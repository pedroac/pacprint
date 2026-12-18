#define _GNU_SOURCE
#include "config.h"
#include "config_file.h"
#include "gui_kit.h"
#include "i18n.h"
#include "language.h"
#include "options.h"
#include "preview.h"
#include "print.h"
#include "setting.h"
#include "ui.h"
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <locale.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *const app_name = "pacprint";

static Options options = { .copies = 1, .speech = true };

static void usage(FILE *out) {
    fputs(_("Usage: pacprint [OPTION]... [FILE]...\n"
            "Prints files on a CUPS printer. A window shows what will be printed; Enter prints. Files can also be dropped on it.\n"
            "A web page (.html) is made a PDF first, if pacprint-html2pdf is installed.\n"
            "\n"
            "  -d, --printer=NAME  the printer (the default one of CUPS if not said)\n"
            "  -n, --copies=N      how many copies\n"
            "  -P, --pages=RANGE   which pages, like 1-3,5\n"
            "      --duplex=SIDES  off, long or short (print on both sides)\n"
            "      --gray          black and white\n"
            "  -L, --landscape     web pages on sheets that are wider than tall (portrait if not said)\n"
            "  -y, --now           print at once, with no window\n"
            "      --wait          the file is still being written: standard input says \"ready\" when it is done\n"
            "                      (closed without it, the file failed); Print is off until then\n"
            "  -h, --help          show this help and exit\n"
            "\n"
            "Exit status: 0 printed (or the window closed), 1 failed, 2 wrong arguments.\n"), out);
}

/* Waits for something to happen on the window, and reads it. False if it is gone. */
static bool wait_window(Kit *kit, Ui *ui, Win *win, int input, bool *input_ready, int loader, bool *loader_ready, int wake) {
    bool prepared = win_prepare(win);
    int wait = kit_speech_timeout(kit), t;
    struct pollfd fds[4] = { { .fd = prepared ? win_fd(win) : -1, .events = POLLIN }, { .fd = input, .events = POLLIN },
                             { .fd = loader, .events = POLLIN }, { .fd = wake, .events = POLLIN } };
    struct pollfd *fd = &fds[0];
    if (!prepared) wait = 0;
    if ((t = win_repeat_timeout(win)) >= 0 && (wait < 0 || t < wait)) wait = t;
    if ((t = ui_timeout(ui)) >= 0 && (wait < 0 || t < wait)) wait = t;
    if (poll(fds, 4, wait) < 0) fds[0].revents = fds[1].revents = fds[2].revents = fds[3].revents = 0;
    if (fds[3].revents & POLLIN) {   /* a page picture or a web page is ready: the loop looks, and the window is drawn again */
        char drain[64];
        while (read(wake, drain, sizeof drain) > 0) {}
        kit->dirty = true;
    }
    *input_ready = fds[1].revents != 0;
    *loader_ready = fds[2].revents != 0;
    bool ok = prepared && win_read(win, fd->revents & POLLIN) && !(fd->revents & (POLLERR | POLLHUP));
    if (ok) win_repeat(win);
    ui_tick(ui);
    kit_speech_tick(kit);
    return ok && win_running(win);
}

/* What the person asked for on the command line, over a printer's own choices. */
static void apply_wishes(PrintJob *job, const PrinterInfo *info) {
    const PrintOpt *d = &info->opt[OPT_DUPLEX], *c = &info->opt[OPT_COLOR];
    int i;
    if (options.duplex == DUPLEX_OFF && (i = print_find(d, "None", true)) >= 0) job->choice[OPT_DUPLEX] = i;
    if (options.duplex == DUPLEX_LONG && (i = print_find(d, "DuplexNoTumble", true)) >= 0) job->choice[OPT_DUPLEX] = i;
    if (options.duplex == DUPLEX_SHORT && (i = print_find(d, "DuplexTumble", true)) >= 0) job->choice[OPT_DUPLEX] = i;
    if (options.gray && (i = print_find(c, "ray", false)) >= 0) job->choice[OPT_COLOR] = i;
}

/* Makes `name` the printer of the job: reads what it can do and starts the choices at its own. */
static bool select_printer(PrintJob *job, PrinterInfo *info, const char *name, char *message, size_t size) {
    snprintf(job->printer, sizeof(job->printer), "%s", name);
    bool ok = print_info(name, info, message, size);
    for (int s = 0; s < OPT_N; s++) job->choice[s] = info->opt[s].def;
    apply_wishes(job, info);
    return ok;
}

static void print_now(const PrintJob *job, const PrinterInfo *info, bool *ok, char *text, size_t size) {
    char id[NAME_LEN];
    *ok = print_submit(job, info, id, sizeof(id), text, size);
    if (*ok && id[0]) snprintf(text, size, _("Sent to %s, job %s"), job->printer, id);
    else if (*ok) snprintf(text, size, _("Sent to %s"), job->printer);
}

/* A web page made a PDF, on a thread: WebKit takes seconds to start and lay it out. The thread fills this and says so; the window's data is only
 * changed by the main thread, when it sees it is done. */
typedef struct {
    char source[PATH_LEN], pdf[PATH_LEN], message[MESSAGE_MAX];
    bool ok, landscape;         /* the layout it was made in */
    atomic_bool finished;
    bool running, threaded;
    pthread_t thread;
    int wake_fd;
} Convert;

static void *convert_thread(void *arg) {
    Convert *c = arg;
    c->ok = print_html_to_pdf(c->source, c->landscape, c->pdf, sizeof(c->pdf), c->message, sizeof(c->message));
    atomic_store(&c->finished, true);
    char b = 1;
    ssize_t w = write(c->wake_fd, &b, 1);
    (void)w;
    return NULL;
}

/* Takes the answer of the conversion, if it is ready: the PDF takes the place of the page in the job, or the page is left out and why is said. */
static void convert_take(Convert *c, PrintJob *job, Ui *u) {
    if (c->threaded) pthread_join(c->thread, NULL);
    c->running = false;
    for (int i = 0; i < job->nfiles; i++) {
        if (strcmp(job->files[i], c->source) != 0) continue;
        if (c->ok && c->landscape != job->landscape) {
            break;   /* the layout was changed meanwhile: the page stays as it is, and is made again */
        } else if (c->ok) {
            snprintf(job->source[i], PATH_LEN, "%s", c->source);
            snprintf(job->files[i], PATH_LEN, "%s", c->pdf);
            job->npages[i] = 0;
        } else {
            print_job_remove(job, i);
            fprintf(stderr, "%s: %s\n", app_name, c->message);
            ui_result(u, false, c->message);
        }
        break;
    }
}

/* Makes PDFs of the web pages in the job, one at a time, once they are written. True while there is one still to be done. */
static bool convert_step(Convert *c, PrintJob *job, Ui *u, bool written) {
    if (c->running && atomic_load(&c->finished)) convert_take(c, job, u);
    if (c->running) return true;
    for (int i = 0; i < job->nfiles; i++) {
        if (!print_is_html(job->files[i])) continue;
        if (!written) return true;   /* the file is still being written: it is made a PDF when it is done */
        snprintf(c->source, sizeof(c->source), "%s", job->files[i]);
        c->landscape = job->landscape;
        atomic_store(&c->finished, false);
        c->threaded = pthread_create(&c->thread, NULL, convert_thread, c) == 0;
        if (c->threaded) {
            c->running = true;
        } else {   /* no thread: as slow as it is, here */
            c->ok = print_html_to_pdf(c->source, c->landscape, c->pdf, sizeof(c->pdf), c->message, sizeof(c->message));
            convert_take(c, job, u);
            return convert_step(c, job, u, written);
        }
        return true;
    }
    return false;
}

/* lpoptions on a thread, for the printer that is likely to be the one: it waits as long as lpstat does, so they run together. */
typedef struct { char printer[NAME_LEN]; PrinterInfo info; char message[MESSAGE_MAX]; bool ok; } Early;

static void *early_info(void *arg) {
    Early *e = arg;
    e->ok = print_info(e->printer, &e->info, e->message, sizeof(e->message));
    return NULL;
}

/* Asks CUPS which printers there are and what the one to use can do. This takes a second or two on some machines (each CUPS program waits for
 * printers it may find on the network), so the window is open first. What is wrong goes in note and the status. */
static void load(PrintJob *job, PrinterInfo *info, PrinterList *printers, char *note, size_t note_size, int *status) {
    char message[MESSAGE_MAX];
    static Early early;
    pthread_t thread;
    snprintf(early.printer, sizeof(early.printer), "%s", options.printer);
    if (!early.printer[0]) print_default_name(early.printer, sizeof(early.printer));
    bool threaded = early.printer[0] && pthread_create(&thread, NULL, early_info, &early) == 0;
    bool listed = print_printers(printers, message, sizeof(message));
    if (threaded) pthread_join(thread, NULL);
    if (!listed) {
        fprintf(stderr, "%s: %s\n", app_name, message);
        snprintf(note, note_size, "%s", message);
        *status = 1;
    } else if (printers->count == 0) {
        snprintf(note, note_size, "%s", _("No printer is set up in CUPS, or none is accepting jobs"));
        *status = 1;
    } else {
        const char *want = options.printer[0] ? options.printer : printers->names[printers->def];
        bool known = false;
        for (int i = 0; i < printers->count; i++) known |= strcmp(printers->names[i], want) == 0;
        if (!known) {
            snprintf(note, note_size, _("There is no printer called %s"), want);
            fprintf(stderr, "%s: %s\n", app_name, note);
            *status = 1;
            want = printers->names[printers->def];
        }
        bool ok;
        if (threaded && strcmp(want, early.printer) == 0) {   /* already read: the same as select_printer would */
            snprintf(job->printer, sizeof(job->printer), "%s", want);
            *info = early.info;
            snprintf(message, sizeof(message), "%s", early.message);
            for (int s = 0; s < OPT_N; s++) job->choice[s] = info->opt[s].def;
            apply_wishes(job, info);
            ok = early.ok;
        } else {
            ok = select_printer(job, info, want, message, sizeof(message));
        }
        if (!ok) {
            fprintf(stderr, "%s: %s\n", app_name, message);
            if (!note[0]) snprintf(note, note_size, "%s", message);
        }
    }
}

/* What the thread that asks CUPS fills in; the window's own data is only changed by the main thread, when the thread is done. */
typedef struct {
    PrintJob job;                   /* only printer and choice[] are used */
    PrinterInfo info;
    PrinterList printers;
    char note[MESSAGE_MAX];
    int status;
    int done_fd;                    /* a byte is written when everything above is filled */
} Loaded;

static void *load_thread(void *arg) {
    Loaded *l = arg;
    load(&l->job, &l->info, &l->printers, l->note, sizeof(l->note), &l->status);
    char b = 1;
    while (write(l->done_fd, &b, 1) < 0 && errno == EINTR) {}
    return NULL;
}

int main(int argc, char **argv) {
#ifndef NO_I18N
    setlocale(LC_MESSAGES, "");
    bindtextdomain("pacprint", LOCALEDIR);
    bind_textdomain_codeset("pacprint", "UTF-8");
    textdomain("pacprint");
#endif
    pac_config_load(app_name, options_config, &options);
#ifndef NO_I18N
    const char *language = pac_setting("language");
    if (language && *language) pac_set_language(language);
#endif
    switch (options_args(&options, argc, argv)) {
    case ARGS_HELP: usage(stdout); return 0;
    case ARGS_BAD: usage(stderr); return 2;
    case ARGS_RUN: break;
    }

    static PrintJob job;
    static PrinterInfo info;
    static PrinterList printers;
    char message[MESSAGE_MAX], note[MESSAGE_MAX] = "";
    job.copies = options.copies;
    job.landscape = options.landscape;
    snprintf(job.pages, sizeof(job.pages), "%s", options.pages);

    /* A file that can't be printed is said; the others are printed. */
    int status = 0;
    for (int i = optind; i < argc; i++) {
        if (job.nfiles >= FILES_MAX) {
            fprintf(stderr, _("%s: no more than %d files at a time\n"), app_name, FILES_MAX);
            break;
        }
        if ((options.wait ? print_file_pending : print_file)(argv[i], job.files[job.nfiles], PATH_LEN, message, sizeof(message))) {
            job.nfiles++;
        } else {
            fprintf(stderr, "%s: %s\n", app_name, message);
            snprintf(note, sizeof(note), "%s", message);
            status = 1;
        }
    }

    if (options.wait && (options.now || job.nfiles != 1)) {
        fprintf(stderr, _("%s: --wait is for one file, and not with --now\n"), app_name);
        return 2;
    }
    if (options.now) {
        load(&job, &info, &printers, note, sizeof(note), &status);
        if (job.nfiles == 0 || printers.count == 0 || status != 0) {
            if (job.nfiles == 0 && status == 0) fprintf(stderr, _("%s: nothing to print\n"), app_name);
            return 1;
        }
        for (int i = 0; i < job.nfiles; i++) {
            if (!print_is_html(job.files[i])) continue;
            char pdf[PATH_LEN];
            if (!print_html_to_pdf(job.files[i], job.landscape, pdf, sizeof(pdf), message, sizeof(message))) {
                fprintf(stderr, "%s: %s\n", app_name, message);
                print_tempdir_remove();
                return 1;
            }
            memcpy(job.files[i], pdf, sizeof(pdf));
        }
        bool ok;
        print_now(&job, &info, &ok, message, sizeof(message));
        if (ok) printf("%s\n", message);
        else fprintf(stderr, "%s: %s\n", app_name, message);
        print_tempdir_remove();
        return ok ? 0 : 1;
    }
    /* The window is not waited for: CUPS is asked at once, on a thread, and the window takes what it says when it comes. */
    static Loaded loaded_data;
    int loader_pipe[2] = { -1, -1 };
    pthread_t loader;
    bool loader_started = false;
    if (pipe2(loader_pipe, O_CLOEXEC) == 0) {
        snprintf(loaded_data.note, sizeof(loaded_data.note), "%s", note);
        loaded_data.done_fd = loader_pipe[1];
        loader_started = pthread_create(&loader, NULL, load_thread, &loaded_data) == 0;
    }
    if (!loader_started) { /* no thread: ask here, before the window, as slow as that is */
        load(&loaded_data.job, &loaded_data.info, &loaded_data.printers, loaded_data.note, sizeof(loaded_data.note), &loaded_data.status);
        loader_pipe[0] = -1;
    }
    const char *contrast = pac_setting("contrast"), *scale_text = pac_setting("text_scale");
    UiOptions uo = { .has_text_size_min = options.has_min, .has_text_size_max = options.has_max,
                     .text_size_min = options.text_size_min, .text_size_max = options.text_size_max, .speech = options.speech,
                     .high_contrast = contrast && strcmp(contrast, "high") == 0, .text_scale = 1,
                     .font = pac_setting("font"), .language = pac_setting("language") };
    if (scale_text) pac_text_scale_parse(scale_text, &uo.text_scale);
    static Kit kit;
    if (!kit_init(&kit, &uo)) {
        fprintf(stderr, _("%s: could not load a font\n"), app_name);
        return 1;
    }
    /* What the threads that make the pictures of pages and the PDFs of web pages say, to wake the loop. */
    int wake[2] = { -1, -1 };
    if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0) wake[0] = wake[1] = -1;
    Preview *preview = wake[1] >= 0 ? preview_start(wake[1]) : NULL;
    static Convert convert;
    convert.wake_fd = wake[1];
    Ui *u = ui_open(&kit, &printers, &info, &job, preview, "");
    if (!u) {
        fprintf(stderr, _("%s: could not open the window (needs a Wayland compositor with wlr-layer-shell)\n"), app_name);
        preview_stop(preview);
        kit_destroy(&kit);
        return 1;
    }
    int loaded = 0;
    status = 0;
    bool loader_ready = !loader_started;
    Win *win = ui_win(u);
    ui_loading(u, true);
    int input = -1;                    /* standard input, while the file is being written */
    char said[16] = "";
    if (options.wait) { input = STDIN_FILENO; ui_pending(u, true); }
    bool input_ready = false, was_busy = options.wait;
    do {
        if (input >= 0 && input_ready) {
            char buf[16];
            ssize_t n = read(input, buf, sizeof buf);
            if (n > 0) {
                size_t have = strlen(said);
                for (ssize_t i = 0; i < n && have < sizeof said - 1; i++) said[have++] = buf[i];
                said[have] = '\0';
            }
            if (strncmp(said, "ready", 5) == 0) {
                input = -1;
            } else if (n <= 0 && !(n < 0 && errno == EINTR)) {
                input = -1;
                job.nfiles = 0;
                ui_pending(u, false);
                ui_result(u, false, _("The page could not be saved"));
                status = 1;
            }
        }
        /* Print is off while the file is being written or a web page is being made a PDF. */
        bool busy = (input >= 0) | convert_step(&convert, &job, u, input < 0);
        if (busy != was_busy) {
            was_busy = busy;
            ui_pending(u, busy);
        }
        if (!loaded && loader_ready) {   /* CUPS has answered: what it said goes to the window */
            if (loader_started) pthread_join(loader, NULL);
            printers = loaded_data.printers;
            info = loaded_data.info;
            snprintf(job.printer, sizeof(job.printer), "%s", loaded_data.job.printer);
            memcpy(job.choice, loaded_data.job.choice, sizeof(job.choice));
            snprintf(note, sizeof(note), "%s", loaded_data.note);
            if (loaded_data.status) status = loaded_data.status;
            ui_loading(u, false);
            ui_info_changed(u);
            if (note[0]) ui_result(u, false, note);
            loaded = 1;
        }
        ui_draw(u);
        UiEvent e = ui_event(u);
        if (e == UI_PRINTER) {
            if (!select_printer(&job, &info, job.printer, message, sizeof(message))) ui_result(u, false, message);
            ui_info_changed(u);
        } else if (e == UI_PRINT) {
            bool ok;
            print_now(&job, &info, &ok, message, sizeof(message));
            ui_result(u, ok, message);
            if (ok) { printf("%s\n", message); fflush(stdout); }
            else status = 1;
        }
    } while (wait_window(&kit, u, win, input, &input_ready, loaded ? -1 : loader_pipe[0], &loader_ready, wake[0]));
    if (!loaded && loader_started) pthread_join(loader, NULL);
    ui_close(u);
    preview_stop(preview);
    print_tempdir_remove();
    kit_destroy(&kit);
    return status;
}
