#define _GNU_SOURCE
#include "preview.h"
#include "gui_img.h"
#include "print.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct Preview {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    int notify_fd;
    bool quit;
    unsigned generation;                    /* changes with every new set of pages: what a render was for */
    PreviewPage page[PREVIEW_PAGES_MAX];
    int n, width;
    cairo_surface_t *image[PREVIEW_PAGES_MAX];
    bool done[PREVIEW_PAGES_MAX];           /* tried: the picture is there, or it could not be made */
};

static void drop_images(Preview *p) {
    for (int i = 0; i < PREVIEW_PAGES_MAX; i++) {
        if (p->image[i]) cairo_surface_destroy(p->image[i]);
        p->image[i] = NULL;
        p->done[i] = false;
    }
}

static void *work(void *arg) {
    Preview *p = arg;
    pthread_mutex_lock(&p->lock);
    while (!p->quit) {
        int i = 0;
        while (i < p->n && p->done[i]) i++;
        if (i == p->n) {
            pthread_cond_wait(&p->wake, &p->lock);
            continue;
        }
        PreviewPage want = p->page[i];
        int width = p->width;
        unsigned generation = p->generation;
        pthread_mutex_unlock(&p->lock);
        char png[PATH_LEN];
        cairo_surface_t *image = NULL;
        if (print_render_page(want.file, want.page, width, png, sizeof(png))) {
            image = img_load(png, 0);
            unlink(png);
        }
        pthread_mutex_lock(&p->lock);
        if (generation == p->generation) {
            p->image[i] = image;
            p->done[i] = true;
            char b = 1;
            ssize_t w = write(p->notify_fd, &b, 1);
            (void)w;   /* a full pipe already says there is something to read */
        } else if (image) {
            cairo_surface_destroy(image);
        }
    }
    pthread_mutex_unlock(&p->lock);
    return NULL;
}

Preview *preview_start(int notify_fd) {
    Preview *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->notify_fd = notify_fd;
    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->wake, NULL);
    if (pthread_create(&p->thread, NULL, work, p) != 0) {
        free(p);
        return NULL;
    }
    return p;
}

void preview_set(Preview *p, const PreviewPage *pages, int n, int width) {
    if (n > PREVIEW_PAGES_MAX) n = PREVIEW_PAGES_MAX;
    if (n < 0) n = 0;
    pthread_mutex_lock(&p->lock);
    bool same = n == p->n && width == p->width;
    for (int i = 0; same && i < n; i++) same = pages[i].page == p->page[i].page && strcmp(pages[i].file, p->page[i].file) == 0;
    if (!same) {
        drop_images(p);
        for (int i = 0; i < n; i++) {
            p->page[i].page = pages[i].page;
            snprintf(p->page[i].file, sizeof(p->page[i].file), "%s", pages[i].file);
        }
        p->n = n;
        p->width = width;
        p->generation++;
        pthread_cond_signal(&p->wake);
    }
    pthread_mutex_unlock(&p->lock);
}

cairo_surface_t *preview_page(Preview *p, int i) {
    pthread_mutex_lock(&p->lock);
    cairo_surface_t *s = i >= 0 && i < p->n ? p->image[i] : NULL;
    pthread_mutex_unlock(&p->lock);
    return s;
}

bool preview_done(Preview *p, int i) {
    pthread_mutex_lock(&p->lock);
    bool done = i >= 0 && i < p->n && p->done[i];
    pthread_mutex_unlock(&p->lock);
    return done;
}

void preview_stop(Preview *p) {
    if (!p) return;
    pthread_mutex_lock(&p->lock);
    p->quit = true;
    pthread_cond_signal(&p->wake);
    pthread_mutex_unlock(&p->lock);
    pthread_join(p->thread, NULL);
    drop_images(p);
    free(p);
}
