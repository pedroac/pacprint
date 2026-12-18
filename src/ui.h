#ifndef UI_H
#define UI_H

#include "gui_kit.h"
#include "preview.h"
#include "print.h"

/* The window: the files, the printer, the copies and what the printer can do, a Print button, and how the last one went. It changes the job it is
 * given; what has to be run (printing, reading a printer's options) it asks for with an event, and main does it. */

typedef struct Ui Ui;

typedef enum { UI_NONE, UI_PRINT, UI_PRINTER } UiEvent;

/* printers, info, job and preview (NULL: no pictures of pages) belong to the caller and are used while the window is open. note: what to say at first
 * ("" none). */
Ui *ui_open(Kit *kit, const PrinterList *printers, const PrinterInfo *info, PrintJob *job, Preview *preview, const char *note);
void ui_close(Ui *u);
Win *ui_win(const Ui *u);
void ui_draw(Ui *u);
/* What the person asked for since the last call. */
UiEvent ui_event(Ui *u);
/* How it went: ok with what to say (a job id), or not with why. */
void ui_result(Ui *u, bool ok, const char *text);
/* The printer's options were read again (the printer changed): draw them. */
void ui_info_changed(Ui *u);

/* What is to be printed is being made ready (a file still being written, a web page being made a PDF): Print is off, and the button says so. */
void ui_pending(Ui *u, bool pending);

/* A copies button held down counts on: add ui_timeout (ms, or -1) to the poll and call ui_tick after it. */
int ui_timeout(const Ui *u);
void ui_tick(Ui *u);

/* The printers are being looked for (the window says so, and does not print), or they have been found. */
void ui_loading(Ui *u, bool loading);

#endif
