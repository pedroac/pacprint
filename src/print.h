#ifndef PRINT_H
#define PRINT_H

#include "tunables.h"
#include <stdbool.h>
#include <stddef.h>

/* Printing, with the programs of CUPS (principle 3): lpstat says which printers there are, lpoptions what each can do, lp prints. Nothing here
 * talks to Wayland, and what is read from the programs is parsed by functions of their own, so that they are tested with the text and with
 * stand-ins for the programs. */

/* The options of a printer that the window offers, in the order it shows them. */
typedef enum { OPT_DUPLEX, OPT_COLOR, OPT_QUALITY, OPT_SIZE, OPT_N } OptSlot;

typedef struct {
    int n;                          /* the choices kept; 0: the printer does not have it (or has nothing to choose) */
    int def;                        /* the one the printer starts with */
    char key[40];                   /* what lp is told: "Duplex" */
    char val[CHOICES_MAX][40];      /* "DuplexNoTumble" */
} PrintOpt;

typedef struct {
    PrintOpt opt[OPT_N];
} PrinterInfo;

typedef struct {
    char names[PRINTERS_MAX][NAME_LEN];
    int count;
    int def;                        /* the one CUPS uses when none is said: an index, 0 if CUPS has none */
} PrinterList;

/* What to print: the files, where, and what was chosen (an index into opt[slot].val; the printer's own default if it was not touched). */
typedef struct {
    char printer[NAME_LEN];
    int copies;
    char pages[PAGES_LEN];          /* "" for all, else "1-3,5" */
    int choice[OPT_N];
    char files[FILES_MAX][PATH_LEN];
    int nfiles;
    bool landscape;                 /* the sheets of web pages are wider than tall (portrait if not) */
    char source[FILES_MAX][PATH_LEN]; /* the web page that file i was made from, or "" */
    bool skip[FILES_MAX][PREVIEW_PAGES_MAX]; /* page p+1 of file i was left out (the pages after the first PREVIEW_PAGES_MAX cannot be) */
    int npages[FILES_MAX];          /* the pages of each file: 0 not looked at yet, -1 not known, else how many */
} PrintJob;

/* ---- reading what the programs say ---- */

/* The printers that take jobs, from `lpstat -a`; the default from `lpstat -d`. A printer that is not accepting requests is left out. */
void print_parse_printers(const char *accepting, const char *default_dest, PrinterList *out);
/* The options of a printer from `lpoptions -p NAME -l` (lines "Key/Title: a *b c"). Only the ones of OptSlot are kept, and only with a choice
 * worth making: the colors are the printer's default and a gray one; the sizes a few that people use and the default. */
void print_parse_options(const char *text, PrinterInfo *out);
/* The id of the job from lp's "request id is Name-12 (1 file(s))" into id. False if it is not that. */
bool print_parse_job_id(const char *text, char *id, size_t size);
/* The index of the choice of o that is `want` (exact: the whole value; else any value that contains it), or -1. */
int print_find(const PrintOpt *o, const char *want, bool exact);
/* What to call a choice, for the person ("Long edge" for DuplexNoTumble); the value itself when it is not one that is known. */
const char *print_choice_text(OptSlot slot, const char *value);
const char *print_slot_title(OptSlot slot);

/* ---- running them ---- */

/* The printers there are. False: lpstat could not be run (message says why). With none, true and count 0. */
bool print_printers(PrinterList *out, char *message, size_t message_size);
/* The name of CUPS's default printer (`lpstat -d`, quick), to start reading its options while `lpstat -a` is still waiting. False if none. */
bool print_default_name(char *name, size_t size);
/* What the printer can do; with the choices of job at the printer's defaults. False: lpoptions could not be run. */
bool print_info(const char *printer, PrinterInfo *out, char *message, size_t message_size);
/* The arguments of lp, in argv (ending with NULL), with the text they point to in `text`. Only what was changed from the printer's default is
 * sent, so that printing with nothing touched is `lp -d printer file`. False if they do not fit. */
bool print_argv(const PrintJob *job, const PrinterInfo *info, char *argv[], size_t max, char *text, size_t text_size);
/* The same for file `file` alone, with the pages of it that were not left out. False if all of them were, or they do not fit. */
bool print_argv_file(const PrintJob *job, const PrinterInfo *info, int file, char *argv[], size_t max, char *text, size_t text_size);
/* Whether any page was left out. */
bool print_has_skips(const PrintJob *job);
/* The pages of file i that go (not counting the list of pages asked for), or -1 if how many it has is not known. */
int print_kept_pages(const PrintJob *job, int i);
/* Hands the job to CUPS and waits for lp: its id ("Name-12") in id. False: why is in message. */
bool print_submit(const PrintJob *job, const PrinterInfo *info, char *id, size_t id_size, char *message, size_t message_size);
/* A file to print, as an absolute path: it must be a regular file that can be read. False: why is in message. */
bool print_file(const char *path, char *out, size_t size, char *message, size_t message_size);
/* The same for a file that is still being written, which may be empty for now. */
bool print_file_pending(const char *path, char *out, size_t size, char *message, size_t message_size);
/* How many pages the file has (a PDF, with pdfinfo), or -1 if that is not known. */
int print_count_pages(const char *path);
/* A file that is a web page (.html, .htm, .xhtml): lp would print its source, so it is made a PDF first. */
bool print_is_html(const char *path);
/* Makes a PDF of the page with pacprint-html2pdf (WebKit, in a program of its own: A4, the print style sheet, no JavaScript) in the private
 * folder of print_tempdir; its absolute path is in out. Takes seconds: not for the thread of the window. False: why is in message. */
bool print_html_to_pdf(const char *html, bool landscape, char *out, size_t size, char *message, size_t message_size);
/* A page of a PDF as a PNG `width` pixels across (pdftoppm), in the private folder; its path in png. False if it could not be. */
bool print_render_page(const char *pdf, int page, int width, char *png, size_t size);
/* The private folder (mode 0700, under XDG_RUNTIME_DIR or /tmp) for what pacprint makes: PDFs of web pages and the pictures of pages. Made on the
 * first call; NULL if it cannot be. Safe from threads. print_tempdir_remove takes away what is in it, and it. */
const char *print_tempdir(void);
void print_tempdir_remove(void);
/* Takes file i out of the job (those after it move up). */
void print_job_remove(PrintJob *job, int i);
/* Pages as lp takes them: digits, commas, hyphens, at least one digit, ascending ranges not checked (CUPS does). */
bool print_pages_ok(const char *pages);

#endif
