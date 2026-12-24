// Snow Leopard Modernized — Retina-Sharp Multi-Monitor Wallpaper Module
// Preserves 100% of ffmpeg Lanczos + Unsharp Retina quality while sharing the single GTK4 GPU context!

#include "shell.hpp"

#include <gtk4-layer-shell.h>
#include <unordered_map>

namespace {

using namespace sl;

static GtkApplication* g_app = nullptr;
static std::string g_imagePath;
static std::unordered_map<GdkMonitor*, GtkWidget*> g_monWindows;
static std::unordered_map<GdkMonitor*, GtkWidget*> g_monPictures;

static std::string prepareSharpWallpaper(const std::string& src, int targetW, int targetH) {
    struct stat st{};
    if (src.empty() || stat(src.c_str(), &st) != 0) return src;

    fs::path cacheDir = fs::path(homeDir()) / ".cache" / "snowleopard-wp-8k";
    std::error_code ec;
    fs::create_directories(cacheDir, ec);

    std::ostringstream key;
    key << src << "|" << st.st_mtime << "|" << st.st_size << "|" << targetW << "x" << targetH << "|v2";
    size_t h = std::hash<std::string>{}(key.str());
    std::ostringstream hex;
    hex << std::hex << std::setw(16) << std::setfill('0') << h << std::dec
        << "_" << targetW << "x" << targetH << ".png";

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

static void getMonitorPixels(GdkMonitor* mon, int& monW, int& monH) {
    monW = 1920;
    monH = 1080;
    if (!mon) return;
    GdkRectangle geom{};
    gdk_monitor_get_geometry(mon, &geom);
    int sf = std::max(1, gdk_monitor_get_scale_factor(mon));
    if (geom.width > 0 && geom.height > 0) {
        monW = geom.width * sf;
        monH = geom.height * sf;
    }
}

static GtkWidget* createMonitorWallpaper(GtkApplication* app, GdkMonitor* mon) {
    int monW = 1920, monH = 1080;
    getMonitorPixels(mon, monW, monH);
    std::string displayPath = prepareSharpWallpaper(g_imagePath, monW, monH);

    GtkWidget* win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_widget_add_css_class(win, "wp-win");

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
    g_monPictures[mon] = pic;

    gtk_window_present(GTK_WINDOW(win));
    return win;
}

static void syncMonitors() {
    if (!g_app) return;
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
            g_monPictures.erase(it->first);
            it = g_monWindows.erase(it);
        } else {
            ++it;
        }
    }

    for (GdkMonitor* m : active) {
        if (!g_monWindows.count(m)) {
            g_monWindows[m] = createMonitorWallpaper(g_app, m);
        }
        g_object_unref(m);
    }
}

static std::string resolveInitialWallpaper(const char* initial_path) {
    if (initial_path && *initial_path && fs::exists(initial_path))
        return std::string(initial_path);
    json cfg = loadSettingsJson();
    std::string wp = cfg.value("wallpaper", "");
    if (!wp.empty() && fs::exists(wp)) return wp;
    std::string fallback = homeDir() + "/.local/share/snowleopard-sddm/wallpaper.jpg";
    if (fs::exists(fallback)) return fallback;
    return wp;
}

} // namespace

extern "C" void sl_wallpaper_init(GtkApplication* app, const char* initial_path) {
    g_app = app;
    g_imagePath = resolveInitialWallpaper(initial_path);

    GdkDisplay* display = gdk_display_get_default();
    if (display) {
        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css, "window.wp-win { background: #0a0c14; }");
        gtk_style_context_add_provider_for_display(
            display, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_USER);
        g_object_unref(css);

        if (GListModel* mons = gdk_display_get_monitors(display)) {
            g_signal_connect(mons, "items-changed", G_CALLBACK(+[](GListModel*, guint, guint, guint, gpointer) {
                syncMonitors();
            }), nullptr);
        }
    }
    syncMonitors();
}

extern "C" void sl_wallpaper_set(const char* image_path) {
    if (!image_path || !*image_path) return;
    std::string next = image_path;
    if (!fs::exists(next)) return;
    g_imagePath = next;

    for (auto& [mon, pic] : g_monPictures) {
        int monW = 1920, monH = 1080;
        getMonitorPixels(mon, monW, monH);
        std::string displayPath = prepareSharpWallpaper(g_imagePath, monW, monH);
        gtk_picture_set_filename(GTK_PICTURE(pic), displayPath.c_str());
    }
    syncMonitors();
}
