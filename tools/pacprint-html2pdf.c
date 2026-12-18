/* pacprint-html2pdf [-l] URL OUTPUT.pdf: a web page as a PDF, laid out as its print style sheet says, on A4 sheets (-l: landscape) with 2 cm margins.
 * WPE WebKit (the pacwebkit build: webkit_web_view_print_to_pdf_file is its addition) in a headless view, in a program of its own so that
 * pacprint itself carries no web engine. JavaScript is off: a page to print is read, not run. Nor does it go out: a content filter blocks every load
 * but the page's own folder (no web, no other file), and the page cannot be left for another (a meta refresh, a link); its frames from that folder are kept. Exit status 0 written, 1 failed, 2 wrong arguments. */
#include <stdlib.h>
#include <string.h>
#include <wpe/webkit.h>
#include <wpe/headless/wpe-headless.h>

#define WAIT_SECONDS 30

static GMainLoop *loop;
static GFile *out;
static int status = 1;
static gboolean landscape;
static const char *start_uri;
static gboolean started;
static WebKitWebView *page_view;
static char *tmpdir;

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

/* The first load of the page itself is let through, and those of its frames (the content filter keeps them to the folder); any other navigation of
 * the page (a meta refresh, a link) and any new window are refused. */
static gboolean decide_policy(WebKitWebView *v, WebKitPolicyDecision *decision, WebKitPolicyDecisionType type, gpointer data) {
    (void)v; (void)data;
    if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) return FALSE;
    WebKitFrameInfo *target = type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION
        ? webkit_navigation_action_get_target_frame_info(
              webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision))) : NULL;
    if (target && !webkit_frame_info_is_main_frame(target)) {
        webkit_policy_decision_use(decision);
    } else if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && !started) {
        started = TRUE;
        webkit_policy_decision_use(decision);
    } else {
        webkit_policy_decision_ignore(decision);
    }
    return TRUE;
}

static void filter_saved(GObject *store, GAsyncResult *result, gpointer data) {
    GError *error = NULL;
    (void)data;
    WebKitUserContentFilter *filter = webkit_user_content_filter_store_save_finish(WEBKIT_USER_CONTENT_FILTER_STORE(store), result, &error);
    if (!filter) {
        g_printerr("could not make the page offline: %s\n", error->message);   /* not loaded rather than loaded open */
        g_clear_error(&error);
        g_main_loop_quit(loop);
        return;
    }
    webkit_user_content_manager_add_filter(webkit_web_view_get_user_content_manager(page_view), filter);
    webkit_user_content_filter_unref(filter);
    webkit_web_view_load_uri(page_view, start_uri);
}

/* The rules: everything is blocked, then what is in the folder of the page is let through again. url-filter is a small regular expression. */
static GBytes *rules_for(const char *uri) {
    char *path = g_filename_from_uri(uri, NULL, NULL), *dir = path ? g_path_get_dirname(path) : NULL;
    char *folder = dir ? g_filename_to_uri(dir, NULL, NULL) : NULL;
    g_free(path);
    g_free(dir);
    if (!folder) return NULL;
    GString *re = g_string_new("^");
    for (const char *c = folder; *c; c++) {
        if (strchr(".^$*+?()[]{}|\\/", *c)) g_string_append_c(re, '\\');
        g_string_append_c(re, *c);
    }
    g_string_append_c(re, '/');   /* no disjunction in url-filter: the folder, then a slash */
    GString *json = g_string_new("[{\"trigger\":{\"url-filter\":\".*\"},\"action\":{\"type\":\"block\"}},{\"trigger\":{\"url-filter\":\"");
    for (const char *c = re->str; *c; c++) {
        if (*c == '\\' || *c == '"') g_string_append_c(json, '\\');
        g_string_append_c(json, *c);
    }
    g_string_append(json, "\"},\"action\":{\"type\":\"ignore-previous-rules\"}}]");
    g_string_free(re, TRUE);
    g_free(folder);
    return g_string_free_to_bytes(json);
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
    start_uri = argv[first];
    if (!g_str_has_prefix(start_uri, "file://")) {   /* a page to print is a file of this computer */
        g_printerr("%s: only a file: URL\n", argv[0]);
        return 2;
    }
    GBytes *rules = rules_for(start_uri);
    tmpdir = g_dir_make_tmp("pacprint-filter-XXXXXX", NULL);
    if (!rules || !tmpdir) {
        g_printerr("could not make the page offline\n");
        return 1;
    }
    WebKitSettings *settings = webkit_settings_new_with_settings("enable-javascript", FALSE, NULL);
    webkit_settings_set_allow_file_access_from_file_urls(settings, FALSE);
    webkit_settings_set_allow_universal_access_from_file_urls(settings, FALSE);
    page_view = g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", wpe_display_headless_new(), "settings", settings, NULL);
    g_signal_connect(page_view, "load-changed", G_CALLBACK(load_changed), NULL);
    g_signal_connect(page_view, "load-failed", G_CALLBACK(load_failed), NULL);
    g_signal_connect(page_view, "decide-policy", G_CALLBACK(decide_policy), NULL);
    WebKitUserContentFilterStore *store = webkit_user_content_filter_store_new(tmpdir);
    webkit_user_content_filter_store_save(store, "offline", rules, NULL, filter_saved, NULL);
    g_timeout_add_seconds(WAIT_SECONDS, timed_out, NULL);
    g_main_loop_run(loop);
    char *rm[] = { "rm", "-rf", tmpdir, NULL };
    g_spawn_sync(NULL, rm, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
    return status;
}
