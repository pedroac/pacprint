#ifndef PREVIEW_H
#define PREVIEW_H

#include "tunables.h"
#include <cairo.h>
#include <stdbool.h>

/* The pictures of the pages, made on a thread of their own (pdftoppm takes a moment for each): the window says which pages and how wide, and
 * draws what is ready. Every time one is ready a byte is written to the descriptor given, to wake the window's loop. */

typedef struct Preview Preview;

typedef struct {
    char file[PATH_LEN];            /* a PDF, absolute */
    int page;                       /* from 1 */
} PreviewPage;

/* NULL if the thread could not be started. notify_fd must not block. */
Preview *preview_start(int notify_fd);
/* The pages to show, in order (at most PREVIEW_PAGES_MAX), each `width` pixels across. The same as before: nothing happens. Otherwise what was
 * ready is dropped and the pages are made again, in order. */
void preview_set(Preview *p, const PreviewPage *pages, int n, int width);
/* The picture of page i of the last preview_set, or NULL while it is not ready (or could not be made). Valid until the next preview_set. */
cairo_surface_t *preview_page(Preview *p, int i);
/* Whether page i has been tried: its picture is there, or it could not be made (preview_page is then NULL). */
bool preview_done(Preview *p, int i);
void preview_stop(Preview *p);

#endif
