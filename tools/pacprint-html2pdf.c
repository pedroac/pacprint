/* pacprint-html2pdf [-l] URL OUTPUT.pdf: a web page as a PDF, laid out as its print style sheet says, on A4 sheets (-l: landscape) with 2 cm margins.
 * WPE WebKit (the pacwebkit build: webkit_web_view_print_to_pdf_file is its addition) in a headless view, in a program of its own so that
 * pacprint itself carries no web engine. JavaScript is off: a page to print is read, not run. Exit status 0 written, 1 failed, 2 wrong arguments. */
#include <stdlib.h>
#include <wpe/webkit.h>
#include <wpe/headless/wpe-headless.h>

#define WAIT_SECONDS 30

static GMainLoop *loop;
static GFile *out;
static int status = 1;
static gboolean landscape;

static void printed(GObject *view, GAsyncResult *result, gpointer data) {
    GError *error = NULL;
    (void)data;
    if (webkit_web_view_print_to_pdf_file_finish(WEBKIT_WEB_VIEW(view), result, &error)) status = 0;
    else g_printerr("could not print the page: %s\n", error->message);
    g_clear_error(&error);
    g_main_loop_quit(loop);
}

static void load_changed(WebKitWebView *view, WebKitLoadEvent event, gpointer data) {
    (void)data;
    if (event == WEBKIT_LOAD_FINISHED) webkit_web_view_print_to_pdf_file(view, out, landscape, NULL, printed, NULL);
}

static void load_failed(WebKitWebView *view, WebKitLoadEvent event, const char *uri, GError *error, gpointer data) {
    (void)view; (void)event; (void)data;
    g_printerr("could not load %s: %s\n", uri, error->message);
    g_main_loop_quit(loop);
}

static gboolean timed_out(gpointer data) {
    (void)data;
    g_printerr("timed out\n");
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv) {
    int first = 1;
    if (argc > 1 && g_strcmp0(argv[1], "-l") == 0) {
        landscape = TRUE;
        first = 2;
    }
    if (argc - first != 2) {
        g_printerr("usage: %s [-l] URL OUTPUT.pdf\n", argv[0]);
        return 2;
    }
    out = g_file_new_for_commandline_arg(argv[first + 1]);
    loop = g_main_loop_new(NULL, FALSE);
    WebKitSettings *settings = webkit_settings_new_with_settings("enable-javascript", FALSE, NULL);
    WebKitWebView *view = g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", wpe_display_headless_new(), "settings", settings, NULL);
    g_signal_connect(view, "load-changed", G_CALLBACK(load_changed), NULL);
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), NULL);
    webkit_web_view_load_uri(view, argv[first]);
    g_timeout_add_seconds(WAIT_SECONDS, timed_out, NULL);
    g_main_loop_run(loop);
    return status;
}
