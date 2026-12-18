/* Unit tests for what needs no Wayland connection: the settings and the command line, reading what the CUPS programs say, the arguments of lp,
 * and printing with stand-ins for lp, lpstat and lpoptions. */
#define _GNU_SOURCE
#include "options.h"
#include "print.h"
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *const app_name = "pacprint";

static int fails;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); fails++; } } while (0)
#define CHECK_STR(got, want) do { if (strcmp((got), (want)) != 0) { printf("FAIL %s:%d: \"%s\" is not \"%s\"\n", __FILE__, __LINE__, (got), (want)); fails++; } } while (0)

static const char *joined(char *const argv[]) {
    static char text[2048];
    text[0] = '\0';
    for (int i = 0; argv[i]; i++) {
        if (i) strcat(text, " ");
        strcat(text, argv[i]);
    }
    return text;
}

/* What the HP ENVY 4520 really said. */
static const char *const ENVY =
    "PageSize/Media Size: 100x150mm 3.5x5 4x6 A4 A4.Borderless A5 A6 Env10 *Legal Letter Letter.Borderless Custom.WIDTHxHEIGHT\n"
    "MediaType/Media Type: *Stationery PhotographicGlossy\n"
    "cupsPrintQuality/cupsPrintQuality: Draft *Normal High\n"
    "ColorModel/Output Mode: *RGB Gray Gray16 DeviceGray DeviceRGB AdobeRGB\n"
    "Duplex/Duplex: *None DuplexNoTumble DuplexTumble\n"
    "OutputBin/OutputBin: *FaceUp\n";

static void test_printers(void) {
    PrinterList l;
    /* The real machine: a queue, and a discovered duplicate that lpstat -a does not list. */
    print_parse_printers("HP_ENVY_4520_series accepting requests since Sat 28 Nov 2026 02:45:24 PM WET\n",
                         "system default destination: HP_ENVY_4520_series\n", &l);
    CHECK(l.count == 1);
    CHECK_STR(l.names[0], "HP_ENVY_4520_series");
    CHECK(l.def == 0);
    print_parse_printers("A accepting requests since x\nB not accepting requests since y\nC accepting requests since z\n",
                         "system default destination: C\n", &l);
    CHECK(l.count == 2);   /* B takes nothing now */
    CHECK_STR(l.names[1], "C");
    CHECK(l.def == 1);
    print_parse_printers("", "no system default destination\n", &l);
    CHECK(l.count == 0);
    print_parse_printers("A accepting requests since x\n", "system default destination: Z\n", &l);
    CHECK(l.count == 1 && l.def == 0);   /* a default that is not there is not used */
    print_parse_printers("garbage\n\n \nA\n", "", &l);
    CHECK(l.count == 0);
}

static void test_options(void) {
    PrinterInfo info;
    print_parse_options(ENVY, &info);
    const PrintOpt *d = &info.opt[OPT_DUPLEX];
    CHECK(d->n == 3 && d->def == 0);
    CHECK_STR(d->key, "Duplex");
    CHECK(print_find(d, "DuplexNoTumble", true) == 1);
    CHECK(print_find(d, "Tumble", true) == -1);
    CHECK(print_find(d, "Tumble", false) == 1);
    const PrintOpt *c = &info.opt[OPT_COLOR];
    CHECK(c->n == 2);   /* the default and one gray */
    CHECK_STR(c->val[c->def], "RGB");
    CHECK_STR(c->val[1], "Gray");
    const PrintOpt *q = &info.opt[OPT_QUALITY];
    CHECK(q->n == 3 && q->def == 1);
    const PrintOpt *p = &info.opt[OPT_SIZE];
    CHECK_STR(p->key, "PageSize");
    CHECK(p->n == 5);   /* A4 A5 A6 Legal Letter: no borderless, no envelopes, no custom */
    CHECK_STR(p->val[p->def], "Legal");
    CHECK_STR(print_choice_text(OPT_DUPLEX, "DuplexNoTumble"), "Long edge");
    CHECK_STR(print_choice_text(OPT_COLOR, "DeviceGray"), "Grayscale");
    CHECK_STR(print_choice_text(OPT_SIZE, "A4"), "A4");

    print_parse_options("Duplex/Duplex: *None\nColorModel/Mode: *Gray\n", &info);   /* one choice is none to make */
    CHECK(info.opt[OPT_DUPLEX].n == 0 && info.opt[OPT_COLOR].n == 0);
    print_parse_options("", &info);
    CHECK(info.opt[OPT_SIZE].n == 0);
    /* Hostile: no colon, a huge word, many values, a key that only starts as ours. */
    char big[20000];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    print_parse_options(big, &info);
    char many[8192] = "PageSize/Size: ";
    for (int i = 0; i < 1000; i++) strcat(many, "A4 ");
    print_parse_options(many, &info);
    CHECK(info.opt[OPT_SIZE].n <= CHOICES_MAX);
    print_parse_options("DuplexExtra/x: a *b\nDuplex: a b\n/Duplex: a b\n", &info);
    CHECK(info.opt[OPT_DUPLEX].n == 0);
}

static void test_job_id(void) {
    char id[32];
    CHECK(print_parse_job_id("request id is HP_ENVY_4520_series-12 (1 file(s))\n", id, sizeof(id)));
    CHECK_STR(id, "HP_ENVY_4520_series-12");
    CHECK(!print_parse_job_id("lp: The printer or class does not exist.\n", id, sizeof(id)));
    CHECK(!print_parse_job_id("request id is \n", id, sizeof(id)));
    CHECK(print_parse_job_id("note\nrequest id is A-1 (1 file(s))\n", id, sizeof(id)) && strcmp(id, "A-1") == 0);
    CHECK(!print_parse_job_id("", id, sizeof(id)));
    CHECK(!print_parse_job_id("request id is Averylongnamethatdoesnotfitinthebuffer-1 x", id, 8));
}

static PrinterInfo envy(void) {
    PrinterInfo i;
    print_parse_options(ENVY, &i);
    return i;
}

static void test_argv(void) {
    PrinterInfo info = envy();
    PrintJob job = { .copies = 1 };
    char *argv[32], text[256];
    snprintf(job.printer, sizeof(job.printer), "P");
    snprintf(job.files[0], PATH_LEN, "/t/a.pdf");
    job.nfiles = 1;
    for (int s = 0; s < OPT_N; s++) job.choice[s] = info.opt[s].def;
    CHECK(print_argv(&job, &info, argv, 32, text, sizeof(text)));
    CHECK_STR(joined(argv), "lp -d P /t/a.pdf");   /* nothing touched: as lp would do it */

    job.copies = 3;
    snprintf(job.pages, sizeof(job.pages), "1-3,5");
    job.choice[OPT_DUPLEX] = print_find(&info.opt[OPT_DUPLEX], "DuplexNoTumble", true);
    job.choice[OPT_COLOR] = 1;
    job.choice[OPT_SIZE] = print_find(&info.opt[OPT_SIZE], "A4", true);
    snprintf(job.files[1], PATH_LEN, "/t/b b.txt");
    job.nfiles = 2;
    CHECK(print_argv(&job, &info, argv, 32, text, sizeof(text)));
    CHECK_STR(joined(argv), "lp -d P -n 3 -P 1-3,5 -o Duplex=DuplexNoTumble -o ColorModel=Gray -o PageSize=A4 /t/a.pdf /t/b b.txt");

    CHECK(!print_argv(&job, &info, argv, 6, text, sizeof(text)));
    CHECK(!print_argv(&job, &info, argv, 32, text, 8));
    snprintf(job.pages, sizeof(job.pages), "1; rm -rf");
    CHECK(!print_argv(&job, &info, argv, 32, text, sizeof(text)));
    job.pages[0] = '\0';
    snprintf(job.files[1], PATH_LEN, "-o");   /* never taken for an option */
    CHECK(!print_argv(&job, &info, argv, 32, text, sizeof(text)));
    job.nfiles = 0;
    CHECK(!print_argv(&job, &info, argv, 32, text, sizeof(text)));
    job.nfiles = 1;
    job.printer[0] = '\0';
    CHECK(!print_argv(&job, &info, argv, 32, text, sizeof(text)));
    /* Pages left out: each file has its own list. */
    job.printer[0] = 'P'; job.printer[1] = '\0';
    job.nfiles = 2;
    snprintf(job.files[1], PATH_LEN, "/t/b.pdf");
    job.npages[0] = 6; job.npages[1] = 3;
    job.skip[0][1] = job.skip[0][2] = job.skip[0][5] = true;   /* 2, 3 and 6 */
    CHECK(print_has_skips(&job) && print_kept_pages(&job, 0) == 3 && print_kept_pages(&job, 1) == 3);
    CHECK(print_argv_file(&job, &info, 0, argv, 32, text, sizeof(text)));
    CHECK_STR(joined(argv), "lp -d P -n 3 -P 1,4-5 -o Duplex=DuplexNoTumble -o ColorModel=Gray -o PageSize=A4 /t/a.pdf");
    CHECK(print_argv_file(&job, &info, 1, argv, 32, text, sizeof(text)));
    CHECK_STR(joined(argv), "lp -d P -n 3 -o Duplex=DuplexNoTumble -o ColorModel=Gray -o PageSize=A4 /t/b.pdf");
    snprintf(job.pages, sizeof(job.pages), "2-4");   /* asked for 2-4 and 3 is left out */
    CHECK(print_argv_file(&job, &info, 0, argv, 32, text, sizeof(text)));
    CHECK_STR(joined(argv), "lp -d P -n 3 -P 4 -o Duplex=DuplexNoTumble -o ColorModel=Gray -o PageSize=A4 /t/a.pdf");
    CHECK(print_argv_file(&job, &info, 1, argv, 32, text, sizeof(text)));
    CHECK_STR(joined(argv), "lp -d P -n 3 -P 2-4 -o Duplex=DuplexNoTumble -o ColorModel=Gray -o PageSize=A4 /t/b.pdf");
    job.pages[0] = '\0';
    for (int k = 0; k < 6; k++) job.skip[0][k] = true;
    CHECK(print_kept_pages(&job, 0) == 0 && !print_argv_file(&job, &info, 0, argv, 32, text, sizeof(text)));
    print_job_remove(&job, 0);   /* the lists go with their files */
    CHECK(job.nfiles == 1 && !print_has_skips(&job));
    CHECK(print_pages_ok("1") && print_pages_ok("2-4,7") && !print_pages_ok("") && !print_pages_ok("-") && !print_pages_ok("1 2"));
}

/* A folder with stand-ins for the CUPS programs first in PATH. */
static void stand_in(const char *dir, const char *name, const char *body) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    if (!f) { printf("FAIL: cannot write %s\n", path); fails++; return; }
    fprintf(f, "#!/bin/sh\n%s\n", body);
    fclose(f);
    chmod(path, 0755);
}

static void test_run(void) {
    char dir[] = "/tmp/pacprint-test-XXXXXX", path[600], message[MESSAGE_MAX], id[64];
    if (!mkdtemp(dir)) { printf("FAIL: no temporary folder\n"); fails++; return; }
    snprintf(path, sizeof(path), "%s:%s", dir, getenv("PATH"));
    char *old = getenv("PATH") ? strdup(getenv("PATH")) : NULL;
    setenv("PATH", path, 1);

    stand_in(dir, "lpstat", "case \"$1\" in -a) echo 'Office accepting requests since today'; echo 'Home accepting requests since today';;"
                            " -d) echo 'system default destination: Home';; esac");
    PrinterList l;
    CHECK(print_printers(&l, message, sizeof(message)));
    CHECK(l.count == 2 && l.def == 1);

    stand_in(dir, "lpstat", "echo 'lpstat: No destinations added.' >&2; exit 1");
    CHECK(print_printers(&l, message, sizeof(message)) && l.count == 0);   /* none is not a failure */

    stand_in(dir, "lpoptions", "case \"$2\" in Office) echo 'Duplex/Duplex: *None DuplexNoTumble';; *) exit 1;; esac");
    PrinterInfo info;
    CHECK(print_info("Office", &info, message, sizeof(message)) && info.opt[OPT_DUPLEX].n == 2);
    CHECK(!print_info("Gone", &info, message, sizeof(message)) && info.opt[OPT_DUPLEX].n == 0);   /* nothing is offered that is not known */
    CHECK(print_info("Office", &info, message, sizeof(message)));

    /* lp: the arguments it got are kept in a file, to see that nothing went through a shell. */
    char log[600];
    snprintf(log, sizeof(log), "%s/lp.log", dir);
    char body[1200];
    snprintf(body, sizeof(body), "for a in \"$@\"; do printf '[%%s]' \"$a\"; done > '%s'; echo 'request id is Office-7 (1 file(s))'", log);
    stand_in(dir, "lp", body);
    PrintJob job = { .copies = 2 };
    snprintf(job.printer, sizeof(job.printer), "Office");
    snprintf(job.files[0], PATH_LEN, "/tmp/it's $(a) file.pdf");
    job.nfiles = 1;
    for (int s = 0; s < OPT_N; s++) job.choice[s] = info.opt[s].def;
    job.choice[OPT_DUPLEX] = 1;
    CHECK(print_submit(&job, &info, id, sizeof(id), message, sizeof(message)));
    CHECK_STR(id, "Office-7");
    char got[512] = "";
    FILE *f = fopen(log, "r");
    if (f) { size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = '\0'; fclose(f); }
    CHECK_STR(got, "[-d][Office][-n][2][-o][Duplex=DuplexNoTumble][/tmp/it's $(a) file.pdf]");

    stand_in(dir, "lp", "echo 'lp: The printer or class does not exist.' >&2; exit 1");
    CHECK(!print_submit(&job, &info, id, sizeof(id), message, sizeof(message)));
    CHECK(strstr(message, "does not exist") != NULL);

    stand_in(dir, "lp", "sleep 30");   /* one that hangs is given up (the test is built with a short wait) */
    CHECK(!print_submit(&job, &info, id, sizeof(id), message, sizeof(message)));

    stand_in(dir, "lp", "echo done");   /* printed, though no id was said */
    CHECK(print_submit(&job, &info, id, sizeof(id), message, sizeof(message)) && id[0] == '\0');

    /* Pages left out: a lp for each file, with its own pages; a file with none left is not sent. */
    snprintf(body, sizeof(body), "for a in \"$@\"; do printf '[%%s]' \"$a\"; done >> '%s'; echo 'request id is Office-8 (1 file(s))'", log);
    stand_in(dir, "lp", body);
    unlink(log);
    snprintf(job.files[1], PATH_LEN, "/tmp/b.pdf");
    snprintf(job.files[2], PATH_LEN, "/tmp/c.pdf");
    job.nfiles = 3;
    job.copies = 1;
    job.choice[OPT_DUPLEX] = info.opt[OPT_DUPLEX].def;
    job.npages[0] = 4; job.npages[1] = 2; job.npages[2] = 5;
    memset(job.skip, 0, sizeof(job.skip));
    job.skip[0][0] = true;
    job.skip[1][0] = job.skip[1][1] = true;
    CHECK(print_submit(&job, &info, id, sizeof(id), message, sizeof(message)));
    CHECK_STR(id, "Office-8");
    got[0] = '\0';
    f = fopen(log, "r");
    if (f) { size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = '\0'; fclose(f); }
    CHECK_STR(got, "[-d][Office][-P][2-4][/tmp/it's $(a) file.pdf][-d][Office][/tmp/c.pdf]");
    job.skip[0][1] = job.skip[0][2] = job.skip[0][3] = true;
    for (int k = 0; k < 5; k++) job.skip[2][k] = true;
    CHECK(!print_submit(&job, &info, id, sizeof(id), message, sizeof(message)));   /* nothing is left */
    memset(job.skip, 0, sizeof(job.skip));

    /* No CUPS at all. */
    setenv("PATH", dir, 1);
    unlink((snprintf(path, sizeof(path), "%s/lp", dir), path));
    CHECK(!print_submit(&job, &info, id, sizeof(id), message, sizeof(message)));
    CHECK(strstr(message, "lp") != NULL);

    if (old) { setenv("PATH", old, 1); free(old); }
    snprintf(path, sizeof(path), "rm -rf '%s'", dir);
    if (system(path) != 0) {}
}

/* Web pages and the pictures of pages, with stand-ins for pacprint-html2pdf and pdftoppm. */
static void test_html_and_pages(void) {
    char dir[] = "/tmp/pacprint-html-XXXXXX", path[700], message[MESSAGE_MAX], pdf[PATH_LEN], png[PATH_LEN], runtime[] = "/tmp/pacprint-rt-XXXXXX";
    CHECK(print_is_html("/a/b.html") && print_is_html("/a/B.HTM") && print_is_html("c.xhtml"));
    CHECK(!print_is_html("/a/b.pdf") && !print_is_html("/a/html") && !print_is_html("/a.html/b"));
    if (!mkdtemp(dir) || !mkdtemp(runtime)) { printf("FAIL: no temporary folder\n"); fails++; return; }
    char *old = getenv("PATH") ? strdup(getenv("PATH")) : NULL;
    snprintf(path, sizeof(path), "%s:%s", dir, getenv("PATH"));
    setenv("PATH", path, 1);
    setenv("XDG_RUNTIME_DIR", runtime, 1);

    /* The stand-in writes what it is given as the PDF, so that what it was told is seen: the address is encoded. */
    stand_in(dir, "pacprint-html2pdf", "printf '%s' \"$1\" > \"$2\"");
    CHECK(print_html_to_pdf("/tmp/my page $1.html", false, pdf, sizeof(pdf), message, sizeof(message)));
    const char *tmp = print_tempdir();
    CHECK(tmp != NULL && strncmp(pdf, tmp, strlen(tmp)) == 0);
    CHECK(strstr(pdf, "/my page $1.pdf") != NULL);
    char got[256] = "";
    FILE *f = fopen(pdf, "r");
    if (f) { size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = '\0'; fclose(f); }
    CHECK_STR(got, "file:///tmp/my%20page%20%241.html");
    char second[PATH_LEN];
    CHECK(print_html_to_pdf("/tmp/my page $1.html", false, second, sizeof(second), message, sizeof(message)) && strcmp(second, pdf) != 0);   /* not over the first */

    /* Landscape is said to the helper before the address; portrait is not said. */
    stand_in(dir, "pacprint-html2pdf", "for last; do :; done; printf '%s' \"$#:$1\" > \"$last\"");
    CHECK(print_html_to_pdf("/tmp/x.html", true, pdf, sizeof(pdf), message, sizeof(message)));
    got[0] = '\0';
    f = fopen(pdf, "r");
    if (f) { size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = '\0'; fclose(f); }
    CHECK_STR(got, "3:-l");
    CHECK(print_html_to_pdf("/tmp/y.html", false, pdf, sizeof(pdf), message, sizeof(message)));
    f = fopen(pdf, "r");
    got[0] = '\0';
    if (f) { size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = '\0'; fclose(f); }
    CHECK_STR(got, "2:file:///tmp/y.html");

    stand_in(dir, "pacprint-html2pdf", "echo 'could not load: nope' >&2; exit 1");
    CHECK(!print_html_to_pdf("/tmp/a.html", false, pdf, sizeof(pdf), message, sizeof(message)) && strstr(message, "nope") != NULL);
    stand_in(dir, "pacprint-html2pdf", "exit 0");   /* said it was done and wrote nothing */
    CHECK(!print_html_to_pdf("/tmp/a.html", false, pdf, sizeof(pdf), message, sizeof(message)));

    /* pdftoppm: the arguments, and that the picture is where it is said to be. */
    char log[700];
    snprintf(log, sizeof(log), "%s/pdftoppm.log", dir);
    char body[1200];
    snprintf(body, sizeof(body), "for a in \"$@\"; do printf '[%%s]' \"$a\"; done > '%s'; for last; do :; done; : > \"$last.png\"", log);
    stand_in(dir, "pdftoppm", body);
    CHECK(print_render_page("/tmp/a b.pdf", 3, 200, png, sizeof(png)));
    CHECK(strncmp(png, tmp, strlen(tmp)) == 0 && access(png, F_OK) == 0);
    f = fopen(log, "r");
    got[0] = '\0';
    if (f) { size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = '\0'; fclose(f); }
    CHECK(strstr(got, "[-singlefile][-f][3][-l][3][-scale-to-x][200][-scale-to-y][-1][/tmp/a b.pdf]") != NULL);
    CHECK(!print_render_page("relative.pdf", 1, 200, png, sizeof(png)));
    CHECK(!print_render_page("/tmp/a.pdf", 0, 200, png, sizeof(png)));
    stand_in(dir, "pdftoppm", "exit 1");
    CHECK(!print_render_page("/tmp/a.pdf", 1, 200, png, sizeof(png)));

    /* The folder is private, and goes with what is in it. */
    struct stat st;
    CHECK(stat(tmp, &st) == 0 && (st.st_mode & 0777) == 0700);
    char kept[PATH_LEN];
    snprintf(kept, sizeof(kept), "%s", tmp);
    print_tempdir_remove();
    CHECK(access(kept, F_OK) != 0);

    PrintJob job = { .nfiles = 3 };
    snprintf(job.files[0], PATH_LEN, "/a");
    snprintf(job.files[1], PATH_LEN, "/b");
    snprintf(job.files[2], PATH_LEN, "/c");
    job.npages[2] = 5;
    print_job_remove(&job, 1);
    CHECK(job.nfiles == 2 && strcmp(job.files[1], "/c") == 0 && job.npages[1] == 5);
    print_job_remove(&job, 7);
    CHECK(job.nfiles == 2);

    if (old) { setenv("PATH", old, 1); free(old); }
    unsetenv("XDG_RUNTIME_DIR");
    snprintf(path, sizeof(path), "rm -rf '%s' '%s'", dir, runtime);
    if (system(path) != 0) {}
}

static void test_files(void) {
    char out[PATH_LEN], message[MESSAGE_MAX], dir[] = "/tmp/pacprint-files-XXXXXX", file[600], empty[600];
    if (!mkdtemp(dir)) { printf("FAIL: no temporary folder\n"); fails++; return; }
    snprintf(file, sizeof(file), "%s/a.txt", dir);
    snprintf(empty, sizeof(empty), "%s/empty.txt", dir);
    FILE *f = fopen(file, "w");
    if (f) { fputs("hello\n", f); fclose(f); }
    f = fopen(empty, "w");
    if (f) fclose(f);
    CHECK(print_file(file, out, sizeof(out), message, sizeof(message)));
    CHECK_STR(out, file);
    CHECK(!print_file(empty, out, sizeof(out), message, sizeof(message)));
    CHECK(!print_file(dir, out, sizeof(out), message, sizeof(message)));   /* a folder */
    CHECK(!print_file("/nonexistent/x.pdf", out, sizeof(out), message, sizeof(message)));
    CHECK(!print_file(file, out, 8, message, sizeof(message)));   /* does not fit: refused, not cut */
    snprintf(out, sizeof(out), "rm -rf '%s'", dir);
    if (system(out) != 0) {}
}

static ArgsResult parse(Options *o, int argc, char **argv) { return options_args(o, argc, argv); }

static void test_args(void) {
    Options o = { .copies = 1 };
    char *a1[] = { "pacprint", "-d", "Office", "-n", "3", "-P", "2-4", "--duplex=long", "--gray", "-y", "f.pdf", NULL };
    CHECK(parse(&o, 11, a1) == ARGS_RUN);
    CHECK_STR(o.printer, "Office");
    CHECK(o.copies == 3 && o.duplex == DUPLEX_LONG && o.gray && o.now);
    CHECK_STR(o.pages, "2-4");
    CHECK(optind == 10);   /* the file is next */
    CHECK(!o.landscape);   /* portrait unless said */
    char *land[] = { "pacprint", "--landscape", "f.html", NULL }, *land2[] = { "pacprint", "-L", "f.html", NULL };
    Options l = { .copies = 1 }, l2 = { .copies = 1 };
    CHECK(parse(&l, 3, land) == ARGS_RUN && l.landscape);
    CHECK(parse(&l2, 3, land2) == ARGS_RUN && l2.landscape);
    char *bad1[] = { "pacprint", "-n", "0", NULL }, *bad2[] = { "pacprint", "-n", "100", NULL }, *bad3[] = { "pacprint", "-P", "a", NULL },
         *bad4[] = { "pacprint", "--duplex=x", NULL }, *bad5[] = { "pacprint", "-d", "-x", NULL }, *bad6[] = { "pacprint", "--nope", NULL },
         *help[] = { "pacprint", "-h", NULL };
    Options p = { .copies = 1 };
    CHECK(parse(&p, 3, bad1) == ARGS_BAD);
    CHECK(parse(&p, 3, bad2) == ARGS_BAD);
    CHECK(parse(&p, 3, bad3) == ARGS_BAD);
    CHECK(parse(&p, 2, bad4) == ARGS_BAD);
    CHECK(parse(&p, 3, bad5) == ARGS_BAD);
    CHECK(parse(&p, 2, bad6) == ARGS_BAD);
    CHECK(parse(&p, 2, help) == ARGS_HELP);
}

static void test_config(void) {
    Options o = { .copies = 1 };
    CHECK(options_config("printer", "Office", &o) && strcmp(o.printer, "Office") == 0);
    CHECK(!options_config("printer", "", &o));
    CHECK(!options_config("printer", "a b", &o));
    CHECK(!options_config("printer", "-x", &o));
    CHECK(options_config("landscape", "true", &o) && o.landscape && options_config("landscape", "false", &o) && !o.landscape && !options_config("landscape", "x", &o));
    CHECK(options_config("copies", "2", &o) && o.copies == 2);
    CHECK(!options_config("copies", "0", &o) && !options_config("copies", "2x", &o) && !options_config("copies", "1000", &o));
    CHECK(!options_config("nonsense", "1", &o));
}

int main(void) {
    test_printers();
    test_options();
    test_job_id();
    test_argv();
    test_run();
    test_files();
    test_html_and_pages();
    test_args();
    test_config();
    if (fails) {
        printf("%d failed\n", fails);
        return 1;
    }
    puts("all passed");
    return 0;
}
