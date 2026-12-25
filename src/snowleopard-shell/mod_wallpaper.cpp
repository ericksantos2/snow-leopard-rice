// Snow Leopard Modernized — Multi-Engine Wallpaper Module
// Engines:
//   - "retina" : ffmpeg Lanczos + Unsharp (máxima nitidez para imagens estáticas)
//   - "gif"    : GIF/APNG animado sem filtros (via mpvpaper, fallback GTK sem filtro)
//   - "video"  : Vídeo mp4/mkv/mov/webm sem filtros (via mpvpaper com hwdec=auto)
// Supports smooth GPU crossfade and ordered slideshow (min interval 30s).

#include "shell.hpp"

#include <gtk4-layer-shell.h>
#include <unordered_map>

namespace {

using namespace sl;

struct MonitorWp {
    GtkWidget* win       = nullptr;
    GtkWidget* overlay   = nullptr;
    GtkWidget* picBack   = nullptr;
    GtkWidget* picFront  = nullptr;
    guint      fadeTick  = 0;
    gint64     fadeStart = 0;
    gint64     fadeLast  = 0;
    std::string curPath;
    std::string nextPath;
};

static GtkApplication* g_app = nullptr;
static std::string g_imagePath;
static std::string g_engine = "retina";
static bool g_slideEnabled = false;
static int g_slideInterval = 60;
static std::vector<std::string> g_slideList;
static size_t g_slideIndex = 0;
static guint g_slideTimerId = 0;
static int g_animFpsLimit = 0;
static pid_t g_mpvPid = -1;
static std::string g_mpvPath;
static std::unordered_map<GdkMonitor*, MonitorWp*> g_monitors;

static std::string toLowerExt(const std::string& path) {
    auto p = fs::path(path).extension().string();
    for (char& c : p) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return p;
}

static bool isVideoExt(const std::string& path) {
    std::string e = toLowerExt(path);
    return e == ".mp4" || e == ".mkv" || e == ".mov" || e == ".webm" || e == ".m4v";
}

static bool isGifExt(const std::string& path) {
    std::string e = toLowerExt(path);
    return e == ".gif" || e == ".apng";
}

static bool hasCommand(const char* name) {
    std::string cmd = std::string("command -v ") + name + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

static void stopMpvpaper() {
    if (g_mpvPid > 0) {
        kill(g_mpvPid, SIGTERM);
        int status = 0;
        waitpid(g_mpvPid, &status, 0);
        g_mpvPid = -1;
        g_mpvPath.clear();
    }
    // Safety cleanup in case of stale child from previous reload
    int rc = std::system("pkill -x mpvpaper >/dev/null 2>&1");
    (void)rc;
}

static bool startMpvpaper(const std::string& path, bool isGif) {
    if (path.empty() || !fs::exists(path)) return false;
    if (!hasCommand("mpvpaper")) return false;
    if (g_mpvPid > 0 && g_mpvPath == path) return true;

    stopMpvpaper();

    std::string mpvOpts = isGif
        ? "no-audio loop-file=inf panscan=1.0 hwdec=no"
        : "no-audio loop-file=inf panscan=1.0 hwdec=auto";

    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        execlp("mpvpaper", "mpvpaper", "-o", mpvOpts.c_str(), "*", path.c_str(), nullptr);
        _exit(127);
    }
    if (pid > 0) {
        g_mpvPid = pid;
        g_mpvPath = path;
        return true;
    }
    return false;
}

static std::string effectiveEngineFor(const std::string& path) {
    if (isVideoExt(path)) return "video";
    if (isGifExt(path)) return "gif";
    if (g_engine == "video") return "video";
    if (g_engine == "gif") return "gif";
    return "retina";
}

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

static std::string resolveDisplayPath(const std::string& src, int monW, int monH) {
    if (effectiveEngineFor(src) == "retina") {
        return prepareSharpWallpaper(src, monW, monH);
    }
    return src;
}

static void cancelFade(MonitorWp* mw) {
    if (!mw) return;
    if (mw->fadeTick && mw->picFront) {
        gtk_widget_remove_tick_callback(mw->picFront, mw->fadeTick);
    }
    mw->fadeTick = 0;
    mw->fadeLast = 0;
}

static gboolean onFadeTick(GtkWidget*, GdkFrameClock*, gpointer d) {
    auto* mw = static_cast<MonitorWp*>(d);
    if (!mw || !mw->picFront || !mw->picBack) {
        if (mw) mw->fadeTick = 0;
        return G_SOURCE_REMOVE;
    }
    constexpr double DUR_US = 2000000.0; // 2s suave crossfade
    gint64 now = g_get_monotonic_time();
    double u = std::clamp(double(now - mw->fadeStart) / DUR_US, 0.0, 1.0);
    if (u < 1.0 && g_animFpsLimit > 0 && mw->fadeLast > 0) {
        gint64 minStepUs = 1000000LL / std::max(15, g_animFpsLimit);
        if ((now - mw->fadeLast) < (minStepUs - 1200)) {
            return G_SOURCE_CONTINUE;
        }
    }
    mw->fadeLast = now;
    double ease = u * u * (3.0 - 2.0 * u); // smoothstep suave nos 2 extremos
    gtk_widget_set_opacity(mw->picFront, ease);

    if (u >= 1.0) {
        mw->fadeTick = 0;
        mw->curPath = mw->nextPath;
        gtk_picture_set_filename(GTK_PICTURE(mw->picBack), mw->curPath.c_str());
        gtk_widget_set_opacity(mw->picFront, 0.0);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void setMonitorImage(MonitorWp* mw, GdkMonitor* mon, const std::string& src, bool fade) {
    if (!mw || !mw->picBack || !mw->picFront) return;
    int monW = 1920, monH = 1080;
    getMonitorPixels(mon, monW, monH);
    std::string displayPath = resolveDisplayPath(src, monW, monH);

    cancelFade(mw);
    if (!fade || mw->curPath.empty() || mw->curPath == displayPath) {
        mw->curPath = displayPath;
        gtk_picture_set_filename(GTK_PICTURE(mw->picBack), displayPath.c_str());
        gtk_widget_set_opacity(mw->picFront, 0.0);
        return;
    }

    mw->nextPath = displayPath;
    gtk_picture_set_filename(GTK_PICTURE(mw->picFront), displayPath.c_str());
    gtk_widget_set_opacity(mw->picFront, 0.0);
    mw->fadeStart = g_get_monotonic_time();
    mw->fadeLast = 0;
    mw->fadeTick = gtk_widget_add_tick_callback(mw->picFront, onFadeTick, mw, nullptr);
}

static MonitorWp* createMonitorWallpaper(GtkApplication* app, GdkMonitor* mon) {
    auto* mw = new MonitorWp();
    GtkWidget* win = gtk_application_window_new(app);
    mw->win = win;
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

    mw->overlay = gtk_overlay_new();
    gtk_widget_set_hexpand(mw->overlay, TRUE);
    gtk_widget_set_vexpand(mw->overlay, TRUE);

    mw->picBack = gtk_picture_new();
    gtk_picture_set_content_fit(GTK_PICTURE(mw->picBack), GTK_CONTENT_FIT_COVER);
    gtk_widget_set_hexpand(mw->picBack, TRUE);
    gtk_widget_set_vexpand(mw->picBack, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(mw->overlay), mw->picBack);

    mw->picFront = gtk_picture_new();
    gtk_picture_set_content_fit(GTK_PICTURE(mw->picFront), GTK_CONTENT_FIT_COVER);
    gtk_widget_set_hexpand(mw->picFront, TRUE);
    gtk_widget_set_vexpand(mw->picFront, TRUE);
    gtk_widget_set_opacity(mw->picFront, 0.0);
    gtk_widget_set_can_target(mw->picFront, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(mw->overlay), mw->picFront);

    gtk_window_set_child(GTK_WINDOW(win), mw->overlay);
    setMonitorImage(mw, mon, g_imagePath, false);

    gtk_window_present(GTK_WINDOW(win));
    return mw;
}

static void destroyMonitorWp(MonitorWp* mw) {
    if (!mw) return;
    cancelFade(mw);
    if (mw->win) gtk_window_destroy(GTK_WINDOW(mw->win));
    delete mw;
}

static void setWindowsVisible(bool visible) {
    for (auto& [_, mw] : g_monitors) {
        if (mw && mw->win) gtk_widget_set_visible(mw->win, visible ? TRUE : FALSE);
    }
}

static void applyActiveWallpaper(const std::string& path, bool fade) {
    if (path.empty() || !fs::exists(path)) return;
    g_imagePath = path;

    std::string eng = effectiveEngineFor(path);
    if (eng == "video" || (eng == "gif" && isGifExt(path))) {
        if (startMpvpaper(path, eng == "gif")) {
            setWindowsVisible(false);
            sl_dock_transition_wallpaper("", false);
            return;
        }
    }

    stopMpvpaper();
    setWindowsVisible(true);
    // 1) Prepara os arquivos Retina (ffmpeg síncrono) para TODOS os monitores primeiro
    //    sem deixar o fade da Dock avançar antes da hora.
    for (auto& [mon, mw] : g_monitors) {
        setMonitorImage(mw, mon, path, fade);
    }
    // 2) Agora dispara o crossfade de 2s da Dock e realinha o startUs dos monitores no mesmo frame 0!
    sl_dock_transition_wallpaper(path.c_str(), fade);
    if (fade) {
        gint64 syncStart = g_get_monotonic_time();
        for (auto& [_, mw] : g_monitors) {
            if (mw && mw->fadeTick) {
                mw->fadeStart = syncStart;
                mw->fadeLast = 0;
            }
        }
    }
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

    for (auto it = g_monitors.begin(); it != g_monitors.end();) {
        if (std::find(active.begin(), active.end(), it->first) == active.end()) {
            destroyMonitorWp(it->second);
            it = g_monitors.erase(it);
        } else {
            ++it;
        }
    }

    for (GdkMonitor* m : active) {
        if (!g_monitors.count(m)) {
            g_monitors[m] = createMonitorWallpaper(g_app, m);
        }
        g_object_unref(m);
    }
}

static void stopSlideshowTimer() {
    if (g_slideTimerId) {
        g_source_remove(g_slideTimerId);
        g_slideTimerId = 0;
    }
}

static void loadWallpaperSettings() {
    json cfg = loadSettingsJson();
    std::string eng = cfg.value("wallpaper_engine", "retina");
    if (eng != "retina" && eng != "gif" && eng != "video") eng = "retina";
    g_engine = eng;
    g_animFpsLimit = cfg.value("anim_fps_limit", 0);
    g_slideEnabled = cfg.value("wallpaper_slideshow_enabled", false);
    g_slideInterval = std::max(30, cfg.value("wallpaper_slideshow_interval", 60));
    g_slideList.clear();
    if (cfg.contains("wallpaper_slideshow_list") && cfg["wallpaper_slideshow_list"].is_array()) {
        for (const auto& item : cfg["wallpaper_slideshow_list"]) {
            if (item.is_string()) {
                std::string p = item.get<std::string>();
                if (!p.empty() && fs::exists(p)) g_slideList.push_back(p);
            }
        }
    }
}

static void startSlideshowTimerIfNeeded() {
    stopSlideshowTimer();
    if (!g_slideEnabled || g_slideList.size() < 2) return;
    g_slideTimerId = g_timeout_add_seconds(static_cast<guint>(std::max(30, g_slideInterval)), +[](gpointer) -> gboolean {
        if (!g_slideEnabled || g_slideList.size() < 2) {
            g_slideTimerId = 0;
            return G_SOURCE_REMOVE;
        }
        g_slideIndex = (g_slideIndex + 1) % g_slideList.size();
        const std::string& nextWp = g_slideList[g_slideIndex];
        applyActiveWallpaper(nextWp, true);
        return G_SOURCE_CONTINUE;
    }, nullptr);
}

static std::string resolveInitialWallpaper(const char* initial_path) {
    if (initial_path && *initial_path && fs::exists(initial_path))
        return std::string(initial_path);
    if (g_slideEnabled && !g_slideList.empty())
        return g_slideList[0];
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
    loadWallpaperSettings();
    g_imagePath = resolveInitialWallpaper(initial_path);
    g_slideIndex = 0;
    for (size_t i = 0; i < g_slideList.size(); ++i) {
        if (g_slideList[i] == g_imagePath) { g_slideIndex = i; break; }
    }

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
    applyActiveWallpaper(g_imagePath, false);
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_set(const char* image_path) {
    if (!image_path || !*image_path) return;
    std::string next = image_path;
    if (!fs::exists(next)) return;
    loadWallpaperSettings();
    for (size_t i = 0; i < g_slideList.size(); ++i) {
        if (g_slideList[i] == next) { g_slideIndex = i; break; }
    }
    applyActiveWallpaper(next, true);
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_next() {
    if (!g_slideEnabled || g_slideList.size() < 2) {
        loadWallpaperSettings();
    }
    if (!g_slideEnabled || g_slideList.size() < 2) return;
    g_slideIndex = (g_slideIndex + 1) % g_slideList.size();
    const std::string& nextWp = g_slideList[g_slideIndex];
    applyActiveWallpaper(nextWp, true);
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_reload() {
    std::string prev = g_imagePath;
    loadWallpaperSettings();
    std::string target = prev;
    if (g_slideEnabled && !g_slideList.empty()) {
        if (std::find(g_slideList.begin(), g_slideList.end(), target) == g_slideList.end()) {
            target = g_slideList[0];
            g_slideIndex = 0;
        }
    } else {
        json cfg = loadSettingsJson();
        std::string wp = cfg.value("wallpaper", "");
        if (!wp.empty() && fs::exists(wp)) target = wp;
    }
    applyActiveWallpaper(target, target != prev);
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_shutdown() {
    stopSlideshowTimer();
    stopMpvpaper();
    for (auto& [_, mw] : g_monitors) destroyMonitorWp(mw);
    g_monitors.clear();
}
