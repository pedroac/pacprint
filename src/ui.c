#define _GNU_SOURCE
#include "gui_para.h"
#include "ui.h"
#include "i18n.h"
#include "cmdjob.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

enum { U_NONE, U_CLOSE, U_PRINT, U_PRINTER, U_LESS, U_MORE, U_OPT, U_FILES, U_LAYOUT, U_PAGE, U_EXCLUDE };

struct Ui {
    Kit *kit;
    Win *win;
    const PrinterList *printers;
    const PrinterInfo *info;
    PrintJob *job;
    Preview *preview;
    KitScroll pv;               /* the preview, when its thumbnails do not fit */
    double col_x, col_w, px;    /* the controls' column (where it starts and how wide, as last drawn), and where the pointer was across */
    UiEvent event;
    bool printed;               /* the last job went: the button says it can go again */
    bool ok;                    /* what is in note is good news */
    bool dropping;              /* files are over the window */
    bool pending;               /* what is to be printed is being made ready (a file still being written, a web page being made a PDF): Print is off */
    bool loading;               /* the printers are being looked for: CUPS can take a second or two to answer */
    char note[MESSAGE_MAX];
    bool sel[PREVIEW_PAGES_MAX];    /* the thumbnails selected, by their place in the preview */
    int sel_n;                      /* how many thumbnails there were when the selection was made: it goes when that changes */
    int anchor;                     /* where a selection with Shift starts from, -1 for none */
    int pfile[PREVIEW_PAGES_MAX], ppage[PREVIEW_PAGES_MAX], pn;   /* the file and page (from 1) of each thumbnail, as last drawn */
    int hold;                   /* the copies button held down (U_LESS or U_MORE), 0 if none */
    long long hold_next;        /* when it counts again, in ms */
};

#define HOLD_DELAY_MS 500
#define HOLD_STEP_MS 70

/* Whether any page is left to print: not when every page of every file was left out. */
static bool pages_left(const PrintJob *job) {
    for (int i = 0; i < job->nfiles; i++)
        if (print_kept_pages(job, i) != 0) return true;
    return false;
}

static bool can_print(const Ui *u) {
    return !u->loading && !u->pending && u->job->nfiles > 0 && u->printers->count > 0 && u->job->printer[0] && pages_left(u->job);
}

static void select_none(Ui *u) {
    memset(u->sel, 0, sizeof(u->sel));
    u->anchor = -1;
}

/* Leaves out the selected pages; when they all are left out already, takes them back. */
static void toggle_excluded(Ui *u) {
    PrintJob *job = u->job;
    bool leave = false;
    for (int i = 0; i < u->pn; i++)
        if (u->sel[i] && !job->skip[u->pfile[i]][u->ppage[i] - 1]) leave = true;
    int changed = 0;
    for (int i = 0; i < u->pn; i++) {
        if (!u->sel[i]) continue;
        job->skip[u->pfile[i]][u->ppage[i] - 1] = leave;
        changed++;
    }
    if (!changed) return;
    u->printed = false;
    u->note[0] = '\0';
    char text[64];
    snprintf(text, sizeof(text), leave ? _("Excluded: %d") : _("Recovered: %d"), changed);
    kit_speak(u->kit, SPEECH_MESSAGE, text);
}

/* A click on thumbnail i: Ctrl adds or takes it out of the selection, Shift selects from the one clicked before, else it is the only one. */
static void select_page(Ui *u, int i, unsigned held) {
    bool ctrl = held & FIELD_CTRL, shift = held & FIELD_SHIFT;
    if (shift && u->anchor >= 0 && u->anchor < u->pn) {
        int lo = u->anchor < i ? u->anchor : i, hi = u->anchor < i ? i : u->anchor;
        if (!ctrl) memset(u->sel, 0, sizeof(u->sel));
        for (int k = lo; k <= hi; k++) u->sel[k] = true;
        return;
    }
    if (ctrl) {
        u->sel[i] = !u->sel[i];
    } else {
        memset(u->sel, 0, sizeof(u->sel));
        u->sel[i] = true;
    }
    u->anchor = i;
}

static int printer_index(const Ui *u) {
    for (int i = 0; i < u->printers->count; i++)
        if (strcmp(u->printers->names[i], u->job->printer) == 0) return i;
    return 0;
}

static void say(Ui *u, bool ok, const char *text) {
    snprintf(u->note, sizeof(u->note), "%s", text);
    u->ok = ok;
}

static void activate(Ui *u, int kind, int index) {
    Kit *k = u->kit;
    PrintJob *job = u->job;
    k->dirty = true;
    switch (kind) {
    case U_CLOSE: win_close(u->win); break;
    case U_PRINT:
        if (!can_print(u)) break;
        u->note[0] = '\0';
        u->event = UI_PRINT;
        break;
    case U_PRINTER:
        if (u->printers->count < 2) break;
        snprintf(job->printer, sizeof(job->printer), "%s", u->printers->names[(printer_index(u) + 1) % u->printers->count]);
        u->event = UI_PRINTER;
        u->printed = false;
        u->note[0] = '\0';
        kit_speak(k, SPEECH_MESSAGE, job->printer);
        break;
    case U_LESS: if (job->copies > 1) job->copies--; u->printed = false; break;
    case U_MORE: if (job->copies < COPIES_MAX) job->copies++; u->printed = false; break;
    case U_LAYOUT:
        /* The web pages are made again in the other layout: what was made from one goes back to being it, and main makes the PDF. */
        job->landscape = !job->landscape;
        for (int i = 0; i < job->nfiles; i++) {
            if (!job->source[i][0]) continue;
            snprintf(job->files[i], PATH_LEN, "%s", job->source[i]);
            job->source[i][0] = '\0';
            job->npages[i] = 0;
        }
        u->printed = false;
        u->note[0] = '\0';
        kit_speak(k, SPEECH_MESSAGE, job->landscape ? _("Landscape") : _("Portrait"));
        break;
    case U_EXCLUDE: toggle_excluded(u); break;
    case U_OPT: {
        if (index < 0 || index >= OPT_N) break;
        const PrintOpt *o = &u->info->opt[index];
        if (o->n < 2) break;
        job->choice[index] = (job->choice[index] + 1) % o->n;
        u->printed = false;
        kit_speak(k, SPEECH_MESSAGE, print_choice_text((OptSlot)index, o->val[job->choice[index]]));
        break;
    }
    default: break;
    }
}

static void key(void *data, uint32_t sym, const char *text, unsigned held) {
    Ui *u = data;
    Kit *k = u->kit;
    (void)text;
    k->kbd = true;
    k->dirty = true;
    switch (sym) {
    case XKB_KEY_Escape: win_close(u->win); break;
    case XKB_KEY_a: case XKB_KEY_A:
        if (held & FIELD_CTRL) {
            for (int i = 0; i < u->pn; i++) u->sel[i] = true;
            if (u->pn > 0) u->anchor = 0;
        }
        break;
    case XKB_KEY_Delete: case XKB_KEY_KP_Delete: case XKB_KEY_BackSpace: toggle_excluded(u); break;
    case XKB_KEY_Page_Down: case XKB_KEY_Page_Up:
        u->pv.scroll += (sym == XKB_KEY_Page_Down ? 0.9 : -0.9) * u->pv.view_h;
        kit_scroll_clamp(&u->pv);
        break;
    case XKB_KEY_Down: case XKB_KEY_Tab: kit_move_focus(k, 1); break;
    case XKB_KEY_Up: case XKB_KEY_ISO_Left_Tab: kit_move_focus(k, -1); break;
    case XKB_KEY_Left: case XKB_KEY_minus: activate(u, U_LESS, 0); break;
    case XKB_KEY_Right: case XKB_KEY_plus: activate(u, U_MORE, 0); break;
    case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space:
        if (kit_focus_position(k) >= 0) activate(u, k->focus_kind, k->focus_index);
        break;
    default: break;
    }
}

static void pointer(void *data, double x, double y, int button) {
    Ui *u = data;
    Kit *k = u->kit;
    k->win = u->win;
    u->px = x;
    /* The bar's place to click has no right edge (it is the window's own, which is the last thing at the right): only the preview's side is its. */
    if ((x < u->col_x || u->pv.sb_drag) && kit_scroll_pointer(k, &u->pv, x, y, button)) return;
    int i = kit_hit_at(k, x, y);
    int kind = i >= 0 ? k->hits[i].kind : U_NONE, index = i >= 0 ? k->hits[i].index : 0;
    if (button == 3) u->hold = 0;
    if (button == 0) {
        if (kind != u->hold) u->hold = 0;
        if (kind != k->hover_kind || index != k->hover_index || k->kbd) {
            k->hover_kind = kind;
            k->hover_index = index;
            k->kbd = false;
            k->dirty = true;
        }
        win_set_cursor(u->win, kind == U_NONE || kind == U_FILES ? WIN_CURSOR_DEFAULT : WIN_CURSOR_POINTER);
        return;
    }
    if (button == 1 && kind == U_PAGE) {
        k->kbd = false;
        if (index >= 0 && index < u->pn) select_page(u, index, win_held(u->win));
        k->dirty = true;
        return;
    }
    if (button == 1 && i < 0 && x < u->col_x && !(win_held(u->win) & (FIELD_CTRL | FIELD_SHIFT))) {   /* the empty part of the preview */
        select_none(u);
        k->dirty = true;
        return;
    }
    if (button == 1 && i >= 0) {
        k->kbd = false;
        k->focus_kind = kind;
        k->focus_index = index;
        activate(u, kind, index);
        if (kind == U_LESS || kind == U_MORE) {
            u->hold = kind;
            u->hold_next = job_now_ms() + HOLD_DELAY_MS;
        }
    }
}

int ui_timeout(const Ui *u) {
    if (!u->hold) return -1;
    long long t = u->hold_next - job_now_ms();
    return t < 0 ? 0 : (int)t;
}

void ui_tick(Ui *u) {
    if (!u->hold || job_now_ms() < u->hold_next) return;
    activate(u, u->hold, 0);
    u->hold_next = job_now_ms() + HOLD_STEP_MS;
}

/* The wheel scrolls the preview when it is over it. */
static void scrolled(void *data, double dy) {
    Ui *u = data;
    if (u->px >= u->col_x) return;
    u->pv.scroll += dy;
    kit_scroll_clamp(&u->pv);
    u->kit->dirty = true;
}

static void redraw(void *data) {
    Ui *u = data;
    if (u) u->kit->dirty = true;
}

static double scale_for(void *data, double known, double guess, double screen_short) {
    Ui *u = data;
    return kit_scale_for(u->kit, WIN_HEIGHT, known, guess, screen_short);
}

/* Files let go over the window: each one that can be printed is added, and what was wrong with the others is said. */
static bool dropped(void *data, DropState state, double x, double y, const char *paths, bool move) {
    Ui *u = data;
    (void)x; (void)y; (void)move;
    if (state == DROP_OVER) {
        u->dropping = true;
        u->kit->dirty = true;
        return true;
    }
    u->dropping = false;
    u->kit->dirty = true;
    if (state != DROP_DROP || !paths) return false;
    char message[MESSAGE_MAX] = "", line[PATH_LEN];
    for (const char *p = paths; *p;) {
        size_t n = strcspn(p, "\n");
        if (n > 0 && n < sizeof(line) && u->job->nfiles < FILES_MAX) {
            memcpy(line, p, n);
            line[n] = '\0';
            if (!print_file(line, u->job->files[u->job->nfiles], PATH_LEN, message, sizeof(message))) say(u, false, message);
            else { u->job->npages[u->job->nfiles] = 0; memset(u->job->skip[u->job->nfiles], 0, sizeof(u->job->skip[0])); u->job->source[u->job->nfiles][0] = '\0'; u->job->nfiles++; u->printed = false; u->note[0] = '\0'; }
        }
        p += n + (p[n] == '\n');
    }
    return true;
}

static const WinHandlers HANDLERS = { .key = key, .pointer = pointer, .scroll = scrolled, .redraw = redraw, .scale = scale_for, .drop = dropped };

Ui *ui_open(Kit *kit, const PrinterList *printers, const PrinterInfo *info, PrintJob *job, Preview *preview, const char *note) {
    Ui *u = calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->kit = kit;
    u->printers = printers;
    u->info = info;
    u->job = job;
    u->preview = preview;
    snprintf(u->note, sizeof(u->note), "%s", note);
    kit->dirty = true;
    kit->focus_kind = U_PRINT;   /* it was asked for with a file: Enter prints */
    kit->focus_index = 0;
    u->anchor = -1;
    kit->hover_kind = U_NONE;
    kit->kbd = true;
    /* A layer surface at the top right, as pacshot's and pacrec's. It takes the keyboard only when clicked, so that what is being typed in another
     * window can go on. */
    u->win = win_create(WIN_WIDTH, WIN_HEIGHT, ANCHOR_TOP_RIGHT, WIN_MARGIN, false, &HANDLERS, u);
    if (!u->win) {
        free(u);
        return NULL;
    }
    win_set_title(u->win, _("Print"));
    return u;
}

void ui_close(Ui *u) {
    if (!u) return;
    win_destroy(u->win);
    free(u);
}

Win *ui_win(const Ui *u) { return u->win; }

UiEvent ui_event(Ui *u) {
    UiEvent e = u->event;
    u->event = UI_NONE;
    return e;
}

void ui_result(Ui *u, bool ok, const char *text) {
    say(u, ok, text);
    u->printed = ok;
    u->kit->dirty = true;
    kit_speak(u->kit, SPEECH_MESSAGE, text);
}

void ui_info_changed(Ui *u) { u->kit->dirty = true; }

void ui_pending(Ui *u, bool pending) {
    u->pending = pending;
    u->kit->dirty = true;
}

void ui_loading(Ui *u, bool loading) {
    u->loading = loading;
    u->kit->dirty = true;
}

/* ---- drawing ---- */

/* A row: a card with a label at the left and a value at the right; a place to click if kind is not U_NONE. */
static void row(Ui *u, cairo_t *cr, double y, double h, const char *label, const char *value, int kind, int index) {
    Kit *k = u->kit;
    double s = k->ts, x0 = u->col_x + kit_pad(k), cw = u->col_w - 2 * kit_pad(k);
    bool live = kind != U_NONE;
    kit_color(cr, live && kit_is_hover(k, kind, index) ? k->c.hover : k->c.card, 1);
    kit_round_rect(cr, x0, y, cw, h, 12 * s);
    cairo_fill(cr);
    double lw = kit_label(k, cr, x0 + 14 * s, y + h / 2, cw * 0.4, label, false, 14, k->c.dim);
    double vx = x0 + 14 * s + lw + 12 * s;
    kit_label(k, cr, vx, y + h / 2, x0 + cw - 14 * s - vx, value, true, 15, live ? k->c.accent : k->c.text);
    if (live) {
        kit_add_hit(k, x0, y, cw, h, kind, index, true, 0, win_height(u->win));
        if (kit_is_focus(k, kind, index)) kit_focus_ring(k, cr, x0, y, cw, h, 12 * s);
    }
}

/* A dot and a line: green for good news, red for what went wrong. */
static void note_line(Ui *u, cairo_t *cr, double y, double h) {
    Kit *k = u->kit;
    double s = k->ts, x0 = u->col_x + kit_pad(k), w = u->col_w - 2 * kit_pad(k) - 20 * s, cy = y + h / 2;
    kit_color(cr, u->ok ? k->c.ok : k->c.error, 1);
    cairo_arc(cr, x0 + 6 * s, cy, 5 * s, 0, 2 * M_PI);
    cairo_fill(cr);
    kit_para(k, cr, x0 + 20 * s, cy - kit_para_extra(k, cr, w, u->note, false, 14) / 2, w, u->note, false, 14, k->c.text);
}

/* ---- the preview ---- */

#define PAGE_RATIO 1.4142   /* A4: the height of a page over its width, for the room each one is given */

/* One thumbnail: the paper, the picture if it is ready, and for several pages the number below. */
static void thumb(Ui *u, cairo_t *cr, double x, double y, double w, double h, int index, int number, bool numbered, bool selected, bool excluded) {
    Kit *k = u->kit;
    double s = k->ts, label = numbered ? 18 * s : 0, ph = h - label;
    cairo_surface_t *img = u->preview ? preview_page(u->preview, index) : NULL;
    bool tried = u->preview && preview_done(u->preview, index);
    double iw = img ? cairo_image_surface_get_width(img) : 0, ih = img ? cairo_image_surface_get_height(img) : 0;
    double f = img && iw > 0 && ih > 0 ? fmin(w / iw, ph / ih) : 1, dw = img ? iw * f : w, dh = img ? ih * f : ph;
    /* Numbered, the page sits on the bottom of its cell so the number is right below it, whatever the page's shape. */
    double dx = x + (w - dw) / 2, dy = numbered ? y + ph - dh : y + (ph - dh) / 2;
    if (excluded) cairo_push_group(cr);   /* a page that will not be printed is drawn faint */
    kit_color(cr, k->c.card, 1);
    kit_round_rect(cr, dx, dy, dw, dh, 3 * s);
    cairo_fill(cr);
    if (img && iw > 0 && ih > 0) {
        cairo_save(cr);
        cairo_translate(cr, dx, dy);
        cairo_scale(cr, f, f);
        cairo_set_source_surface(cr, img, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    }
    kit_color(cr, k->c.rule, 1);
    cairo_set_line_width(cr, s);
    kit_round_rect(cr, dx + 0.5, dy + 0.5, dw - 1, dh - 1, 3 * s);
    cairo_stroke(cr);
    if (!img) {   /* the picture is being made, or it could not be */
        const char *text = tried ? _("Can't draw this page") : _("Drawing the page…");
        double tw = w - 12 * s, ty = dy + dh / 2 - kit_para_extra(k, cr, tw, text, false, 12) / 2;
        kit_para(k, cr, dx + 6 * s, ty, tw, text, false, 12, k->c.dim);
    }
    if (numbered) {
        char n[16];
        snprintf(n, sizeof(n), "%d", number);
        double nw = kit_label_width(k, cr, n, false, 12);
        kit_label(k, cr, x + (w - nw) / 2, y + ph + label / 2, w, n, false, 12, k->c.dim);
    }
    if (excluded) {
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, 0.3);
    }
    if (selected) {   /* the outline of what the next click on the button, or Delete, is about */
        kit_color(cr, k->c.accent, 1);
        cairo_set_line_width(cr, 3 * s);
        kit_round_rect(cr, dx - 1.5 * s, dy - 1.5 * s, dw + 3 * s, dh + 3 * s, 4 * s);
        cairo_stroke(cr);
    }
}

/* The pages of the files, as thumbnails at the left: one page is one large picture; with more they are in a grid as large as will show them all,
 * and when that would make them narrower than THUMB_MIN they stay at that and the preview scrolls. */
static void draw_preview(Ui *u, cairo_t *cr, double top) {
    Kit *k = u->kit;
    double s = k->ts, H = win_height(u->win), pad = kit_pad(k), x0 = pad, gap = 8 * s;
    double w = u->col_x - x0 - pad - 4 * s, view_h = H - pad - top;
    const PrintJob *job = u->job;
    static PreviewPage pages[PREVIEW_PAGES_MAX];
    int n = 0, total = 0, files_of[PREVIEW_PAGES_MAX];
    bool unknown = false;
    for (int i = 0; i < job->nfiles; i++) {
        if (job->npages[i] <= 0) { unknown |= job->npages[i] < 0; continue; }
        for (int p = 1; p <= job->npages[i]; p++) {
            total++;
            if (n < PREVIEW_PAGES_MAX) {
                snprintf(pages[n].file, sizeof(pages[n].file), "%s", job->files[i]);
                files_of[n] = i;
                pages[n++].page = p;
            }
        }
    }
    u->pv.view_h = view_h;
    if (n == 0 || !u->preview) {
        if (u->preview) preview_set(u->preview, pages, 0, 1);
        /* What is going on, not only that there is nothing: the page is being made a PDF, or this kind of file has no picture. */
        const char *text = job->nfiles == 0 ? "" : u->pending ? _("Getting the page ready to print…")
                         : unknown ? _("This kind of file has no preview here. It will be printed as it is.") : _("Nothing to show yet");
        if (text[0]) {
            double tw = kit_label_width(k, cr, text, false, 14);
            if (tw < w) kit_label(k, cr, x0 + (w - tw) / 2, top + view_h / 2, w, text, false, 14, k->c.dim);
            else kit_para(k, cr, x0 + 12 * s, top + view_h / 2 - kit_para_extra(k, cr, w - 24 * s, text, false, 14) / 2, w - 24 * s, text, false, 14, k->c.dim);
        }
        u->pv.content_h = 0;
        u->pn = 0;
        select_none(u);
        return;
    }
    if (n != u->sel_n) select_none(u);   /* other pages: what was selected is not what it was */
    u->sel_n = n;
    u->pn = n;
    for (int i = 0; i < n; i++) { u->pfile[i] = files_of[i]; u->ppage[i] = pages[i].page; }
    /* The button that leaves out the selected pages, under the thumbnails. */
    {
        double bh = 40 * s, by = H - pad - bh;
        int count = 0;
        bool leave = false;
        for (int i = 0; i < n; i++) {
            if (!u->sel[i]) continue;
            count++;
            if (!job->skip[files_of[i]][pages[i].page - 1]) leave = true;
        }
        char text[64];
        if (count == 0) snprintf(text, sizeof(text), "%s", _("Select pages to exclude them"));
        else snprintf(text, sizeof(text), leave ? _("Exclude %d selected") : _("Recover %d selected"), count);
        kit_button(k, cr, x0, by, w, bh, text, false, count > 0, U_EXCLUDE, 0, true, 0, H);
        view_h = by - gap - top;
        u->pv.view_h = view_h;
    }
    /* The columns: the fewest that show every page, else as many as keep a thumbnail at THUMB_MIN. */
    double label = n > 1 ? 18 * s : 0, min = THUMB_MIN * s;
    /* The shape of a page: the first picture's when it is ready, else A4 the way the job turns it. */
    double ratio = job->landscape ? 1 / PAGE_RATIO : PAGE_RATIO;
    cairo_surface_t *first = preview_page(u->preview, 0);
    if (first && cairo_image_surface_get_width(first) > 0 && cairo_image_surface_get_height(first) > 0)
        ratio = (double)cairo_image_surface_get_height(first) / cairo_image_surface_get_width(first);
    int cmax = (int)((w + gap) / (min + gap)), cols = 1;
    if (cmax < 1) cmax = 1;
    if (n == 1) cmax = 1;
    for (cols = 1; cols < cmax; cols++) {
        double cw = (w - (cols - 1) * gap) / cols, rows = (n + cols - 1) / cols;
        if (rows * (cw * ratio + label) + (rows - 1) * gap <= view_h) break;
    }
    double cw = (w - (cols - 1) * gap) / cols, ch = cw * ratio + label;
    if (n == 1 && ch > view_h) { ch = view_h; cw = (ch - label) / ratio; }
    int rows = (n + cols - 1) / cols;
    double content = rows * ch + (rows - 1) * gap;
    int width = ((int)ceil(cw) + 15) / 16 * 16;
    preview_set(u->preview, pages, n, width);
    u->pv.content_h = content;
    kit_scroll_clamp(&u->pv);
    cairo_save(cr);
    cairo_rectangle(cr, x0 - 2 * s, top, w + 4 * s, view_h);
    cairo_clip(cr);
    double ox = x0 + (w - (cols * cw + (cols - 1) * gap)) / 2;
    for (int i = 0; i < n; i++) {
        double x = ox + (i % cols) * (cw + gap), y = top - u->pv.scroll + (i / cols) * (ch + gap);
        if (y + ch < top || y > top + view_h) continue;
        int number = pages[i].page;
        bool out = job->skip[files_of[i]][number - 1];
        thumb(u, cr, x, y, cw, ch, i, number, n > 1, u->sel[i], out);
        kit_add_hit(k, x, y, cw, ch, U_PAGE, i, false, top, top + view_h);
    }
    cairo_restore(cr);
    kit_scroll_end(k, &u->pv, cr, u->col_x - 2 * s, top, content);
    if (total > n) {
        char more[64];
        snprintf(more, sizeof(more), _("The first %d of %d pages"), n, total);
        kit_label(k, cr, x0, top + view_h - 8 * s, w, more, false, 12, k->c.dim);
    }
}

void ui_draw(Ui *u) {
    Kit *k = u->kit;
    if (!k->dirty || !win_ready(u->win)) return;
    k->dirty = false;
    k->win = u->win;
    cairo_t *cr = win_begin(u->win);
    if (!cr) return;
    double s = k->ts, W = win_width(u->win), H = win_height(u->win), pad = kit_pad(k), rh = 44 * s, gap = 8 * s;
    u->col_w = COLUMN_WIDTH * s < W ? COLUMN_WIDTH * s : W;
    u->col_x = W - u->col_w;
    double X = u->col_x + pad, CW = u->col_w - 2 * pad;
    const PrintJob *job = u->job;
    k->nhits = 0;

    double y = kit_frame(k, cr, _("Print"), U_CLOSE);
    double top = y;
    int known = 0, unknown = 0;
    for (int i = 0; i < job->nfiles; i++) {
        if (job->npages[i] == 0 && !u->pending) u->job->npages[i] = print_count_pages(job->files[i]);
        if (job->npages[i] > 0) known += print_kept_pages(job, i);
        else unknown++;
    }

    draw_preview(u, cr, top);

    /* The files. */
    double fh = 60 * s;
    char pg[64] = "";   /* how many pages go: only when it is known */
    if (known > 0) {
        char v[40];
        if (job->copies > 1) snprintf(v, sizeof(v), "%d \xc3\x97 %d = %d%s", known, job->copies, known * job->copies, unknown ? "+" : "");
        else snprintf(v, sizeof(v), "%d%s", known, unknown ? "+" : "");
        snprintf(pg, sizeof(pg), _("Pages: %s"), v);
    }
    kit_color(cr, u->dropping ? k->c.hover : k->c.card, 1);
    kit_round_rect(cr, X, y, CW, fh, 12 * s);
    cairo_fill(cr);
    if (job->nfiles == 0) {
        kit_label(k, cr, X + 14 * s, y + fh / 2, CW - 28 * s, _("Drop a file here, or run: pacprint FILE"), false, 14, k->c.dim);
    } else {
        const char *shown = job->source[0][0] ? job->source[0] : job->files[0];   /* a web page by its own name, not its PDF's */
        const char *name = strrchr(shown, '/');
        name = name ? name + 1 : shown;
        char more[48] = "";
        if (job->nfiles > 1) snprintf(more, sizeof(more), _("and %d more"), job->nfiles - 1);
        double mw = more[0] ? kit_label_width(k, cr, more, false, 13) + 12 * s : 0;
        double ny = pg[0] ? y + fh * 0.34 : y + fh / 2;
        kit_label(k, cr, X + 14 * s, ny, CW - 28 * s - mw, name, true, 17, k->c.text);
        if (pg[0]) kit_label(k, cr, X + 14 * s, y + fh * 0.74, CW - 28 * s, pg, false, 13, k->c.dim);
        if (more[0]) kit_label(k, cr, X + CW - 14 * s - mw + 12 * s, ny, mw, more, false, 13, k->c.dim);
    }
    y += fh + gap;

    /* The printer: one is named, not chosen. */
    if (u->loading) {
        row(u, cr, y, rh, _("Printer"), _("looking…"), U_NONE, 0);
    } else if (u->printers->count == 0) {
        row(u, cr, y, rh, _("Printer"), _("none found"), U_NONE, 0);
    } else if (u->printers->count == 1) {
        row(u, cr, y, rh, _("Printer"), job->printer, U_NONE, 0);
    } else {
        row(u, cr, y, rh, _("Printer"), job->printer, U_PRINTER, 0);
    }
    y += rh + gap;

    /* The copies. */
    {
        double cw = CW, bw = 44 * s, bh = rh - 12 * s, by = y + 6 * s;
        kit_color(cr, k->c.card, 1);
        kit_round_rect(cr, X, y, cw, rh, 12 * s);
        cairo_fill(cr);
        kit_label(k, cr, X + 14 * s, y + rh / 2, cw * 0.4, _("Copies"), false, 14, k->c.dim);
        double right = X + cw - 8 * s;
        double gp = 4 * s, minus = right - 2 * bw - gp;
        kit_button(k, cr, minus, by, bw, bh, "\xe2\x88\x92", false, job->copies > 1, U_LESS, 0, true, 0, H);
        kit_button(k, cr, right - bw, by, bw, bh, "+", false, job->copies < COPIES_MAX, U_MORE, 0, true, 0, H);
        char n[16];
        snprintf(n, sizeof(n), "%d", job->copies);
        double nw = kit_label_width(k, cr, n, true, 17);
        if (nw > 44 * s) nw = 44 * s;
        kit_label(k, cr, minus - 8 * s - nw, y + rh / 2, 44 * s, n, true, 17, k->c.text);
        y += rh + gap;
    }

    /* What the printer can do: only what it says it can. */
    for (int sl = 0; sl < OPT_N; sl++) {
        const PrintOpt *o = &u->info->opt[sl];
        if (o->n < 2) continue;
        row(u, cr, y, rh, print_slot_title((OptSlot)sl), print_choice_text((OptSlot)sl, o->val[job->choice[sl]]), U_OPT, sl);
        y += rh + gap;
    }
    bool web = false;
    for (int i = 0; i < job->nfiles; i++) web |= job->source[i][0] || print_is_html(job->files[i]);
    if (web) {
        row(u, cr, y, rh, _("Layout"), job->landscape ? _("Landscape") : _("Portrait"), U_LAYOUT, 0);
        y += rh + gap;
    }
    if (job->pages[0]) {
        row(u, cr, y, rh, _("Pages"), job->pages, U_NONE, 0);
        y += rh + gap;
    }

    /* How it went, and the button. */
    double bh = 52 * s, by = H - 20 * s - bh, nh = 40 * s;
    if (u->note[0]) note_line(u, cr, by - nh - gap, nh);
    kit_button(k, cr, X, by, CW, bh, u->pending ? _("Preparing…") : u->printed ? _("Print again") : _("Print"), true, can_print(u), U_PRINT, 0, true, 0, H);
    win_end(u->win, cr);
}
