// Snow Leopard Modernized — Multi-Engine Wallpaper Module
// Engines:
//   - "retina" : ffmpeg Lanczos + Unsharp (máxima nitidez para imagens estáticas)
//   - "gif"    : GIF/APNG animado sem filtros (via mpvpaper, fallback GTK sem filtro)
//   - "video"  : Vídeo mp4/mkv/mov/webm sem filtros (via mpvpaper com hwdec=auto)
// Supports smooth GPU crossfade and ordered slideshow (min interval 30s).

#include "shell.hpp"

#include <atomic>
#include <deque>
#include <dirent.h>
#include <gtk4-layer-shell.h>
#include <random>
#include <thread>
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
static bool g_slideRandom = false;
static std::string g_slideMode = "off"; // "off" | "images" | "folder"
static std::string g_slideFolder;
static int g_slideInterval = 60;
static std::vector<std::string> g_slideList;
static size_t g_slideIndex = 0;
static guint g_slideTimerId = 0;
static std::atomic<uint64_t> g_folderPickGen{0};
static std::atomic<bool> g_folderPickBusy{false};
static std::atomic<uint64_t> g_loginSyncGen{0};
static guint g_folderRetryTimerId = 0;
static int g_folderRetryCount = 0;
static std::deque<std::string> g_folderRecent;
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

static void copyFileInPlace(const std::string& src, const std::string& dst) {
    std::ifstream in(src, std::ios::binary);
    if (!in) return;
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << in.rdbuf();
}

static void syncLoginWallpaperAsync(const std::string& path) {
    if (path.empty() || isVideoExt(path) || isGifExt(path)) return;
    uint64_t gen = g_loginSyncGen.fetch_add(1) + 1;
    std::string home = homeDir();
    uid_t uid = getuid();

    std::thread([gen, path, home, uid]() {
        if (gen != g_loginSyncGen.load()) return;
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) return;

        std::string ext = toLowerExt(path);
        std::string jpgSrc = path;
        std::string tmpJpg;
        if (ext != ".jpg" && ext != ".jpeg") {
            tmpJpg = "/tmp/snowleopard-sddm-wp-" + std::to_string(uid) + ".jpg";
            std::string cmd = "ffmpeg -y -loglevel error -i " + shellQuote(path) +
                              " -frames:v 1 -q:v 2 " + shellQuote(tmpJpg) + " 2>/dev/null";
            if (std::system(cmd.c_str()) == 0 && fs::is_regular_file(tmpJpg, ec) && fs::file_size(tmpJpg, ec) > 1024) {
                jpgSrc = tmpJpg;
            }
        }

        if (gen != g_loginSyncGen.load()) {
            if (!tmpJpg.empty()) unlink(tmpJpg.c_str());
            return;
        }

        // Atualiza SDDM (staging local + tema instalado se gravável)
        const std::string sddmDirs[2] = {
            home + "/.local/share/snowleopard-sddm",
            "/usr/share/sddm/themes/snowleopard"
        };
        for (const auto& dir : sddmDirs) {
            if (!fs::is_directory(dir, ec)) continue;
            std::string dst = dir + "/wallpaper.jpg";
            bool writable = (access(dst.c_str(), W_OK) == 0) ||
                            (!fs::exists(dst, ec) && access(dir.c_str(), W_OK) == 0);
            if (writable) {
                copyFileInPlace(jpgSrc, dst);
            }
        }

        // Atualiza path do background em ~/.config/hypr/hyprlock.conf (se existir)
        std::string hyprlockPath = home + "/.config/hypr/hyprlock.conf";
        if (fs::is_regular_file(hyprlockPath, ec)) {
            std::ifstream in(hyprlockPath);
            if (in) {
                std::string hyprWp = (ext == ".avif" && !tmpJpg.empty())
                    ? (home + "/.local/share/snowleopard-sddm/wallpaper.jpg")
                    : path;
                std::ostringstream outBuf;
                std::string line;
                bool inBg = false;
                bool replaced = false;
                while (std::getline(in, line)) {
                    std::string trimmed = line;
                    size_t first = trimmed.find_first_not_of(" \t");
                    if (first != std::string::npos) trimmed = trimmed.substr(first);
                    if (trimmed.rfind("background", 0) == 0 && trimmed.find('{') != std::string::npos) {
                        inBg = true;
                    } else if (inBg && trimmed.rfind("}", 0) == 0) {
                        inBg = false;
                    } else if (inBg && !replaced && trimmed.rfind("path", 0) == 0 && trimmed.find('=') != std::string::npos) {
                        line = "    path = " + hyprWp;
                        replaced = true;
                    }
                    outBuf << line << "\n";
                }
                in.close();
                if (replaced && gen == g_loginSyncGen.load()) {
                    std::ofstream out(hyprlockPath, std::ios::trunc);
                    if (out) out << outBuf.str();
                }
            }
        }

        if (!tmpJpg.empty()) unlink(tmpJpg.c_str());
    }).detach();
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
    syncLoginWallpaperAsync(path);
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

static bool isSupportedSlideMediaExt(const char* name, const std::string& engine) {
    if (!name || name[0] == '.') return false;
    const char* dot = std::strrchr(name, '.');
    if (!dot || !dot[1]) return false;
    char ext[16];
    size_t i = 0;
    for (const char* p = dot; *p && i + 1 < sizeof(ext); ++p, ++i) {
        ext[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
    }
    ext[i] = '\0';

    if (std::strcmp(ext, ".jpg") == 0 || std::strcmp(ext, ".jpeg") == 0 ||
        std::strcmp(ext, ".png") == 0 || std::strcmp(ext, ".webp") == 0 ||
        std::strcmp(ext, ".bmp") == 0 || std::strcmp(ext, ".avif") == 0) {
        return true;
    }
    if (engine == "gif" && (std::strcmp(ext, ".gif") == 0 || std::strcmp(ext, ".apng") == 0)) {
        return true;
    }
    if (engine == "video" &&
        (std::strcmp(ext, ".mp4") == 0 || std::strcmp(ext, ".mkv") == 0 ||
         std::strcmp(ext, ".mov") == 0 || std::strcmp(ext, ".webm") == 0 ||
         std::strcmp(ext, ".m4v") == 0)) {
        return true;
    }
    return false;
}

// Reservoir sampling O(1) de memória usando opendir/readdir (sem stat por arquivo).
// Suporta pastas com centenas de milhares de imagens sem travar a interface.
static std::string pickRandomFromFolder(const std::string& rootDir,
                                        const std::string& engine,
                                        const std::vector<std::string>& avoid) {
    if (rootDir.empty()) return "";
    std::mt19937_64 rng(std::random_device{}() ^ static_cast<uint64_t>(g_get_monotonic_time()));

    std::string chosen;
    std::string fallbackChosen;
    uint64_t count = 0;
    uint64_t fallbackCount = 0;

    std::vector<std::string> stack;
    stack.push_back(rootDir);

    while (!stack.empty()) {
        std::string dirPath = std::move(stack.back());
        stack.pop_back();

        DIR* dir = opendir(dirPath.c_str());
        if (!dir) continue;

        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            const char* nm = ent->d_name;
            if (!nm || nm[0] == '.') continue;

            unsigned char dt = ent->d_type;
            if (dt == DT_DIR) {
                // Evita profundidade infinita em árvores gigantes (limite razoável de 64k subpastas na pilha)
                if (stack.size() < 65536) {
                    stack.push_back(dirPath + "/" + nm);
                }
                continue;
            }
            if (dt != DT_REG && dt != DT_LNK && dt != DT_UNKNOWN) continue;
            if (!isSupportedSlideMediaExt(nm, engine)) continue;

            std::string full = dirPath + "/" + nm;
            bool isRecent = (std::find(avoid.begin(), avoid.end(), full) != avoid.end());
            if (!isRecent) {
                ++count;
                std::uniform_int_distribution<uint64_t> dist(0, count - 1);
                if (dist(rng) == 0) chosen = std::move(full);
            } else if (count == 0) {
                ++fallbackCount;
                std::uniform_int_distribution<uint64_t> dist(0, fallbackCount - 1);
                if (dist(rng) == 0) fallbackChosen = std::move(full);
            }
        }
        closedir(dir);
    }

    return !chosen.empty() ? chosen : fallbackChosen;
}

static std::string slideStatePath() {
    return homeDir() + "/.cache/snowleopard-slide-state.txt";
}

static void saveSlideState(const std::string& path) {
    if (!g_slideEnabled || path.empty()) return;
    fs::path p(slideStatePath());
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (out) out << path << "\n";
}

static std::string loadSlideState() {
    std::ifstream in(slideStatePath());
    if (!in) return "";
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    return line;
}

static bool pathIsInsideFolder(const std::string& path, const std::string& folder) {
    if (path.empty() || folder.empty()) return false;
    std::string prefix = folder;
    while (prefix.size() > 1 && prefix.back() == '/') prefix.pop_back();
    if (path.size() <= prefix.size()) return false;
    return path.compare(0, prefix.size(), prefix) == 0 && path[prefix.size()] == '/';
}

static size_t pickRandomIndex(size_t count, size_t excludeIdx) {
    if (count <= 1) return 0;
    std::mt19937_64 rng(std::random_device{}() ^ static_cast<uint64_t>(g_get_monotonic_time()));
    std::uniform_int_distribution<size_t> dist(0, count - 2);
    size_t r = dist(rng);
    return (r >= excludeIdx) ? (r + 1) : r;
}

// Próximo arquivo em ordem lexicográfica O(1) de memória usando opendir/readdir.
// Encontra o menor caminho estritamente maior que afterPath (ou o menor de todos no wrap-around).
static std::string pickNextSequentialFromFolder(const std::string& rootDir,
                                                const std::string& engine,
                                                const std::string& afterPath) {
    if (rootDir.empty()) return "";
    std::string minPath;
    std::string nextPath;

    std::vector<std::string> stack;
    stack.push_back(rootDir);

    while (!stack.empty()) {
        std::string dirPath = std::move(stack.back());
        stack.pop_back();

        DIR* dir = opendir(dirPath.c_str());
        if (!dir) continue;

        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            const char* nm = ent->d_name;
            if (!nm || nm[0] == '.') continue;

            unsigned char dt = ent->d_type;
            if (dt == DT_DIR) {
                if (stack.size() < 65536) stack.push_back(dirPath + "/" + nm);
                continue;
            }
            if (dt != DT_REG && dt != DT_LNK && dt != DT_UNKNOWN) continue;
            if (!isSupportedSlideMediaExt(nm, engine)) continue;

            std::string full = dirPath + "/" + nm;
            if (minPath.empty() || full < minPath) minPath = full;
            if (!afterPath.empty() && full > afterPath) {
                if (nextPath.empty() || full < nextPath) nextPath = std::move(full);
            }
        }
        closedir(dir);
    }

    return !nextPath.empty() ? nextPath : minPath;
}

static void triggerAsyncFolderPick(bool fade) {
    if (!g_slideEnabled || g_slideMode != "folder" || g_slideFolder.empty()) return;
    if (g_folderPickBusy.exchange(true)) return;

    uint64_t gen = g_folderPickGen.load();
    std::string folder = g_slideFolder;
    std::string engine = g_engine;
    bool isRandom = g_slideRandom;
    std::string afterPath = pathIsInsideFolder(g_imagePath, folder) ? g_imagePath : "";
    std::vector<std::string> avoid(g_folderRecent.begin(), g_folderRecent.end());
    if (!g_imagePath.empty()) avoid.push_back(g_imagePath);

    std::thread([gen, folder, engine, isRandom, afterPath, avoid, fade]() {
        std::string picked = isRandom
            ? pickRandomFromFolder(folder, engine, avoid)
            : pickNextSequentialFromFolder(folder, engine, afterPath);
        struct PickResult {
            uint64_t gen;
            std::string path;
            bool fade;
            bool isRandom;
        };
        auto* res = new PickResult{gen, std::move(picked), fade, isRandom};
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* r = static_cast<PickResult*>(d);
            g_folderPickBusy.store(false);
            if (r->gen == g_folderPickGen.load() && g_slideEnabled && g_slideMode == "folder" && !r->path.empty()) {
                if (fs::exists(r->path)) {
                    if (r->isRandom) {
                        g_folderRecent.push_back(r->path);
                        while (g_folderRecent.size() > 16) g_folderRecent.pop_front();
                    }
                    saveSlideState(r->path);
                    applyActiveWallpaper(r->path, r->fade);
                }
            }
            delete r;
            return G_SOURCE_REMOVE;
        }, res);
    }).detach();
}

static void advanceImagesSlide() {
    if (!g_slideEnabled || g_slideMode != "images" || g_slideList.size() < 2) return;
    if (g_slideRandom) {
        g_slideIndex = pickRandomIndex(g_slideList.size(), g_slideIndex);
    } else {
        g_slideIndex = (g_slideIndex + 1) % g_slideList.size();
    }
    const std::string& nextWp = g_slideList[g_slideIndex];
    saveSlideState(nextWp);
    applyActiveWallpaper(nextWp, true);
}

static void loadWallpaperSettings() {
    json cfg = loadSettingsJson();
    std::string eng = cfg.value("wallpaper_engine", "retina");
    if (eng != "retina" && eng != "gif" && eng != "video") eng = "retina";
    g_engine = eng;
    g_animFpsLimit = cfg.value("anim_fps_limit", 0);

    bool legacyEnabled = cfg.value("wallpaper_slideshow_enabled", false);
    std::string mode = cfg.value("wallpaper_slideshow_mode", "");
    if (mode != "off" && mode != "images" && mode != "folder") {
        mode = legacyEnabled ? "images" : "off";
    }
    std::string prevFolder = g_slideFolder;
    g_slideMode = mode;
    g_slideRandom = cfg.value("wallpaper_slideshow_random", false);
    // Slideshow só atua quando o motor está em "retina"
    g_slideEnabled = (g_engine == "retina") && (g_slideMode != "off");
    g_slideFolder = cfg.value("wallpaper_slideshow_folder", "");
    if (g_slideFolder != prevFolder) {
        g_folderRecent.clear();
        g_folderPickGen.fetch_add(1);
    }

    g_slideInterval = std::max(30, cfg.value("wallpaper_slideshow_interval", 60));
    g_slideList.clear();
    if (g_slideEnabled && g_slideMode == "images" && cfg.contains("wallpaper_slideshow_list") && cfg["wallpaper_slideshow_list"].is_array()) {
        for (const auto& item : cfg["wallpaper_slideshow_list"]) {
            if (item.is_string()) {
                std::string p = item.get<std::string>();
                if (!p.empty() && fs::exists(p)) g_slideList.push_back(p);
            }
        }
    }
}

static void stopFolderRetryTimer() {
    if (g_folderRetryTimerId) {
        g_source_remove(g_folderRetryTimerId);
        g_folderRetryTimerId = 0;
    }
    g_folderRetryCount = 0;
}

static void scheduleFolderBootRetry() {
    stopFolderRetryTimer();
    if (!g_slideEnabled || g_slideMode != "folder" || g_slideFolder.empty()) return;
    g_folderRetryTimerId = g_timeout_add_seconds(1, +[](gpointer) -> gboolean {
        if (!g_slideEnabled || g_slideMode != "folder" || g_slideFolder.empty()) {
            g_folderRetryTimerId = 0;
            return G_SOURCE_REMOVE;
        }
        std::error_code ec;
        if (fs::is_directory(g_slideFolder, ec)) {
            g_folderRetryTimerId = 0;
            std::string saved = loadSlideState();
            if (pathIsInsideFolder(saved, g_slideFolder) && fs::exists(saved, ec)) {
                applyActiveWallpaper(saved, false);
            } else {
                triggerAsyncFolderPick(false);
            }
            return G_SOURCE_REMOVE;
        }
        if (++g_folderRetryCount >= 20) {
            g_folderRetryTimerId = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, nullptr);
}

static void startSlideshowTimerIfNeeded() {
    stopSlideshowTimer();
    if (!g_slideEnabled) return;
    if (g_slideMode == "images") {
        if (g_slideList.size() < 2) return;
        g_slideTimerId = g_timeout_add_seconds(static_cast<guint>(std::max(30, g_slideInterval)), +[](gpointer) -> gboolean {
            if (!g_slideEnabled || g_slideMode != "images" || g_slideList.size() < 2) {
                g_slideTimerId = 0;
                return G_SOURCE_REMOVE;
            }
            advanceImagesSlide();
            return G_SOURCE_CONTINUE;
        }, nullptr);
    } else if (g_slideMode == "folder") {
        if (g_slideFolder.empty()) return;
        g_slideTimerId = g_timeout_add_seconds(static_cast<guint>(std::max(30, g_slideInterval)), +[](gpointer) -> gboolean {
            if (!g_slideEnabled || g_slideMode != "folder" || g_slideFolder.empty()) {
                g_slideTimerId = 0;
                return G_SOURCE_REMOVE;
            }
            std::error_code ec;
            if (fs::is_directory(g_slideFolder, ec)) {
                triggerAsyncFolderPick(true);
            }
            return G_SOURCE_CONTINUE;
        }, nullptr);
    }
}

static std::string resolveInitialWallpaper(const char* initial_path) {
    if (initial_path && *initial_path && fs::exists(initial_path))
        return std::string(initial_path);

    if (g_slideEnabled && g_slideMode == "images" && !g_slideList.empty()) {
        std::string saved = loadSlideState();
        if (!saved.empty()) {
            for (size_t i = 0; i < g_slideList.size(); ++i) {
                if (g_slideList[i] == saved) {
                    g_slideIndex = i;
                    return saved;
                }
            }
        }
        if (g_slideRandom) {
            g_slideIndex = pickRandomIndex(g_slideList.size(), g_slideList.size());
            return g_slideList[g_slideIndex];
        }
        g_slideIndex = 0;
        return g_slideList[0];
    }

    if (g_slideEnabled && g_slideMode == "folder" && !g_slideFolder.empty()) {
        std::string saved = loadSlideState();
        if (pathIsInsideFolder(saved, g_slideFolder) && fs::exists(saved)) {
            return saved;
        }
    }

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
        gtk_css_provider_load_from_string(css, "window.wp-win { background: #0d0d0d; }");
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
    if (g_slideEnabled && g_slideMode == "folder" && !g_slideFolder.empty()) {
        std::error_code ec;
        bool resumed = pathIsInsideFolder(g_imagePath, g_slideFolder) && fs::exists(g_imagePath, ec);
        if (!resumed) {
            if (fs::is_directory(g_slideFolder, ec)) {
                triggerAsyncFolderPick(false);
            } else {
                scheduleFolderBootRetry();
            }
        }
    }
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
    if (g_slideEnabled) saveSlideState(next);
    // Só aplica crossfade quando o modo slide está ativo; troca manual fora do slide é instantânea
    applyActiveWallpaper(next, g_slideEnabled);
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_next() {
    loadWallpaperSettings();
    if (!g_slideEnabled) return;
    if (g_slideMode == "folder") {
        if (!g_slideFolder.empty() && fs::is_directory(g_slideFolder)) {
            triggerAsyncFolderPick(true);
            startSlideshowTimerIfNeeded();
        }
        return;
    }
    if (g_slideMode != "images" || g_slideList.size() < 2) return;
    advanceImagesSlide();
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_reload() {
    std::string prev = g_imagePath;
    bool prevEnabled = g_slideEnabled;
    std::string prevMode = g_slideMode;
    std::string prevFolder = g_slideFolder;
    loadWallpaperSettings();
    stopFolderRetryTimer();

    if (g_slideEnabled && g_slideMode == "folder") {
        std::error_code ec;
        if (!g_slideFolder.empty() && fs::is_directory(g_slideFolder, ec)) {
            bool needPick = (!prevEnabled) || (prevMode != "folder") || (g_slideFolder != prevFolder) || !pathIsInsideFolder(prev, g_slideFolder);
            if (needPick) {
                std::string saved = loadSlideState();
                if (pathIsInsideFolder(saved, g_slideFolder) && fs::exists(saved, ec)) {
                    applyActiveWallpaper(saved, saved != prev);
                } else {
                    triggerAsyncFolderPick(!prev.empty());
                }
            }
        } else if (!g_slideFolder.empty()) {
            scheduleFolderBootRetry();
        }
        startSlideshowTimerIfNeeded();
        return;
    }

    std::string target = prev;
    if (g_slideEnabled && g_slideMode == "images" && !g_slideList.empty()) {
        if (std::find(g_slideList.begin(), g_slideList.end(), target) == g_slideList.end()) {
            std::string saved = loadSlideState();
            auto it = std::find(g_slideList.begin(), g_slideList.end(), saved);
            if (it != g_slideList.end()) {
                g_slideIndex = static_cast<size_t>(std::distance(g_slideList.begin(), it));
                target = *it;
            } else {
                target = g_slideList[0];
                g_slideIndex = 0;
            }
        }
    } else {
        json cfg = loadSettingsJson();
        std::string wp = cfg.value("wallpaper", "");
        if (!wp.empty() && fs::exists(wp)) target = wp;
    }
    applyActiveWallpaper(target, g_slideEnabled && (target != prev));
    startSlideshowTimerIfNeeded();
}

extern "C" void sl_wallpaper_shutdown() {
    g_folderPickGen.fetch_add(1);
    g_loginSyncGen.fetch_add(1);
    stopFolderRetryTimer();
    stopSlideshowTimer();
    stopMpvpaper();
    for (auto& [_, mw] : g_monitors) destroyMonitorWp(mw);
    g_monitors.clear();
}
