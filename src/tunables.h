#ifndef TUNABLES_H
#define TUNABLES_H

/* Every size, limit and default of pacprint. Change one with -DNAME=value when building. */

/* ---- the window (logical pixels, before text_scale) ---- */
/* The window is the preview at the left and a column of controls at the right. */
#ifndef COLUMN_WIDTH
#define COLUMN_WIDTH 420
#endif
#ifndef PREVIEW_WIDTH
#define PREVIEW_WIDTH 340
#endif
#ifndef WIN_WIDTH
#define WIN_WIDTH (PREVIEW_WIDTH + COLUMN_WIDTH)
#endif
/* The narrowest a page thumbnail gets before the preview scrolls instead. */
#ifndef THUMB_MIN
#define THUMB_MIN 96
#endif
/* The most pages the preview draws (the rest are printed all the same). */
#ifndef PREVIEW_PAGES_MAX
#define PREVIEW_PAGES_MAX 60
#endif
#ifndef WIN_HEIGHT
#define WIN_HEIGHT 620
#endif
#ifndef WIN_MARGIN
#define WIN_MARGIN 8
#endif

/* ---- what is printed ---- */
#ifndef PRINTERS_MAX
#define PRINTERS_MAX 16
#endif
#ifndef FILES_MAX
#define FILES_MAX 16
#endif
#ifndef COPIES_MAX
#define COPIES_MAX 99
#endif
#ifndef PATH_LEN
#define PATH_LEN 1024
#endif
#ifndef NAME_LEN
#define NAME_LEN 128
#endif
#ifndef PAGES_LEN
#define PAGES_LEN 64
#endif
/* The choices kept of one option of a printer (a paper size list has about fifty). */
#ifndef CHOICES_MAX
#define CHOICES_MAX 64
#endif

/* ---- the programs ---- */
/* How long lp, lpstat and lpoptions are each given. */
#ifndef PROGRAM_WAIT_MS
#define PROGRAM_WAIT_MS 15000
#endif
/* How long pacprint-html2pdf is given (WebKit starts, loads the page and lays it out). */
#ifndef HTML_WAIT_MS
#define HTML_WAIT_MS 40000
#endif
/* The largest output kept from a program, and the largest message shown. */
#ifndef OUTPUT_MAX
#define OUTPUT_MAX 16384
#endif
#ifndef MESSAGE_MAX
#define MESSAGE_MAX 512
#endif

#endif
