// Snow Leopard Modernized — Native C++17 macOS Mission Control for Wayfire
// Resident instant-open daemon (< 1ms toggle via snowleopard-mc.sock)
// - Accurate per-workspace filtering (shows ONLY windows belonging to the current workspace)
// - Working Drag-and-Drop onto Workspace cards using Wayfire's exact IPC vswitch/send-view ("view-id")
// - Fast single-shot grim capture cropped in-memory per window for instant live thumbnails
// - Smooth fade-in/out animation, localized UI (pt_BR / en_US), and Waybar tooltip suppression

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;

static const std::set<std::string> IGNORED_CLASSES = {
    "com.snowleopard.dock",
    "com.snowleopard.shell",
    "com.snowleopard.audiopopover",
    "com.snowleopard.archmenu",
    "com.snowleopard.appmenu",
    "com.snowleopard.calendarpopover",
    "com.snowleopard.screenshotbar",
    "com.snowleopard.downloadsfan",
    "com.snowleopard.launchpad",
    "com.snowleopard.desktop",
    "com.snowleopard.missioncontrol",
    "snowleopard-notification-center",
    "snowleopard-banner",
    "snowleopard-launchpad",
    "snowleopard-downloads-fan",
    "wofi",
};

static std::string homeDir() {
    const char* h = std::getenv("HOME");
    return h ? std::string(h) : "/tmp";
}

static std::string runtimeDir() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return (rt && *rt) ? std::string(rt) : ("/run/user/" + std::to_string(getuid()));
}

static std::string sockPath() { return runtimeDir() + "/snowleopard-mc.sock"; }

static std::string toLower(const std::string& s) {
    std::string o = s;
    for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static bool sendDgram(const std::string& path, const std::string& msg) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    ssize_t sent = sendto(fd, msg.data(), msg.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    close(fd);
    return sent == static_cast<ssize_t>(msg.size());
}

static void closeOtherOverlays() {
    std::string rt = runtimeDir();
    for (const char* sk : {"snowleopard-launchpad.sock", "snowleopard-downloads-fan.sock", "snowleopard-desktop.sock", "snowleopard-barmenu.sock"}) {
        sendDgram(rt + "/" + sk, "close");
    }
    for (const char* pf : {"snowleopard-arch-menu.pid", "snowleopard-app-menu.pid",
                           "snowleopard-volume-popover.pid", "snowleopard-calendar-popover.pid"}) {
        std::ifstream in(rt + "/" + pf);
        int pid = 0;
        if (in >> pid && pid > 1) kill(pid, SIGTERM);
    }
}

// ---------------------------------------------------------------------------
// Wayfire IPC
// ---------------------------------------------------------------------------

static std::string findWayfireSocket() {
    const char* env = std::getenv("WAYFIRE_SOCKET");
    if (env && *env && fs::exists(env)) return std::string(env);
    std::string rt = runtimeDir();
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(rt, ec)) {
        std::string fn = entry.path().filename().string();
        if (fn.rfind("wayfire-", 0) == 0 && fn.size() > 7 && fn.substr(fn.size() - 7) == ".socket") {
            return entry.path().string();
        }
    }
    return "";
}

static bool writeFull(int fd, const void* buf, size_t n) {
    const char* p = static_cast<const char*>(buf);
    size_t sent = 0;
    while (sent < n) {
        ssize_t w = write(fd, p + sent, n - sent);
        if (w <= 0) return false;
        sent += static_cast<size_t>(w);
    }
    return true;
}

static bool readFull(int fd, void* buf, size_t n) {
    char* p = static_cast<char*>(buf);
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r <= 0) return false;
        got += static_cast<size_t>(r);
    }
    return true;
}

static int connectUnixSocket(const std::string& sp) {
    if (sp.empty() || sp.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool wayfireSendMsg(int fd, const json& msg) {
    std::string body = msg.dump();
    uint32_t len = static_cast<uint32_t>(body.size());
    return writeFull(fd, &len, 4) && writeFull(fd, body.data(), body.size());
}

static bool wayfireRecvMsg(int fd, json& out) {
    uint32_t rlen = 0;
    if (!readFull(fd, &rlen, 4) || rlen == 0 || rlen >= 16 * 1024 * 1024) return false;
    std::string rbuf(rlen, '\0');
    if (!readFull(fd, rbuf.data(), rlen)) return false;
    try { out = json::parse(rbuf); return true; } catch (...) { return false; }
}

static json wayfireCall(const std::string& method, const json& data = json::object()) {
    std::string sp = findWayfireSocket();
    if (sp.empty() || sp.size() >= sizeof(sockaddr_un::sun_path)) return json();
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return json();
    timeval tv{1, 500000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return json();
    }
    std::string body = json{{"method", method}, {"data", data}}.dump();
    uint32_t len = static_cast<uint32_t>(body.size());
    json resp;
    if (writeFull(fd, &len, 4) && writeFull(fd, body.data(), body.size())) {
        uint32_t rlen = 0;
        if (readFull(fd, &rlen, 4) && rlen > 0 && rlen < 16 * 1024 * 1024) {
            std::string rbuf(rlen, '\0');
            if (readFull(fd, rbuf.data(), rlen)) {
                try { resp = json::parse(rbuf); } catch (...) {}
            }
        }
    }
    close(fd);
    return resp;
}

// ---------------------------------------------------------------------------
// Settings, Accent & Desktop Icon Resolution
// ---------------------------------------------------------------------------

struct McSettings {
    bool        darkMode  = false;
    std::string iconTheme = "WhiteSur";
    std::string accent    = "#2080eb";
    bool        isPt      = true;
};

static McSettings loadSettings() {
    McSettings s;
    std::ifstream in(homeDir() + "/.config/snowleopard/settings.json");
    if (!in) return s;
    try {
        json j;
        in >> j;
        s.darkMode  = j.value("dark_mode", false);
        s.iconTheme = j.value("icon_theme", std::string("WhiteSur"));
        s.accent    = j.value("accent_color", std::string("#2080eb"));
        std::string lang = j.value("language", std::string("auto"));
        if (lang == "en_US") s.isPt = false;
        else if (lang == "pt_BR") s.isPt = true;
        else {
            const char* el = std::getenv("LANG");
            s.isPt = el && toLower(el).rfind("pt", 0) == 0;
        }
    } catch (...) {}
    return s;
}

static std::string buildCss(const McSettings& st) {
    std::string h = trim(st.accent);
    if (!h.empty() && h[0] == '#') h = h.substr(1);
    int r = 32, g = 128, b = 235;
    if (h.size() == 6) {
        try {
            r = std::stoi(h.substr(0, 2), nullptr, 16);
            g = std::stoi(h.substr(2, 2), nullptr, 16);
            b = std::stoi(h.substr(4, 2), nullptr, 16);
        } catch (...) {}
    }
    auto mix = [](int c, int t, double f) { return std::clamp(int(std::round(c + (t - c) * f)), 0, 255); };
    char lightHex[16];
    std::snprintf(lightHex, sizeof(lightHex), "#%02x%02x%02x", mix(r, 255, 0.34), mix(g, 255, 0.34), mix(b, 255, 0.34));

    std::ostringstream os;
    os << R"CSS(
window.mc-win {
    background: rgba(12, 16, 26, 0.68);
    color: #ffffff;
    font-family: "Adwaita Sans", "Noto Sans", sans-serif;
}
.mc-root { padding: 34px 48px 40px 48px; }
.mc-spaces-bar {
    background: rgba(255, 255, 255, 0.10);
    border: 1px solid rgba(255, 255, 255, 0.18);
    border-radius: 18px;
    padding: 12px 18px;
    margin-bottom: 18px;
}
button.ws-card {
    background: rgba(255, 255, 255, 0.10);
    border: 2px solid rgba(255, 255, 255, 0.18);
    border-radius: 12px;
    padding: 10px 16px;
    min-width: 175px;
    min-height: 76px;
    color: #ffffff;
    transition: all 130ms ease;
}
button.ws-card:hover {
    background: rgba(255, 255, 255, 0.18);
    transform: translateY(-2px);
}
button.ws-card.drop-hover {
    transform: scale(1.06);
}
.ws-title { font-size: 13px; font-weight: 700; color: #ffffff; }
.ws-count { font-size: 11px; color: rgba(255, 255, 255, 0.72); margin-top: 2px; }
.mc-hint {
    font-size: 12px;
    color: rgba(255, 255, 255, 0.72);
    margin-bottom: 6px;
}
flowbox {
    padding: 16px 18px 26px 18px;
}
.mc-empty {
    font-size: 15px;
    font-weight: 600;
    color: rgba(255, 255, 255, 0.68);
    margin-top: 80px;
}
button.win-card {
    background: rgba(34, 38, 50, 0.82);
    border: 1px solid rgba(255, 255, 255, 0.22);
    border-radius: 14px;
    padding: 10px 12px;
    color: #ffffff;
    box-shadow: 0 10px 28px rgba(0, 0, 0, 0.38);
    transition: all 130ms ease;
}
button.win-card:hover {
    background: rgba(54, 62, 82, 0.92);
    transform: translateY(-3px) scale(1.02);
}
.win-thumb-box {
    border-radius: 8px;
    background: rgba(0, 0, 0, 0.32);
}
.win-title { font-size: 12.5px; font-weight: 600; color: #ffffff; }
.win-min-pill {
    font-size: 10px;
    font-weight: 600;
    background: rgba(254, 188, 46, 0.28);
    border: 1px solid rgba(254, 188, 46, 0.65);
    color: #ffe4a0;
    border-radius: 99px;
    padding: 1px 7px;
}
button.win-close {
    background: rgba(255, 255, 255, 0.14);
    border-radius: 99px;
    min-width: 22px;
    min-height: 22px;
    padding: 0;
    color: #ffffff;
    font-weight: 700;
}
button.win-close:hover {
    background: #ff5f57;
}
scrolledwindow overshoot, scrolledwindow undershoot {
    background: none;
    background-image: none;
    box-shadow: none;
}
)CSS";
    os << "button.ws-card.active, button.ws-card.drop-hover { "
       << "background: rgba(" << r << "," << g << "," << b << ",0.28); "
       << "border-color: " << lightHex << "; "
       << "box-shadow: 0 0 18px rgba(" << r << "," << g << "," << b << ",0.48); }\n";
    os << "button.win-card:hover { border-color: " << lightHex << "; }\n";
    return os.str();
}

static std::map<std::string, std::string> buildIconMap() {
    std::map<std::string, std::string> m;
    for (const auto& dir : {"/usr/share/applications", (homeDir() + "/.local/share/applications").c_str(),
                            "/var/lib/flatpak/exports/share/applications"}) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            if (entry.path().extension() != ".desktop") continue;
            std::ifstream in(entry.path());
            if (!in) continue;
            bool inMain = false;
            std::string icon, wmclass, line;
            while (std::getline(in, line)) {
                line = trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') { inMain = (line == "[Desktop Entry]"); continue; }
                if (!inMain) continue;
                auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string k = line.substr(0, eq), v = line.substr(eq + 1);
                if (k == "Icon" && icon.empty()) icon = v;
                else if (k == "StartupWMClass" && wmclass.empty()) wmclass = v;
            }
            if (!icon.empty()) {
                m[toLower(entry.path().stem().string())] = icon;
                if (!wmclass.empty()) m[toLower(wmclass)] = icon;
            }
        }
    }
    return m;
}

// Fast single-shot scaled fullscreen capture for a specific output via grim (~30-40ms total)
static GdkPixbuf* captureScaledScreen(const std::string& outputName, double scale = 0.22) {
    char scArg[16];
    std::snprintf(scArg, sizeof(scArg), "%.2f", scale);
    int pipefd[2];
    if (pipe(pipefd) != 0) return nullptr;
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
        if (!outputName.empty()) {
            execlp("grim", "grim", "-o", outputName.c_str(), "-s", scArg, "-t", "ppm", "-", nullptr);
        } else {
            execlp("grim", "grim", "-s", scArg, "-t", "ppm", "-", nullptr);
        }
        _exit(127);
    }
    close(pipefd[1]);
    std::vector<guchar> bytes;
    guchar chunk[16384];
    ssize_t n;
    while ((n = read(pipefd[0], chunk, sizeof(chunk))) > 0) {
        bytes.insert(bytes.end(), chunk, chunk + n);
    }
    close(pipefd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0 || bytes.empty()) return nullptr;

    GdkPixbufLoader* loader = gdk_pixbuf_loader_new_with_type("pnm", nullptr);
    if (!loader) return nullptr;
    GdkPixbuf* pb = nullptr;
    if (gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr)) {
        gdk_pixbuf_loader_close(loader, nullptr);
        if (GdkPixbuf* got = gdk_pixbuf_loader_get_pixbuf(loader)) {
            pb = static_cast<GdkPixbuf*>(g_object_ref(got));
        }
    }
    g_object_unref(loader);
    return pb;
}

static GdkTexture* scalePixbufCrisp(GdkPixbuf* src, int maxW = 380, int maxH = 220) {
    if (!src) return nullptr;
    int w = gdk_pixbuf_get_width(src);
    int h = gdk_pixbuf_get_height(src);
    if (w <= 0 || h <= 0) return nullptr;
    double sc = std::min(1.0, std::min(static_cast<double>(maxW) / w, static_cast<double>(maxH) / h));
    int tw = std::max(1, static_cast<int>(std::round(w * sc)));
    int th = std::max(1, static_cast<int>(std::round(h * sc)));
    if (tw == w && th == h) {
        return gdk_texture_new_for_pixbuf(src);
    }
    GdkPixbuf* scaled = gdk_pixbuf_scale_simple(src, tw, th, GDK_INTERP_HYPER);
    if (!scaled) return gdk_texture_new_for_pixbuf(src);
    GdkTexture* tex = gdk_texture_new_for_pixbuf(scaled);
    g_object_unref(scaled);
    return tex;
}

static GdkTexture* cropWindowThumb(GdkPixbuf* screenPb, int gx, int gy, int gw, int gh, int outW, int outH) {
    if (!screenPb || outW <= 0 || outH <= 0 || gw < 60 || gh < 50) return nullptr;
    int sw = gdk_pixbuf_get_width(screenPb);
    int sh = gdk_pixbuf_get_height(screenPb);
    double sx = static_cast<double>(sw) / static_cast<double>(outW);
    double sy = static_cast<double>(sh) / static_cast<double>(outH);

    int x0 = std::clamp(static_cast<int>(std::round(gx * sx)), 0, sw - 1);
    int y0 = std::clamp(static_cast<int>(std::round(gy * sy)), 0, sh - 1);
    int x1 = std::clamp(static_cast<int>(std::round((gx + gw) * sx)), x0 + 1, sw);
    int y1 = std::clamp(static_cast<int>(std::round((gy + gh) * sy)), y0 + 1, sh);
    int cw = x1 - x0;
    int ch = y1 - y0;
    if (cw < 12 || ch < 10) return nullptr;

    GdkPixbuf* sub = gdk_pixbuf_new_subpixbuf(screenPb, x0, y0, cw, ch);
    if (!sub) return nullptr;
    GdkTexture* tex = scalePixbufCrisp(sub, 380, 220);
    g_object_unref(sub);
    return tex;
}

// Capture a specific global screen rectangle at native 1.0 scale via grim and downscale crisply
static GdkTexture* captureRegionTexture(int gx, int gy, int gw, int gh, double /*scale*/ = 1.0) {
    if (gw < 40 || gh < 40) return nullptr;
    char geomArg[64];
    std::snprintf(geomArg, sizeof(geomArg), "%d,%d %dx%d", gx, gy, gw, gh);
    int pipefd[2];
    if (pipe(pipefd) != 0) return nullptr;
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
        execlp("grim", "grim", "-g", geomArg, "-t", "ppm", "-", nullptr);
        _exit(127);
    }
    close(pipefd[1]);
    std::vector<guchar> bytes;
    guchar chunk[16384];
    ssize_t n;
    while ((n = read(pipefd[0], chunk, sizeof(chunk))) > 0) bytes.insert(bytes.end(), chunk, chunk + n);
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || bytes.empty()) return nullptr;

    GdkPixbufLoader* loader = gdk_pixbuf_loader_new_with_type("pnm", nullptr);
    if (!loader) return nullptr;
    GdkTexture* tex = nullptr;
    if (gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr)) {
        gdk_pixbuf_loader_close(loader, nullptr);
        if (GdkPixbuf* pb = gdk_pixbuf_loader_get_pixbuf(loader)) {
            tex = scalePixbufCrisp(pb, 380, 220);
        }
    }
    g_object_unref(loader);
    return tex;
}

// ---------------------------------------------------------------------------
// Mission Control State & UI
// ---------------------------------------------------------------------------

struct McView {
    int64_t     id          = -1;
    int         outputId    = 1;
    std::string appId;
    std::string title;
    int         ws          = 0;
    bool        minimized   = false;
    bool        activated   = false;
    int64_t     lastFocusTs = 0;
    int         gx = 0, gy = 0, gw = 0, gh = 0;
};

struct McState;

struct McMonitorWin {
    McState*        st        = nullptr;
    GtkWindow*      window    = nullptr;
    GtkWidget*      rootBox   = nullptr;
    GtkWidget*      spacesBar = nullptr;
    GtkWidget*      hintLabel = nullptr;
    GtkFlowBox*     flow      = nullptr;

    int             outId     = 1;
    std::string     outName;
    int             outX      = 0;
    int             outY      = 0;
    int             outW      = 1920;
    int             outH      = 1080;
    int             curWs     = 0;
    int             gridW     = 4;
};

struct McState {
    GtkApplication* app         = nullptr;
    GtkCssProvider* cssProv     = nullptr;
    GtkIconTheme*   iconTheme   = nullptr;

    McSettings      cfg;
    std::map<std::string, std::string> iconMap;
    std::vector<McMonitorWin*> monitors;

    // Clean per-window thumbnails captured while each window was focused/unoccluded
    std::mutex                               thumbMtx;
    std::unordered_map<int64_t, GdkTexture*> thumbs;
    std::atomic<bool>                        stopping{false};
    std::atomic<bool>                        capBusy{false};
    std::thread                              ipcThread;
    guint                                    focusCapTimer = 0;

    int             focusedOutId = 1;
    bool            isOpen       = false;
    bool            closing      = false;
    double          animT        = 0.0;
    double          animFrom     = 0.0;
    double          animTo       = 1.0;
    double          animDurUs    = 130000.0;
    gint64          animStartUs  = 0;
    guint           tickId       = 0;
    int             sockFd       = -1;
};

static GdkTexture* getCachedThumb(McState* st, int64_t vid) {
    std::lock_guard<std::mutex> lk(st->thumbMtx);
    auto it = st->thumbs.find(vid);
    return (it != st->thumbs.end()) ? it->second : nullptr;
}

static void setCachedThumb(McState* st, int64_t vid, GdkTexture* tex) {
    if (!tex) return;
    std::lock_guard<std::mutex> lk(st->thumbMtx);
    auto it = st->thumbs.find(vid);
    if (it != st->thumbs.end() && it->second) g_object_unref(it->second);
    st->thumbs[vid] = tex;
}

static void eraseCachedThumb(McState* st, int64_t vid) {
    std::lock_guard<std::mutex> lk(st->thumbMtx);
    auto it = st->thumbs.find(vid);
    if (it != st->thumbs.end()) {
        if (it->second) g_object_unref(it->second);
        st->thumbs.erase(it);
    }
}

static void pruneDeadThumbs(McState* st, const std::set<int64_t>& liveIds) {
    std::lock_guard<std::mutex> lk(st->thumbMtx);
    for (auto it = st->thumbs.begin(); it != st->thumbs.end();) {
        if (!liveIds.count(it->first)) {
            if (it->second) g_object_unref(it->second);
            it = st->thumbs.erase(it);
        } else {
            ++it;
        }
    }
}

static void reloadTheme(McState* st) {
    st->cfg = loadSettings();
    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
    std::string css = buildCss(st->cfg);
    gtk_css_provider_load_from_string(st->cssProv, css.c_str());

    if (st->iconTheme) g_object_unref(st->iconTheme);
    st->iconTheme = gtk_icon_theme_new();
    gtk_icon_theme_add_search_path(st->iconTheme, (homeDir() + "/.local/share/icons").c_str());
    gtk_icon_theme_add_search_path(st->iconTheme, "/usr/share/icons");
    std::string th = (st->cfg.iconTheme == "WhiteSur" && st->cfg.darkMode) ? "WhiteSur-dark" : st->cfg.iconTheme;
    gtk_icon_theme_set_theme_name(st->iconTheme, th.c_str());
    st->iconMap = buildIconMap();
}

static GtkWidget* makeAppIcon(McState* st, const std::string& appId, int size) {
    std::string low = toLower(appId);
    std::vector<std::string> cands;
    auto it = st->iconMap.find(low);
    if (it != st->iconMap.end()) cands.push_back(it->second);
    cands.push_back(appId);
    cands.push_back(low);
    cands.push_back("application-x-executable");

    for (const auto& c : cands) {
        if (c.empty()) continue;
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) {
            GtkWidget* img = gtk_image_new_from_file(c.c_str());
            gtk_image_set_pixel_size(GTK_IMAGE(img), size);
            return img;
        }
        std::string custom = homeDir() + "/.local/share/icons/" + c + ".svg";
        if (fs::is_regular_file(custom, ec)) {
            GtkWidget* img = gtk_image_new_from_file(custom.c_str());
            gtk_image_set_pixel_size(GTK_IMAGE(img), size);
            return img;
        }
        if (st->iconTheme && gtk_icon_theme_has_icon(st->iconTheme, c.c_str())) {
            GtkWidget* img = gtk_image_new_from_icon_name(c.c_str());
            gtk_image_set_pixel_size(GTK_IMAGE(img), size);
            return img;
        }
    }
    GtkWidget* img = gtk_image_new_from_icon_name("application-x-executable");
    gtk_image_set_pixel_size(GTK_IMAGE(img), size);
    return img;
}

static void closeMc(McState* st);
static void rebuildAllMonitorsUi(McState* st);

static GdkMonitor* findGdkMonitorByName(const std::string& outName) {
    if (outName.empty()) return nullptr;
    GdkDisplay* dpy = gdk_display_get_default();
    if (!dpy) return nullptr;
    GListModel* mons = gdk_display_get_monitors(dpy);
    if (!mons) return nullptr;
    guint n = g_list_model_get_n_items(mons);
    for (guint i = 0; i < n; ++i) {
        GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
        if (!m) continue;
        const char* conn = gdk_monitor_get_connector(m);
        if (conn && outName == conn) {
            return m; // caller unrefs
        }
        g_object_unref(m);
    }
    return nullptr;
}

static McMonitorWin* createMonitorWin(McState* st, int outId, const std::string& outName, GdkMonitor* gdkMon) {
    auto* mw = new McMonitorWin();
    mw->st = st;
    mw->outId = outId;
    mw->outName = outName;

    GtkWidget* win = gtk_application_window_new(st->app);
    mw->window = GTK_WINDOW(win);
    gtk_window_set_title(mw->window, ("Mission Control — " + outName).c_str());
    gtk_window_set_decorated(mw->window, FALSE);
    gtk_widget_add_css_class(win, "mc-win");

    gtk_layer_init_for_window(mw->window);
    gtk_layer_set_namespace(mw->window, "snowleopard-mission-control");
    gtk_layer_set_layer(mw->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    if (gdkMon) gtk_layer_set_monitor(mw->window, gdkMon);
    gtk_layer_set_anchor(mw->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(mw->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(mw->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(mw->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone(mw->window, -1);
    gtk_layer_set_keyboard_mode(mw->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    GtkEventController* kctrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(kctrl, GTK_PHASE_CAPTURE);
    g_signal_connect(kctrl, "key-pressed", G_CALLBACK((+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        if (keyval == GDK_KEY_Escape) {
            closeMc(static_cast<McState*>(d));
            return TRUE;
        }
        return FALSE;
    })), st);
    gtk_widget_add_controller(win, kctrl);

    mw->rootBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(mw->rootBox, "mc-root");
    gtk_widget_set_hexpand(mw->rootBox, TRUE);
    gtk_widget_set_vexpand(mw->rootBox, TRUE);
    gtk_window_set_child(mw->window, mw->rootBox);

    GtkGesture* bgClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bgClick), 1);
    g_signal_connect(bgClick, "pressed", G_CALLBACK((+[](GtkGestureClick*, gint, gdouble x, gdouble y, gpointer d) {
        auto* m = static_cast<McMonitorWin*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(m->window), x, y, GTK_PICK_DEFAULT);
        for (GtkWidget* w = picked; w; w = gtk_widget_get_parent(w)) {
            if (GTK_IS_BUTTON(w)) return;
        }
        closeMc(m->st);
    })), mw);
    gtk_widget_add_controller(mw->rootBox, GTK_EVENT_CONTROLLER(bgClick));

    mw->spacesBar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_add_css_class(mw->spacesBar, "mc-spaces-bar");
    gtk_widget_set_halign(mw->spacesBar, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(mw->rootBox), mw->spacesBar);

    mw->hintLabel = gtk_label_new("");
    gtk_widget_add_css_class(mw->hintLabel, "mc-hint");
    gtk_widget_set_halign(mw->hintLabel, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(mw->rootBox), mw->hintLabel);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_kinetic_scrolling(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(mw->rootBox), scroll);

    // Drop target on the main overview area: drag a window from one monitor directly onto the other!
    GtkDropTarget* monDrop = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_MOVE);
    g_signal_connect(monDrop, "drop", G_CALLBACK((+[](GtkDropTarget*, const GValue* val, double, double, gpointer d) -> gboolean {
        auto* m = static_cast<McMonitorWin*>(d);
        if (!G_VALUE_HOLDS_STRING(val)) return FALSE;
        const char* cs = g_value_get_string(val);
        if (!cs) return FALSE;
        std::string s(cs);
        if (s.rfind("MC_VIEW:", 0) != 0) return FALSE;
        // Format: MC_VIEW:<vid>:<srcOutId>
        std::string rest = s.substr(8);
        auto sep = rest.find(':');
        int64_t vid = std::stoll(sep == std::string::npos ? rest : rest.substr(0, sep));
        int srcOut = (sep == std::string::npos) ? -1 : std::stoi(rest.substr(sep + 1));
        if (srcOut == m->outId) return FALSE;
        wayfireCall("window-rules/configure-view", {{"id", vid}, {"output_id", m->outId}});
        g_timeout_add(70, +[](gpointer p) -> gboolean {
            rebuildAllMonitorsUi(static_cast<McState*>(p));
            return G_SOURCE_REMOVE;
        }, m->st);
        return TRUE;
    })), mw);
    gtk_widget_add_controller(scroll, GTK_EVENT_CONTROLLER(monDrop));

    GtkWidget* fb = gtk_flow_box_new();
    mw->flow = GTK_FLOW_BOX(fb);
    gtk_flow_box_set_selection_mode(mw->flow, GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(mw->flow, TRUE);
    gtk_flow_box_set_min_children_per_line(mw->flow, 2);
    gtk_flow_box_set_max_children_per_line(mw->flow, 4);
    gtk_flow_box_set_row_spacing(mw->flow, 18);
    gtk_flow_box_set_column_spacing(mw->flow, 18);
    gtk_widget_set_valign(fb, GTK_ALIGN_START);
    gtk_widget_set_halign(fb, GTK_ALIGN_CENTER);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), fb);

    gtk_widget_set_visible(win, FALSE);
    return mw;
}

static void syncOutputsAndMonitors(McState* st) {
    json foc = wayfireCall("window-rules/get-focused-output");
    if (foc.is_object() && foc.contains("info") && foc["info"].is_object()) {
        st->focusedOutId = foc["info"].value("id", 1);
    }

    json outs = wayfireCall("window-rules/list-outputs");
    if (!outs.is_array() || outs.empty()) return;

    std::set<int> liveOutIds;
    for (const auto& o : outs) {
        int oid = o.value("id", -1);
        if (oid < 0) continue;
        liveOutIds.insert(oid);
        std::string oname = o.value("name", std::string(""));
        int ox = 0, oy = 0, ow = 1920, oh = 1080, cws = 0, gw = 4;
        if (o.contains("geometry") && o["geometry"].is_object()) {
            ox = static_cast<int>(std::round(o["geometry"].value("x", 0.0)));
            oy = static_cast<int>(std::round(o["geometry"].value("y", 0.0)));
            ow = std::max(1, static_cast<int>(std::round(o["geometry"].value("width", 1920.0))));
            oh = std::max(1, static_cast<int>(std::round(o["geometry"].value("height", 1080.0))));
        }
        if (o.contains("workspace") && o["workspace"].is_object()) {
            cws = o["workspace"].value("x", 0);
            gw = std::clamp(o["workspace"].value("grid_width", 4), 1, 8);
        }

        McMonitorWin* found = nullptr;
        for (auto* mw : st->monitors) {
            if (mw->outId == oid || (!oname.empty() && mw->outName == oname)) {
                found = mw;
                break;
            }
        }
        if (!found) {
            GdkMonitor* gm = findGdkMonitorByName(oname);
            found = createMonitorWin(st, oid, oname, gm);
            if (gm) g_object_unref(gm);
            st->monitors.push_back(found);
        } else {
            found->outId = oid;
            found->outName = oname;
            GdkMonitor* gm = findGdkMonitorByName(oname);
            if (gm) {
                gtk_layer_set_monitor(found->window, gm);
                g_object_unref(gm);
            }
        }
        found->outX = ox;
        found->outY = oy;
        found->outW = ow;
        found->outH = oh;
        found->curWs = cws;
        found->gridW = gw;
    }

    for (auto it = st->monitors.begin(); it != st->monitors.end();) {
        if (!liveOutIds.count((*it)->outId)) {
            if ((*it)->window) gtk_window_destroy((*it)->window);
            delete *it;
            it = st->monitors.erase(it);
        } else {
            ++it;
        }
    }
}

static std::vector<McView> queryAllViews(McState* st) {
    std::vector<McView> views;
    std::unordered_map<int, McMonitorWin*> monById;
    for (auto* mw : st->monitors) monById[mw->outId] = mw;

    json raw = wayfireCall("window-rules/list-views");
    if (!raw.is_array()) return views;

    std::set<int64_t> liveIds;
    for (const auto& v : raw) {
        if (!v.value("mapped", false) || v.value("type", std::string()) != "toplevel") continue;
        if (v.value("layer", std::string("workspace")) != "workspace") continue;
        if (v.value("parent", static_cast<int64_t>(-1)) > 0) continue;
        std::string appId = v.value("app-id", std::string(""));
        std::string title = v.value("title", appId);
        std::string lcApp = toLower(appId);
        std::string lcTitle = toLower(title);
        if (IGNORED_CLASSES.count(lcApp)) continue;
        if (lcApp == "handy" && (lcTitle == "recording" || lcTitle == "transcribing" || lcTitle == "overlay")) continue;

        McView mv;
        mv.id = v.value("id", static_cast<int64_t>(-1));
        mv.outputId = v.value("output-id", 1);
        mv.appId = appId;
        mv.title = title;
        mv.minimized = v.value("minimized", false);
        mv.activated = v.value("activated", false);
        mv.lastFocusTs = v.value("last-focus-timestamp", static_cast<int64_t>(0));
        if (v.contains("geometry") && v["geometry"].is_object()) {
            const auto& g = v["geometry"];
            mv.gx = static_cast<int>(std::round(g.value("x", 0.0)));
            mv.gy = static_cast<int>(std::round(g.value("y", 0.0)));
            mv.gw = static_cast<int>(std::round(g.value("width", 0.0)));
            mv.gh = static_cast<int>(std::round(g.value("height", 0.0)));
        }

        int outW = 1920, curWs = 0, gridW = 4;
        auto mit = monById.find(mv.outputId);
        if (mit != monById.end()) {
            outW = mit->second->outW;
            curWs = mit->second->curWs;
            gridW = mit->second->gridW;
        }
        double centerX = static_cast<double>(mv.gx) + static_cast<double>(mv.gw) * 0.5;
        int relWs = static_cast<int>(std::floor(centerX / static_cast<double>(std::max(1, outW))));
        mv.ws = std::clamp(curWs + relWs, 0, gridW - 1);
        liveIds.insert(mv.id);
        views.push_back(std::move(mv));
    }
    pruneDeadThumbs(st, liveIds);
    return views;
}

static bool isWindowOccluded(const McView& target, const std::vector<McView>& peers) {
    if (target.activated) return false;
    int64_t tArea = static_cast<int64_t>(std::max(1, target.gw)) * static_cast<int64_t>(std::max(1, target.gh));
    for (const auto& o : peers) {
        if (o.id == target.id || o.minimized || o.outputId != target.outputId || o.ws != target.ws) continue;
        bool above = o.activated || (o.lastFocusTs > target.lastFocusTs);
        if (!above) continue;
        int ix0 = std::max(target.gx, o.gx);
        int iy0 = std::max(target.gy, o.gy);
        int ix1 = std::min(target.gx + target.gw, o.gx + o.gw);
        int iy1 = std::min(target.gy + target.gh, o.gy + o.gh);
        if (ix1 > ix0 && iy1 > iy0) {
            int64_t ov = static_cast<int64_t>(ix1 - ix0) * static_cast<int64_t>(iy1 - iy0);
            if (ov * 20 > tArea) return true; // >5% covered by a window in front
        }
    }
    return false;
}

static void captureFocusedViewAsync(McState* st) {
    if (st->isOpen || st->closing) return;
    if (st->capBusy.exchange(true)) return;
    std::thread([st]() {
        struct Guard { std::atomic<bool>& b; ~Guard() { b.store(false); } } g{st->capBusy};
        json outs = wayfireCall("window-rules/list-outputs");
        std::unordered_map<int, std::tuple<int, int, int, int>> outGeoms;
        if (outs.is_array()) {
            for (const auto& o : outs) {
                int oid = o.value("id", -1);
                if (oid >= 0 && o.contains("geometry") && o["geometry"].is_object()) {
                    const auto& gg = o["geometry"];
                    outGeoms[oid] = {
                        static_cast<int>(std::round(gg.value("x", 0.0))),
                        static_cast<int>(std::round(gg.value("y", 0.0))),
                        static_cast<int>(std::round(gg.value("width", 1920.0))),
                        static_cast<int>(std::round(gg.value("height", 1080.0)))
                    };
                }
            }
        }
        json fv = wayfireCall("window-rules/get-focused-view");
        if (!fv.is_object() || !fv.contains("info") || !fv["info"].is_object()) return;
        const auto& v = fv["info"];
        if (!v.value("mapped", false) || v.value("minimized", false) || v.value("type", std::string()) != "toplevel") return;
        if (v.value("layer", std::string("workspace")) != "workspace") return;
        int64_t vid = v.value("id", static_cast<int64_t>(-1));
        if (vid < 0) return;
        std::string appId = v.value("app-id", std::string(""));
        if (IGNORED_CLASSES.count(toLower(appId))) return;
        if (!v.contains("geometry") || !v["geometry"].is_object()) return;
        const auto& vg = v["geometry"];
        int vx = static_cast<int>(std::round(vg.value("x", 0.0)));
        int vy = static_cast<int>(std::round(vg.value("y", 0.0)));
        int vw = static_cast<int>(std::round(vg.value("width", 0.0)));
        int vh = static_cast<int>(std::round(vg.value("height", 0.0)));
        int oid = v.value("output-id", 1);
        int ox = 0, oy = 0, ow = 1920, oh = 1080;
        if (outGeoms.count(oid)) std::tie(ox, oy, ow, oh) = outGeoms[oid];

        int x0 = std::clamp(vx, 0, ow);
        int y0 = std::clamp(vy, 0, oh);
        int x1 = std::clamp(vx + vw, 0, ow);
        int y1 = std::clamp(vy + vh, 0, oh);
        int cw = x1 - x0, ch = y1 - y0;
        if (cw < 80 || ch < 60) return;

        if (st->isOpen || st->closing) return;
        double capScale = std::clamp(660.0 / static_cast<double>(std::max(cw, 1)), 0.40, 1.0);
        if (GdkTexture* tex = captureRegionTexture(ox + x0, oy + y0, cw, ch, capScale)) {
            setCachedThumb(st, vid, tex);
        }
    }).detach();
}

static gboolean onAnimTick(GtkWidget*, GdkFrameClock*, gpointer data) {
    auto* st = static_cast<McState*>(data);
    double u = std::clamp(double(g_get_monotonic_time() - st->animStartUs) / std::max(1.0, st->animDurUs), 0.0, 1.0);
    double ease = 1.0 - std::pow(1.0 - u, 3.0);
    st->animT = st->animFrom + (st->animTo - st->animFrom) * ease;
    for (auto* mw : st->monitors) {
        if (mw->rootBox) gtk_widget_set_opacity(mw->rootBox, st->animT);
    }
    if (u >= 1.0) {
        st->tickId = 0;
        if (st->closing) {
            st->isOpen = false;
            st->closing = false;
            for (auto* mw : st->monitors) {
                gtk_layer_set_keyboard_mode(mw->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
                gtk_widget_set_visible(GTK_WIDGET(mw->window), FALSE);
            }
        }
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void startAnim(McState* st, double toVal, double durMs, bool closing) {
    if (st->tickId && !st->monitors.empty()) {
        gtk_widget_remove_tick_callback(st->monitors[0]->rootBox, st->tickId);
        st->tickId = 0;
    }
    if (st->monitors.empty()) return;
    st->closing = closing;
    st->animFrom = st->animT;
    st->animTo = toVal;
    st->animDurUs = durMs * 1000.0;
    st->animStartUs = g_get_monotonic_time();
    st->tickId = gtk_widget_add_tick_callback(st->monitors[0]->rootBox, onAnimTick, st, nullptr);
}

static void closeMc(McState* st) {
    if (!st->isOpen || st->closing) return;
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
    startAnim(st, 0.0, 100.0, true);
}

static void rebuildMonitorUi(McMonitorWin* mw, const std::vector<McView>& allViews) {
    McState* st = mw->st;
    auto clearBox = [](GtkWidget* box) {
        GtkWidget* ch = gtk_widget_get_first_child(box);
        while (ch) {
            GtkWidget* nxt = gtk_widget_get_next_sibling(ch);
            gtk_box_remove(GTK_BOX(box), ch);
            ch = nxt;
        }
    };
    clearBox(mw->spacesBar);
    gtk_flow_box_remove_all(mw->flow);

    std::vector<McView> monViews;
    for (const auto& v : allViews) {
        if (v.outputId == mw->outId) monViews.push_back(v);
    }

    gtk_label_set_text(GTK_LABEL(mw->hintLabel),
        st->cfg.isPt
            ? "Arraste uma janela para um Workspace ou para o outro monitor  •  Esc para sair"
            : "Drag any window onto a Workspace or the other monitor  •  Press Esc to close");

    // 1. Top Workspace Strip (only this monitor's workspaces!)
    for (int wsIdx = 0; wsIdx < mw->gridW; ++wsIdx) {
        std::vector<const McView*> wsViews;
        for (const auto& v : monViews) {
            if (v.ws == wsIdx) wsViews.push_back(&v);
        }

        GtkWidget* wsBtn = gtk_button_new();
        gtk_widget_add_css_class(wsBtn, "ws-card");
        if (wsIdx == mw->curWs) gtk_widget_add_css_class(wsBtn, "active");

        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
        gtk_widget_set_valign(col, GTK_ALIGN_CENTER);

        std::string wsName = "Workspace " + std::to_string(wsIdx + 1);
        GtkWidget* tl = gtk_label_new(wsName.c_str());
        gtk_widget_add_css_class(tl, "ws-title");
        gtk_box_append(GTK_BOX(col), tl);

        GtkWidget* irow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
        gtk_widget_set_halign(irow, GTK_ALIGN_CENTER);
        for (size_t k = 0; k < std::min<size_t>(wsViews.size(), 5); ++k) {
            gtk_box_append(GTK_BOX(irow), makeAppIcon(st, wsViews[k]->appId, 18));
        }
        if (wsViews.empty()) {
            GtkWidget* em = gtk_label_new("—");
            gtk_widget_add_css_class(em, "ws-count");
            gtk_box_append(GTK_BOX(irow), em);
        }
        gtk_box_append(GTK_BOX(col), irow);
        gtk_button_set_child(GTK_BUTTON(wsBtn), col);

        struct WsCtx { McMonitorWin* mw; int ws; GtkWidget* btn; };
        auto* clickCtx = new WsCtx{mw, wsIdx, wsBtn};
        g_signal_connect_data(
            wsBtn, "clicked",
            G_CALLBACK((+[](GtkButton*, gpointer d) {
                auto* c = static_cast<WsCtx*>(d);
                wayfireCall("vswitch/set-workspace", {{"x", c->ws}, {"y", 0}, {"output-id", c->mw->outId}});
                closeMc(c->mw->st);
            })),
            clickCtx, +[](gpointer d, GClosure*) { delete static_cast<WsCtx*>(d); }, static_cast<GConnectFlags>(0));

        GtkDropTarget* dt = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_MOVE);
        auto* dropCtx = new WsCtx{mw, wsIdx, wsBtn};
        g_signal_connect(dt, "enter", G_CALLBACK((+[](GtkDropTarget*, double, double, gpointer d) -> GdkDragAction {
            gtk_widget_add_css_class(static_cast<WsCtx*>(d)->btn, "drop-hover");
            return GDK_ACTION_MOVE;
        })), dropCtx);
        g_signal_connect(dt, "leave", G_CALLBACK((+[](GtkDropTarget*, gpointer d) {
            gtk_widget_remove_css_class(static_cast<WsCtx*>(d)->btn, "drop-hover");
        })), dropCtx);
        g_signal_connect_data(
            dt, "drop",
            G_CALLBACK((+[](GtkDropTarget*, const GValue* val, double, double, gpointer d) -> gboolean {
                auto* c = static_cast<WsCtx*>(d);
                gtk_widget_remove_css_class(c->btn, "drop-hover");
                if (!G_VALUE_HOLDS_STRING(val)) return FALSE;
                const char* cs = g_value_get_string(val);
                if (!cs) return FALSE;
                std::string s(cs);
                if (s.rfind("MC_VIEW:", 0) != 0) return FALSE;
                std::string rest = s.substr(8);
                auto sep = rest.find(':');
                int64_t vid = std::stoll(sep == std::string::npos ? rest : rest.substr(0, sep));
                int srcOut = (sep == std::string::npos) ? -1 : std::stoi(rest.substr(sep + 1));
                if (srcOut != c->mw->outId) {
                    wayfireCall("window-rules/configure-view", {{"id", vid}, {"output_id", c->mw->outId}});
                }
                wayfireCall("vswitch/send-view", {{"view-id", vid}, {"x", c->ws}, {"y", 0}});
                g_timeout_add(70, +[](gpointer p) -> gboolean {
                    rebuildAllMonitorsUi(static_cast<McState*>(p));
                    return G_SOURCE_REMOVE;
                }, c->mw->st);
                return TRUE;
            })),
            dropCtx, +[](gpointer d, GClosure*) { delete static_cast<WsCtx*>(d); }, static_cast<GConnectFlags>(0));
        gtk_widget_add_controller(wsBtn, GTK_EVENT_CONTROLLER(dt));

        gtk_box_append(GTK_BOX(mw->spacesBar), wsBtn);
    }

    // 2. Main Overview Grid — ONLY windows belonging to THIS monitor & its current workspace!
    std::vector<McView> curViews;
    for (const auto& v : monViews) {
        if (v.ws == mw->curWs) curViews.push_back(v);
    }

    if (curViews.empty()) {
        GtkWidget* em = gtk_label_new(st->cfg.isPt ? "Nenhuma janela aberta neste monitor" : "No open windows on this monitor");
        gtk_widget_add_css_class(em, "mc-empty");
        gtk_flow_box_insert(mw->flow, em, -1);
        return;
    }

    for (const auto& v : curViews) {
        GtkWidget* cardBtn = gtk_button_new();
        gtk_widget_add_css_class(cardBtn, "win-card");

        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_append(GTK_BOX(hdr), makeAppIcon(st, v.appId, 20));

        GtkWidget* tlbl = gtk_label_new(v.title.c_str());
        gtk_widget_add_css_class(tlbl, "win-title");
        gtk_widget_set_hexpand(tlbl, TRUE);
        gtk_label_set_xalign(GTK_LABEL(tlbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(tlbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(tlbl), 26);
        gtk_box_append(GTK_BOX(hdr), tlbl);

        if (v.minimized) {
            GtkWidget* mp = gtk_label_new("Min");
            gtk_widget_add_css_class(mp, "win-min-pill");
            gtk_box_append(GTK_BOX(hdr), mp);
        }

        GtkWidget* closeBtn = gtk_button_new_with_label("×");
        gtk_widget_add_css_class(closeBtn, "win-close-btn");
        struct CloseCtx { McState* st; int64_t vid; };
        auto* cctx = new CloseCtx{st, v.id};
        g_signal_connect_data(
            closeBtn, "clicked",
            G_CALLBACK((+[](GtkButton*, gpointer d) {
                auto* c = static_cast<CloseCtx*>(d);
                wayfireCall("window-rules/close-view", {{"id", c->vid}});
                eraseCachedThumb(c->st, c->vid);
                g_timeout_add(90, +[](gpointer p) -> gboolean {
                    rebuildAllMonitorsUi(static_cast<McState*>(p));
                    return G_SOURCE_REMOVE;
                }, c->st);
            })),
            cctx, +[](gpointer d, GClosure*) { delete static_cast<CloseCtx*>(d); }, static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(hdr), closeBtn);
        gtk_box_append(GTK_BOX(box), hdr);

        GdkTexture* tex = getCachedThumb(st, v.id);
        if (tex) {
            GtkWidget* pic = gtk_picture_new_for_paintable(GDK_PAINTABLE(tex));
            gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_CONTAIN);
            gtk_picture_set_can_shrink(GTK_PICTURE(pic), TRUE);
            gtk_widget_set_size_request(pic, 340, 195);
            gtk_widget_set_halign(pic, GTK_ALIGN_CENTER);
            gtk_widget_set_valign(pic, GTK_ALIGN_CENTER);
            gtk_widget_add_css_class(pic, "win-thumb");
            gtk_box_append(GTK_BOX(box), pic);
        } else {
            GtkWidget* ph = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
            gtk_widget_set_size_request(ph, 340, 195);
            gtk_widget_set_valign(ph, GTK_ALIGN_CENTER);
            gtk_widget_set_halign(ph, GTK_ALIGN_CENTER);
            gtk_widget_add_css_class(ph, "win-thumb-placeholder");
            gtk_box_append(GTK_BOX(ph), makeAppIcon(st, v.appId, 64));
            gtk_box_append(GTK_BOX(box), ph);
        }

        gtk_button_set_child(GTK_BUTTON(cardBtn), box);

        struct FocusCtx { McState* st; int64_t vid; bool minimized; };
        auto* fctx = new FocusCtx{st, v.id, v.minimized};
        g_signal_connect_data(
            cardBtn, "clicked",
            G_CALLBACK((+[](GtkButton*, gpointer d) {
                auto* c = static_cast<FocusCtx*>(d);
                if (c->minimized) {
                    wayfireCall("wm-actions/set-minimized", {{"view_id", c->vid}, {"state", false}});
                }
                wayfireCall("window-rules/focus-view", {{"id", c->vid}});
                closeMc(c->st);
            })),
            fctx, +[](gpointer d, GClosure*) { delete static_cast<FocusCtx*>(d); }, static_cast<GConnectFlags>(0));

        // DragSource to drag window onto any Workspace OR onto the other monitor!
        GtkDragSource* ds = gtk_drag_source_new();
        gtk_drag_source_set_actions(ds, GDK_ACTION_MOVE);
        struct DragCtx { int64_t vid; int outId; GdkTexture* tex; };
        if (tex) g_object_ref(tex);
        auto* dctx = new DragCtx{v.id, v.outputId, tex};
        g_object_set_data_full(G_OBJECT(ds), "mc-drag", dctx, +[](gpointer p) {
            auto* x = static_cast<DragCtx*>(p);
            if (x->tex) g_object_unref(x->tex);
            delete x;
        });
        g_signal_connect(ds, "prepare", G_CALLBACK((+[](GtkDragSource* s, double, double, gpointer) -> GdkContentProvider* {
            auto* x = static_cast<DragCtx*>(g_object_get_data(G_OBJECT(s), "mc-drag"));
            std::string pl = "MC_VIEW:" + std::to_string(x->vid) + ":" + std::to_string(x->outId);
            return gdk_content_provider_new_typed(G_TYPE_STRING, pl.c_str());
        })), nullptr);
        g_signal_connect(ds, "drag-begin", G_CALLBACK((+[](GtkDragSource* s, GdkDrag*, gpointer) {
            auto* x = static_cast<DragCtx*>(g_object_get_data(G_OBJECT(s), "mc-drag"));
            if (x->tex) gtk_drag_source_set_icon(s, GDK_PAINTABLE(x->tex), 90, 52);
        })), nullptr);
        gtk_widget_add_controller(cardBtn, GTK_EVENT_CONTROLLER(ds));

        gtk_flow_box_insert(mw->flow, cardBtn, -1);
    }
}

static void rebuildAllMonitorsUi(McState* st) {
    syncOutputsAndMonitors(st);
    std::vector<McView> allViews = queryAllViews(st);
    for (auto* mw : st->monitors) {
        rebuildMonitorUi(mw, allViews);
    }
}

static void openMc(McState* st) {
    closeOtherOverlays();
    syncOutputsAndMonitors(st);
    std::vector<McView> allViews = queryAllViews(st);

    // Capture each monitor ONCE before mapping overlay, and ONLY crop windows that are NOT occluded!
    // Occluded/background windows keep their clean cached thumbnail from when they were last in front.
    for (auto* mw : st->monitors) {
        GdkPixbuf* screenPb = captureScaledScreen(mw->outName, 1.0);
        if (!screenPb) continue;
        for (const auto& v : allViews) {
            if (v.outputId == mw->outId && v.ws == mw->curWs && !v.minimized) {
                if (!isWindowOccluded(v, allViews)) {
                    if (GdkTexture* tex = cropWindowThumb(screenPb, v.gx, v.gy, v.gw, v.gh, mw->outW, mw->outH)) {
                        setCachedThumb(st, v.id, tex);
                    }
                }
            }
        }
        g_object_unref(screenPb);
    }

    for (auto* mw : st->monitors) {
        rebuildMonitorUi(mw, allViews);
    }

    st->isOpen = true;
    st->closing = false;
    { std::ofstream f(runtimeDir() + "/snowleopard-overlay-open"); f << "mission-control\n"; }

    st->animT = 0.0;
    for (auto* mw : st->monitors) {
        gtk_widget_set_opacity(mw->rootBox, 0.0);
        gtk_layer_set_keyboard_mode(mw->window,
            (mw->outId == st->focusedOutId)
                ? GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
                : GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
        gtk_widget_set_visible(GTK_WIDGET(mw->window), TRUE);
        gtk_window_present(mw->window);
    }
    startAnim(st, 1.0, 130.0, false);
}

static void startFocusWatcher(McState* st) {
    st->ipcThread = std::thread([st]() {
        while (!st->stopping.load()) {
            int fd = connectUnixSocket(findWayfireSocket());
            if (fd < 0) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
                continue;
            }
            timeval tv{0, 0};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            json sub = {
                {"method", "window-rules/events/watch"},
                {"data", {{"events", {"view-focused", "view-unmapped"}}}}
            };
            if (!wayfireSendMsg(fd, sub)) {
                close(fd);
                continue;
            }
            json msg;
            while (!st->stopping.load() && wayfireRecvMsg(fd, msg)) {
                std::string ev = msg.value("event", std::string());
                if (ev == "view-focused") {
                    g_idle_add(+[](gpointer data) -> gboolean {
                        auto* s = static_cast<McState*>(data);
                        if (s->focusCapTimer) {
                            g_source_remove(s->focusCapTimer);
                            s->focusCapTimer = 0;
                        }
                        s->focusCapTimer = g_timeout_add(420, +[](gpointer p) -> gboolean {
                            auto* st2 = static_cast<McState*>(p);
                            st2->focusCapTimer = 0;
                            captureFocusedViewAsync(st2);
                            return G_SOURCE_REMOVE;
                        }, s);
                        return G_SOURCE_REMOVE;
                    }, st);
                } else if (ev == "view-unmapped") {
                    if (msg.contains("view") && msg["view"].is_object()) {
                        int64_t vid = msg["view"].value("id", static_cast<int64_t>(-1));
                        if (vid >= 0) eraseCachedThumb(st, vid);
                    }
                }
            }
            close(fd);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    });
}

static gboolean onSocketReadable(GIOChannel*, GIOCondition, gpointer data) {
    auto* st = static_cast<McState*>(data);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg = trim(buf);
    if (msg == "toggle") {
        if (st->isOpen && !st->closing) closeMc(st);
        else openMc(st);
    } else if (msg == "close") {
        closeMc(st);
    } else if (msg == "reload") {
        reloadTheme(st);
    }
    return G_SOURCE_CONTINUE;
}

static void onActivate(GtkApplication* app, gpointer data) {
    auto* st = static_cast<McState*>(data);
    if (st->app) return;
    st->app = app;

    reloadTheme(st);
    syncOutputsAndMonitors(st);

    // Capture currently focused window once on startup so cache is warm right away
    g_timeout_add(400, +[](gpointer d) -> gboolean {
        captureFocusedViewAsync(static_cast<McState*>(d));
        return G_SOURCE_REMOVE;
    }, st);
    startFocusWatcher(st);

    // Listen on Unix DGRAM socket
    std::string sp = sockPath();
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onSocketReadable, st);
            g_io_channel_unref(ch);
        }
    }
}

static McState* g_mcState = nullptr;

} // namespace

#ifdef SNOWLEOPARD_SHELL_MODULE
extern "C" void sl_mission_control_init(GtkApplication* app) {
    g_mcState = new McState();
    onActivate(app, g_mcState);
}
extern "C" void sl_mission_control_reload() {
    if (!g_mcState) return;
    reloadTheme(g_mcState);
}
extern "C" void sl_mission_control_shutdown() {
    if (!g_mcState) return;
    g_mcState->stopping.store(true);
    if (g_mcState->ipcThread.joinable()) g_mcState->ipcThread.detach();
    if (g_mcState->sockFd >= 0) close(g_mcState->sockFd);
    unlink(sockPath().c_str());
    delete g_mcState;
    g_mcState = nullptr;
}
#else
int main(int argc, char** argv) {
    bool wantToggle = false;
    bool wantClose  = false;
    bool wantReload = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--toggle") == 0) wantToggle = true;
        else if (std::strcmp(argv[i], "--close") == 0) wantClose = true;
        else if (std::strcmp(argv[i], "--reload") == 0) wantReload = true;
    }

    if (wantToggle && sendDgram(sockPath(), "toggle")) return 0;
    if (wantClose) { sendDgram(sockPath(), "close"); return 0; }
    if (wantReload) { sendDgram(sockPath(), "reload"); return 0; }

    std::signal(SIGPIPE, SIG_IGN);
    auto* st = new McState();
    GtkApplication* app = gtk_application_new("com.snowleopard.missioncontrol", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), st);
    if (wantToggle) {
        g_timeout_add(80, +[](gpointer d) -> gboolean {
            openMc(static_cast<McState*>(d));
            return G_SOURCE_REMOVE;
        }, st);
    }
    int status = g_application_run(G_APPLICATION(app), 0, nullptr);
    st->stopping.store(true);
    if (st->ipcThread.joinable()) st->ipcThread.detach();
    g_object_unref(app);
    return status;
}
#endif
