// Snow Leopard Modernized — Retina-Sharp Native Wayland Wallpaper Daemon (GTK4 + LayerShell)
// Multi-monitor aware: automatically creates a crisp per-monitor background window for every
// connected display (including hotplug), rendered at each monitor's exact pixel dimensions.

#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

static std::string g_imagePath;
static std::unordered_map<GdkMonitor*, GtkWidget*> g_monWindows;

static std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    out += "'";
    return out;
}

static std::string prepareSharpWallpaper(const std::string& src, int targetW, int targetH) {
    struct stat st{};
    if (stat(src.c_str(), &st) != 0)
        return src;

    const char* home = std::getenv("HOME");
    fs::path cacheDir = fs::path(home ? home : "/tmp") / ".cache" / "snowleopard-wp-8k";
    std::error_code ec;
    fs::create_directories(cacheDir, ec);

    std::ostringstream key;
    key << src << "|" << st.st_mtime << "|" << st.st_size << "|" << targetW << "x" << targetH << "|v2";
    size_t h = std::hash<std::string>{}(key.str());
    std::ostringstream hex;
    hex << std::hex << std::setw(16) << std::setfill('0') << h << std::dec << "_" << targetW << "x" << targetH << ".png";

    fs::path dst = cacheDir / hex.str();
    if (fs::exists(dst, ec) && fs::file_size(dst, ec) > 1024)
        return dst.string();

    std::ostringstream vf;
    vf << "scale=" << targetW << ":" << targetH
       << ":force_original_aspect_ratio=increase:flags=lanczos+accurate_rnd+full_chroma_int,"
       << "crop=" << targetW << ":" << targetH << ","
       << "unsharp=3:3:0.62:3:3:0.0,"
       << "format=rgb24";

    std::string cmd = "ffmpeg -y -loglevel error -i " + shellQuote(src) +
                      " -vf " + shellQuote(vf.str()) +
                      " -frames:v 1 " + shellQuote(dst.string()) + " 2>/dev/null";
    int rc = std::system(cmd.c_str());
    if (rc == 0 && fs::exists(dst, ec) && fs::file_size(dst, ec) > 1024)
        return dst.string();

    return src;
}

static GtkWidget* createMonitorWallpaper(GtkApplication* app, GdkMonitor* mon) {
    int monW = 1920, monH = 1080;
    if (mon) {
        GdkRectangle geom{};
        gdk_monitor_get_geometry(mon, &geom);
        int sf = std::max(1, gdk_monitor_get_scale_factor(mon));
        if (geom.width > 0 && geom.height > 0) {
            monW = geom.width * sf;
            monH = geom.height * sf;
        }
    }

    std::string displayPath = prepareSharpWallpaper(g_imagePath, monW, monH);

    GtkWidget* win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);

    gtk_layer_init_for_window(GTK_WINDOW(win));
    gtk_layer_set_namespace(GTK_WINDOW(win), "snowleopard-wallpaper");
    gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_BACKGROUND);
    if (mon) gtk_layer_set_monitor(GTK_WINDOW(win), mon);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(win), -1);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    GtkWidget* pic = gtk_picture_new_for_filename(displayPath.c_str());
    gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_COVER);
    gtk_widget_set_hexpand(pic, TRUE);
    gtk_widget_set_vexpand(pic, TRUE);
    gtk_window_set_child(GTK_WINDOW(win), pic);

    gtk_window_present(GTK_WINDOW(win));
    return win;
}

static void syncMonitors(GtkApplication* app) {
    GdkDisplay* display = gdk_display_get_default();
    if (!display) return;
    GListModel* mons = gdk_display_get_monitors(display);
    if (!mons) return;

    std::vector<GdkMonitor*> active;
    guint n = g_list_model_get_n_items(mons);
    for (guint i = 0; i < n; ++i) {
        GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
        if (m) active.push_back(m);
    }

    for (auto it = g_monWindows.begin(); it != g_monWindows.end();) {
        if (std::find(active.begin(), active.end(), it->first) == active.end()) {
            gtk_window_destroy(GTK_WINDOW(it->second));
            it = g_monWindows.erase(it);
        } else {
            ++it;
        }
    }

    for (GdkMonitor* m : active) {
        if (!g_monWindows.count(m)) {
            g_monWindows[m] = createMonitorWallpaper(app, m);
        }
        g_object_unref(m);
    }
}

static void onActivate(GtkApplication* app, gpointer) {
    GdkDisplay* display = gdk_display_get_default();
    if (display) {
        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css, "window { background: #0a0c14; }");
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_USER);
        g_object_unref(css);

        if (GListModel* mons = gdk_display_get_monitors(display)) {
            g_signal_connect(mons, "items-changed", G_CALLBACK(+[](GListModel*, guint, guint, guint, gpointer data) {
                syncMonitors(static_cast<GtkApplication*>(data));
            }), app);
        }
    }
    syncMonitors(app);
}

int main(int argc, char** argv) {
    if (argc < 2)
        return 1;
    g_imagePath = argv[1];
    GtkApplication* app = gtk_application_new("com.snowleopard.wallpaper", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), nullptr);
    int status = g_application_run(G_APPLICATION(app), 1, argv);
    g_object_unref(app);
    return status;
}
