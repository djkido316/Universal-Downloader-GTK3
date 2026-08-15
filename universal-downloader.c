/*
 * Created: 03/26/2022
 * Updated: 08/15/2026
 * Distro: Arch Linux
 * Author: djkido316
 * Description: Universal downloader (YouTube, Flathub, GitHub, Torrents, Direct Links)
 * GTK3 / C version. Uses aria2c for torrents/magnets/direct links instead of wget.
 * Works with Wayland and X11 clipboards (via GTK's native clipboard API).
 *
 * Build:
 *   gcc $(pkg-config --cflags gtk+-3.0 glib-2.0 gio-2.0) -o universal-downloader \
 *       universal-downloader-gtk.c $(pkg-config --libs gtk+-3.0 glib-2.0 gio-2.0)
 *
 * Runtime deps: gtk3, aria2, yt-dlp, git, flatpak
 */

#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

/* ICON_INSTALL_PATH is passed at compile time (see build.sh / Makefile),
 * pointing at wherever the icon ends up installed. */
#ifndef ICON_INSTALL_PATH
#define ICON_INSTALL_PATH ""
#endif

#ifndef WORDMARK_INSTALL_PATH
#define WORDMARK_INSTALL_PATH ""
#endif

#define ICON_FILENAME "universal-downloader.png"
#define WORDMARK_FILENAME "universal-downloader-wordmark.png"

/* Color scheme lifted straight from the app icon */
#define COLOR_BG        "#1a1a1a"
#define COLOR_BG_ALT    "#131313"
#define COLOR_ENTRY_BG  "#262626"
#define COLOR_BORDER    "#3a3a3a"
#define COLOR_FG        "#f5f5f5"
#define COLOR_ORANGE    "#fe8429"
#define COLOR_ORANGE_HI "#ff9a4d"
#define COLOR_RED       "#fe432c"
#define COLOR_RED_HI    "#ff6247"

static gchar *g_icon_path = NULL;
static gchar *g_wordmark_path = NULL;

typedef struct {
    GtkWidget *window;
    GtkWidget *url_entry;
    GtkWidget *status_label;
    GtkWidget *download_btn;
    GtkWidget *cancel_btn;
    GtkWidget *progress_bar;
    GtkWidget *log_view;
    GtkTextBuffer *log_buffer;

    gchar *download_dir;
    gchar *torrent_dir;
    gchar *youtube_dir;
    gchar *github_dir;
} AppWidgets;

/* Only one download job runs at a time. This lets the Cancel button terminate
 * the subprocess currently being executed by the worker thread. */
static GMutex subprocess_mutex;
static GSubprocess *current_subprocess = NULL;
static gboolean cancel_requested = FALSE;

static void
set_current_subprocess(GSubprocess *proc)
{
    g_mutex_lock(&subprocess_mutex);
    current_subprocess = proc;
    g_mutex_unlock(&subprocess_mutex);
}

static void
clear_current_subprocess(GSubprocess *proc)
{
    g_mutex_lock(&subprocess_mutex);
    if (current_subprocess == proc)
        current_subprocess = NULL;
    g_mutex_unlock(&subprocess_mutex);
}

static gboolean
is_cancel_requested(void)
{
    gboolean requested;
    g_mutex_lock(&subprocess_mutex);
    requested = cancel_requested;
    g_mutex_unlock(&subprocess_mutex);
    return requested;
}

static void
request_cancel(void)
{
    g_mutex_lock(&subprocess_mutex);
    cancel_requested = TRUE;
    if (current_subprocess)
        g_subprocess_force_exit(current_subprocess);
    g_mutex_unlock(&subprocess_mutex);
}

static void
reset_cancel(void)
{
    g_mutex_lock(&subprocess_mutex);
    cancel_requested = FALSE;
    g_mutex_unlock(&subprocess_mutex);
}

static void
clear_console(AppWidgets *app)
{
    gtk_text_buffer_set_text(app->log_buffer, "", -1);
}

static void
notify_download_complete(void)
{
    GError *error = NULL;
    if (!g_spawn_command_line_async(
            "notify-send -a \"Universal Downloader\" \"Download complete\" \"The download finished successfully.\"",
            &error)) {
        g_warning("Could not send desktop notification: %s", error->message);
        g_error_free(error);
    }
}

/* ---------- idle-callback payloads (worker thread -> main thread) ---------- */

typedef struct {
    AppWidgets *app;
    gchar *text;
} LogMsg;

static gboolean
idle_append_log(gpointer data)
{
    LogMsg *msg = data;
    GtkTextIter end_iter;

    gtk_text_buffer_get_end_iter(msg->app->log_buffer, &end_iter);
    gtk_text_buffer_insert(msg->app->log_buffer, &end_iter, msg->text, -1);
    gtk_text_buffer_insert(msg->app->log_buffer, &end_iter, "\n", -1);

    GtkTextMark *mark = gtk_text_buffer_get_insert(msg->app->log_buffer);
    gtk_text_buffer_get_end_iter(msg->app->log_buffer, &end_iter);
    gtk_text_buffer_move_mark(msg->app->log_buffer, mark, &end_iter);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(msg->app->log_view), mark);

    g_free(msg->text);
    g_free(msg);
    return G_SOURCE_REMOVE;
}

static void
app_log(AppWidgets *app, const gchar *text)
{
    LogMsg *msg = g_new0(LogMsg, 1);
    msg->app = app;
    msg->text = g_strdup(text);
    g_idle_add(idle_append_log, msg);
}

static void
app_logf(AppWidgets *app, const gchar *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    gchar *text = g_strdup_vprintf(fmt, args);
    va_end(args);
    app_log(app, text);
    g_free(text);
}

typedef struct {
    AppWidgets *app;
    gchar *text;
} StatusMsg;

static gboolean
idle_set_status(gpointer data)
{
    StatusMsg *msg = data;
    gtk_label_set_text(GTK_LABEL(msg->app->status_label), msg->text);
    g_free(msg->text);
    g_free(msg);
    return G_SOURCE_REMOVE;
}

static void
app_set_status(AppWidgets *app, const gchar *text)
{
    StatusMsg *msg = g_new0(StatusMsg, 1);
    msg->app = app;
    msg->text = g_strdup(text);
    g_idle_add(idle_set_status, msg);
}

/* ---------- progress bar updates ---------- */

typedef struct {
    AppWidgets *app;
    gdouble fraction;
    gchar *text;
} ProgressMsg;

static gboolean
idle_set_progress(gpointer data)
{
    ProgressMsg *msg = data;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(msg->app->progress_bar), msg->fraction);
    if (msg->text) {
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(msg->app->progress_bar), msg->text);
    }
    g_free(msg->text);
    g_free(msg);
    return G_SOURCE_REMOVE;
}

static void
app_set_progress(AppWidgets *app, gdouble fraction, const gchar *text)
{
    ProgressMsg *msg = g_new0(ProgressMsg, 1);
    msg->app = app;
    msg->fraction = fraction;
    msg->text = g_strdup(text ? text : "");
    g_idle_add(idle_set_progress, msg);
}

static gboolean
idle_pulse_progress(gpointer data)
{
    AppWidgets *app = data;
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app->progress_bar));
    return G_SOURCE_CONTINUE;
}

static guint pulse_timeout_id = 0;

static void
start_pulse_progress(AppWidgets *app)
{
    if (pulse_timeout_id == 0) {
        pulse_timeout_id = g_timeout_add(100, idle_pulse_progress, app);
    }
}

static void
stop_pulse_progress(void)
{
    if (pulse_timeout_id != 0) {
        g_source_remove(pulse_timeout_id);
        pulse_timeout_id = 0;
    }
}

/* ---------- run a command, streaming its combined stdout/stderr to the log ---------- */

static gint
run_cmd(AppWidgets *app, gchar **argv, const gchar *cwd)
{
    GError *error = NULL;

    gchar *joined = g_strjoinv(" ", argv);
    app_logf(app, "$ %s", joined);
    g_free(joined);

    GSubprocess *proc = g_subprocess_newv(
        (const gchar * const *) argv,
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
        &error);

    if (proc)
        set_current_subprocess(proc);

    if (!proc) {
        app_logf(app, "Error: failed to launch '%s': %s", argv[0], error->message);
        g_error_free(error);
        return -1;
    }

    /* cwd isn't supported directly by g_subprocess_newv; use launcher if needed */
    (void) cwd;

    GInputStream *raw_stdout = g_subprocess_get_stdout_pipe(proc);
    GDataInputStream *dis = g_data_input_stream_new(raw_stdout);

    while (TRUE) {
        gsize len = 0;
        GError *rerr = NULL;
        gchar *line = g_data_input_stream_read_line(dis, &len, NULL, &rerr);
        if (rerr) {
            app_logf(app, "Error reading output: %s", rerr->message);
            g_error_free(rerr);
            break;
        }
        if (!line)
            break;
        app_log(app, line);
        g_free(line);
    }

    g_object_unref(dis);

    g_subprocess_wait(proc, NULL, &error);
    gint exit_status = g_subprocess_get_exit_status(proc);
    clear_current_subprocess(proc);
    g_object_unref(proc);

    return exit_status;
}

/* Variant that sets a working directory, via GSubprocessLauncher */
static gint
run_cmd_cwd(AppWidgets *app, gchar **argv, const gchar *cwd)
{
    GError *error = NULL;

    gchar *joined = g_strjoinv(" ", argv);
    app_logf(app, "$ (cd %s && %s)", cwd, joined);
    g_free(joined);

    GSubprocessLauncher *launcher = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
    g_subprocess_launcher_set_cwd(launcher, cwd);

    GSubprocess *proc = g_subprocess_launcher_spawnv(
        launcher, (const gchar * const *) argv, &error);
    g_object_unref(launcher);

    if (proc)
        set_current_subprocess(proc);

    if (!proc) {
        app_logf(app, "Error: failed to launch '%s': %s", argv[0], error->message);
        g_error_free(error);
        return -1;
    }

    GInputStream *raw_stdout = g_subprocess_get_stdout_pipe(proc);
    GDataInputStream *dis = g_data_input_stream_new(raw_stdout);

    while (TRUE) {
        gsize len = 0;
        GError *rerr = NULL;
        gchar *line = g_data_input_stream_read_line(dis, &len, NULL, &rerr);
        if (rerr) {
            app_logf(app, "Error reading output: %s", rerr->message);
            g_error_free(rerr);
            break;
        }
        if (!line)
            break;
        app_log(app, line);
        g_free(line);
    }

    g_object_unref(dis);

    g_subprocess_wait(proc, NULL, &error);
    gint exit_status = g_subprocess_get_exit_status(proc);
    clear_current_subprocess(proc);
    g_object_unref(proc);

    return exit_status;
}

/* ---------- flatpak install ---------- */

static gboolean
install_flatpak(AppWidgets *app, const gchar *url_in)
{
    gchar *url = g_strdup(url_in);

    if (g_str_has_prefix(url, "flatpak+")) {
        gchar *stripped = g_strdup(url + strlen("flatpak+"));
        g_free(url);
        url = stripped;
    }

    GRegex *regex = g_regex_new(
        "^https://flathub\\.org/.*/apps/([^/?#]+)$", 0, 0, NULL);
    GMatchInfo *match_info = NULL;
    if (g_regex_match(regex, url, 0, &match_info)) {
        gchar *app_id = g_match_info_fetch(match_info, 1);
        gchar *new_url = g_strdup_printf(
            "https://dl.flathub.org/repo/appstream/%s.flatpakref", app_id);
        g_free(url);
        url = new_url;
        g_free(app_id);
    }
    g_match_info_free(match_info);
    g_regex_unref(regex);

    gchar *base = g_path_get_basename(url);
    gchar *app_name = g_strdup(base);
    if (g_str_has_suffix(app_name, ".flatpakref"))
        app_name[strlen(app_name) - strlen(".flatpakref")] = '\0';
    g_free(base);

    app_logf(app, "Installing: %s", app_name);
    app_logf(app, "Source: %s", url);
    g_free(app_name);

    app_set_progress(app, 0.2, "Installing Flatpak...");
    app_log(app, "Attempting system installation...");
    gchar *argv_system[] = {
        "flatpak", "install", "--system", "--from", url, NULL
    };
    gint rc = run_cmd(app, argv_system, NULL);

    if (rc == 0) {
        app_log(app, "\xE2\x9C\x85 System installation completed.");
        g_free(url);
        app_set_progress(app, 1.0, "Complete!");
        return !is_cancel_requested();
    }

    if (is_cancel_requested()) {
        g_free(url);
        return FALSE;
    }

    app_set_progress(app, 0.5, "Trying user install...");
    app_log(app, "System install failed, trying user install...");
    gchar *argv_user[] = {
        "flatpak", "install", "--user", "--from", url, NULL
    };
    gint user_rc = run_cmd(app, argv_user, NULL);

    g_free(url);
    if (user_rc == 0 && !is_cancel_requested()) {
        app_set_progress(app, 1.0, "Complete!");
    }
    return user_rc == 0 && !is_cancel_requested();
}

/* ---------- download dispatch ---------- */

typedef struct {
    AppWidgets *app;
    gchar *url;
} DownloadJob;

static gboolean
download_finished_successfully(gpointer data)
{
    AppWidgets *app = data;
    clear_console(app);
    gtk_label_set_text(GTK_LABEL(app->status_label), "Download complete.");
    gtk_widget_set_sensitive(app->download_btn, TRUE);
    gtk_widget_set_sensitive(app->cancel_btn, FALSE);
    stop_pulse_progress();
    app_set_progress(app, 1.0, "Complete!");
    notify_download_complete();
    return G_SOURCE_REMOVE;
}

static gboolean
enable_download_button(gpointer data)
{
    AppWidgets *app = data;
    gtk_widget_set_sensitive(app->download_btn, TRUE);
    gtk_widget_set_sensitive(app->cancel_btn, FALSE);
    stop_pulse_progress();
    return G_SOURCE_REMOVE;
}

static gboolean download_finished_successfully(gpointer data);
static gboolean enable_download_button(gpointer data);

static gpointer
download_thread(gpointer data)
{
    DownloadJob *job = data;
    AppWidgets *app = job->app;
    const gchar *url = job->url;
    gboolean success = FALSE;

    start_pulse_progress(app);

    if (g_str_has_prefix(url, "flatpak+")) {
        app_set_status(app, "Installing Flatpak...");
        success = install_flatpak(app, url);
    } else if (g_regex_match_simple(
                   "^https://flathub\\.org/.*/apps/", url, 0, 0)) {
        app_set_status(app, "Installing Flatpak...");
        success = install_flatpak(app, url);
    } else if (strstr(url, "youtube.com/") || strstr(url, "youtu.be/")) {
        app_set_status(app, "Downloading YouTube video...");
        app_set_progress(app, 0.1, "Fetching video info...");
        gchar *argv[] = {
            "yt-dlp",
            "-f", "bestvideo[height<=1080]+bestaudio/best[height<=1080]",
            "-P", app->youtube_dir,
            "--progress",
            (gchar *) url,
            NULL
        };
        success = run_cmd(app, argv, NULL) == 0 && !is_cancel_requested();
        if (success) app_set_progress(app, 1.0, "Complete!");
    } else if (strstr(url, "github.com/")) {
        app_set_status(app, "Cloning GitHub repository...");
        app_set_progress(app, 0.2, "Cloning...");
        gchar *argv[] = { "git", "clone", "--progress", (gchar *) url, NULL };
        success = run_cmd_cwd(app, argv, app->github_dir) == 0 && !is_cancel_requested();
        if (success) app_set_progress(app, 1.0, "Complete!");
    } else if (g_str_has_prefix(url, "magnet:")) {
        app_set_status(app, "Downloading torrent...");
        app_set_progress(app, 0.1, "Connecting to peers...");
        gchar *argv[] = {
            "aria2c", "-d", app->torrent_dir, "--seed-time=0",
            "--summary-interval=1",
            (gchar *) url, NULL
        };
        success = run_cmd(app, argv, NULL) == 0 && !is_cancel_requested();
        if (success) app_set_progress(app, 1.0, "Complete!");
    } else if (g_str_has_suffix(url, ".torrent")) {
        app_set_status(app, "Downloading torrent...");
        app_set_progress(app, 0.1, "Connecting to peers...");
        gchar *argv[] = { 
            "aria2c", "-d", app->torrent_dir, "--seed-time=0",
            "--summary-interval=1",
            (gchar *) url, NULL 
        };
        success = run_cmd(app, argv, NULL) == 0 && !is_cancel_requested();
        if (success) app_set_progress(app, 1.0, "Complete!");
    } else {
        /* direct link — aria2c instead of wget */
        app_set_status(app, "Downloading file...");
        app_set_progress(app, 0.1, "Starting download...");
        gchar *argv[] = {
            "aria2c", "-d", app->download_dir, "-x", "16", "-s", "16",
            "--summary-interval=1",
            (gchar *) url, NULL
        };
        success = run_cmd(app, argv, NULL) == 0 && !is_cancel_requested();
        if (success) app_set_progress(app, 1.0, "Complete!");
    }

    if (is_cancel_requested()) {
        app_set_status(app, "Cancelled.");
        app_set_progress(app, 0, "Cancelled");
    } else if (success) {
        /* UI updates happen on GTK's main thread. */
        g_idle_add(download_finished_successfully, app);
    } else {
        app_set_status(app, "Download failed.");
        app_set_progress(app, 0, "Failed");
    }

    if (!success || is_cancel_requested()) {
        g_idle_add(enable_download_button, app);
        stop_pulse_progress();
    }

    reset_cancel();
    g_free(job->url);
    g_free(job);
    return NULL;
}

/* ---------- UI callbacks ---------- */

static void
on_download_clicked(GtkWidget *widget, gpointer user_data)
{
    (void) widget;
    AppWidgets *app = user_data;

    if (!gtk_widget_get_sensitive(app->download_btn))
        return;

    const gchar *text = gtk_entry_get_text(GTK_ENTRY(app->url_entry));
    if (!text || strlen(text) == 0) {
        gtk_label_set_text(GTK_LABEL(app->status_label),
                            "Enter a URL or paste one from the clipboard.");
        return;
    }

    gtk_label_set_text(GTK_LABEL(app->status_label), "Working...");
    gtk_widget_set_sensitive(app->download_btn, FALSE);
    gtk_widget_set_sensitive(app->cancel_btn, TRUE);
    app_set_progress(app, 0, "Starting...");
    reset_cancel();

    DownloadJob *job = g_new0(DownloadJob, 1);
    job->app = app;
    job->url = g_strdup(text);

    GThread *thread = g_thread_new("download", download_thread, job);
    g_thread_unref(thread);
}

static void
on_cancel_clicked(GtkWidget *widget, gpointer user_data)
{
    (void) widget;
    AppWidgets *app = user_data;

    if (!gtk_widget_get_sensitive(app->cancel_btn))
        return;

    gtk_label_set_text(GTK_LABEL(app->status_label), "Cancelling...");
    app_set_progress(app, 0, "Cancelling...");
    request_cancel();
}

static void
on_paste_clicked(GtkWidget *widget, gpointer user_data)
{
    (void) widget;
    AppWidgets *app = user_data;

    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gchar *text = gtk_clipboard_wait_for_text(clipboard);
    if (text) {
        g_strstrip(text);
        gtk_entry_set_text(GTK_ENTRY(app->url_entry), text);
        g_free(text);
    }
}

static gboolean
looks_like_url(const gchar *text)
{
    return g_str_has_prefix(text, "http://") ||
           g_str_has_prefix(text, "https://") ||
           g_str_has_prefix(text, "magnet:") ||
           g_str_has_prefix(text, "flatpak+");
}

/* ---------- icon / logo resolution ---------- */

/* Looks for an asset file in a few sensible places, in priority order:
 *   1. install_path baked in at compile time (where build.sh/Makefile installs it)
 *   2. next to the running executable (so it works uninstalled, from the build dir)
 *   3. the current working directory
 */
static gchar *
resolve_asset_path(const gchar *argv0, const gchar *install_path,
                    const gchar *filename)
{
    if (install_path && install_path[0] != '\0' &&
        g_file_test(install_path, G_FILE_TEST_EXISTS)) {
        return g_strdup(install_path);
    }

    if (argv0) {
        gchar *exe = g_find_program_in_path(argv0);
        gchar *dir = g_path_get_dirname(exe ? exe : argv0);
        gchar *candidate = g_build_filename(dir, filename, NULL);
        g_free(exe);
        g_free(dir);
        if (g_file_test(candidate, G_FILE_TEST_EXISTS))
            return candidate;
        g_free(candidate);
    }

    gchar *cwd_candidate = g_build_filename(".", filename, NULL);
    if (g_file_test(cwd_candidate, G_FILE_TEST_EXISTS))
        return cwd_candidate;
    g_free(cwd_candidate);

    return NULL;
}

/* ---------- styling ---------- */

static void
apply_css(void)
{
    GtkCssProvider *provider = gtk_css_provider_new();

    const gchar *css =
        "window { background-color: " COLOR_BG "; }\n"
        "label { color: " COLOR_FG "; }\n"
        "entry {\n"
        "    background-color: " COLOR_ENTRY_BG ";\n"
        "    color: " COLOR_FG ";\n"
        "    border: 1px solid " COLOR_BORDER ";\n"
        "    border-radius: 6px;\n"
        "    padding: 6px;\n"
        "}\n"
        "textview, textview text {\n"
        "    background-color: " COLOR_BG_ALT ";\n"
        "    color: " COLOR_FG ";\n"
        "}\n"
        "scrolledwindow {\n"
        "    border: 1px solid " COLOR_BORDER ";\n"
        "    border-radius: 6px;\n"
        "}\n"
        "progressbar {\n"
        "    background-color: " COLOR_BG_ALT ";\n"
        "    border: 1px solid " COLOR_BORDER ";\n"
        "    border-radius: 6px;\n"
        "    padding: 2px;\n"
        "}\n"
        "progressbar trough {\n"
        "    background-color: " COLOR_BG_ALT ";\n"
        "    border-radius: 4px;\n"
        "}\n"
        "progressbar progress {\n"
        "    background-color: " COLOR_ORANGE ";\n"
        "    border-radius: 4px;\n"
        "}\n"
        "button.accent-orange {\n"
        "    background-image: none;\n"
        "    background-color: " COLOR_ORANGE ";\n"
        "    color: " COLOR_BG ";\n"
        "    font-weight: bold;\n"
        "    border: none;\n"
        "    border-radius: 6px;\n"
        "    padding: 4px 10px;\n"
        "    font-size: 11px;\n"
        "}\n"
        "button.accent-orange:hover { background-color: " COLOR_ORANGE_HI "; }\n"
        "button.accent-red {\n"
        "    background-image: none;\n"
        "    background-color: " COLOR_RED ";\n"
        "    color: " COLOR_BG ";\n"
        "    font-weight: bold;\n"
        "    border: none;\n"
        "    border-radius: 6px;\n"
        "    padding: 4px 10px;\n"
        "    font-size: 11px;\n"
        "}\n"
        "button.accent-red:hover { background-color: " COLOR_RED_HI "; }\n"
        "button.cancel-black {\n"
        "    background-image: none;\n"
        "    background-color: #3d3d3d;\n"
        "    color: #ff6b6b;\n"
        "    font-weight: bold;\n"
        "    border: 1px solid #5a5a5a;\n"
        "    border-radius: 6px;\n"
        "    padding: 4px 10px;\n"
        "    font-size: 11px;\n"
        "}\n"
        "button.cancel-black:hover {\n"
        "    background-color: #6a2a2a;\n"
        "    border-color: #ff6b6b;\n"
        "    color: #ffffff;\n"
        "}\n"
        "button.cancel-black:active {\n"
        "    background-color: #4a1a1a;\n"
        "    border-color: #ff8a8a;\n"
        "}\n"
        "button.cancel-black:disabled {\n"
        "    opacity: 0.4;\n"
        "}\n"
        "headerbar.app-headerbar {\n"
        "    background-color: " COLOR_BG_ALT ";\n"
        "    color: " COLOR_FG ";\n"
        "    border-bottom: 1px solid " COLOR_BORDER ";\n"
        "    box-shadow: none;\n"
        "}\n";

    gtk_css_provider_load_from_data(provider, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

/* ---------- app setup ---------- */

static void
ensure_dirs(AppWidgets *app)
{
    g_mkdir_with_parents(app->download_dir, 0755);
    g_mkdir_with_parents(app->torrent_dir, 0755);
    g_mkdir_with_parents(app->youtube_dir, 0755);
    g_mkdir_with_parents(app->github_dir, 0755);
}

static void
activate(GtkApplication *gtk_app, gpointer user_data)
{
    (void) user_data;
    AppWidgets *app = g_new0(AppWidgets, 1);

    const gchar *home = g_get_home_dir();
    app->download_dir = g_build_filename(home, "UD3", "Downloads", NULL);
    app->torrent_dir  = g_build_filename(home, "UD3", "Torrents", NULL);
    app->youtube_dir  = g_build_filename(home, "UD3", "Youtube", NULL);
    app->github_dir   = g_build_filename(home, "UD3", "Github", NULL);
    ensure_dirs(app);

    apply_css();

    app->window = gtk_application_window_new(gtk_app);
    gtk_window_set_title(GTK_WINDOW(app->window), "Universal Downloader");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 640, 280);
    gtk_container_set_border_width(GTK_CONTAINER(app->window), 12);

    if (g_icon_path) {
        GError *icon_err = NULL;
        gtk_window_set_default_icon_from_file(g_icon_path, &icon_err);
        if (icon_err) {
            g_warning("Could not load icon '%s': %s", g_icon_path, icon_err->message);
            g_error_free(icon_err);
        }
    }

    /* Header bar acting as the window decoration: app icon + wordmark logo
     * in place of a plain text title, plus the usual close/minimize controls. */
    GtkWidget *header_bar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header_bar), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(header_bar),
                                 "app-headerbar");

    if (g_icon_path) {
        GdkPixbuf *icon_pixbuf = gdk_pixbuf_new_from_file_at_scale(
            g_icon_path, -1, 24, TRUE, NULL);
        if (icon_pixbuf) {
            GtkWidget *icon_image = gtk_image_new_from_pixbuf(icon_pixbuf);
            g_object_unref(icon_pixbuf);
            gtk_header_bar_pack_start(GTK_HEADER_BAR(header_bar), icon_image);
        }
    }

    if (g_wordmark_path) {
        GdkPixbuf *logo_pixbuf = gdk_pixbuf_new_from_file_at_scale(
            g_wordmark_path, -1, 49, TRUE, NULL);
        if (logo_pixbuf) {
            GtkWidget *logo_image = gtk_image_new_from_pixbuf(logo_pixbuf);
            gtk_widget_set_tooltip_text(logo_image, "Universal Downloader");
            gtk_header_bar_set_custom_title(GTK_HEADER_BAR(header_bar), logo_image);
            g_object_unref(logo_pixbuf);
        } else {
            gtk_header_bar_set_title(GTK_HEADER_BAR(header_bar), "Universal Downloader");
        }
    } else {
        gtk_header_bar_set_title(GTK_HEADER_BAR(header_bar), "Universal Downloader");
    }

    gtk_window_set_titlebar(GTK_WINDOW(app->window), header_bar);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(app->window), vbox);

    GtkWidget *url_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(vbox), url_row, FALSE, FALSE, 0);

    app->url_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->url_entry),
                                    "URL, magnet link, or flatpak+<url> ...");
    gtk_widget_set_hexpand(app->url_entry, TRUE);
    g_signal_connect(app->url_entry, "activate",
                      G_CALLBACK(on_download_clicked), app);
    gtk_box_pack_start(GTK_BOX(url_row), app->url_entry, TRUE, TRUE, 0);

    GtkWidget *paste_btn = gtk_button_new_with_label("Paste");
    gtk_style_context_add_class(gtk_widget_get_style_context(paste_btn),
                                 "accent-red");
    g_signal_connect(paste_btn, "clicked", G_CALLBACK(on_paste_clicked), app);
    gtk_box_pack_start(GTK_BOX(url_row), paste_btn, FALSE, FALSE, 0);

    GtkWidget *download_btn = gtk_button_new_with_label("Download");
    app->download_btn = download_btn;
    gtk_style_context_add_class(gtk_widget_get_style_context(download_btn),
                                 "accent-orange");
    g_signal_connect(download_btn, "clicked",
                      G_CALLBACK(on_download_clicked), app);
    gtk_box_pack_start(GTK_BOX(url_row), download_btn, FALSE, FALSE, 0);

    GtkWidget *cancel_btn = gtk_button_new_with_label("Cancel");
    app->cancel_btn = cancel_btn;
    gtk_widget_set_sensitive(cancel_btn, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(cancel_btn),
                                 "cancel-black");
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_cancel_clicked), app);
    gtk_box_pack_start(GTK_BOX(url_row), cancel_btn, FALSE, FALSE, 0);

    /* Progress Bar */
    app->progress_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress_bar), "Ready");
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app->progress_bar), TRUE);
    gtk_widget_set_size_request(app->progress_bar, -1, 35);
    gtk_box_pack_start(GTK_BOX(vbox), app->progress_bar, FALSE, FALSE, 0);

    /* Status label */
    app->status_label = gtk_label_new("Idle");
    gtk_label_set_xalign(GTK_LABEL(app->status_label), 0.0);
    gtk_box_pack_start(GTK_BOX(vbox), app->status_label, FALSE, FALSE, 0);

    /* Small console for debugging (optional - can be removed) */
    GtkWidget *scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                    GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_widget_set_size_request(scroller, -1, 80);
    gtk_box_pack_start(GTK_BOX(vbox), scroller, TRUE, TRUE, 0);

    app->log_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app->log_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(app->log_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->log_view), GTK_WRAP_WORD);
    app->log_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->log_view));
    gtk_container_add(GTK_CONTAINER(scroller), app->log_view);

    /* Auto-fill from clipboard on launch if it looks like a URL */
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gchar *clip_text = gtk_clipboard_wait_for_text(clipboard);
    if (clip_text) {
        g_strstrip(clip_text);
        if (strlen(clip_text) > 0 && looks_like_url(clip_text))
            gtk_entry_set_text(GTK_ENTRY(app->url_entry), clip_text);
        g_free(clip_text);
    }

    gtk_widget_show_all(app->window);
}

int
main(int argc, char **argv)
{
    const gchar *argv0 = argc > 0 ? argv[0] : NULL;
    g_icon_path = resolve_asset_path(argv0, ICON_INSTALL_PATH, ICON_FILENAME);
    g_wordmark_path = resolve_asset_path(argv0, WORDMARK_INSTALL_PATH, WORDMARK_FILENAME);

    GtkApplication *gtk_app = gtk_application_new(
        "com.djkido316.universaldownloader", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(gtk_app, "activate", G_CALLBACK(activate), NULL);
    int status = g_application_run(G_APPLICATION(gtk_app), argc, argv);
    g_object_unref(gtk_app);

    g_free(g_icon_path);
    g_free(g_wordmark_path);
    return status;
}
