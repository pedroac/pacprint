#define _GNU_SOURCE
#include "print.h"
#include "cmdjob.h"
#include "fileuri.h"
#include "i18n.h"
#include <errno.h>
#include <limits.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const SLOT_KEY[OPT_N] = { "Duplex", "ColorModel", "cupsPrintQuality", "PageSize" };

const char *print_slot_title(OptSlot slot) {
    switch (slot) {
    case OPT_DUPLEX: return _("Two-sided");
    case OPT_COLOR: return _("Color");
    case OPT_QUALITY: return _("Quality");
    default: return _("Paper");
    }
}

const char *print_choice_text(OptSlot slot, const char *value) {
    static const struct { OptSlot slot; const char *value; const char *text; } known[] = {
        { OPT_DUPLEX, "None", N_("Off") }, { OPT_DUPLEX, "DuplexNoTumble", N_("Long edge") }, { OPT_DUPLEX, "DuplexTumble", N_("Short edge") },
        { OPT_QUALITY, "Draft", N_("Draft") }, { OPT_QUALITY, "Normal", N_("Normal") }, { OPT_QUALITY, "High", N_("High") },
    };
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
        if (known[i].slot == slot && strcmp(known[i].value, value) == 0) return _(known[i].text);
    if (slot == OPT_COLOR) return strcasestr(value, "gray") ? _("Grayscale") : _("Color");
    return value;
}

/* ---- parsing ---- */

/* The next line of text into line (cut if long), and where the one after it starts; NULL at the end. */
static const char *next_line(const char *p, char *line, size_t size) {
    if (!*p) return NULL;
    size_t n = strcspn(p, "\n");
    size_t take = n < size - 1 ? n : size - 1;
    memcpy(line, p, take);
    line[take] = '\0';
    return p[n] == '\n' ? p + n + 1 : p + n;
}

void print_parse_printers(const char *accepting, const char *default_dest, PrinterList *out) {
    out->count = 0;
    out->def = 0;
    char line[512];
    for (const char *p = accepting; (p = next_line(p, line, sizeof(line))) != NULL;) {
        /* "Name accepting requests since ...": a name has no spaces; "not accepting" is a printer that takes nothing now. */
        char *space = strchr(line, ' ');
        if (!space || out->count >= PRINTERS_MAX) continue;
        if (strncmp(space + 1, "accepting requests", 18) != 0) continue;
        size_t n = (size_t)(space - line);
        if (n == 0 || n >= NAME_LEN) continue;
        memcpy(out->names[out->count], line, n);
        out->names[out->count][n] = '\0';
        out->count++;
    }
    static const char head[] = "system default destination: ";
    if (strncmp(default_dest, head, sizeof(head) - 1) == 0) {
        size_t n = strcspn(default_dest + sizeof(head) - 1, "\n");
        for (int i = 0; i < out->count; i++)
            if (strlen(out->names[i]) == n && strncmp(out->names[i], default_dest + sizeof(head) - 1, n) == 0) out->def = i;
    }
}

int print_find(const PrintOpt *o, const char *want, bool exact) {
    for (int i = 0; i < o->n; i++)
        if (exact ? strcmp(o->val[i], want) == 0 : strstr(o->val[i], want) != NULL) return i;
    return -1;
}

/* Whether a choice of the paper sizes is one that people use: the rest (envelopes, borderless, photo sizes) are for lp -o PageSize=. */
static bool usual_size(const char *v) {
    static const char *const sizes[] = { "A4", "A5", "A6", "Letter", "Legal" };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
        if (strcmp(v, sizes[i]) == 0) return true;
    return false;
}

static void add_choice(PrintOpt *o, const char *v, size_t n, bool is_default) {
    if (n == 0 || n >= sizeof(o->val[0]) || o->n >= CHOICES_MAX) return;
    memcpy(o->val[o->n], v, n);
    o->val[o->n][n] = '\0';
    if (is_default) o->def = o->n;
    o->n++;
}

/* The choices on the rest of a line ("a *b c"), as the slot wants them. */
static void parse_choices(OptSlot slot, const char *p, PrintOpt *o) {
    bool gray_taken = false;
    while (*p) {
        while (*p == ' ') p++;
        bool is_default = *p == '*';
        if (is_default) p++;
        size_t n = strcspn(p, " ");
        char v[40] = "";
        if (n < sizeof(v)) { memcpy(v, p, n); v[n] = '\0'; }
        p += n;
        if (!v[0] || strncmp(v, "Custom.", 7) == 0) continue;
        bool keep = true;
        if (slot == OPT_COLOR) {   /* the default, and the first one that is gray */
            bool gray = strcasestr(v, "gray") != NULL;
            keep = is_default || (gray && !gray_taken);
            if (gray && keep) gray_taken = true;
        } else if (slot == OPT_SIZE) {
            keep = is_default || usual_size(v);
        }
        if (keep) add_choice(o, v, strlen(v), is_default);
    }
}

void print_parse_options(const char *text, PrinterInfo *out) {
    memset(out, 0, sizeof(*out));
    char line[4096];
    for (const char *p = text; (p = next_line(p, line, sizeof(line))) != NULL;) {
        char *slash = strchr(line, '/'), *colon = strchr(line, ':');
        if (!slash || !colon || slash > colon) continue;
        *slash = '\0';
        for (int s = 0; s < OPT_N; s++) {
            if (strcmp(line, SLOT_KEY[s]) != 0 || out->opt[s].n > 0) continue;
            PrintOpt *o = &out->opt[s];
            snprintf(o->key, sizeof(o->key), "%s", SLOT_KEY[s]);
            parse_choices((OptSlot)s, colon + 1, o);
            if (o->n < 2) memset(o, 0, sizeof(*o));   /* nothing to choose */
        }
    }
}

bool print_parse_job_id(const char *text, char *id, size_t size) {
    static const char head[] = "request id is ";
    for (const char *p = text; p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {   /* on a line of its own: lp may say something before */
        if (strncmp(p, head, sizeof(head) - 1) != 0) continue;
        size_t n = strcspn(p + sizeof(head) - 1, " \n");
        if (n == 0 || n >= size) return false;
        memcpy(id, p + sizeof(head) - 1, n);
        id[n] = '\0';
        return true;
    }
    return false;
}

bool print_pages_ok(const char *pages) {
    bool digit = false;
    for (const char *p = pages; *p; p++) {
        if (*p >= '0' && *p <= '9') digit = true;
        else if (*p != ',' && *p != '-') return false;
    }
    return digit;
}

/* ---- running them ---- */

/* Runs argv with no shell, waits at most PROGRAM_WAIT_MS and keeps what it says (with its errors if want_err). True if it exited with 0. */
/* job_start keeps the environment it makes in one buffer: threads start their programs one at a time. */
static pthread_mutex_t start_lock = PTHREAD_MUTEX_INITIALIZER;

static bool run_for(char *const argv[], bool want_err, char *out, size_t size, bool *started, long long wait_ms) {
    Job j;
    job_init(&j, size);
    out[0] = '\0';
    pthread_mutex_lock(&start_lock);
    *started = job_start(&j, argv, NULL, want_err, wait_ms);
    pthread_mutex_unlock(&start_lock);
    if (!*started) {
        job_free(&j);
        return false;
    }
    bool ok = false;
    for (;;) {
        long long left = j.deadline - job_now_ms();
        if (left <= 0) {
            job_kill(&j);
            job_free(&j);
            return false;
        }
        struct pollfd p = { .fd = j.fd, .events = POLLIN };
        int r = poll(&p, 1, left > INT_MAX ? INT_MAX : (int)left);
        if (r < 0 && errno != EINTR) {
            job_kill(&j);
            job_free(&j);
            return false;
        }
        if (job_read(&j, &ok) == 1) break;
    }
    snprintf(out, size, "%s", j.buf ? j.buf : "");
    job_free(&j);
    return ok;
}

static bool run(char *const argv[], bool want_err, char *out, size_t size, bool *started) {
    return run_for(argv, want_err, out, size, started, PROGRAM_WAIT_MS);
}

/* The first line of what a program said, for the person. */
static void say(const char *program, bool started, const char *output, char *message, size_t size) {
    if (!started) {
        snprintf(message, size, _("Can't run %s: is CUPS installed?"), program);
        return;
    }
    int len = (int)strcspn(output, "\n");
    if (len > 0) snprintf(message, size, _("%s failed: %.*s"), program, len, output);
    else snprintf(message, size, _("%s failed"), program);
}

bool print_printers(PrinterList *out, char *message, size_t message_size) {
    static char accepting[OUTPUT_MAX], dest[OUTPUT_MAX];
    char *a[] = { "lpstat", "-a", NULL }, *d[] = { "lpstat", "-d", NULL };
    bool started;
    /* lpstat -a exits with 1 and says "No destinations added." when there is none: that is no printers, not a failure. */
    bool ok = run(a, false, accepting, sizeof(accepting), &started);
    if (!started) {
        say("lpstat", false, "", message, message_size);
        return false;
    }
    if (!ok) accepting[0] = '\0';
    run(d, false, dest, sizeof(dest), &started);
    print_parse_printers(accepting, dest, out);
    return true;
}

bool print_default_name(char *name, size_t size) {
    static char dest[OUTPUT_MAX];
    static const char head[] = "system default destination: ";
    char *d[] = { "lpstat", "-d", NULL };
    bool started;
    name[0] = '\0';
    run(d, false, dest, sizeof(dest), &started);
    if (strncmp(dest, head, sizeof(head) - 1) != 0) return false;
    size_t n = strcspn(dest + sizeof(head) - 1, "\n");
    if (n == 0 || n >= size) return false;
    memcpy(name, dest + sizeof(head) - 1, n);
    name[n] = '\0';
    return true;
}

bool print_info(const char *printer, PrinterInfo *out, char *message, size_t message_size) {
    static char text[OUTPUT_MAX];
    char *argv[] = { "lpoptions", "-p", (char *)printer, "-l", NULL };
    bool started;
    if (!run(argv, false, text, sizeof(text), &started)) {
        memset(out, 0, sizeof(*out));
        say("lpoptions", started, text, message, message_size);
        return false;
    }
    print_parse_options(text, out);
    return true;
}

/* ---- the pages that were left out ---- */

/* Whether `page` is in a list like "1-3,5" ("3-" is from 3 on, "-5" up to 5). */
static bool spec_has(const char *spec, int page) {
    const char *p = spec;
    while (*p) {
        long lo = 1, hi = INT_MAX;
        bool has_lo = false;
        if (*p >= '0' && *p <= '9') { lo = strtol(p, (char **)&p, 10); hi = lo; has_lo = true; }
        if (*p == '-') {
            p++;
            hi = INT_MAX;
            if (*p >= '0' && *p <= '9') hi = strtol(p, (char **)&p, 10);
        } else if (!has_lo) {
            p++;
            continue;
        }
        if (page >= lo && page <= hi) return true;
        if (*p == ',') p++;
    }
    return false;
}

/* Page `page` (from 1) of file i goes: it was not left out, and it is in the pages that were asked for, if any were. */
static bool page_kept(const PrintJob *job, int i, int page) {
    if (page <= PREVIEW_PAGES_MAX && job->skip[i][page - 1]) return false;
    return !job->pages[0] || spec_has(job->pages, page);
}

static bool file_has_skips(const PrintJob *job, int i) {
    for (int p = 0; p < PREVIEW_PAGES_MAX && p < job->npages[i]; p++)
        if (job->skip[i][p]) return true;
    return false;
}

bool print_has_skips(const PrintJob *job) {
    for (int i = 0; i < job->nfiles; i++)
        if (file_has_skips(job, i)) return true;
    return false;
}

int print_kept_pages(const PrintJob *job, int i) {
    if (i < 0 || i >= job->nfiles || job->npages[i] <= 0) return -1;
    int n = job->npages[i];
    for (int p = 0; p < PREVIEW_PAGES_MAX && p < job->npages[i]; p++)
        if (job->skip[i][p]) n--;
    return n;
}

/* The pages of file i that go, as ranges ("1-3,5"). False if they do not fit. */
static bool kept_ranges(const PrintJob *job, int i, char *out, size_t size, int *count) {
    int n = job->npages[i];
    size_t used = 0;
    *count = 0;
    out[0] = '\0';
    for (int p = 1; p <= n;) {
        if (!page_kept(job, i, p)) { p++; continue; }
        int q = p;
        while (q < n && page_kept(job, i, q + 1)) q++;
        *count += q - p + 1;
        int w = q > p ? snprintf(out + used, size - used, "%s%d-%d", used ? "," : "", p, q)
                      : snprintf(out + used, size - used, "%s%d", used ? "," : "", p);
        if (w < 0 || (size_t)w >= size - used) return false;
        used += (size_t)w;
        p = q + 1;
    }
    return true;
}

/* The arguments of lp for the whole job (only < 0) or for file `only` alone, with the pages it keeps. */
static bool build_argv(const PrintJob *job, const PrinterInfo *info, int only, char *argv[], size_t max, char *text, size_t text_size) {
    size_t n = 0, used = 0;
#define ARG(s) do { if (n + 1 >= max) return false; argv[n++] = (s); } while (0)
#define TEXT(...) ({ int w_ = snprintf(text + used, text_size - used, __VA_ARGS__); char *at_ = text + used; \
                     if (w_ < 0 || (size_t)w_ >= text_size - used) return false; used += (size_t)w_ + 1; at_; })
    if (job->nfiles <= 0 || job->printer[0] == '\0' || only >= job->nfiles) return false;
    char ranges[512];
    const char *pages = job->pages;
    if (only >= 0 && job->npages[only] > 0 && file_has_skips(job, only)) {
        int count;
        if (!kept_ranges(job, only, ranges, sizeof(ranges), &count) || count == 0) return false;
        pages = ranges;
    }
    ARG("lp");
    ARG("-d");
    ARG((char *)job->printer);
    if (job->copies > 1) {
        ARG("-n");
        ARG(TEXT("%d", job->copies));
    }
    if (pages[0]) {
        if (!print_pages_ok(pages)) return false;
        ARG("-P");
        ARG(TEXT("%s", pages));
    }
    for (int s = 0; s < OPT_N; s++) {
        const PrintOpt *o = &info->opt[s];
        if (o->n == 0 || job->choice[s] == o->def || job->choice[s] < 0 || job->choice[s] >= o->n) continue;
        ARG("-o");
        ARG(TEXT("%s=%s", o->key, o->val[job->choice[s]]));
    }
    for (int i = only >= 0 ? only : 0; i < (only >= 0 ? only + 1 : job->nfiles); i++) {
        if (job->files[i][0] != '/') return false;   /* an absolute path never starts with "-", so lp cannot take it for an option */
        ARG((char *)job->files[i]);
    }
    argv[n] = NULL;
#undef ARG
#undef TEXT
    return true;
}

bool print_argv(const PrintJob *job, const PrinterInfo *info, char *argv[], size_t max, char *text, size_t text_size) {
    return build_argv(job, info, -1, argv, max, text, text_size);
}

bool print_argv_file(const PrintJob *job, const PrinterInfo *info, int file, char *argv[], size_t max, char *text, size_t text_size) {
    return file >= 0 && build_argv(job, info, file, argv, max, text, text_size);
}

bool print_submit(const PrintJob *job, const PrinterInfo *info, char *id, size_t id_size, char *message, size_t message_size) {
    char *argv[16 + FILES_MAX], text[768];
    id[0] = '\0';
    /* Pages left out are different for each file, and lp takes one list for all of them: then each file goes on its own. */
    bool each = print_has_skips(job);
    int sent = 0;
    for (int i = each ? 0 : -1; i < (each ? job->nfiles : 0); i++) {
        if (each && print_kept_pages(job, i) == 0) continue;   /* all of its pages were left out */
        if (!build_argv(job, info, i, argv, sizeof(argv) / sizeof(argv[0]), text, sizeof(text))) {
            snprintf(message, message_size, "%s", _("Nothing to print, or the choices do not fit"));
            return false;
        }
        char out[1024], one[128];
        bool started;
        if (!run(argv, true, out, sizeof(out), &started)) {
            say("lp", started, out, message, message_size);
            return false;
        }
        if (print_parse_job_id(out, one, sizeof(one))) snprintf(id, id_size, "%s", one);   /* printed, though lp may not say its id */
        sent++;
    }
    if (sent == 0) {
        snprintf(message, message_size, "%s", _("Nothing to print, or the choices do not fit"));
        return false;
    }
    return true;
}

static bool file_ok(const char *path, bool empty_ok, char *out, size_t size, char *message, size_t message_size) {
    char real[PATH_MAX];
    struct stat st;
    if (!realpath(path, real)) {
        snprintf(message, message_size, _("%s: %s"), path, strerror(errno));
        return false;
    }
    if (stat(real, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(message, message_size, _("%s is not a file"), path);
        return false;
    }
    if (access(real, R_OK) != 0) {
        snprintf(message, message_size, _("%s: %s"), path, strerror(errno));
        return false;
    }
    if (st.st_size == 0 && !empty_ok) {
        snprintf(message, message_size, _("%s is empty"), path);
        return false;
    }
    int n = snprintf(out, size, "%s", real);
    if (n < 0 || (size_t)n >= size) {
        snprintf(message, message_size, "%s", _("The path is too long"));
        return false;
    }
    return true;
}

bool print_file(const char *path, char *out, size_t size, char *message, size_t message_size) {
    return file_ok(path, false, out, size, message, message_size);
}

bool print_file_pending(const char *path, char *out, size_t size, char *message, size_t message_size) {
    return file_ok(path, true, out, size, message, message_size);
}

int print_count_pages(const char *path) {
    char out[4096], *argv[] = { "pdfinfo", (char *)path, NULL };
    bool started;
    if (!run(argv, false, out, sizeof(out), &started)) return -1;
    const char *p = strstr(out, "Pages:");
    int n = p ? atoi(p + 6) : 0;
    return n > 0 ? n : -1;
}

/* ---- web pages and pictures of pages ---- */

bool print_is_html(const char *path) {
    const char *dot = strrchr(path, '.');
    return dot && (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0 || strcasecmp(dot, ".xhtml") == 0);
}

static pthread_mutex_t temp_lock = PTHREAD_MUTEX_INITIALIZER;
static char temp_dir[PATH_MAX];

const char *print_tempdir(void) {
    pthread_mutex_lock(&temp_lock);
    if (!temp_dir[0]) {
        const char *base = getenv("XDG_RUNTIME_DIR");
        char made[PATH_MAX];
        if (!base || base[0] != '/') base = "/tmp";
        int n = snprintf(made, sizeof(made), "%s/pacprint-XXXXXX", base);
        if (n > 0 && (size_t)n < sizeof(made) && mkdtemp(made)) snprintf(temp_dir, sizeof(temp_dir), "%s", made);
    }
    const char *dir = temp_dir[0] ? temp_dir : NULL;
    pthread_mutex_unlock(&temp_lock);
    return dir;
}

void print_tempdir_remove(void) {
    pthread_mutex_lock(&temp_lock);
    DIR *d = temp_dir[0] ? opendir(temp_dir) : NULL;
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL)
            if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) unlinkat(dirfd(d), e->d_name, 0);
        closedir(d);
        rmdir(temp_dir);
    }
    temp_dir[0] = '\0';
    pthread_mutex_unlock(&temp_lock);
}

bool print_html_to_pdf(const char *html, bool landscape, char *out, size_t size, char *message, size_t message_size) {
    char uri[PATH_LEN * 3], pdf[PATH_MAX], text[OUTPUT_MAX];
    const char *dir = print_tempdir();
    if (!dir) {
        snprintf(message, message_size, "%s", _("Can't make a folder for the PDF"));
        return false;
    }
    if (!fileuri_write(html, "/-_.~", uri, sizeof(uri))) {
        snprintf(message, message_size, "%s", _("The path is too long"));
        return false;
    }
    const char *name = strrchr(html, '/');
    name = name ? name + 1 : html;
    int stem = (int)(strrchr(name, '.') ? (size_t)(strrchr(name, '.') - name) : strlen(name));
    if (stem > 100) stem = 100;
    /* The name of the page, as the window will show it; a second page of the same name gets a number. */
    for (int i = 0;; i++) {
        int n = i == 0 ? snprintf(pdf, sizeof(pdf), "%s/%.*s.pdf", dir, stem, name) : snprintf(pdf, sizeof(pdf), "%s/%.*s-%d.pdf", dir, stem, name, i + 1);
        if (n < 0 || (size_t)n >= sizeof(pdf) || i > 99) {
            snprintf(message, message_size, "%s", _("The path is too long"));
            return false;
        }
        if (access(pdf, F_OK) != 0) break;
    }
    char *argv[] = { "pacprint-html2pdf", landscape ? "-l" : uri, landscape ? uri : pdf, landscape ? pdf : NULL, NULL };
    bool started;
    struct stat st;
    if (!run_for(argv, true, text, sizeof(text), &started, HTML_WAIT_MS) || stat(pdf, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
        if (!started) snprintf(message, message_size, _("Can't run %s: build it with make pacprint-html2pdf"), "pacprint-html2pdf");
        else say("pacprint-html2pdf", true, text, message, message_size);
        return false;
    }
    int n = snprintf(out, size, "%s", pdf);
    if (n < 0 || (size_t)n >= size) {
        snprintf(message, message_size, "%s", _("The path is too long"));
        return false;
    }
    return true;
}

bool print_render_page(const char *pdf, int page, int width, char *png, size_t size) {
    const char *dir = print_tempdir();
    char prefix[PATH_MAX], first[16], w[16], text[256];
    if (!dir || page < 1 || width < 1 || pdf[0] != '/') return false;
    int n = snprintf(prefix, sizeof(prefix), "%s/page", dir);
    if (n < 0 || (size_t)n >= sizeof(prefix) || snprintf(png, size, "%s.png", prefix) >= (int)size) return false;
    snprintf(first, sizeof(first), "%d", page);
    snprintf(w, sizeof(w), "%d", width);
    /* -singlefile: the file is exactly prefix.png, not prefix-07.png. */
    char *argv[] = { "pdftoppm", "-png", "-singlefile", "-f", first, "-l", first, "-scale-to-x", w, "-scale-to-y", "-1", (char *)pdf, prefix, NULL };
    bool started;
    return run(argv, false, text, sizeof(text), &started);
}

void print_job_remove(PrintJob *job, int i) {
    if (i < 0 || i >= job->nfiles) return;
    for (int k = i; k + 1 < job->nfiles; k++) {
        memcpy(job->files[k], job->files[k + 1], PATH_LEN);
        job->npages[k] = job->npages[k + 1];
        memcpy(job->source[k], job->source[k + 1], PATH_LEN);
        memcpy(job->skip[k], job->skip[k + 1], sizeof(job->skip[k]));
    }
    job->nfiles--;
    memset(job->skip[job->nfiles], 0, sizeof(job->skip[0]));
}
