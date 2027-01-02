// Snow Leopard Modernized — Native C++17 Subpixel VSync macOS Dock for Wayfire
// Architecture (zero-jitter, 165Hz VSync smooth like real macOS Dock / Plank):
// - Fixed-size Wayland LayerShell surface (NEVER resizes wl_surface during hover magnification!)
// - Exact click-through input region via gdk_surface_set_input_region() matching visible Dock bounds
// - Single GtkDrawingArea rendering Modern Glass Pill or Snow Leopard 10.6 3D Shelf + icons + orbs +
//   macOS floating label pill in pure floating-point (double) subpixel Cairo coordinates at monitor VSync
// - Hann/cosine magnification curve with spring-damped lerp + fluid return to rest width on mouse leave
// - Crisp macOS hover highlight when magnification is OFF; immediate hover freeze on right-click popover
// - Smart squircle detection (preserves Zen, VS Code, Kitty, Settings without double white plates)
// - Full Drag-and-Drop (Launchpad -> Dock pin, reorder pinned icons, drag outside Dock to unpin)
// - Live minimized window thumbnails, exact "minimize-target" Wayfire IPC, multi-monitor primary pinning,
//   auto-hide with cubic ease-out, SIGUSR2 & snowleopard-dock.sock hot-reload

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
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib-unix.h>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;

// ---------------------------------------------------------------------------
// Constants & Helpers
// ---------------------------------------------------------------------------

static const char* APP_ID       = "com.snowleopard.dock";
static constexpr double BASE_SZ = 46.0;
static constexpr double MAX_SZ  = 70.0;
static constexpr double ITEM_GAP = 9.0;   // horizontal gap between icons at rest
static constexpr double SEP_W   = 15.0;   // separator column width
static constexpr double MAG_RADIUS_PX = 148.0; // Hann wave influence radius in pixels
static constexpr double EXTRA_W_PAD = 180.0;   // transparent horizontal headroom inside fixed Wayland surface
static constexpr int    FIXED_WIN_H = 114;     // headroom for 70px magnified icons + floating macOS label pill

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
    if (rt && *rt) return std::string(rt);
    return "/run/user/" + std::to_string(getuid());
}

static std::string pidFilePath() { return runtimeDir() + "/snowleopard-dock.pid"; }
static std::string sockFilePath() { return runtimeDir() + "/snowleopard-dock.sock"; }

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

static std::string utf8Truncate(const std::string& s, size_t maxChars) {
    const char* p = s.c_str();
    const char* end = p + s.size();
    size_t count = 0;
    while (p < end) {
        if (count >= maxChars) {
            std::string cut(s.c_str(), static_cast<size_t>(p - s.c_str()));
            return trim(cut) + "...";
        }
        p = g_utf8_next_char(p);
        ++count;
    }
    return s;
}

static std::string formatMinimizedLabel(const std::string& rawTitle, const std::string& appName, const std::string& minTag) {
    std::string t = trim(rawTitle);
    std::string app = trim(appName);
    if (t.empty() || toLower(t) == toLower(app)) {
        return (app.empty() ? t : app) + " (" + minTag + ")";
    }
    // Strip trailing " — AppName" or " - AppName" so we don't repeat the app name twice
    if (!app.empty()) {
        for (const std::string& sep : {std::string(" \xE2\x80\x94 ") + app, std::string(" - ") + app, std::string(" \xE2\x80\x93 ") + app}) {
            if (t.size() > sep.size() && toLower(t.substr(t.size() - sep.size())) == toLower(sep)) {
                t = trim(t.substr(0, t.size() - sep.size()));
                break;
            }
        }
    }
    std::string shortTitle = utf8Truncate(t, 22);
    if (app.empty() || toLower(shortTitle) == toLower(app)) {
        return shortTitle + " (" + minTag + ")";
    }
    return shortTitle + " - " + app + " (" + minTag + ")";
}

static std::string stripFieldCodes(const std::string& execStr) {
    std::string out;
    out.reserve(execStr.size());
    for (size_t i = 0; i < execStr.size(); ++i) {
        if (execStr[i] == '%' && i + 1 < execStr.size()) {
            if (execStr[i + 1] == '%') out.push_back('%');
            ++i;
            continue;
        }
        out.push_back(execStr[i]);
    }
    return trim(out);
}

static void runDetached(const std::string& cmd) {
    if (cmd.empty()) return;
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            // Ensure child apps always have ~/.local/bin, Flatpak exports, and XWayland DISPLAY even at early session autostart
            const char* curPath = std::getenv("PATH");
            std::string newPath = homeDir() + "/.local/bin:/var/lib/flatpak/exports/bin:/usr/local/bin:/usr/bin";
            if (curPath && *curPath) newPath += std::string(":") + curPath;
            setenv("PATH", newPath.c_str(), 1);
            const char* disp = std::getenv("DISPLAY");
            if ((!disp || !*disp) && access("/tmp/.X11-unix/X0", F_OK) == 0) {
                setenv("DISPLAY", ":0", 1);
            }
            execl("/bin/sh", "sh", "-c", cmd.c_str(), nullptr);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
}

static void writeOverlayFlag(bool open) {
    std::string flag = runtimeDir() + "/snowleopard-overlay-open";
    if (open) {
        std::ofstream out(flag);
        out << "dock\n";
    } else {
        std::error_code ec;
        fs::remove(flag, ec);
    }
}

static void closeOtherPopovers() {
    std::string rt = runtimeDir();
    for (const char* pf : {"snowleopard-arch-menu.pid", "snowleopard-app-menu.pid",
                           "snowleopard-volume-popover.pid", "snowleopard-calendar-popover.pid"}) {
        std::ifstream in(rt + "/" + pf);
        int pid = 0;
        if (in >> pid && pid > 1) kill(pid, SIGTERM);
    }
    for (const char* sk : {"snowleopard-downloads-fan.sock", "snowleopard-desktop.sock", "snowleopard-barmenu.sock"}) {
        std::string sp = rt + "/" + sk;
        std::error_code ec;
        if (!fs::exists(sp, ec)) continue;
        int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
        if (fd < 0) continue;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        const char* msg = "close";
        sendto(fd, msg, 5, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        close(fd);
    }
}

// ---------------------------------------------------------------------------
// Settings, Accent Palette & Locale
// ---------------------------------------------------------------------------

struct DockSettings {
    bool        darkMode           = false;
    bool        macosIcons         = true;
    std::string iconTheme          = "WhiteSur";
    std::string dockStyle          = "classic";
    bool        dockAutohide       = false;
    int         dockAutohideDelay  = 260;
    bool        dockHoverEffect    = true;
    int         dockGapClassic     = 1;
    std::string accentColor        = "#2080eb";
    std::string language           = "auto";
    std::string wallpaper          = "";
    std::string blurMode           = "static";
    std::string dockRenderMode     = "mipmap";
    int         animFpsLimit       = 0;
    bool        dockSearchPill     = false;
    bool        dockCycleWindows   = false;
    std::string dockMonitor        = "primary"; // "primary" | "cursor" | connector name (e.g. "DP-3")
    std::string primaryOutput      = "";
};

struct AccentPalette {
    double r = 0.125, g = 0.502, b = 0.922;
    double lr = 0.44, lg = 0.68, lb = 0.95;
    std::string base, light, mid, dark, rgba45;
};

static std::string hexStr(int r, int g, int b) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
    return buf;
}

static AccentPalette buildAccentPalette(const std::string& hexIn) {
    std::string h = trim(hexIn);
    if (!h.empty() && h[0] == '#') h = h.substr(1);
    int r = 32, g = 128, b = 235;
    if (h.size() == 6) {
        try {
            r = std::stoi(h.substr(0, 2), nullptr, 16);
            g = std::stoi(h.substr(2, 2), nullptr, 16);
            b = std::stoi(h.substr(4, 2), nullptr, 16);
        } catch (...) {}
    }
    auto mix = [](int c, int target, double t) -> int {
        return static_cast<int>(std::round(c + (target - c) * t));
    };
    AccentPalette p;
    p.r = r / 255.0; p.g = g / 255.0; p.b = b / 255.0;
    int lr = mix(r, 255, 0.36), lg = mix(g, 255, 0.36), lb = mix(b, 255, 0.36);
    p.lr = lr / 255.0; p.lg = lg / 255.0; p.lb = lb / 255.0;
    p.base   = hexStr(r, g, b);
    p.light  = hexStr(lr, lg, lb);
    p.mid    = hexStr(mix(r, 255, 0.14), mix(g, 255, 0.14), mix(b, 255, 0.14));
    p.dark   = hexStr(mix(r, 0, 0.22), mix(g, 0, 0.22), mix(b, 0, 0.22));
    char rbuf[64];
    std::snprintf(rbuf, sizeof(rbuf), "rgba(%d, %d, %d, 0.45)", r, g, b);
    p.rgba45 = rbuf;
    return p;
}

static std::string resolveLocaleCode(const DockSettings& st) {
    if (st.language == "pt_BR" || st.language == "en_US") return st.language;
    const char* lc = std::getenv("LC_ALL");
    const char* lg = std::getenv("LANG");
    std::string env = lc && *lc ? lc : (lg ? lg : "");
    if (toLower(env).rfind("pt", 0) == 0) return "pt_BR";
    std::error_code ec;
    if (fs::is_directory(homeDir() + "/Imagens", ec) && !fs::is_directory(homeDir() + "/Pictures", ec)) {
        return "pt_BR";
    }
    return "en_US";
}

static DockSettings loadSettings() {
    DockSettings s;
    std::ifstream in(homeDir() + "/.config/snowleopard/settings.json");
    if (!in) return s;
    try {
        json j;
        in >> j;
        s.darkMode          = j.value("dark_mode", false);
        s.macosIcons        = j.value("macos_icons", true);
        s.iconTheme         = "WhiteSur";
        s.dockStyle         = "classic";
        s.dockAutohide      = j.value("dock_autohide", false);
        s.dockAutohideDelay = j.value("dock_autohide_delay_ms", 260);
        s.dockHoverEffect   = j.value("dock_hover_effect", true);
        s.dockGapClassic    = j.value("dock_gap_classic", 1);
        s.accentColor       = j.value("accent_color", std::string("#2080eb"));
        s.language          = j.value("language", std::string("auto"));
        s.wallpaper         = j.value("wallpaper", std::string(""));
        s.blurMode          = j.value("blur_mode", std::string("static"));
        s.dockRenderMode    = j.value("dock_render_mode", std::string("mipmap"));
        s.animFpsLimit      = j.value("anim_fps_limit", 0);
        s.dockSearchPill    = j.value("dock_search_pill", false);
        s.dockCycleWindows  = j.value("dock_cycle_windows", false);
        s.dockMonitor       = j.value("dock_monitor", std::string("primary"));
        s.primaryOutput     = j.value("primary_output", std::string(""));
    } catch (...) {}
    return s;
}

static std::map<std::string, std::string> loadLocaleMap(const std::string& code) {
    std::map<std::string, std::string> m;
    std::ifstream in(homeDir() + "/.config/snowleopard/locales/" + code + ".json");
    if (!in) return m;
    try {
        json j;
        in >> j;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (it.value().is_string()) m[it.key()] = it.value().get<std::string>();
        }
    } catch (...) {}
    return m;
}

// ---------------------------------------------------------------------------
// Pinned Dock config + Desktop Metadata + Actions
// ---------------------------------------------------------------------------

struct PinnedItem {
    std::string name;
    std::string wclass;
    std::string icon;
    std::string exec;
};

static std::string dockJsonPath() { return homeDir() + "/.config/hypr/dock.json"; }

static std::vector<PinnedItem> loadPinnedConfig() {
    std::vector<PinnedItem> out;
    std::ifstream in(dockJsonPath());
    if (!in) return out;
    try {
        json j;
        in >> j;
        if (j.contains("pinned") && j["pinned"].is_array()) {
            for (const auto& it : j["pinned"]) {
                PinnedItem p;
                p.name   = it.value("name", std::string("App"));
                p.wclass = it.value("class", std::string(""));
                p.icon   = it.value("icon", std::string("application-x-executable"));
                p.exec   = it.value("exec", std::string(""));
                out.push_back(std::move(p));
            }
        }
    } catch (...) {}
    return out;
}

static void savePinnedConfig(const std::vector<PinnedItem>& pinned) {
    std::string path = dockJsonPath();
    fs::create_directories(fs::path(path).parent_path());
    json arr = json::array();
    for (const auto& p : pinned) {
        arr.push_back({{"name", p.name}, {"class", p.wclass}, {"icon", p.icon}, {"exec", p.exec}});
    }
    json root = {{"pinned", arr}};
    std::ofstream out(path);
    out << root.dump(4) << "\n";
}

struct DesktopInfo {
    std::string icon;
    std::string name;
    std::string exec;
};

static std::map<std::string, DesktopInfo> buildDesktopIconMap() {
    std::map<std::string, DesktopInfo> mapping;
    std::vector<std::string> dirs = {
        "/usr/share/applications",
        homeDir() + "/.local/share/applications",
        "/var/lib/flatpak/exports/share/applications",
    };
    for (const auto& d : dirs) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        for (const auto& entry : fs::directory_iterator(d, ec)) {
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            if (entry.path().extension() != ".desktop") continue;
            std::ifstream in(entry.path());
            if (!in) continue;
            bool inEntry = false;
            bool noDisplay = false;
            std::string name, icon, wmclass, execStr, line;
            while (std::getline(in, line)) {
                line = trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') { inEntry = (line == "[Desktop Entry]"); continue; }
                if (!inEntry) continue;
                auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string k = line.substr(0, eq), v = line.substr(eq + 1);
                if (k == "Name" && name.empty()) name = v;
                else if (k == "Icon" && icon.empty()) icon = v;
                else if (k == "StartupWMClass" && wmclass.empty()) wmclass = v;
                else if (k == "Exec" && execStr.empty()) execStr = stripFieldCodes(v);
                else if (k == "NoDisplay" && toLower(v) == "true") noDisplay = true;
            }
            if (!icon.empty() || !execStr.empty()) {
                std::string stem = toLower(entry.path().stem().string());
                DesktopInfo info{icon.empty() ? stem : icon, name.empty() ? stem : name, execStr};
                if (!noDisplay || mapping.find(stem) == mapping.end()) mapping[stem] = info;
                if (!wmclass.empty()) {
                    std::string wl = toLower(wmclass);
                    if (!noDisplay || mapping.find(wl) == mapping.end()) mapping[wl] = info;
                }
            }
        }
    }
    return mapping;
}

static std::string readProcCommLower(int pid) {
    if (pid <= 0) return "";
    std::ifstream in("/proc/" + std::to_string(pid) + "/comm");
    if (!in) return "";
    std::string s;
    std::getline(in, s);
    return toLower(trim(s));
}

static std::string friendlyAppNameFromClass(const std::string& rawClass) {
    std::string s = trim(rawClass);
    if (s.empty()) return "";
    // Remove prefixo reverse-DNS (ex.: com.ardia.browser -> browser ou org.mozilla.firefox -> firefox)
    auto dot = s.rfind('.');
    if (dot != std::string::npos && dot + 1 < s.size()) {
        std::string tail = s.substr(dot + 1);
        std::string lowTail = toLower(tail);
        if (lowTail != "app" && lowTail != "browser" && lowTail != "desktop") {
            s = tail;
        } else {
            auto prevDot = s.rfind('.', dot - 1);
            if (prevDot != std::string::npos && prevDot + 1 < dot) {
                s = s.substr(prevDot + 1, dot - prevDot - 1);
            }
        }
    }
    std::string out;
    bool capNext = true;
    for (char c : s) {
        if (c == '-' || c == '_') {
            out += ' ';
            capNext = true;
        } else {
            out += capNext ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
            capNext = false;
        }
    }
    return trim(out);
}

static const DesktopInfo* lookupDesktopInfo(const std::map<std::string, DesktopInfo>& desktopIcons,
                                            const std::string& k, int pid) {
    if (auto it = desktopIcons.find(k); it != desktopIcons.end()) return &it->second;
    auto dot = k.rfind('.');
    if (dot != std::string::npos && dot + 1 < k.size()) {
        if (auto it = desktopIcons.find(k.substr(dot + 1)); it != desktopIcons.end()) return &it->second;
    }
    auto dash = k.find('-');
    if (dash != std::string::npos && dash > 0) {
        if (auto it = desktopIcons.find(k.substr(0, dash)); it != desktopIcons.end()) return &it->second;
    }
    std::string comm = readProcCommLower(pid);
    if (!comm.empty()) {
        if (auto it = desktopIcons.find(comm); it != desktopIcons.end()) return &it->second;
        auto cdash = comm.find('-');
        if (cdash != std::string::npos && cdash > 0) {
            if (auto it = desktopIcons.find(comm.substr(0, cdash)); it != desktopIcons.end()) return &it->second;
        }
    }
    return nullptr;
}

struct DesktopAction {
    std::string label;
    std::string exec;
};

static std::vector<DesktopAction> findDesktopActions(const std::string& wclass, const std::string& appName) {
    std::vector<DesktopAction> actions;
    std::vector<std::string> dirs = {
        homeDir() + "/.local/share/applications",
        "/usr/local/share/applications",
        "/usr/share/applications",
        "/var/lib/flatpak/exports/share/applications",
    };
    std::string clLow = toLower(wclass);
    std::string nmLow = toLower(appName);
    std::vector<std::string> patterns;
    if (!clLow.empty()) {
        std::stringstream ss(clLow);
        std::string part;
        while (std::getline(ss, part, '|')) {
            part = trim(part);
            if (!part.empty()) patterns.push_back(part);
        }
    }
    std::string matchedFile;
    for (const auto& d : dirs) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        for (const auto& entry : fs::directory_iterator(d, ec)) {
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            if (entry.path().extension() != ".desktop") continue;
            std::string stem = toLower(entry.path().stem().string());
            bool hit = false;
            for (const auto& p : patterns) {
                if (stem == p || stem.find(p) != std::string::npos || p.find(stem) != std::string::npos) {
                    hit = true; break;
                }
            }
            if (!hit && !nmLow.empty() && (stem == nmLow || nmLow.find(stem) != std::string::npos)) hit = true;
            if (hit) { matchedFile = entry.path().string(); break; }
        }
        if (!matchedFile.empty()) break;
    }
    if (matchedFile.empty()) return actions;

    std::ifstream in(matchedFile);
    if (!in) return actions;
    std::string curSec, line;
    struct RawAct { std::string name, namePtBr, namePt, exec; };
    std::map<std::string, RawAct> rawMap;
    std::vector<std::string> order;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            curSec = line;
            if (curSec.rfind("[Desktop Action ", 0) == 0 && curSec.back() == ']') order.push_back(curSec);
            continue;
        }
        if (curSec.rfind("[Desktop Action ", 0) != 0) continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        auto& ra = rawMap[curSec];
        if (k == "Name") ra.name = v;
        else if (k == "Name[pt_BR]") ra.namePtBr = v;
        else if (k == "Name[pt]") ra.namePt = v;
        else if (k == "Exec") ra.exec = stripFieldCodes(v);
    }
    for (const auto& sec : order) {
        const auto& ra = rawMap[sec];
        std::string lbl = !ra.namePtBr.empty() ? ra.namePtBr : (!ra.namePt.empty() ? ra.namePt : ra.name);
        if (!lbl.empty() && !ra.exec.empty()) {
            actions.push_back(DesktopAction{lbl, ra.exec});
            if (actions.size() >= 6) break;
        }
    }
    return actions;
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

static int connectUnixSocket(const std::string& path) {
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    timeval tv{1, 500000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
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

static bool wayfireSendMsg(int fd, const json& payload) {
    std::string body = payload.dump();
    uint32_t len = static_cast<uint32_t>(body.size());
    return writeFull(fd, &len, 4) && writeFull(fd, body.data(), body.size());
}

static bool wayfireRecvMsg(int fd, json& out) {
    uint32_t len = 0;
    if (!readFull(fd, &len, 4) || len == 0 || len > 16 * 1024 * 1024) return false;
    std::string buf(len, '\0');
    if (!readFull(fd, buf.data(), len)) return false;
    try { out = json::parse(buf); return true; } catch (...) { return false; }
}

static json wayfireCall(const std::string& method, const json& data = json::object()) {
    int fd = connectUnixSocket(findWayfireSocket());
    if (fd < 0) return json();
    json req = {{"method", method}, {"data", data}}, resp;
    if (wayfireSendMsg(fd, req)) wayfireRecvMsg(fd, resp);
    close(fd);
    return resp;
}

struct WayfireClient {
    int64_t     wfId      = -1;
    int         pid       = -1;
    std::string address;
    std::string wclass;
    std::string title;
    std::string outputName;
    bool        minimized = false;
    bool        activated = false;
    int         gx = 0, gy = 0, gw = 0, gh = 0;
};

struct OutputGeom {
    int x = 0, y = 0, w = 1920, h = 1080;
};

static std::unordered_map<std::string, OutputGeom> queryWayfireOutputs() {
    std::unordered_map<std::string, OutputGeom> res;
    json outs = wayfireCall("window-rules/list-outputs");
    if (!outs.is_array()) return res;
    for (const auto& o : outs) {
        std::string name = o.value("name", std::string(""));
        if (name.empty()) continue;
        OutputGeom og;
        if (o.contains("geometry") && o["geometry"].is_object()) {
            const auto& g = o["geometry"];
            og.x = static_cast<int>(std::round(g.value("x", 0.0)));
            og.y = static_cast<int>(std::round(g.value("y", 0.0)));
            og.w = static_cast<int>(std::round(g.value("width", 1920.0)));
            og.h = static_cast<int>(std::round(g.value("height", 1080.0)));
        }
        res[name] = og;
    }
    return res;
}

static bool isDockPopupOrOverlay(const json& v, const std::string& appId, const std::string& title,
                                 bool minimized, int gw, int gh) {
    std::string role = toLower(v.value("role", std::string("toplevel")));
    if (!role.empty() && role != "toplevel") return true;

    std::string layer = toLower(v.value("layer", std::string("workspace")));
    if (!layer.empty() && layer != "workspace") return true;

    int64_t parentId = v.value("parent", static_cast<int64_t>(-1));
    if (parentId > 0) return true;

    if (v.contains("focusable") && v["focusable"].is_boolean() && !v["focusable"].get<bool>())
        return true;

    std::string lcApp = toLower(trim(appId));
    std::string lcTitle = toLower(trim(title));
    if (lcApp.empty() && lcTitle.empty()) return true;

    // Ignore tiny helper/dummy windows when not minimized
    if (!minimized && gw > 0 && gh > 0 && (gw <= 16 || gh <= 16)) return true;

    // Specific speech/dictation overlays that present as regular workspace toplevels
    // (e.g. Handy's "Recording" popup while speaking, keeping its main "Handy" window visible)
    if (lcApp == "handy" && (lcTitle == "recording" || lcTitle == "transcribing" || lcTitle == "overlay"))
        return true;

    return false;
}

static bool queryWayfireClients(std::string& activeAddrOut, std::vector<WayfireClient>& out) {
    out.clear();
    activeAddrOut.clear();
    json views = wayfireCall("window-rules/list-views");
    if (!views.is_array()) return false;
    for (const auto& v : views) {
        if (!v.value("mapped", false) || v.value("type", std::string()) != "toplevel") continue;
        WayfireClient wc;
        wc.wfId      = v.value("id", static_cast<int64_t>(-1));
        wc.pid       = v.value("pid", -1);
        wc.address   = std::to_string(wc.wfId);
        wc.wclass     = v.value("app-id", std::string(""));
        wc.title      = v.value("title", std::string(""));
        wc.outputName = v.value("output-name", std::string(""));
        wc.minimized  = v.value("minimized", false);
        wc.activated = v.value("activated", false);
        if (v.contains("geometry") && v["geometry"].is_object()) {
            const auto& g = v["geometry"];
            wc.gx = g.value("x", 0); wc.gy = g.value("y", 0);
            wc.gw = g.value("width", 0); wc.gh = g.value("height", 0);
        }
        if (isDockPopupOrOverlay(v, wc.wclass, wc.title, wc.minimized, wc.gw, wc.gh)) continue;
        if (wc.activated) activeAddrOut = wc.address;
        out.push_back(std::move(wc));
    }
    return true;
}

static bool classMatches(const std::string& pattern, const std::string& winClass) {
    if (pattern.empty() || winClass.empty()) return false;
    std::string wc = toLower(winClass);
    std::stringstream ss(pattern);
    std::string part;
    while (std::getline(ss, part, '|')) {
        part = toLower(trim(part));
        if (!part.empty() && (wc == part || wc.find(part) != std::string::npos)) return true;
    }
    return false;
}

static void setViewMinimizeTargetSync(int64_t wfId, int tx, int ty) {
    if (wfId < 0) return;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d,%d,%d,%d",
                  tx, ty, static_cast<int>(BASE_SZ), static_cast<int>(BASE_SZ));
    wayfireCall("window-rules/set-view-property",
                {{"id", wfId}, {"property", "minimize-target"}, {"value", std::string(buf)}});
}

static void focusOrRestoreWindow(int64_t wfId, bool wasMinimized) {
    if (wfId < 0) return;
    if (wasMinimized) wayfireCall("wm-actions/set-minimized", {{"view_id", wfId}, {"state", false}});
    wayfireCall("window-rules/focus-view", {{"id", wfId}});
}

static void minimizeWindow(int64_t wfId) {
    if (wfId >= 0) wayfireCall("wm-actions/set-minimized", {{"view_id", wfId}, {"state", true}});
}

static void closeWindow(int64_t wfId) {
    if (wfId >= 0) wayfireCall("window-rules/close-view", {{"id", wfId}});
}

// ---------------------------------------------------------------------------
// Cairo Icon & Miniature Thumbnail Surface Builders
// ---------------------------------------------------------------------------

static void drawSquircle(cairo_t* cr, double x, double y, double s, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + s - r, y + r, r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + s - r, y + s - r, r, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + r, y + s - r, r, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static void drawRRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::min(r, std::min(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static cairo_surface_t* pixbufToCairo(GdkPixbuf* pb) {
    GdkPixbuf* rgba = gdk_pixbuf_get_has_alpha(pb) ? static_cast<GdkPixbuf*>(g_object_ref(pb))
                                                   : gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);
    int w = gdk_pixbuf_get_width(rgba);
    int h = gdk_pixbuf_get_height(rgba);
    int rs = gdk_pixbuf_get_rowstride(rgba);
    const guchar* px = gdk_pixbuf_get_pixels(rgba);
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char* dst = cairo_image_surface_get_data(surf);
    int ds = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < h; ++y) {
        const guchar* sr = px + y * rs;
        uint32_t* dr = reinterpret_cast<uint32_t*>(dst + y * ds);
        for (int x = 0; x < w; ++x) {
            uint8_t r = sr[x * 4 + 0], g = sr[x * 4 + 1], b = sr[x * 4 + 2], a = sr[x * 4 + 3];
            if (a != 255) {
                r = static_cast<uint8_t>((r * a) / 255);
                g = static_cast<uint8_t>((g * a) / 255);
                b = static_cast<uint8_t>((b * a) / 255);
            }
            dr[x] = (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
                    (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }
    }
    cairo_surface_mark_dirty(surf);
    g_object_unref(rgba);
    return surf;
}

static GdkTexture* cairoSurfaceToTexture(cairo_surface_t* surf) {
    if (!surf) return nullptr;
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int st = cairo_image_surface_get_stride(surf);
    GBytes* bytes = g_bytes_new(cairo_image_surface_get_data(surf), static_cast<gsize>(st * h));
    GdkTexture* tex = gdk_memory_texture_new(w, h, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, bytes, st);
    g_bytes_unref(bytes);
    return tex;
}

static bool iconAlreadyHasPlate(const std::string& path, GdkPixbuf* pb) {
    if (path.find("WhiteSur") != std::string::npos ||
        path.find("MacOS-3D") != std::string::npos ||
        path.find("snowleopard-") != std::string::npos) {
        return true;
    }
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    if (w < 16 || h < 16) return false;
    int ch = gdk_pixbuf_get_n_channels(pb);
    if (ch < 4) return true;
    int rs = gdk_pixbuf_get_rowstride(pb);
    const guchar* px = gdk_pixbuf_get_pixels(pb);
    const std::pair<int, int> pts[] = {
        {22, 22}, {78, 22}, {22, 78}, {78, 78},
        {50, 16}, {50, 84}, {16, 50}, {84, 50},
    };
    int opaque = 0;
    for (auto [fx, fy] : pts) {
        if (px[((h * fy) / 100) * rs + ((w * fx) / 100) * ch + 3] > 200) ++opaque;
    }
    return opaque >= 7;
}

static std::string resolveIconFile(GtkIconTheme* theme, const std::string& iconName, const std::string& fallback = "application-x-executable") {
    std::string h = homeDir();
    for (const std::string& cand : {iconName, fallback}) {
        if (cand.empty()) continue;
        std::error_code ec;
        if (fs::is_regular_file(cand, ec)) return cand;
        std::string customSvg = h + "/.local/share/icons/" + cand + ".svg";
        if (fs::is_regular_file(customSvg, ec)) return customSvg;
        if (theme && gtk_icon_theme_has_icon(theme, cand.c_str())) {
            GtkIconPaintable* p = gtk_icon_theme_lookup_icon(
                theme, cand.c_str(), nullptr, 128, 1, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0));
            if (p) {
                GFile* gf = gtk_icon_paintable_get_file(p);
                std::string res;
                if (gf) {
                    char* fp = g_file_get_path(gf);
                    if (fp) { res = fp; g_free(fp); }
                    g_object_unref(gf);
                }
                g_object_unref(p);
                if (!res.empty()) return res;
            }
        }
    }
    return "";
}

static GtkIconTheme* makeIconTheme(const std::string& /*themeName*/, bool darkMode) {
    GtkIconTheme* th = gtk_icon_theme_new();
    std::string h = homeDir();
    const char* cpaths[] = { (h + "/.local/share/icons").c_str(), "/usr/share/icons", "/usr/share/pixmaps", nullptr };
    std::string p0 = h + "/.local/share/icons";
    cpaths[0] = p0.c_str();
    gtk_icon_theme_set_search_path(th, cpaths);
    std::string chosen = darkMode ? "WhiteSur-dark" : "WhiteSur-light";
    gtk_icon_theme_set_theme_name(th, chosen.c_str());
    return th;
}

static bool isNativeMacosThemeIcon(const std::string& path) {
    return path.find("WhiteSur") != std::string::npos ||
           path.find("MacOS-3D") != std::string::npos ||
           path.find("snowleopard-") != std::string::npos;
}

static cairo_user_data_key_t kIconMipKey{};

struct IconMipPair {
    int sf = 1;
    cairo_surface_t* rest46 = nullptr; // Pre-filtered ONCE with CAIRO_FILTER_BEST at resting size (46*sf px)
    cairo_surface_t* zoom70 = nullptr; // Pre-filtered ONCE with CAIRO_FILTER_BEST at peak hover (70*sf px)
};

static void destroyIconMipPair(void* p) {
    auto* m = static_cast<IconMipPair*>(p);
    if (!m) return;
    if (m->rest46) cairo_surface_destroy(m->rest46);
    if (m->zoom70) cairo_surface_destroy(m->zoom70);
    delete m;
}

static cairo_surface_t* prefilterIconMip(cairo_surface_t* src, int logicalSz, int sf) {
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    if (sw <= 0 || sh <= 0) return nullptr;
    int pxSz = std::max(1, logicalSz * std::max(1, sf));
    cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pxSz, pxSz);
    cairo_t* cr = cairo_create(out);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    double sc = double(pxSz) / double(std::max(sw, sh));
    double dw = sw * sc, dh = sh * sc;
    cairo_translate(cr, (pxSz - dw) * 0.5, (pxSz - dh) * 0.5);
    cairo_scale(cr, sc, sc);
    cairo_set_source_surface(cr, src, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_set_device_scale(out, std::max(1, sf), std::max(1, sf));
    return out;
}

static IconMipPair* getOrBuildIconMips(cairo_surface_t* src, int sf) {
    if (!src) return nullptr;
    sf = std::max(1, sf);
    if (auto* existing = static_cast<IconMipPair*>(cairo_surface_get_user_data(src, &kIconMipKey))) {
        if (existing->sf == sf) return existing;
    }
    auto* m = new IconMipPair();
    m->sf = sf;
    m->rest46 = prefilterIconMip(src, static_cast<int>(BASE_SZ), sf);
    m->zoom70 = prefilterIconMip(src, static_cast<int>(MAX_SZ), sf);
    cairo_surface_set_user_data(src, &kIconMipKey, m, destroyIconMipPair);
    return m;
}

static cairo_surface_t* buildDockIconSurface(GtkIconTheme* theme, const std::string& iconName, const std::string& fallback,
                                             bool macosIcons, bool darkMode, int hi = 140, bool skipPlate = false) {
    std::string effectiveIcon = iconName;
    bool forceDarkFolderPlate = false;
    if (darkMode) {
        if (effectiveIcon.find("snowleopard-launchpad.svg") != std::string::npos) {
            std::string darkLp = homeDir() + "/.local/share/icons/snowleopard-launchpad-dark.svg";
            std::error_code ec;
            if (fs::is_regular_file(darkLp, ec)) effectiveIcon = darkLp;
        } else if (effectiveIcon == "system-file-manager" && macosIcons && !skipPlate) {
            effectiveIcon = "folder";
            forceDarkFolderPlate = true;
        }
    }

    std::string fp = resolveIconFile(theme, effectiveIcon, fallback);
    if (fp.empty()) return nullptr;
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_size(fp.c_str(), hi, hi, &err);
    if (!pb) { if (err) g_error_free(err); return nullptr; }

    // Match WhiteSur squircle footprint (~79% of canvas) so standardized plates
    // align pixel-for-pixel in size with WhiteSur icons (Kitty, VLC, VS Code, Zen, etc.)
    double pad = std::max(4.0, hi * 0.105);
    double s = hi - 2.0 * pad;
    double rad = s * 0.225;

    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, hi, hi);
    cairo_t* cr = cairo_create(surf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    bool nativeStyled = !forceDarkFolderPlate && isNativeMacosThemeIcon(fp);
    bool opaqueSquare = !forceDarkFolderPlate && iconAlreadyHasPlate(fp, pb);
    bool addPlate = forceDarkFolderPlate || (macosIcons && !skipPlate && !nativeStyled);
    cairo_surface_t* isurf = pixbufToCairo(pb);
    int iw = gdk_pixbuf_get_width(pb), ih = gdk_pixbuf_get_height(pb);

    if (addPlate) {
        drawSquircle(cr, pad, pad + hi * 0.025, s, rad);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.22);
        cairo_fill(cr);

        if (opaqueSquare) {
            // Icon already has its own full-bleed squircle/plate (e.g. Helium, Zen, etc.):
            // crop any outer transparent margin and clip cleanly to our squircle WITHOUT a white plate/ring!
            int ch = gdk_pixbuf_get_n_channels(pb);
            int rs = gdk_pixbuf_get_rowstride(pb);
            const guchar* px = gdk_pixbuf_get_pixels(pb);
            int minX = iw, maxX = -1, minY = ih, maxY = -1;
            if (ch >= 4) {
                for (int y = 0; y < ih; ++y) {
                    const guchar* row = px + y * rs;
                    for (int x = 0; x < iw; ++x) {
                        if (row[x * ch + 3] > 28) {
                            if (x < minX) minX = x;
                            if (x > maxX) maxX = x;
                            if (y < minY) minY = y;
                            if (y > maxY) maxY = y;
                        }
                    }
                }
            }
            if (maxX < minX || maxY < minY) { minX = 0; minY = 0; maxX = iw - 1; maxY = ih - 1; }
            int bw = std::max(1, maxX - minX + 1);
            int bh = std::max(1, maxY - minY + 1);
            // Slightly overscale by ~2% so antialiasing edges of the source rounded corners never leak gaps
            double sc = std::max(s / double(bw), s / double(bh)) * 1.02;
            double dw = bw * sc, dh = bh * sc;

            cairo_save(cr);
            drawSquircle(cr, pad, pad, s, rad);
            cairo_clip(cr);
            cairo_translate(cr, pad + (s - dw) * 0.5 - minX * sc, pad + (s - dh) * 0.5 - minY * sc);
            cairo_scale(cr, sc, sc);
            cairo_set_source_surface(cr, isurf, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint(cr);
            cairo_restore(cr);
        } else {
            drawSquircle(cr, pad, pad, s, rad);
            cairo_pattern_t* grad = cairo_pattern_create_linear(0, pad, 0, pad + s);
            if (darkMode) {
                cairo_pattern_add_color_stop_rgba(grad, 0.0, 0.30, 0.30, 0.30, 0.99);
                cairo_pattern_add_color_stop_rgba(grad, 1.0, 0.16, 0.16, 0.16, 0.99);
            } else {
                cairo_pattern_add_color_stop_rgba(grad, 0.0, 0.99, 0.99, 1.0, 0.98);
                cairo_pattern_add_color_stop_rgba(grad, 1.0, 0.91, 0.93, 0.96, 0.98);
            }
            cairo_set_source(cr, grad);
            cairo_fill(cr);
            cairo_pattern_destroy(grad);

            double innerPad = s * 0.14;
            double avail = s - 2.0 * innerPad;
            double sc = std::min(avail / std::max(1, iw), avail / std::max(1, ih));
            double dw = iw * sc, dh = ih * sc;
            cairo_save(cr);
            drawSquircle(cr, pad, pad, s, rad);
            cairo_clip(cr);
            cairo_translate(cr, pad + (s - dw) * 0.5, pad + (s - dh) * 0.5);
            cairo_scale(cr, sc, sc);
            cairo_set_source_surface(cr, isurf, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint(cr);
            cairo_restore(cr);

            drawSquircle(cr, pad + 0.8, pad + 0.8, s - 1.6, std::max(1.0, rad - 0.8));
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, darkMode ? 0.16 : 0.65);
            cairo_set_line_width(cr, 1.8);
            cairo_stroke(cr);
        }
    } else {
        double target = skipPlate ? (hi * 0.94) : (nativeStyled ? (hi * 0.91) : s);
        double sc = std::min(target / std::max(1, iw), target / std::max(1, ih));
        double dw = iw * sc, dh = ih * sc;
        cairo_save(cr);
        cairo_translate(cr, (hi - dw) * 0.5, (hi - dh) * 0.5);
        cairo_scale(cr, sc, sc);
        cairo_set_source_surface(cr, isurf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_restore(cr);
    }

    cairo_surface_destroy(isurf);
    g_object_unref(pb);
    cairo_destroy(cr);
    return surf;
}

static cairo_surface_t* buildMinimizedThumbSurface(GdkPixbuf* winPb, cairo_surface_t* badgeSurf, bool darkMode, int hi = 140) {
    if (!winPb) return nullptr;
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, hi, hi);
    cairo_t* cr = cairo_create(surf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    int pw = gdk_pixbuf_get_width(winPb), ph = gdk_pixbuf_get_height(winPb);
    double aspect = static_cast<double>(pw) / std::max(1, ph);
    double cardW = hi * 0.90;
    double cardH = std::min(hi * 0.80, std::max(hi * 0.56, cardW / std::max(0.8, std::min(2.0, aspect))));
    double cx = (hi - cardW) * 0.5;
    double cy = (hi - cardH) * 0.5 - hi * 0.04;
    double rad = hi * 0.12;

    drawRRect(cr, cx, cy + hi * 0.05, cardW, cardH, rad);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.34);
    cairo_fill(cr);

    cairo_surface_t* wsurf = pixbufToCairo(winPb);
    cairo_save(cr);
    drawRRect(cr, cx, cy, cardW, cardH, rad);
    cairo_clip(cr);

    double sx = cardW / std::max(1, pw), sy = cardH / std::max(1, ph);
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_scale(cr, sx, sy);
    cairo_set_source_surface(cr, wsurf, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_restore(cr);

    double barH = hi * 0.12;
    cairo_pattern_t* barGrad = cairo_pattern_create_linear(0, cy, 0, cy + barH);
    if (darkMode) {
        cairo_pattern_add_color_stop_rgba(barGrad, 0.0, 0.26, 0.26, 0.26, 0.92);
        cairo_pattern_add_color_stop_rgba(barGrad, 1.0, 0.17, 0.17, 0.17, 0.92);
    } else {
        cairo_pattern_add_color_stop_rgba(barGrad, 0.0, 0.92, 0.94, 0.97, 0.92);
        cairo_pattern_add_color_stop_rgba(barGrad, 1.0, 0.80, 0.83, 0.89, 0.92);
    }
    cairo_set_source(cr, barGrad);
    cairo_rectangle(cr, cx, cy, cardW, barH);
    cairo_fill(cr);
    cairo_pattern_destroy(barGrad);

    double dy = cy + barH * 0.5, dr = hi * 0.028;
    cairo_set_source_rgb(cr, 1.0, 0.37, 0.34); cairo_arc(cr, cx + hi * 0.09, dy, dr, 0, 2 * M_PI); cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.99, 0.74, 0.18); cairo_arc(cr, cx + hi * 0.17, dy, dr, 0, 2 * M_PI); cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.16, 0.79, 0.25); cairo_arc(cr, cx + hi * 0.25, dy, dr, 0, 2 * M_PI); cairo_fill(cr);
    cairo_restore(cr);
    cairo_surface_destroy(wsurf);

    drawRRect(cr, cx, cy, cardW, cardH, rad);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.72);
    cairo_set_line_width(cr, 2.2);
    cairo_stroke(cr);

    if (badgeSurf) {
        int bw = cairo_image_surface_get_width(badgeSurf);
        int bh = cairo_image_surface_get_height(badgeSurf);
        double badgeSize = hi * 0.40;
        double bx = hi - badgeSize - hi * 0.02;
        double by = hi - badgeSize - hi * 0.02;
        double bsc = badgeSize / std::max(1, std::max(bw, bh));
        cairo_save(cr);
        cairo_translate(cr, bx, by);
        cairo_scale(cr, bsc, bsc);
        cairo_set_source_surface(cr, badgeSurf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_restore(cr);
    }

    cairo_destroy(cr);
    return surf;
}

// ---------------------------------------------------------------------------
// Popover CSS
// ---------------------------------------------------------------------------

static std::string buildPopoverCss(bool darkMode, const std::string& accentHex) {
    AccentPalette pal = buildAccentPalette(accentHex);
    std::ostringstream os;
    os << R"CSS(
window.dock-win {
    background: transparent;
    font-family: "Adwaita Sans", "Inter", sans-serif;
}
drawingarea:drop(active), *:drop(active) {
    box-shadow: none;
    outline: none;
    border: none;
}
.ctx-menu-box { padding: 5px 4px; min-width: 195px; }
button.ctx-item {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 5px 10px;
    margin: 1px 0;
    font-size: 12.5px;
    font-weight: 500;
}
separator.ctx-sep { min-height: 1px; margin: 4px 6px; }
)CSS";
    os << ".ctx-menu-box:not(.ctx-settling) button.ctx-item:hover { background: linear-gradient(to bottom, "
       << pal.light << " 0%, " << pal.mid << " 48%, " << pal.base << " 52%, " << pal.dark
       << " 100%); border-color: " << pal.rgba45 << "; color: #ffffff; }\n";
    os << R"CSS(
.ctx-menu-box:not(.ctx-settling) button.ctx-item.danger:hover {
    background: linear-gradient(to bottom, #ff7b72 0%, #e03e36 100%);
    border-color: rgba(150, 25, 25, 0.5);
    color: #ffffff;
}
)CSS";
    if (darkMode) {
        os << R"CSS(
popover.dock-popover > contents {
    background: linear-gradient(to bottom, #2c2c2c, #1f1f1f);
    border: 1px solid rgba(255, 255, 255, 0.14);
    border-radius: 11px;
    box-shadow: 0 14px 36px rgba(0, 0, 0, 0.54);
    color: #f0f0f0;
    padding: 2px;
}
popover.dock-popover > arrow {
    background-color: #1f1f1f;
    background-image: none;
    border: 1px solid rgba(255, 255, 255, 0.14);
}
button.ctx-item { color: #f0f0f0; }
.ctx-title { color: #9e9e9e; font-size: 11px; font-weight: 700; padding: 3px 10px 4px 10px; }
separator.ctx-sep { background: rgba(255, 255, 255, 0.12); }
)CSS";
    } else {
        os << R"CSS(
popover.dock-popover > contents {
    background: linear-gradient(to bottom, #f4f7fc, #e4ebf5);
    border: 1px solid #d0dae8;
    border-radius: 11px;
    box-shadow: 0 12px 32px rgba(0, 0, 0, 0.34);
    color: #181c24;
    padding: 2px;
}
popover.dock-popover > arrow {
    background-color: #e4ebf5;
    background-image: none;
    border: 1px solid #d0dae8;
}
button.ctx-item { color: #181c24; }
.ctx-title { color: #546072; font-size: 11px; font-weight: 700; padding: 3px 10px 4px 10px; }
separator.ctx-sep { background: rgba(25, 38, 56, 0.14); }
)CSS";
    }
    return os.str();
}

// ---------------------------------------------------------------------------
// Dock Item Model (Pure Data — Zero Child GtkWidgets!)
// ---------------------------------------------------------------------------

struct CtxAction {
    std::string label;
    std::function<void()> cb;
    bool isDanger = false;
};

struct DockItem {
    bool                     isSeparator = false;
    bool                     isDownloads = false;
    bool                     isSearchPill = false;
    std::string              name;
    std::string              bounceKey;
    cairo_surface_t*         surf        = nullptr; // owned (refcounted via cairo_surface_reference)
    bool                     running     = false;
    bool                     focused     = false;
    bool                     minimized   = false;
    int                      pinnedIdx   = -1;
    int64_t                  primaryWfId = -1;
    std::vector<std::string> addrs;
    std::function<void()>    onClick;
    std::function<void()>    onMiddleClick;
    std::vector<CtxAction>   ctxActions;

    // Subpixel float layout & animation state (double precision!)
    std::string              animId;
    double                   slotScale   = 1.0; // smooth 0..1 appear/disappear expansion
    bool                     closing     = false;
    double                   curSize     = BASE_SZ;
    double                   targetSize  = BASE_SZ;
    double                   hoverAlpha  = 0.0; // smooth hover highlight alpha (0..1)
    double                   drawX       = 0.0; // rendered left X inside canvas
    double                   drawY       = 0.0; // rendered top Y inside canvas
    double                   drawW       = BASE_SZ;
    double                   restCenterX = 0.0; // nominal resting center X inside canvas
};

// ---------------------------------------------------------------------------
// SnowLeopardDock (Fixed-Surface Subpixel Cairo Engine)
// ---------------------------------------------------------------------------

class SnowLeopardDock {
public:
    GtkWidget*      window     = nullptr;
    GtkWidget*      canvas     = nullptr;
    GtkCssProvider* cssProv    = nullptr;
    GtkIconTheme*   theme      = nullptr;

    DockSettings    settings;
    AccentPalette   palette;
    std::string     langCode;
    std::map<std::string, std::string> loc;
    std::vector<PinnedItem>            pinned;
    std::map<std::string, DesktopInfo> desktopIcons;

    std::vector<DockItem>              items;
    std::unordered_map<std::string, cairo_surface_t*> iconSurfCache;

    std::string                        lastStructSig;
    bool                               hasBuiltOnce = false;
    std::string                        lastActiveAddr;
    std::unordered_map<std::string, int64_t> lastFocusedByApp;
    std::vector<WayfireClient>         lastClients;
    std::vector<int64_t>               minOrder;
    bool                               hasIconKey = false;
    bool                               lastDark = false, lastMacos = true;
    std::string                        lastIconTheme;

    // Thumbnails cache
    struct ThumbGeom { int x = 0, y = 0, w = 0, h = 0; };
    std::mutex                              thumbMtx;
    std::unordered_map<int64_t, GdkPixbuf*> windowThumbs;
    std::unordered_map<int64_t, int64_t>    thumbCaptureUs;
    std::unordered_map<int64_t, uint64_t>   thumbGen;
    std::unordered_map<int64_t, int64_t>    viewAnimEndUs;
    std::unordered_map<int64_t, ThumbGeom>  lastClientGeom;
    std::set<int64_t>                       minimizedThumbIds;
    std::set<int64_t>                       seenVisibleIds;
    bool                                    seenVisibleInit   = false;
    std::atomic<bool>                       thumbBusy{false};
    guint                                   pendingThumbTimer = 0;
    int64_t                                 pendingThumbWfId  = -1;

    // Fixed surface & subpixel animation state
    int         fixedWinW      = 920;
    double      curShelfLeft   = 0.0;
    double      curShelfW      = 700.0;
    double      restShelfW     = 700.0;
    int         lastInputX     = -1;
    int         lastInputY     = -1;
    int         lastInputW     = -1;
    int         lastInputH     = -1;

    // Pointer & hover state
    bool        pointerInside  = false;
    double      pointerX       = -1000.0;
    double      pointerY       = -1000.0;
    int         hoveredItem    = -1;
    int         pressedItem    = -1;
    double      labelAlpha     = 0.0;
    int         labelItem      = -1;
    bool        popoverOpen    = false;
    bool        hoverFrozen    = false;
    int         draggingPinIdx = -1;
    guint       tickId         = 0;
    gint64      lastTickUs     = 0;
    gint64      lastDrawUs     = 0;

    // Static wallpaper blur cache (0% Wayfire GPU blur overhead during games/video!)
    cairo_surface_t* staticBlurSurf     = nullptr;
    cairo_surface_t* staticBlurNextSurf = nullptr;
    double           blurFadeAlpha      = 0.0;
    guint            blurFadeTick       = 0;
    gint64           blurFadeStartUs    = 0;
    gint64           blurFadeLastUs     = 0;
    std::string      activeBlurWpOverride;
    std::string      cachedBlurWp;
    int              cachedBlurMonW = 0;
    int              cachedBlurMonH = 0;
    int              cachedBlurStripH = 0;

    struct BounceState {
        gint64 startUs    = 0;
        gint64 endUs      = 0;
        bool   continuous = false;
    };
    std::unordered_map<std::string, BounceState> bounces;

    // Fullscreen & Auto-hide
    bool        fullscreenHidden = false;
    bool        ahHidden         = false;
    guint       ahShowTid      = 0;
    guint       ahHideTid      = 0;
    guint       ahAnimId       = 0;
    double      ahCurMargin    = 0.0;
    double      ahFrom         = 0.0;
    double      ahTo           = 0.0;
    gint64      ahStartUs      = 0;

    // Sync & threads
    bool               syncQueued    = false;
    bool               targetsQueued = false;
    std::atomic<bool>  stopping{false};
    std::thread        ipcWatchThread;
    std::thread        dgramThread;

    GdkMonitor* findMonitorByConnector(const std::string& target) const {
        if (target.empty()) return nullptr;
        GdkDisplay* dpy = gdk_display_get_default();
        if (!dpy) return nullptr;
        GListModel* mons = gdk_display_get_monitors(dpy);
        if (!mons) return nullptr;
        guint n = g_list_model_get_n_items(mons);
        for (guint i = 0; i < n; ++i) {
            GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
            if (!m) continue;
            const char* conn = gdk_monitor_get_connector(m);
            if (conn && target == conn) return m;
            g_object_unref(m);
        }
        return nullptr;
    }

    GdkMonitor* primaryMonitor() const {
        // 1. Honor explicit dock_monitor preference ("cursor" or connector name)
        if (settings.dockMonitor == "cursor") {
            json cp = wayfireCall("window-rules/get_cursor_position");
            json outs = wayfireCall("window-rules/list-outputs");
            if (cp.is_object() && cp.contains("pos") && cp["pos"].is_object() && outs.is_array()) {
                double cx = cp["pos"].value("x", -1.0);
                double cy = cp["pos"].value("y", -1.0);
                for (const auto& o : outs) {
                    if (!o.is_object() || !o.contains("geometry")) continue;
                    const auto& g = o["geometry"];
                    double ox = g.value("x", 0.0), oy = g.value("y", 0.0);
                    double ow = g.value("width", 0.0), oh = g.value("height", 0.0);
                    if (cx >= ox && cx < ox + ow && cy >= oy && cy < oy + oh) {
                        if (GdkMonitor* m = findMonitorByConnector(o.value("name", std::string("")))) return m;
                    }
                }
            }
        } else if (!settings.dockMonitor.empty() && settings.dockMonitor != "primary") {
            if (GdkMonitor* m = findMonitorByConnector(settings.dockMonitor)) return m;
        }
        // 2. Configured primary_output
        if (!settings.primaryOutput.empty()) {
            if (GdkMonitor* m = findMonitorByConnector(settings.primaryOutput)) return m;
        }
        // 3. Fallback: DP-3 or leftmost output
        GdkDisplay* dpy = gdk_display_get_default();
        if (!dpy) return nullptr;
        GListModel* mons = gdk_display_get_monitors(dpy);
        if (!mons) return nullptr;
        guint n = g_list_model_get_n_items(mons);
        GdkMonitor* best = nullptr;
        int bestX = INT32_MAX;
        for (guint i = 0; i < n; ++i) {
            GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
            if (!m) continue;
            const char* conn = gdk_monitor_get_connector(m);
            if (conn && std::strcmp(conn, "DP-3") == 0) {
                if (best) g_object_unref(best);
                return m;
            }
            GdkRectangle r{};
            gdk_monitor_get_geometry(m, &r);
            if (r.x < bestX) {
                bestX = r.x;
                if (best) g_object_unref(best);
                best = m;
            } else {
                g_object_unref(m);
            }
        }
        return best;
    }

    void pinToPrimaryMonitor() const {
        if (!window || !gtk_layer_is_supported()) return;
        if (GdkMonitor* pm = primaryMonitor()) {
            gtk_layer_set_monitor(GTK_WINDOW(window), pm);
            g_object_unref(pm);
        }
    }

    int screenWidth() const {
        if (GdkMonitor* m = primaryMonitor()) {
            GdkRectangle rect{};
            gdk_monitor_get_geometry(m, &rect);
            g_object_unref(m);
            if (rect.width > 0) return rect.width;
        }
        return 1920;
    }

    int screenHeight() const {
        if (GdkMonitor* m = primaryMonitor()) {
            GdkRectangle rect{};
            gdk_monitor_get_geometry(m, &rect);
            g_object_unref(m);
            if (rect.height > 0) return rect.height;
        }
        return 1080;
    }

    std::string t(const std::string& key, const std::string& defVal) const {
        auto it = loc.find(key);
        return (it != loc.end()) ? it->second : defVal;
    }

    int baseBottomMargin() const { return 0; }
    int shelfPillHeight() const  { return 58; }
    double sidePad() const       { return 28.0; }

    int hiddenBottomMargin() const { return -(FIXED_WIN_H - 4); }

    void clearIconCache() {
        for (auto& kv : iconSurfCache) {
            if (kv.second) cairo_surface_destroy(kv.second);
        }
        iconSurfCache.clear();
    }

    void clearItems() {
        for (auto& it : items) {
            if (it.surf) cairo_surface_destroy(it.surf);
        }
        items.clear();
    }

    cairo_surface_t* getCachedIconSurf(const std::string& iconName, const std::string& fallback, bool skipPlate = false) {
        std::string key = iconName + "|" + fallback + "|" + (skipPlate ? "1" : "0") + "|" +
                          (settings.macosIcons ? "m" : "r") + "|" + (settings.darkMode ? "d" : "l");
        auto it = iconSurfCache.find(key);
        if (it != iconSurfCache.end()) {
            return it->second ? cairo_surface_reference(it->second) : nullptr;
        }
        cairo_surface_t* s = buildDockIconSurface(theme, iconName, fallback, settings.macosIcons, settings.darkMode, 140, skipPlate);
        if (s) {
            iconSurfCache[key] = s;
            return cairo_surface_reference(s);
        }
        return nullptr;
    }

    cairo_surface_t* getMinimizedThumbSurf(int64_t wfId, const std::string& iconName, const std::string& fallback) {
        GdkPixbuf* pb = nullptr;
        {
            std::lock_guard<std::mutex> lk(thumbMtx);
            auto it = windowThumbs.find(wfId);
            if (it != windowThumbs.end() && it->second) pb = static_cast<GdkPixbuf*>(g_object_ref(it->second));
        }
        if (!pb) return getCachedIconSurf(iconName, fallback, false);
        cairo_surface_t* badge = getCachedIconSurf(iconName, fallback, false);
        cairo_surface_t* thumb = buildMinimizedThumbSurface(pb, badge, settings.darkMode, 140);
        if (badge) cairo_surface_destroy(badge);
        g_object_unref(pb);
        return thumb ? thumb : getCachedIconSurf(iconName, fallback, false);
    }

    void applyCss() {
        palette = buildAccentPalette(settings.accentColor);
        std::string css = buildPopoverCss(settings.darkMode, settings.accentColor);
        gtk_css_provider_load_from_string(cssProv, css.c_str());
    }

    bool checkFullscreenOnPrimary() const {
        json outputs = wayfireCall("window-rules/list-outputs");
        json views = wayfireCall("window-rules/list-views");
        if (!outputs.is_array() || !views.is_array()) return fullscreenHidden;

        int64_t primaryOutId = -1;
        int outW = screenWidth();
        int outH = screenHeight();
        double bestX = 1e18;
        for (const auto& o : outputs) {
            std::string name = o.value("name", std::string(""));
            int64_t oid = o.value("id", static_cast<int64_t>(-1));
            double gx = 0.0, gw = 1920.0, gh = 1080.0;
            if (o.contains("geometry") && o["geometry"].is_object()) {
                gx = o["geometry"].value("x", 0.0);
                gw = o["geometry"].value("width", 1920.0);
                gh = o["geometry"].value("height", 1080.0);
            }
            if (name == "DP-3") {
                primaryOutId = oid;
                outW = static_cast<int>(std::round(gw));
                outH = static_cast<int>(std::round(gh));
                break;
            }
            if (gx < bestX) {
                bestX = gx;
                primaryOutId = oid;
                outW = static_cast<int>(std::round(gw));
                outH = static_cast<int>(std::round(gh));
            }
        }
        if (primaryOutId < 0) return false;

        for (const auto& v : views) {
            if (!v.value("mapped", false)) continue;
            if (v.value("minimized", false)) continue;
            std::string vtype = toLower(v.value("type", std::string("")));
            if (vtype != "toplevel") continue;
            std::string layer = toLower(v.value("layer", std::string("workspace")));
            if (!layer.empty() && layer != "workspace") continue;
            int64_t oid = v.value("output-id", static_cast<int64_t>(-1));
            if (oid != primaryOutId) continue;

            double gx = 0.0, gy = 0.0, gw = 0.0, gh = 0.0;
            if (v.contains("geometry") && v["geometry"].is_object()) {
                gx = v["geometry"].value("x", 0.0);
                gy = v["geometry"].value("y", 0.0);
                gw = v["geometry"].value("width", 0.0);
                gh = v["geometry"].value("height", 0.0);
            }
            // Must be on the currently visible workspace of primary output
            double cx = gx + gw * 0.5;
            double cy = gy + gh * 0.5;
            if (gw <= 0.0 || gh <= 0.0 || cx < 0.0 || cx >= outW || cy < 0.0 || cy >= outH) continue;

            if (v.value("fullscreen", false)) return true;
            // Borderless-fullscreen games/apps (e.g. XWayland/Wine/PengVIn) covering full monitor
            if (gx <= 2.0 && gy <= 2.0 && gw >= outW - 4.0 && gh >= outH - 4.0) return true;
        }
        return false;
    }

    void setFullscreenHidden(bool hidden) {
        if (hidden == fullscreenHidden) return;
        fullscreenHidden = hidden;
        if (hidden) {
            if (ahShowTid) { g_source_remove(ahShowTid); ahShowTid = 0; }
            if (ahHideTid) { g_source_remove(ahHideTid); ahHideTid = 0; }
            if (ahAnimId)  { g_source_remove(ahAnimId);  ahAnimId  = 0; }
            pointerInside = false;
            hoveredItem = -1;
            labelItem = -1;
            labelAlpha = 0.0;
            pressedItem = -1;
            if (gtk_layer_is_supported() && window) {
                gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_BOTTOM);
                // NEVER change exclusive_zone or bottom margin when dock is fixed (not autohide):
                // Wayfire calculates workarea from exclusive_zone + margin, and emitting workarea_changed
                // causes the grid plugin to snap maximized apps right back out of fullscreen!
                // Fullscreen windows already cover the entire output ignoring exclusive_zone,
                // and the dock is already 100% invisible via BOTTOM layer + CLEAR draw + empty input region.
                if (settings.dockAutohide) {
                    gtk_layer_set_margin(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_BOTTOM, hiddenBottomMargin());
                }
            }
            updateInputRegion(true);
            if (canvas) gtk_widget_queue_draw(canvas);
        } else {
            if (gtk_layer_is_supported() && window) {
                gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_OVERLAY);
            }
            applyLayerMargins();
            if (canvas) gtk_widget_queue_draw(canvas);
            if (window) {
                if (GdkSurface* s = gtk_native_get_surface(GTK_NATIVE(window))) {
                    gdk_surface_queue_render(s);
                }
            }
        }
    }

    void updateFullscreenState() {
        setFullscreenHidden(checkFullscreenOnPrimary());
    }

    void applyLayerMargins() {
        if (!gtk_layer_is_supported()) return;
        if (fullscreenHidden) {
            if (ahAnimId) { g_source_remove(ahAnimId); ahAnimId = 0; }
            gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_BOTTOM);
            if (settings.dockAutohide) {
                gtk_layer_set_margin(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_BOTTOM, hiddenBottomMargin());
            }
            updateInputRegion(true);
            return;
        }
        int baseM = baseBottomMargin();
        if (settings.dockAutohide) {
            ahHidden = true;
            ahCurMargin = static_cast<double>(hiddenBottomMargin());
            gtk_layer_set_exclusive_zone(GTK_WINDOW(window), 0);
            gtk_layer_set_margin(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_BOTTOM, static_cast<int>(std::round(ahCurMargin)));
            updateInputRegion(true);
        } else {
            if (ahAnimId) { g_source_remove(ahAnimId); ahAnimId = 0; }
            ahHidden = false;
            ahCurMargin = static_cast<double>(baseM);
            gtk_layer_set_margin(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_BOTTOM, baseM);
            int gap = std::clamp(settings.dockGapClassic, 0, 32);
            // Wayfire already adds margin-bottom to exclusive_zone, so reserve shelfPillHeight + gap
            gtk_layer_set_exclusive_zone(GTK_WINDOW(window), shelfPillHeight() + gap);
            updateInputRegion(true);
        }
    }

    void animateBottomMargin(double target) {
        if (!gtk_layer_is_supported() || fullscreenHidden) return;
        if (ahAnimId) { g_source_remove(ahAnimId); ahAnimId = 0; }
        ahFrom = ahCurMargin;
        ahTo = target;
        ahStartUs = g_get_monotonic_time();
        int ahIntervalMs = (settings.animFpsLimit > 0) ? std::clamp(1000 / settings.animFpsLimit, 6, 34) : 6;
        ahAnimId = g_timeout_add(ahIntervalMs, +[](gpointer data) -> gboolean {
            auto* self = static_cast<SnowLeopardDock*>(data);
            double u = std::clamp((g_get_monotonic_time() - self->ahStartUs) / 180000.0, 0.0, 1.0);
            double inv = 1.0 - u;
            self->ahCurMargin = self->ahFrom + (self->ahTo - self->ahFrom) * (1.0 - inv * inv * inv);
            gtk_layer_set_margin(GTK_WINDOW(self->window), GTK_LAYER_SHELL_EDGE_BOTTOM,
                                 static_cast<int>(std::round(self->ahCurMargin)));
            if (u >= 1.0) {
                self->ahAnimId = 0;
                self->updateInputRegion(true);
                return G_SOURCE_REMOVE;
            }
            return G_SOURCE_CONTINUE;
        }, this);
        // Keep full surface input-active throughout slide animation so pointer never loses hover mid-slide!
        updateInputRegion(true);
    }

    // Recompute resting nominal centers & fixed surface width (only called when item count changes!)
    void recomputeFixedSurfaceGeometry() {
        double innerW = 0.0;
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) innerW += ITEM_GAP;
            innerW += items[i].isSeparator ? SEP_W : (items[i].isSearchPill ? BASE_SZ * 1.5 : BASE_SZ);
        }
        restShelfW = innerW + 2.0 * sidePad();
        int maxW = std::min(screenWidth() - 16, static_cast<int>(std::ceil(restShelfW + EXTRA_W_PAD)));
        fixedWinW = std::max(320, (maxW / 2) * 2);

        // Compute resting centers in fixedWinW coordinates
        double curX = (static_cast<double>(fixedWinW) - innerW) * 0.5;
        for (size_t i = 0; i < items.size(); ++i) {
            double w = items[i].isSeparator ? SEP_W : (items[i].isSearchPill ? BASE_SZ * 1.5 : BASE_SZ);
            items[i].restCenterX = curX + w * 0.5;
            curX += w + ITEM_GAP;
        }

        if (canvas) {
            gtk_widget_set_size_request(canvas, fixedWinW, FIXED_WIN_H);
        }
        if (window) {
            gtk_window_set_default_size(GTK_WINDOW(window), fixedWinW, FIXED_WIN_H);
        }
        recomputeDynamicLayout();
        updateInputRegion(true);
    }

    static bool commandExists(const std::string& cmd) {
        std::string t = trim(cmd);
        if (t.empty()) return false;
        // Extract first token (respecting simple quotes)
        std::string tok;
        if (t[0] == '"' || t[0] == '\'') {
            auto q = t.find(t[0], 1);
            tok = (q == std::string::npos) ? t.substr(1) : t.substr(1, q - 1);
        } else {
            auto sp = t.find_first_of(" \t");
            tok = (sp == std::string::npos) ? t : t.substr(0, sp);
        }
        if (tok.empty()) return false;
        if (tok.find('/') != std::string::npos) {
            return access(tok.c_str(), X_OK) == 0;
        }
        const std::vector<std::string> dirs = {
            homeDir() + "/.local/bin",
            "/var/lib/flatpak/exports/bin",
            "/usr/local/bin",
            "/usr/bin",
            "/bin",
        };
        for (const auto& d : dirs) {
            if (access((d + "/" + tok).c_str(), X_OK) == 0) return true;
        }
        return false;
    }

    std::string resolveLaunchCommand(const std::string& execCmd, const std::string& wclass, const std::string& appName) const {
        if (commandExists(execCmd)) return execCmd;
        // Fallback: look up real Exec= from desktopIcons by class patterns or name
        std::stringstream ss(wclass);
        std::string part;
        while (std::getline(ss, part, '|')) {
            auto it = desktopIcons.find(toLower(trim(part)));
            if (it != desktopIcons.end() && !it->second.exec.empty()) return it->second.exec;
        }
        auto it2 = desktopIcons.find(toLower(trim(appName)));
        if (it2 != desktopIcons.end() && !it2->second.exec.empty()) return it2->second.exec;
        return execCmd;
    }

    void startBounce(const std::string& key, bool continuous) {
        if (key.empty()) return;
        gint64 now = g_get_monotonic_time();
        BounceState bs;
        bs.startUs = now;
        bs.continuous = continuous;
        bs.endUs = now + (continuous ? 5500000LL : 260000LL);
        bounces[key] = bs;
        ensureTickRunning();
    }

    void finishBounceSmoothly(const std::string& key) {
        auto it = bounces.find(key);
        if (it == bounces.end() || !it->second.continuous) return;
        gint64 now = g_get_monotonic_time();
        const gint64 cycleUs = 620000LL;
        gint64 elapsed = std::max<gint64>(0, now - it->second.startUs);
        gint64 curArcEnd = it->second.startUs + ((elapsed / cycleUs) + 1) * cycleUs;
        it->second.continuous = false;
        it->second.endUs = std::min(it->second.endUs, curArcEnd);
    }

    double currentBounceOffset(const std::string& key, gint64 now) const {
        if (key.empty()) return 0.0;
        auto it = bounces.find(key);
        if (it == bounces.end()) return 0.0;
        if (now >= it->second.endUs) return 0.0;
        double elapsed = std::max(0.0, (now - it->second.startUs) / 1000000.0);
        if (it->second.continuous || (it->second.endUs - it->second.startUs) > 400000LL) {
            // Iconic macOS Dock bounce: 0.42s parabolic jump (19px) + 0.20s landing pause
            const double cycle = 0.62;
            const double air   = 0.42;
            double ph = std::fmod(elapsed, cycle);
            if (ph >= air) return 0.0;
            double u = ph / air;
            return 19.0 * 4.0 * u * (1.0 - u);
        } else {
            // Single crisp click confirmation hop (9px, 0.26s)
            double u = std::clamp(elapsed / 0.26, 0.0, 1.0);
            return 9.0 * 4.0 * u * (1.0 - u);
        }
    }

    // Pure double-precision subpixel layout computation — ZERO integer truncation!
    void recomputeDynamicLayout() {
        double innerW = 0.0;
        for (size_t i = 0; i < items.size(); ++i) {
            double sc = std::clamp(items[i].slotScale, 0.0, 1.0);
            if (i > 0) innerW += ITEM_GAP * sc;
            double itemBaseW = items[i].isSearchPill ? (items[i].curSize * 1.5) : items[i].curSize;
            innerW += items[i].isSeparator ? SEP_W : (itemBaseW * sc);
        }
        curShelfW = innerW + 2.0 * sidePad();
        curShelfLeft = (static_cast<double>(fixedWinW) - curShelfW) * 0.5;

        gint64 now = g_get_monotonic_time();
        double bottomBaseY = static_cast<double>(FIXED_WIN_H) - 11.0; // bottom of icon (above orb)
        double x = curShelfLeft + sidePad();
        for (size_t i = 0; i < items.size(); ++i) {
            auto& it = items[i];
            if (it.isSeparator) {
                it.drawX = x;
                it.drawW = SEP_W;
                it.drawY = bottomBaseY - BASE_SZ;
                x += SEP_W + ITEM_GAP;
            } else if (it.isSearchPill) {
                double sc = std::clamp(it.slotScale, 0.0, 1.0);
                double pw = it.curSize * 1.5 * sc;
                double ph = it.curSize * 0.75 * sc;
                double lift = (!settings.dockHoverEffect) ? (it.hoverAlpha * 2.5) : 0.0;
                it.drawX = x;
                it.drawW = pw;
                // Center vertically relative to normal icon height
                it.drawY = bottomBaseY - it.curSize * 0.5 - ph * 0.5 - lift;
                x += pw + ITEM_GAP * sc;
            } else {
                double sc = std::clamp(it.slotScale, 0.0, 1.0);
                double w = it.curSize * sc;
                it.drawX = x;
                it.drawW = w;
                // When magnification OFF, subtle -2.5px macOS hover float; plus parabolic launch bounce
                double lift = (!settings.dockHoverEffect) ? (it.hoverAlpha * 2.5) : 0.0;
                double bounce = currentBounceOffset(it.bounceKey, now);
                double centerOffset = (it.curSize - w) * 0.5;
                it.drawY = bottomBaseY - w - centerOffset - lift - bounce;
                x += w + ITEM_GAP * sc;
            }
        }
    }

    // Keep transparent headroom click-through so underlying windows remain 100% clickable!
    void updateInputRegion(bool force = false) {
        if (!window || !gtk_widget_get_realized(window)) return;
        GdkSurface* surf = gtk_native_get_surface(GTK_NATIVE(window));
        if (!surf) return;

        if (fullscreenHidden) {
            if (!force && lastInputW == 0 && lastInputH == 0) return;
            lastInputX = 0; lastInputY = 0; lastInputW = 0; lastInputH = 0;
            cairo_region_t* emptyReg = cairo_region_create();
            gdk_surface_set_input_region(surf, emptyReg);
            cairo_region_destroy(emptyReg);
            if (canvas) gtk_widget_queue_draw(canvas);
            return;
        }

        int rx, ry, rw, rh;
        if (popoverOpen || ahAnimId != 0) {
            rx = 0; ry = 0; rw = fixedWinW; rh = FIXED_WIN_H;
        } else if (ahHidden) {
            // Wide bottom-edge trigger strip at y=0..14 (the visible top 4px when hidden)
            rx = 0;
            rw = fixedWinW;
            ry = 0;
            rh = 14;
        } else {
            double maxIcon = BASE_SZ;
            for (const auto& it : items) {
                if (!it.isSeparator && it.curSize > maxIcon) maxIcon = it.curSize;
            }
            int activeH = std::min(FIXED_WIN_H, static_cast<int>(std::ceil(std::max<double>(shelfPillHeight(), maxIcon + 14.0))) + 4);
            rx = std::max(0, static_cast<int>(std::floor(curShelfLeft)) - 6);
            rw = std::min(fixedWinW - rx, static_cast<int>(std::ceil(curShelfW)) + 12);
            ry = FIXED_WIN_H - activeH;
            rh = activeH;
        }

        if (!force && std::abs(rx - lastInputX) < 3 && std::abs(rw - lastInputW) < 3 &&
            std::abs(ry - lastInputY) < 3 && std::abs(rh - lastInputH) < 3) {
            return;
        }
        lastInputX = rx; lastInputY = ry; lastInputW = rw; lastInputH = rh;
        cairo_rectangle_int_t rect{rx, ry, rw, rh};
        cairo_region_t* reg = cairo_region_create_rectangle(&rect);
        gdk_surface_set_input_region(surf, reg);
        cairo_region_destroy(reg);
        // CRITICAL in Wayland: wl_surface.set_input_region is double-buffered and only takes
        // effect on wl_surface.commit (triggered by queueing a redraw on the canvas!).
        if (canvas) gtk_widget_queue_draw(canvas);
    }

    int hitTestItem(double x, double y) const {
        if (y < FIXED_WIN_H - MAX_SZ - 18.0 || y > FIXED_WIN_H) return -1;
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            if (items[i].isSeparator || items[i].closing) continue;
            if (x >= items[i].drawX - ITEM_GAP * 0.5 && x <= items[i].drawX + items[i].drawW + ITEM_GAP * 0.5) {
                return i;
            }
        }
        return -1;
    }

    void updateTargetsFromPointer() {
        if (hoverFrozen || popoverOpen) return;
        bool activePointer = pointerInside && (pointerX >= curShelfLeft - 8.0) && (pointerX <= curShelfLeft + curShelfW + 8.0);
        hoveredItem = activePointer ? hitTestItem(pointerX, pointerY) : -1;
        if (hoveredItem >= 0) labelItem = hoveredItem;

        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            auto& it = items[i];
            if (it.isSeparator) continue;
            if (activePointer && settings.dockHoverEffect) {
                // Evaluate smooth Hann/cosine wave against fixed resting center X -> ZERO layout feedback!
                double d = std::fabs(pointerX - it.restCenterX);
                if (d < MAG_RADIUS_PX) {
                    double u = 0.5 * (1.0 + std::cos(M_PI * d / MAG_RADIUS_PX));
                    it.targetSize = BASE_SZ + (MAX_SZ - BASE_SZ) * u;
                } else {
                    it.targetSize = BASE_SZ;
                }
            } else {
                it.targetSize = BASE_SZ;
            }
        }
        ensureTickRunning();
    }

    void ensureTickRunning() {
        if (tickId || !canvas) return;
        lastTickUs = g_get_monotonic_time();
        lastDrawUs = 0;
        tickId = gtk_widget_add_tick_callback(canvas, +[](GtkWidget*, GdkFrameClock*, gpointer data) -> gboolean {
            auto* self = static_cast<SnowLeopardDock*>(data);
            gint64 now = g_get_monotonic_time();
            if (self->settings.animFpsLimit > 0 && self->lastDrawUs > 0) {
                gint64 minStepUs = 1000000LL / std::max(15, self->settings.animFpsLimit);
                // Allow slight jitter tolerance (~1.2ms) so 60fps on 165Hz aligns cleanly
                if ((now - self->lastDrawUs) < (minStepUs - 1200)) {
                    return G_SOURCE_CONTINUE;
                }
            }
            self->lastDrawUs = now;
            double dt = std::clamp((now - self->lastTickUs) / 1000000.0, 0.001, 0.08);
            self->lastTickUs = now;

            // Frame-rate independent exponential smoothing (silky smooth at 60Hz, 120Hz, 165Hz!)
            double kSize  = 1.0 - std::exp(-18.0 * dt);
            double kHover = 1.0 - std::exp(-22.0 * dt);
            double kSlot  = 1.0 - std::exp(-14.0 * dt);
            bool anyMoving = false;
            bool removedClosing = false;

            // Animate minimized/appearing/closing item slot expansion smoothly
            for (auto it = self->items.begin(); it != self->items.end();) {
                double targetSlot = it->closing ? 0.0 : 1.0;
                double sdiff = targetSlot - it->slotScale;
                if (std::fabs(sdiff) < 0.012) {
                    it->slotScale = targetSlot;
                    if (it->closing) {
                        if (it->surf) cairo_surface_destroy(it->surf);
                        it = self->items.erase(it);
                        removedClosing = true;
                        continue;
                    }
                } else {
                    it->slotScale += sdiff * kSlot;
                    anyMoving = true;
                }
                ++it;
            }
            if (removedClosing) {
                self->recomputeFixedSurfaceGeometry();
            }

            if (!self->hoverFrozen && !self->popoverOpen) {
                for (int i = 0; i < static_cast<int>(self->items.size()); ++i) {
                    auto& it = self->items[i];
                    if (it.isSeparator) continue;
                    double diff = it.targetSize - it.curSize;
                    if (std::fabs(diff) < 0.08) {
                        it.curSize = it.targetSize;
                    } else {
                        it.curSize += diff * kSize;
                        anyMoving = true;
                    }
                    double targetHov = (i == self->hoveredItem) ? 1.0 : 0.0;
                    double hdiff = targetHov - it.hoverAlpha;
                    if (std::fabs(hdiff) < 0.01) {
                        it.hoverAlpha = targetHov;
                    } else {
                        it.hoverAlpha += hdiff * kHover;
                        anyMoving = true;
                    }
                }
            }

            double targetLbl = (self->hoveredItem >= 0 && !self->popoverOpen && self->draggingPinIdx < 0) ? 1.0 : 0.0;
            double ldiff = targetLbl - self->labelAlpha;
            if (std::fabs(ldiff) < 0.01) {
                self->labelAlpha = targetLbl;
                if (targetLbl == 0.0) self->labelItem = -1;
            } else {
                self->labelAlpha += ldiff * kHover;
                anyMoving = true;
            }

            // Prune finished bounces & keep VSync loop running while any icon is bouncing
            for (auto bit = self->bounces.begin(); bit != self->bounces.end();) {
                if (now >= bit->second.endUs) {
                    bit = self->bounces.erase(bit);
                } else {
                    anyMoving = true;
                    ++bit;
                }
            }

            self->recomputeDynamicLayout();
            self->updateInputRegion(false);
            gtk_widget_queue_draw(self->canvas);

            if (!anyMoving) {
                self->tickId = 0;
                return G_SOURCE_REMOVE;
            }
            return G_SOURCE_CONTINUE;
        }, this, nullptr);
    }

    void cancelBlurFade() {
        if (blurFadeTick && canvas) {
            gtk_widget_remove_tick_callback(canvas, blurFadeTick);
        }
        blurFadeTick = 0;
        blurFadeLastUs = 0;
        blurFadeAlpha = 0.0;
        if (staticBlurNextSurf) {
            cairo_surface_destroy(staticBlurNextSurf);
            staticBlurNextSurf = nullptr;
        }
    }

    void clearStaticBlur() {
        cancelBlurFade();
        if (staticBlurSurf) {
            cairo_surface_destroy(staticBlurSurf);
            staticBlurSurf = nullptr;
        }
        cachedBlurWp.clear();
        cachedBlurMonW = 0;
        cachedBlurMonH = 0;
        cachedBlurStripH = 0;
    }

    static void boxBlurPass(unsigned char* data, int w, int h, int stride, int r) {
        if (r <= 0 || w <= 1 || h <= 1) return;
        std::vector<uint32_t> tmp(static_cast<size_t>(w) * h);
        int diam = 2 * r + 1;
        // Horizontal
        for (int y = 0; y < h; ++y) {
            const uint32_t* row = reinterpret_cast<const uint32_t*>(data + y * stride);
            uint32_t sb = 0, sg = 0, sr = 0, sa = 0;
            for (int i = -r; i <= r; ++i) {
                uint32_t px = row[std::clamp(i, 0, w - 1)];
                sb += (px & 0xFF); sg += ((px >> 8) & 0xFF); sr += ((px >> 16) & 0xFF); sa += ((px >> 24) & 0xFF);
            }
            for (int x = 0; x < w; ++x) {
                tmp[static_cast<size_t>(y) * w + x] =
                    ((sa / diam) << 24) | ((sr / diam) << 16) | ((sg / diam) << 8) | (sb / diam);
                uint32_t rem = row[std::clamp(x - r, 0, w - 1)];
                uint32_t add = row[std::clamp(x + r + 1, 0, w - 1)];
                sb += (add & 0xFF) - (rem & 0xFF);
                sg += ((add >> 8) & 0xFF) - ((rem >> 8) & 0xFF);
                sr += ((add >> 16) & 0xFF) - ((rem >> 16) & 0xFF);
                sa += ((add >> 24) & 0xFF) - ((rem >> 24) & 0xFF);
            }
        }
        // Vertical
        for (int x = 0; x < w; ++x) {
            uint32_t sb = 0, sg = 0, sr = 0, sa = 0;
            for (int i = -r; i <= r; ++i) {
                uint32_t px = tmp[static_cast<size_t>(std::clamp(i, 0, h - 1)) * w + x];
                sb += (px & 0xFF); sg += ((px >> 8) & 0xFF); sr += ((px >> 16) & 0xFF); sa += ((px >> 24) & 0xFF);
            }
            for (int y = 0; y < h; ++y) {
                uint32_t* dstRow = reinterpret_cast<uint32_t*>(data + y * stride);
                dstRow[x] = ((sa / diam) << 24) | ((sr / diam) << 16) | ((sg / diam) << 8) | (sb / diam);
                uint32_t rem = tmp[static_cast<size_t>(std::clamp(y - r, 0, h - 1)) * w + x];
                uint32_t add = tmp[static_cast<size_t>(std::clamp(y + r + 1, 0, h - 1)) * w + x];
                sb += (add & 0xFF) - (rem & 0xFF);
                sg += ((add >> 8) & 0xFF) - ((rem >> 8) & 0xFF);
                sr += ((add >> 16) & 0xFF) - ((rem >> 16) & 0xFF);
                sa += ((add >> 24) & 0xFF) - ((rem >> 24) & 0xFF);
            }
        }
    }

    cairo_surface_t* buildBlurSurfaceForPath(const std::string& path, int monW, int monH, int stripH) {
        if (path.empty()) return nullptr;
        GError* err = nullptr;
        GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
        if (err) g_error_free(err);
        if (!pb) return nullptr;

        int imgW = gdk_pixbuf_get_width(pb);
        int imgH = gdk_pixbuf_get_height(pb);
        if (imgW <= 0 || imgH <= 0) { g_object_unref(pb); return nullptr; }

        int smallW = std::max(64, monW / 4);
        int smallH = std::max(16, stripH / 4);
        cairo_surface_t* srcSurf = pixbufToCairo(pb);
        g_object_unref(pb);
        if (!srcSurf) return nullptr;

        double scale = std::max(double(monW) / double(imgW), double(monH) / double(imgH));
        double drawW = imgW * scale;
        double drawH = imgH * scale;
        double offX = (monW - drawW) * 0.5;
        double offY = (monH - drawH) * 0.5;
        double stripTopY = monH - stripH;

        cairo_surface_t* smallSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, smallW, smallH);
        cairo_t* scr = cairo_create(smallSurf);
        cairo_scale(scr, double(smallW) / double(monW), double(smallH) / double(stripH));
        cairo_translate(scr, offX, offY - stripTopY);
        cairo_scale(scr, scale, scale);
        cairo_set_source_surface(scr, srcSurf, 0.0, 0.0);
        cairo_pattern_set_filter(cairo_get_source(scr), CAIRO_FILTER_BILINEAR);
        cairo_paint(scr);
        cairo_destroy(scr);
        cairo_surface_destroy(srcSurf);

        cairo_surface_flush(smallSurf);
        unsigned char* sdata = cairo_image_surface_get_data(smallSurf);
        int sstride = cairo_image_surface_get_stride(smallSurf);
        boxBlurPass(sdata, smallW, smallH, sstride, 5);
        boxBlurPass(sdata, smallW, smallH, sstride, 5);
        boxBlurPass(sdata, smallW, smallH, sstride, 4);
        cairo_surface_mark_dirty(smallSurf);

        cairo_surface_t* fullSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, monW, stripH);
        cairo_t* fcr = cairo_create(fullSurf);
        cairo_scale(fcr, double(monW) / double(smallW), double(stripH) / double(smallH));
        cairo_set_source_surface(fcr, smallSurf, 0.0, 0.0);
        cairo_pattern_set_filter(cairo_get_source(fcr), CAIRO_FILTER_BILINEAR);
        cairo_paint(fcr);
        cairo_destroy(fcr);
        cairo_surface_destroy(smallSurf);
        return fullSurf;
    }

    static gboolean onBlurFadeTick(GtkWidget*, GdkFrameClock*, gpointer d) {
        auto* self = static_cast<SnowLeopardDock*>(d);
        if (!self || !self->staticBlurNextSurf) {
            if (self) self->blurFadeTick = 0;
            return G_SOURCE_REMOVE;
        }
        constexpr double DUR_US = 2000000.0; // sincronizado com o fade de 2s do wallpaper
        gint64 now = g_get_monotonic_time();
        double u = std::clamp(double(now - self->blurFadeStartUs) / DUR_US, 0.0, 1.0);
        if (u < 1.0 && self->settings.animFpsLimit > 0 && self->blurFadeLastUs > 0) {
            gint64 minStepUs = 1000000LL / std::max(15, self->settings.animFpsLimit);
            if ((now - self->blurFadeLastUs) < (minStepUs - 1200)) {
                return G_SOURCE_CONTINUE;
            }
        }
        self->blurFadeLastUs = now;
        self->blurFadeAlpha = u * u * (3.0 - 2.0 * u); // smoothstep idêntico ao wallpaper
        if (self->canvas) gtk_widget_queue_draw(self->canvas);

        if (u >= 1.0) {
            if (self->staticBlurSurf) cairo_surface_destroy(self->staticBlurSurf);
            self->staticBlurSurf = self->staticBlurNextSurf;
            self->staticBlurNextSurf = nullptr;
            self->blurFadeAlpha = 0.0;
            self->blurFadeTick = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }

    void rebuildStaticWallpaperBlur(bool fade = false) {
        std::string targetWp = activeBlurWpOverride.empty() ? settings.wallpaper : activeBlurWpOverride;
        if (settings.blurMode != "static" || targetWp.empty()) {
            clearStaticBlur();
            return;
        }
        int monW = 1920, monH = 1080;
        if (GdkMonitor* pm = primaryMonitor()) {
            GdkRectangle geo{};
            gdk_monitor_get_geometry(pm, &geo);
            if (geo.width > 0 && geo.height > 0) {
                monW = geo.width;
                monH = geo.height;
            }
        }
        int stripH = FIXED_WIN_H + 36;
        if (cachedBlurWp == targetWp && cachedBlurMonW == monW &&
            cachedBlurMonH == monH && cachedBlurStripH == stripH) {
            if (staticBlurNextSurf || staticBlurSurf) return;
        }

        // Constrói o novo blur ANTES de descartar o atual -> nunca perde o blur em nenhum frame!
        cairo_surface_t* fullSurf = buildBlurSurfaceForPath(targetWp, monW, monH, stripH);
        if (!fullSurf) return;

        cachedBlurWp = targetWp;
        cachedBlurMonW = monW;
        cachedBlurMonH = monH;
        cachedBlurStripH = stripH;

        if (fade && staticBlurSurf && canvas) {
            if (staticBlurNextSurf) {
                // Se já estava em fade, promove o mais adiantado para evitar salto brusco
                if (blurFadeAlpha >= 0.5) {
                    cairo_surface_destroy(staticBlurSurf);
                    staticBlurSurf = staticBlurNextSurf;
                } else {
                    cairo_surface_destroy(staticBlurNextSurf);
                }
                staticBlurNextSurf = nullptr;
            }
            staticBlurNextSurf = fullSurf;
            blurFadeAlpha = 0.0;
            blurFadeStartUs = g_get_monotonic_time();
            blurFadeLastUs = 0;
            if (!blurFadeTick) {
                blurFadeTick = gtk_widget_add_tick_callback(canvas, onBlurFadeTick, this, nullptr);
            }
            gtk_widget_queue_draw(canvas);
            return;
        }

        cancelBlurFade();
        if (staticBlurSurf) cairo_surface_destroy(staticBlurSurf);
        staticBlurSurf = fullSurf;
        if (canvas) gtk_widget_queue_draw(canvas);
    }

    // -----------------------------------------------------------------------
    // Pure Subpixel Cairo Renderer (Zero integer layout jumps!)
    // -----------------------------------------------------------------------

    void renderCanvas(cairo_t* cr, int w, int h) {
        if (fullscreenHidden) {
            cairo_save(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
            cairo_paint(cr);
            cairo_restore(cr);
            return;
        }
        if (w < 40 || h < 20) return;
        bool fastRender = (settings.dockRenderMode != "sharp");
        cairo_set_antialias(cr, fastRender ? CAIRO_ANTIALIAS_GOOD : CAIRO_ANTIALIAS_BEST);
        bool dark = settings.darkMode;

        double sx = curShelfLeft;
        double sw = curShelfW;

        // 1. Draw Classic Snow Leopard 10.6 3D Perspective Glass Shelf
        {
            double lipH = 7.0;
            double deckTop = h - 32.0;
            double deckBot = h - lipH;
            double inset = 18.0;

            cairo_new_path(cr);
            cairo_move_to(cr, sx + inset, deckTop);
            cairo_line_to(cr, sx + sw - inset, deckTop);
            cairo_line_to(cr, sx + sw - 2.0, deckBot);
            cairo_line_to(cr, sx + 2.0, deckBot);
            cairo_close_path(cr);

            // Static pre-blurred wallpaper frosted glass backdrop (0% Wayfire blur cost!)
            if (settings.blurMode == "static" && staticBlurSurf && cachedBlurMonW > 0) {
                cairo_save(cr);
                cairo_clip_preserve(cr);
                double dockLeftOnMon = (cachedBlurMonW - w) * 0.5;
                double bottomMargin = settings.dockAutohide ? ahCurMargin : double(std::max(0, settings.dockGapClassic));
                double dockTopInStrip = double(cachedBlurStripH) - double(h) - bottomMargin;
                cairo_set_source_surface(cr, staticBlurSurf, -dockLeftOnMon, -dockTopInStrip);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_FAST);
                cairo_paint(cr);
                if (staticBlurNextSurf && blurFadeAlpha > 0.001) {
                    cairo_set_source_surface(cr, staticBlurNextSurf, -dockLeftOnMon, -dockTopInStrip);
                    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_FAST);
                    cairo_paint_with_alpha(cr, blurFadeAlpha);
                }
                cairo_restore(cr);
            }

            cairo_pattern_t* deckGrad = cairo_pattern_create_linear(0, deckTop, 0, deckBot);
            if (dark) {
                cairo_pattern_add_color_stop_rgba(deckGrad, 0.00, 0.26, 0.26, 0.26, 0.66);
                cairo_pattern_add_color_stop_rgba(deckGrad, 0.55, 0.16, 0.16, 0.16, 0.74);
                cairo_pattern_add_color_stop_rgba(deckGrad, 1.00, 0.21, 0.21, 0.21, 0.80);
            } else {
                cairo_pattern_add_color_stop_rgba(deckGrad, 0.00, 0.86, 0.90, 0.96, 0.56);
                cairo_pattern_add_color_stop_rgba(deckGrad, 0.50, 0.72, 0.78, 0.88, 0.64);
                cairo_pattern_add_color_stop_rgba(deckGrad, 1.00, 0.88, 0.92, 0.98, 0.74);
            }
            cairo_set_source(cr, deckGrad);
            cairo_fill_preserve(cr);
            cairo_pattern_destroy(deckGrad);

            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, dark ? 0.32 : 0.72);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);

            cairo_save(cr);
            cairo_new_path(cr);
            cairo_move_to(cr, sx + inset, deckTop);
            cairo_line_to(cr, sx + sw - inset, deckTop);
            cairo_line_to(cr, sx + sw - 2.0, deckBot);
            cairo_line_to(cr, sx + 2.0, deckBot);
            cairo_close_path(cr);
            cairo_clip(cr);

            cairo_pattern_t* sheen = cairo_pattern_create_linear(sx, deckTop, sx + sw * 0.65, deckBot);
            cairo_pattern_add_color_stop_rgba(sheen, 0.0, 1.0, 1.0, 1.0, 0.0);
            cairo_pattern_add_color_stop_rgba(sheen, 0.35, 1.0, 1.0, 1.0, dark ? 0.10 : 0.26);
            cairo_pattern_add_color_stop_rgba(sheen, 0.55, 1.0, 1.0, 1.0, 0.0);
            cairo_set_source(cr, sheen);
            cairo_rectangle(cr, sx, deckTop, sw, deckBot - deckTop);
            cairo_fill(cr);
            cairo_pattern_destroy(sheen);
            cairo_restore(cr);

            cairo_pattern_t* lipGrad = cairo_pattern_create_linear(0, deckBot, 0, h);
            if (dark) {
                cairo_pattern_add_color_stop_rgba(lipGrad, 0.0, 0.38, 0.38, 0.38, 0.92);
                cairo_pattern_add_color_stop_rgba(lipGrad, 0.4, 0.24, 0.24, 0.24, 0.95);
                cairo_pattern_add_color_stop_rgba(lipGrad, 1.0, 0.14, 0.14, 0.14, 0.96);
            } else {
                cairo_pattern_add_color_stop_rgba(lipGrad, 0.0, 0.98, 0.99, 1.00, 0.95);
                cairo_pattern_add_color_stop_rgba(lipGrad, 0.35, 0.84, 0.87, 0.92, 0.95);
                cairo_pattern_add_color_stop_rgba(lipGrad, 1.0, 0.66, 0.70, 0.77, 0.96);
            }
            cairo_set_source(cr, lipGrad);
            cairo_rectangle(cr, sx + 2.0, deckBot, sw - 4.0, lipH);
            cairo_fill(cr);
            cairo_pattern_destroy(lipGrad);

            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, dark ? 0.45 : 0.92);
            cairo_rectangle(cr, sx + 2.0, deckBot, sw - 4.0, 1.0);
            cairo_fill(cr);
        }

        // 2. Draw Separator, Icons & Glowing Orbs in pure subpixel double coordinates
        double orbY = h - 5.5;
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            const auto& it = items[i];
            if (it.isSeparator) {
                double mx = it.drawX + it.drawW * 0.5;
                double sy0 = h - 52.0, sy1 = h - 14.0;
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, dark ? 0.28 : 0.48);
                cairo_set_line_width(cr, 1.0);
                cairo_move_to(cr, mx, sy0);
                cairo_line_to(cr, mx, sy1);
                cairo_stroke(cr);
                cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.26);
                cairo_move_to(cr, mx + 1.0, sy0);
                cairo_line_to(cr, mx + 1.0, sy1);
                cairo_stroke(cr);
                continue;
            }

            double itemAlpha = std::clamp(it.slotScale, 0.0, 1.0);
            if (itemAlpha <= 0.01 || it.drawW <= 1.0) continue;

            if (it.isSearchPill) {
                double pw = it.drawW;
                double ph = pw * 0.5; // 1.5x width, 0.75x height => ratio 2:1
                double px = it.drawX;
                double py = it.drawY;
                if (i == pressedItem) {
                    px += pw * 0.025;
                    py += ph * 0.04;
                    pw *= 0.95;
                    ph *= 0.92;
                }
                double rad = ph * 0.5;

                cairo_save(cr);
                // Soft outer drop shadow
                drawRRect(cr, px, py + 1.5, pw, ph, rad);
                cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.24 * itemAlpha);
                cairo_fill(cr);

                // Translucent Frutiger Aero silver/glass pill body
                drawRRect(cr, px, py, pw, ph, rad);
                cairo_pattern_t* body = cairo_pattern_create_linear(0, py, 0, py + ph);
                double br = (it.hoverAlpha > 0.01) ? 0.06 * it.hoverAlpha : 0.0;
                if (dark) {
                    cairo_pattern_add_color_stop_rgba(body, 0.00, 0.35 + br, 0.35 + br, 0.35 + br, 0.88 * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(body, 0.50, 0.23 + br, 0.23 + br, 0.23 + br, 0.84 * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(body, 1.00, 0.17 + br, 0.17 + br, 0.17 + br, 0.90 * itemAlpha);
                } else {
                    cairo_pattern_add_color_stop_rgba(body, 0.00, 0.98, 0.99, 1.00, (0.90 + br) * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(body, 0.48, 0.89, 0.91, 0.94, (0.86 + br) * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(body, 0.52, 0.83, 0.85, 0.88, (0.84 + br) * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(body, 1.00, 0.93, 0.95, 0.97, (0.92 + br) * itemAlpha);
                }
                cairo_set_source(cr, body);
                cairo_fill_preserve(cr);
                cairo_pattern_destroy(body);

                // Clip inner glossy dome highlight (classic Frutiger Aero)
                cairo_save(cr);
                cairo_clip(cr);
                drawRRect(cr, px + 2.0, py + 1.0, pw - 4.0, ph * 0.50, rad * 0.82);
                cairo_pattern_t* gloss = cairo_pattern_create_linear(0, py + 1.0, 0, py + ph * 0.50);
                cairo_pattern_add_color_stop_rgba(gloss, 0.0, 1.0, 1.0, 1.0, (dark ? 0.34 : 0.78) * itemAlpha);
                cairo_pattern_add_color_stop_rgba(gloss, 1.0, 1.0, 1.0, 1.0, (dark ? 0.05 : 0.14) * itemAlpha);
                cairo_set_source(cr, gloss);
                cairo_fill(cr);
                cairo_pattern_destroy(gloss);
                cairo_restore(cr);

                // Crisp double rim border (outer subtle dark, inner white specular)
                drawRRect(cr, px + 0.5, py + 0.5, pw - 1.0, ph - 1.0, rad - 0.5);
                cairo_set_source_rgba(cr, dark ? 0.0 : 0.18, dark ? 0.0 : 0.22, dark ? 0.0 : 0.28, (dark ? 0.50 : 0.38) * itemAlpha);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
                drawRRect(cr, px + 1.5, py + 1.5, pw - 3.0, ph - 3.0, std::max(1.0, rad - 1.5));
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (dark ? 0.24 : 0.75) * itemAlpha);
                cairo_set_line_width(cr, 0.9);
                cairo_stroke(cr);

                // Magnifying glass + label centered together inside pill
                std::string label = (langCode.rfind("pt", 0) == 0) ? "Pesquisar" : "Search";
                double fontSz = std::clamp(ph * 0.30, 8.5, 16.0);
                cairo_select_font_face(cr, "Inter", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
                cairo_set_font_size(cr, fontSz);
                cairo_text_extents_t te{};
                cairo_text_extents(cr, label.c_str(), &te);
                double icoSz = ph * 0.34;
                double gap = ph * 0.12;
                double totalW = icoSz + gap + te.width;
                // Shrink slightly if text + icon overflows pill width
                double maxInnerW = pw - ph * 0.55;
                if (totalW > maxInnerW && maxInnerW > 8.0) {
                    fontSz *= (maxInnerW / totalW);
                    cairo_set_font_size(cr, fontSz);
                    cairo_text_extents(cr, label.c_str(), &te);
                    icoSz *= (maxInnerW / totalW);
                    gap *= (maxInnerW / totalW);
                    totalW = icoSz + gap + te.width;
                }
                double sx = px + (pw - totalW) * 0.5;
                double cy = py + ph * 0.5;

                // Vector magnifying glass
                double gr = icoSz * 0.36;
                double gcx = sx + gr + 0.5;
                double gcy = cy - icoSz * 0.08;
                cairo_set_source_rgba(cr, dark ? 0.90 : 0.22, dark ? 0.92 : 0.25, dark ? 0.96 : 0.30, 0.92 * itemAlpha);
                cairo_set_line_width(cr, std::max(1.2, icoSz * 0.13));
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_arc(cr, gcx, gcy, gr, 0, 2.0 * M_PI);
                cairo_stroke(cr);
                cairo_move_to(cr, gcx + gr * 0.72, gcy + gr * 0.72);
                cairo_line_to(cr, gcx + gr * 1.48, gcy + gr * 1.48);
                cairo_stroke(cr);

                // Label text
                double tx = sx + icoSz + gap - te.x_bearing;
                double ty = cy - (te.y_bearing + te.height * 0.5);
                cairo_set_source_rgba(cr, dark ? 0.92 : 0.23, dark ? 0.94 : 0.26, dark ? 0.97 : 0.30, 0.95 * itemAlpha);
                cairo_move_to(cr, tx, ty);
                cairo_show_text(cr, label.c_str());
                cairo_restore(cr);
                continue;
            }

            double ix = it.drawX;
            double iy = it.drawY;
            double isz = it.drawW;
            if (i == pressedItem) {
                double shrink = isz * 0.05;
                ix += shrink * 0.5;
                iy += shrink;
                isz -= shrink;
            }

            // Focused or hover-without-magnification frosted highlight pill
            double bgAlpha = 0.0;
            if (it.focused) bgAlpha = std::max(bgAlpha, dark ? 0.16 : 0.22);
            if (!settings.dockHoverEffect && it.hoverAlpha > 0.01) {
                bgAlpha = std::max(bgAlpha, it.hoverAlpha * (dark ? 0.20 : 0.28));
            }
            if (it.minimized) {
                drawRRect(cr, ix - 2.0, iy - 2.0, isz + 4.0, isz + 4.0, 11.0);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (dark ? 0.14 : 0.28) * itemAlpha);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (dark ? 0.30 : 0.52) * itemAlpha);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
            } else if (bgAlpha > 0.01) {
                drawRRect(cr, ix - 1.5, iy - 1.5, isz + 3.0, isz + 3.0, 12.0);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, bgAlpha * itemAlpha);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, bgAlpha * 1.45 * itemAlpha);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
            }

            // Icon surface scaled smoothly (pixel-snapped 1:1 blit at rest/peak for razor sharpness!)
            if (it.surf) {
                int widgetSf = canvas ? std::max(1, gtk_widget_get_scale_factor(GTK_WIDGET(canvas))) : 1;
                cairo_surface_t* drawSurf = it.surf;
                cairo_filter_t drawFilter = (settings.dockRenderMode == "sharp") ? CAIRO_FILTER_BEST : CAIRO_FILTER_BILINEAR;
                double drawX = ix;
                double drawY = iy;
                double logicalSw = static_cast<double>(cairo_image_surface_get_width(it.surf));
                double logicalSh = static_cast<double>(cairo_image_surface_get_height(it.surf));

                if (settings.dockRenderMode == "mipmap" || settings.dockRenderMode.empty()) {
                    if (IconMipPair* mips = getOrBuildIconMips(it.surf, widgetSf)) {
                        if (std::fabs(isz - BASE_SZ) < 0.35 && mips->rest46) {
                            drawSurf = mips->rest46;
                            logicalSw = BASE_SZ;
                            logicalSh = BASE_SZ;
                            drawX = std::round(ix);
                            drawY = std::round(iy);
                            drawFilter = CAIRO_FILTER_NEAREST;
                        } else if (std::fabs(isz - MAX_SZ) < 0.35 && mips->zoom70) {
                            drawSurf = mips->zoom70;
                            logicalSw = MAX_SZ;
                            logicalSh = MAX_SZ;
                            drawX = std::round(ix);
                            drawY = std::round(iy);
                            drawFilter = CAIRO_FILTER_NEAREST;
                        } else {
                            // Mid-zoom transition: single-pass crisp box filter from full 140px source
                            drawSurf = it.surf;
                            drawFilter = CAIRO_FILTER_GOOD;
                        }
                    }
                }
                double sc = isz / std::max(1.0, std::max(logicalSw, logicalSh));
                cairo_save(cr);
                cairo_translate(cr, drawX, drawY);
                if (std::fabs(sc - 1.0) > 0.008) {
                    cairo_scale(cr, sc, sc);
                }
                cairo_set_source_surface(cr, drawSurf, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr), drawFilter);
                if (itemAlpha < 0.999) cairo_paint_with_alpha(cr, itemAlpha);
                else cairo_paint(cr);
                cairo_restore(cr);
            }

            // Glowing running / focused / minimized orb
            if (it.minimized || it.focused || it.running) {
                double cx = it.drawX + it.drawW * 0.5;
                double rad = it.focused ? 3.3 : (it.minimized ? 3.0 : 2.5);
                double glowR = it.focused ? 8.5 : 6.5;

                cairo_pattern_t* glow = cairo_pattern_create_radial(cx, orbY, 0.4, cx, orbY, glowR);
                if (it.minimized) {
                    cairo_pattern_add_color_stop_rgba(glow, 0.0, 1.0, 0.96, 0.80, 1.0 * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(glow, 0.42, 0.996, 0.737, 0.18, 0.92 * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(glow, 1.0, 0.996, 0.737, 0.18, 0.0);
                } else {
                    cairo_pattern_add_color_stop_rgba(glow, 0.0, 1.0, 1.0, 1.0, 1.0 * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(glow, 0.40, palette.lr, palette.lg, palette.lb, 0.95 * itemAlpha);
                    cairo_pattern_add_color_stop_rgba(glow, 1.0, palette.r, palette.g, palette.b, 0.0);
                }
                cairo_set_source(cr, glow);
                cairo_arc(cr, cx, orbY, glowR, 0, 2 * M_PI);
                cairo_fill(cr);
                cairo_pattern_destroy(glow);

                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95 * itemAlpha);
                cairo_arc(cr, cx, orbY, rad * 0.55, 0, 2 * M_PI);
                cairo_fill(cr);
            }
        }

        // 3. Crisp macOS Floating Name Pill above hovered icon (zero GTK tooltip popup lag!)
        if (labelAlpha > 0.02 && labelItem >= 0 && labelItem < static_cast<int>(items.size()) && !items[labelItem].isSeparator) {
            const auto& it = items[labelItem];
            std::string displayLabel = utf8Truncate(it.name, 52);
            cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 12.0);
            cairo_text_extents_t te{};
            cairo_text_extents(cr, displayLabel.c_str(), &te);

            double padX = 10.0;
            double pillW = te.width + 2.0 * padX;
            double pillH = 22.0;
            double cx = it.drawX + it.drawW * 0.5;
            double px = std::clamp(cx - pillW * 0.5, 4.0, static_cast<double>(w) - pillW - 4.0);
            double py = std::max(2.0, it.drawY - pillH - 7.0);

            cairo_save(cr);
            drawRRect(cr, px, py + 1.5, pillW, pillH, 7.0);
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.22 * labelAlpha);
            cairo_fill(cr);

            drawRRect(cr, px, py, pillW, pillH, 7.0);
            if (dark) cairo_set_source_rgba(cr, 0.16, 0.16, 0.16, 0.95 * labelAlpha);
            else cairo_set_source_rgba(cr, 0.96, 0.98, 1.0, 0.95 * labelAlpha);
            cairo_fill_preserve(cr);
            if (dark) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.18 * labelAlpha);
            else cairo_set_source_rgba(cr, 0.15, 0.22, 0.34, 0.22 * labelAlpha);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);

            if (dark) cairo_set_source_rgba(cr, 0.95, 0.95, 0.95, labelAlpha);
            else cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, labelAlpha);
            double tx = px + padX - te.x_bearing;
            double ty = py + (pillH - te.height) * 0.5 - te.y_bearing;
            cairo_move_to(cr, tx, ty);
            cairo_show_text(cr, displayLabel.c_str());
            cairo_restore(cr);
        }
    }

    // -----------------------------------------------------------------------
    // Context Menu Popover (Freezes magnification & anchors to clicked icon)
    // -----------------------------------------------------------------------

    void openContextMenu(int itemIdx) {
        if (itemIdx < 0 || itemIdx >= static_cast<int>(items.size())) return;
        const auto& it = items[itemIdx];
        if (it.isSeparator || it.ctxActions.empty()) return;

        closeOtherPopovers();
        writeOverlayFlag(true);
        popoverOpen = true;
        hoverFrozen = true;
        labelAlpha = 0.0;
        updateInputRegion(true);
        gtk_widget_queue_draw(canvas);

        GtkWidget* pop = gtk_popover_new();
        gtk_widget_add_css_class(pop, "dock-popover");
        gtk_widget_set_parent(pop, canvas);
        GdkRectangle pt{
            static_cast<int>(std::round(it.drawX)),
            static_cast<int>(std::round(it.drawY)),
            static_cast<int>(std::round(it.drawW)),
            static_cast<int>(std::round(it.drawW))
        };
        gtk_popover_set_pointing_to(GTK_POPOVER(pop), &pt);
        gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_TOP);
        gtk_popover_set_offset(GTK_POPOVER(pop), 0, -6);
        gtk_popover_set_has_arrow(GTK_POPOVER(pop), TRUE);
        gtk_popover_set_autohide(GTK_POPOVER(pop), TRUE);

        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(box, "ctx-menu-box");
        gtk_widget_add_css_class(box, "ctx-settling");
        gtk_widget_set_can_focus(box, FALSE);

        char* upTitle = g_utf8_strup(it.name.c_str(), -1);
        GtkWidget* hdr = gtk_label_new(upTitle ? upTitle : it.name.c_str());
        if (upTitle) g_free(upTitle);
        gtk_widget_add_css_class(hdr, "ctx-title");
        gtk_widget_set_halign(hdr, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(box), hdr);

        for (const auto& act : it.ctxActions) {
            if (act.label == "---") {
                GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
                gtk_widget_add_css_class(sep, "ctx-sep");
                gtk_box_append(GTK_BOX(box), sep);
                continue;
            }
            GtkWidget* btn = gtk_button_new_with_label(act.label.c_str());
            gtk_widget_add_css_class(btn, "ctx-item");
            gtk_widget_set_can_focus(btn, FALSE);
            gtk_widget_set_focus_on_click(btn, FALSE);
            if (act.isDanger) gtk_widget_add_css_class(btn, "danger");
            if (GtkWidget* ch = gtk_button_get_child(GTK_BUTTON(btn))) gtk_widget_set_halign(ch, GTK_ALIGN_START);
            struct ClickCtx { GtkPopover* p; std::function<void()> cb; };
            auto* cc = new ClickCtx{GTK_POPOVER(pop), act.cb};
            g_signal_connect_data(
                btn, "clicked",
                G_CALLBACK((+[](GtkButton*, gpointer data) {
                    auto* c = static_cast<ClickCtx*>(data);
                    gtk_popover_popdown(c->p);
                    if (c->cb) c->cb();
                })),
                cc, +[](gpointer data, GClosure*) { delete static_cast<ClickCtx*>(data); }, static_cast<GConnectFlags>(0));
            gtk_box_append(GTK_BOX(box), btn);
        }

        gtk_popover_set_child(GTK_POPOVER(pop), box);
        g_signal_connect(pop, "closed", G_CALLBACK((+[](GtkPopover* p, gpointer data) {
            auto* self = static_cast<SnowLeopardDock*>(data);
            self->popoverOpen = false;
            self->hoverFrozen = false;
            self->pointerInside = false;
            self->hoveredItem = -1;
            self->updateTargetsFromPointer();
            self->updateInputRegion(true);
            writeOverlayFlag(false);
            gtk_widget_unparent(GTK_WIDGET(p));
        })), this);

        gtk_popover_popup(GTK_POPOVER(pop));

        g_object_ref(box);
        g_timeout_add(130, +[](gpointer data) -> gboolean {
            GtkWidget* b = GTK_WIDGET(data);
            gtk_widget_remove_css_class(b, "ctx-settling");
            g_object_unref(b);
            return G_SOURCE_REMOVE;
        }, box);
    }

    void updateSettingBool(const std::string& key, bool val) {
        std::string path = homeDir() + "/.config/snowleopard/settings.json";
        json j = json::object();
        {
            std::ifstream in(path);
            if (in) {
                try { in >> j; } catch (...) { j = json::object(); }
            }
        }
        j[key] = val;
        {
            std::ofstream out(path);
            out << j.dump(2) << "\n";
        }
        reloadThemeAndSettings();
    }

    void openDockOptionsMenu(double x) {
        closeOtherPopovers();
        writeOverlayFlag(true);
        popoverOpen = true;
        hoverFrozen = true;
        labelAlpha = 0.0;
        updateInputRegion(true);
        gtk_widget_queue_draw(canvas);

        GtkWidget* pop = gtk_popover_new();
        gtk_widget_add_css_class(pop, "dock-popover");
        gtk_widget_set_parent(pop, canvas);
        GdkRectangle pt{
            static_cast<int>(std::round(x - 10.0)),
            FIXED_WIN_H - shelfPillHeight(),
            20,
            shelfPillHeight()
        };
        gtk_popover_set_pointing_to(GTK_POPOVER(pop), &pt);
        gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_TOP);
        gtk_popover_set_offset(GTK_POPOVER(pop), 0, -6);
        gtk_popover_set_has_arrow(GTK_POPOVER(pop), TRUE);
        gtk_popover_set_autohide(GTK_POPOVER(pop), TRUE);

        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(box, "ctx-menu-box");
        gtk_widget_add_css_class(box, "ctx-settling");
        gtk_widget_set_can_focus(box, FALSE);

        GtkWidget* hdr = gtk_label_new("DOCK");
        gtk_widget_add_css_class(hdr, "ctx-title");
        gtk_widget_set_halign(hdr, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(box), hdr);

        std::vector<CtxAction> acts = {
            {
                settings.dockAutohide
                    ? t("dock.autohide_off", "Desativar Ocultamento Automático")
                    : t("dock.autohide_on", "Ativar Ocultamento Automático"),
                [this]() { updateSettingBool("dock_autohide", !settings.dockAutohide); },
                false
            },
            {
                settings.dockHoverEffect
                    ? t("dock.mag_off", "Desativar Ampliação")
                    : t("dock.mag_on", "Ativar Ampliação"),
                [this]() { updateSettingBool("dock_hover_effect", !settings.dockHoverEffect); },
                false
            },
            {"---", nullptr, false},
            {
                t("dock.settings", "Ajustes da Dock..."),
                []() { runDetached(homeDir() + "/.local/bin/snowleopard-settings"); },
                false
            }
        };

        for (const auto& act : acts) {
            if (act.label == "---") {
                GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
                gtk_widget_add_css_class(sep, "ctx-sep");
                gtk_box_append(GTK_BOX(box), sep);
                continue;
            }
            GtkWidget* btn = gtk_button_new_with_label(act.label.c_str());
            gtk_widget_add_css_class(btn, "ctx-item");
            gtk_widget_set_can_focus(btn, FALSE);
            gtk_widget_set_focus_on_click(btn, FALSE);
            if (GtkWidget* ch = gtk_button_get_child(GTK_BUTTON(btn))) gtk_widget_set_halign(ch, GTK_ALIGN_START);
            struct ClickCtx { GtkPopover* p; std::function<void()> cb; };
            auto* cc = new ClickCtx{GTK_POPOVER(pop), act.cb};
            g_signal_connect_data(
                btn, "clicked",
                G_CALLBACK((+[](GtkButton*, gpointer data) {
                    auto* c = static_cast<ClickCtx*>(data);
                    gtk_popover_popdown(c->p);
                    if (c->cb) c->cb();
                })),
                cc, +[](gpointer data, GClosure*) { delete static_cast<ClickCtx*>(data); }, static_cast<GConnectFlags>(0));
            gtk_box_append(GTK_BOX(box), btn);
        }

        gtk_popover_set_child(GTK_POPOVER(pop), box);
        g_signal_connect(pop, "closed", G_CALLBACK((+[](GtkPopover* p, gpointer data) {
            auto* self = static_cast<SnowLeopardDock*>(data);
            self->popoverOpen = false;
            self->hoverFrozen = false;
            self->pointerInside = false;
            self->hoveredItem = -1;
            self->updateTargetsFromPointer();
            self->updateInputRegion(true);
            writeOverlayFlag(false);
            gtk_widget_unparent(GTK_WIDGET(p));
        })), this);

        gtk_popover_popup(GTK_POPOVER(pop));

        g_object_ref(box);
        g_timeout_add(130, +[](gpointer data) -> gboolean {
            GtkWidget* b = GTK_WIDGET(data);
            gtk_widget_remove_css_class(b, "ctx-settling");
            g_object_unref(b);
            return G_SOURCE_REMOVE;
        }, box);
    }

    // -----------------------------------------------------------------------
    // Minimize-Target Calculation (Exact Screen Coordinates!)
    // -----------------------------------------------------------------------

    OutputGeom primaryOutputGeom(const std::unordered_map<std::string, OutputGeom>& outs) const {
        if (GdkMonitor* pm = primaryMonitor()) {
            const char* conn = gdk_monitor_get_connector(pm);
            if (conn && *conn) {
                auto it = outs.find(conn);
                if (it != outs.end()) return it->second;
            }
            GdkRectangle geo{};
            gdk_monitor_get_geometry(pm, &geo);
            if (geo.width > 0 && geo.height > 0) {
                return OutputGeom{geo.x, geo.y, geo.width, geo.height};
            }
        }
        OutputGeom best{0, 0, screenWidth(), screenHeight()};
        int bestX = INT32_MAX;
        for (const auto& [name, og] : outs) {
            if (og.x < bestX) { bestX = og.x; best = og; }
        }
        return best;
    }

    int computeCurrentSlotTargetX(int64_t wfId, int fallbackX) const {
        int scrW = screenWidth();
        double winLeft = (static_cast<double>(scrW) - static_cast<double>(fixedWinW)) * 0.5;
        for (const auto& it : items) {
            if (it.minimized && !it.closing && it.primaryWfId == wfId) {
                double sx = winLeft + it.drawX + (it.drawW - BASE_SZ) * 0.5;
                return std::clamp(static_cast<int>(std::round(sx)), 8,
                                  std::max(8, scrW - static_cast<int>(BASE_SZ) - 8));
            }
        }
        return fallbackX;
    }

    void restoreMinimizedWithTarget(int64_t wfId) {
        auto outs = queryWayfireOutputs();
        OutputGeom prim = primaryOutputGeom(outs);
        int targetY = prim.h - baseBottomMargin() - 57;
        int slotX = computeCurrentSlotTargetX(wfId, prim.w / 2);

        OutputGeom viewOut = prim;
        for (const auto& c : lastClients) {
            if (c.wfId == wfId && !c.outputName.empty()) {
                auto it = outs.find(c.outputName);
                if (it != outs.end()) viewOut = it->second;
                break;
            }
        }
        int localTx = (prim.x + slotX) - viewOut.x;
        int localTy = (prim.y + targetY) - viewOut.y;
        {
            // Genie restore animation runs 330ms; wait 550ms before capturing so we never grab background pixels.
            std::lock_guard<std::mutex> lk(thumbMtx);
            int64_t endUs = g_get_monotonic_time() + 550000LL;
            if (viewAnimEndUs[wfId] < endUs) viewAnimEndUs[wfId] = endUs;
            thumbGen[wfId]++;
        }
        setViewMinimizeTargetSync(wfId, localTx, localTy);
        focusOrRestoreWindow(wfId, true);
    }

    void updateMinimizeTargets() {
        if (items.empty()) return;
        auto outs = queryWayfireOutputs();
        OutputGeom prim = primaryOutputGeom(outs);
        int scrW = prim.w > 0 ? prim.w : screenWidth();
        int scrH = prim.h > 0 ? prim.h : screenHeight();
        // Exact top-Y of resting icons inside the dock: FIXED_WIN_H - (FIXED_WIN_H - 11 - BASE_SZ) = 57
        int targetY = scrH - baseBottomMargin() - 57;

        // Compute exact resting layout ignoring closing ghosts so targets match final settled positions
        double innerW = 0.0;
        double offsetBeforeDl = -1.0;
        bool firstReal = true;
        std::unordered_map<int64_t, double> minOffset;
        for (const auto& it : items) {
            if (it.closing) continue;
            if (!firstReal) innerW += ITEM_GAP;
            firstReal = false;
            if (it.isDownloads) {
                offsetBeforeDl = innerW;
            }
            if (it.minimized && it.primaryWfId >= 0) {
                minOffset[it.primaryWfId] = innerW;
            }
            innerW += it.isSeparator ? SEP_W : (it.isSearchPill ? BASE_SZ * 1.5 : BASE_SZ);
        }

        double startX = (static_cast<double>(scrW) - innerW) * 0.5;
        double step = BASE_SZ + ITEM_GAP;
        double dlLeft = (offsetBeforeDl >= 0.0)
            ? (startX + offsetBeforeDl)
            : (startX + innerW - 2.0 * BASE_SZ - ITEM_GAP);

        std::vector<std::tuple<int64_t, int, int>> updates;
        for (const auto& c : lastClients) {
            if (c.wfId < 0 || IGNORED_CLASSES.count(toLower(c.wclass))) continue;
            int slotX = 0;
            auto it = minOffset.find(c.wfId);
            if (c.minimized && it != minOffset.end()) {
                slotX = static_cast<int>(std::round(startX + it->second));
            } else {
                // Minimizing any window (pinned or unpinned) always appends 1 new minimized thumbnail
                // immediately before Downloads, growing total dock width by +step and shifting left by step/2.
                double futureSlotLeft = dlLeft - step * 0.5;
                slotX = static_cast<int>(std::round(futureSlotLeft));
            }
            slotX = std::clamp(slotX, 8, std::max(8, scrW - static_cast<int>(BASE_SZ) - 8));

            // Convert Dock slot from primary-monitor global coordinates into this view's output-local coordinates
            // so windows on secondary monitors animate cleanly toward the primary monitor's Dock!
            OutputGeom viewOut = prim;
            if (!c.outputName.empty()) {
                auto oit = outs.find(c.outputName);
                if (oit != outs.end()) viewOut = oit->second;
            }
            int localTx = (prim.x + slotX) - viewOut.x;
            int localTy = (prim.y + targetY) - viewOut.y;
            updates.emplace_back(c.wfId, localTx, localTy);
        }
        if (updates.empty()) return;
        std::thread([updates = std::move(updates)]() {
            int fd = connectUnixSocket(findWayfireSocket());
            if (fd < 0) return;
            json reply;
            for (const auto& [vid, tx, ty] : updates) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%d,%d,46,46", tx, ty);
                json req = {
                    {"method", "window-rules/set-view-property"},
                    {"data", {{"id", vid}, {"property", "minimize-target"}, {"value", std::string(buf)}}}
                };
                if (!wayfireSendMsg(fd, req) || !wayfireRecvMsg(fd, reply)) break;
            }
            close(fd);
        }).detach();
    }

    void queueMinimizeTargetUpdate() {
        if (targetsQueued) return;
        targetsQueued = true;
        g_idle_add(+[](gpointer data) -> gboolean {
            auto* self = static_cast<SnowLeopardDock*>(data);
            self->targetsQueued = false;
            self->updateMinimizeTargets();
            return G_SOURCE_REMOVE;
        }, this);
    }

    // -----------------------------------------------------------------------
    // Thumbnails Capture
    // -----------------------------------------------------------------------

    static bool queryCapturableView(int64_t wfId, bool requireActivated,
                                    int& gx, int& gy, int& gw, int& gh, std::string& outName) {
        json views = wayfireCall("window-rules/list-views");
        if (!views.is_array()) return false;
        for (const auto& v : views) {
            if (!v.is_object()) continue;
            if (v.value("id", static_cast<int64_t>(-1)) != wfId) continue;
            if (!v.value("mapped", false) || v.value("minimized", false)) return false;
            if (requireActivated && !v.value("activated", false)) return false;
            if (!v.contains("geometry") || !v["geometry"].is_object()) return false;
            const auto& g = v["geometry"];
            gx = g.value("x", 0);
            gy = g.value("y", 0);
            gw = g.value("width", 0);
            gh = g.value("height", 0);
            outName = v.value("output-name", std::string(""));
            return gw >= 80 && gh >= 60;
        }
        return false;
    }

    void updateThumbVisibilityState(const std::vector<WayfireClient>& clients) {
        int64_t now = g_get_monotonic_time();
        std::set<int64_t> curMinIds, curVisIds, liveIds;
        for (const auto& c : clients) {
            if (IGNORED_CLASSES.count(toLower(c.wclass))) continue;
            liveIds.insert(c.wfId);
            if (c.minimized) curMinIds.insert(c.wfId);
            else curVisIds.insert(c.wfId);
        }
        std::lock_guard<std::mutex> lk(thumbMtx);
        for (int64_t id : curMinIds) {
            if (!minimizedThumbIds.count(id)) {
                thumbGen[id]++;
            }
        }
        for (const auto& c : clients) {
            if (IGNORED_CLASSES.count(toLower(c.wclass)) || c.minimized) continue;
            bool wasMin = minimizedThumbIds.count(c.wfId) > 0;
            bool newlyVisible = seenVisibleInit && !seenVisibleIds.count(c.wfId);
            if (wasMin || newlyVisible) {
                // Wait past Wayfire's open (320ms) / genie restore (330ms) animations before capturing.
                int64_t endUs = now + 550000LL;
                if (viewAnimEndUs[c.wfId] < endUs) viewAnimEndUs[c.wfId] = endUs;
                thumbGen[c.wfId]++;
            } else {
                auto git = lastClientGeom.find(c.wfId);
                if (git != lastClientGeom.end()) {
                    const auto& pg = git->second;
                    if (std::abs(pg.x - c.gx) > 4 || std::abs(pg.y - c.gy) > 4 ||
                        std::abs(pg.w - c.gw) > 4 || std::abs(pg.h - c.gh) > 4) {
                        int64_t endUs = now + 260000LL;
                        if (viewAnimEndUs[c.wfId] < endUs) viewAnimEndUs[c.wfId] = endUs;
                    }
                }
            }
            lastClientGeom[c.wfId] = {c.gx, c.gy, c.gw, c.gh};
        }
        minimizedThumbIds = std::move(curMinIds);
        seenVisibleIds = std::move(curVisIds);
        seenVisibleInit = true;
        if (pendingThumbTimer && minimizedThumbIds.count(pendingThumbWfId)) {
            g_source_remove(pendingThumbTimer);
            pendingThumbTimer = 0;
            pendingThumbWfId = -1;
        }
        for (auto it = viewAnimEndUs.begin(); it != viewAnimEndUs.end();) {
            if (!liveIds.count(it->first)) it = viewAnimEndUs.erase(it);
            else ++it;
        }
        for (auto it = lastClientGeom.begin(); it != lastClientGeom.end();) {
            if (!liveIds.count(it->first)) it = lastClientGeom.erase(it);
            else ++it;
        }
    }

    void captureThumbWorker(int64_t wfId, int gx, int gy, int gw, int gh,
                            const std::string& outName = "", bool requireActivated = true) {
        if (thumbBusy.exchange(true)) return;
        struct Guard { std::atomic<bool>& b; ~Guard() { b.store(false); } } guard{thumbBusy};

        uint64_t startGen = 0;
        int64_t preNow = g_get_monotonic_time();
        {
            std::lock_guard<std::mutex> lk(thumbMtx);
            if (minimizedThumbIds.count(wfId)) return;
            auto ait = viewAnimEndUs.find(wfId);
            if (ait != viewAnimEndUs.end() && ait->second > preNow) return;
            startGen = thumbGen[wfId];
        }

        // Always fetch live geometry right before grim so open/restore/move coordinates are exact.
        int liveX = gx, liveY = gy, liveW = gw, liveH = gh;
        std::string liveOut = outName;
        if (!queryCapturableView(wfId, requireActivated, liveX, liveY, liveW, liveH, liveOut)) return;

        int ox = 0, oy = 0, ow = screenWidth(), oh = screenHeight();
        if (!liveOut.empty()) {
            auto outs = queryWayfireOutputs();
            auto it = outs.find(liveOut);
            if (it != outs.end()) {
                ox = it->second.x; oy = it->second.y;
                ow = it->second.w; oh = it->second.h;
            }
        }
        int x0 = std::max(ox, ox + liveX), y0 = std::max(oy, oy + liveY);
        int x1 = std::min(ox + ow, ox + liveX + liveW), y1 = std::min(oy + oh, oy + liveY + liveH);
        int cw = x1 - x0, ch = y1 - y0;
        if (cw < 60 || ch < 50) return;

        char geomArg[64];
        std::snprintf(geomArg, sizeof(geomArg), "%d,%d %dx%d", x0, y0, cw, ch);
        int pipefd[2];
        if (pipe(pipefd) != 0) return;
        pid_t pid = fork();
        if (pid == 0) {
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
            int dn = open("/dev/null", O_WRONLY);
            if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
            execlp("grim", "grim", "-s", "0.16", "-g", geomArg, "-t", "ppm", "-", nullptr);
            _exit(127);
        }
        close(pipefd[1]);
        std::vector<guchar> bytes;
        guchar chunk[8192];
        ssize_t n;
        while ((n = read(pipefd[0], chunk, sizeof(chunk))) > 0) bytes.insert(bytes.end(), chunk, chunk + n);
        close(pipefd[0]);
        int st = 0;
        waitpid(pid, &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0 || bytes.empty()) return;

        // Re-check after grim completes so a window that started minimizing, animating, moving,
        // or lost focus during capture never overwrites its thumbnail with genie/background pixels.
        int postX = 0, postY = 0, postW = 0, postH = 0;
        std::string postOut;
        if (!queryCapturableView(wfId, requireActivated, postX, postY, postW, postH, postOut)) return;
        if (std::abs(postX - liveX) > 8 || std::abs(postY - liveY) > 8 ||
            std::abs(postW - liveW) > 8 || std::abs(postH - liveH) > 8) return;

        GdkPixbufLoader* loader = gdk_pixbuf_loader_new_with_type("pnm", nullptr);
        if (!loader) return;
        if (gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr)) {
            gdk_pixbuf_loader_close(loader, nullptr);
            if (GdkPixbuf* pb = gdk_pixbuf_loader_get_pixbuf(loader)) {
                g_object_ref(pb);
                std::lock_guard<std::mutex> lk(thumbMtx);
                auto ait = viewAnimEndUs.find(wfId);
                bool animTriggeredDuringCap = (ait != viewAnimEndUs.end() && ait->second > preNow);
                if (minimizedThumbIds.count(wfId) || thumbGen[wfId] != startGen || animTriggeredDuringCap) {
                    g_object_unref(pb);
                } else {
                    auto old = windowThumbs.find(wfId);
                    if (old != windowThumbs.end() && old->second) g_object_unref(old->second);
                    windowThumbs[wfId] = pb;
                    thumbCaptureUs[wfId] = g_get_monotonic_time();
                }
            }
        }
        g_object_unref(loader);
    }

    void scheduleThumbCapture(const WayfireClient& c) {
        if (c.wfId < 0 || c.minimized) return;
        int64_t now = g_get_monotonic_time();
        bool hasThumb = false;
        int64_t animWaitMs = 0;
        {
            std::lock_guard<std::mutex> lk(thumbMtx);
            if (minimizedThumbIds.count(c.wfId)) return;
            hasThumb = windowThumbs.count(c.wfId) > 0;
            auto it = thumbCaptureUs.find(c.wfId);
            if (hasThumb && it != thumbCaptureUs.end() && (now - it->second) < 2500000LL) return;
            auto ait = viewAnimEndUs.find(c.wfId);
            if (ait != viewAnimEndUs.end() && ait->second > now) {
                animWaitMs = (ait->second - now + 999) / 1000 + 20;
            }
        }
        guint delayMs = static_cast<guint>(std::max<int64_t>(hasThumb ? 180 : 140, animWaitMs));
        if (pendingThumbTimer && pendingThumbWfId == c.wfId) {
            // If an animation just extended the wait time, reschedule with the longer delay.
            if (animWaitMs == 0) return;
        }
        if (pendingThumbTimer) { g_source_remove(pendingThumbTimer); pendingThumbTimer = 0; }
        pendingThumbWfId = c.wfId;
        struct CapData { SnowLeopardDock* dock; WayfireClient c; };
        auto* cd = new CapData{this, c};
        pendingThumbTimer = g_timeout_add(delayMs, +[](gpointer data) -> gboolean {
            auto* d = static_cast<CapData*>(data);
            d->dock->pendingThumbTimer = 0;
            d->dock->pendingThumbWfId = -1;
            std::thread([dock = d->dock, wc = d->c]() {
                dock->captureThumbWorker(wc.wfId, wc.gx, wc.gy, wc.gw, wc.gh, wc.outputName, true);
            }).detach();
            delete d;
            return G_SOURCE_REMOVE;
        }, cd);
    }

    // -----------------------------------------------------------------------
    // Pinning / Reordering / Unpinning (Drag-and-Drop)
    // -----------------------------------------------------------------------

    bool pinFromPayload(const std::string& jsonStr, int insertIdx = -1) {
        try {
            json app = json::parse(jsonStr);
            std::string name = app.value("name", std::string("App"));
            std::string exec = app.value("exec", std::string(""));
            std::string icon = app.value("icon", std::string("application-x-executable"));
            std::string wclass = app.value("class", app.value("wmclass", toLower(name)));
            if (exec.empty()) return false;
            for (const auto& ex : pinned) {
                if (toLower(ex.name) == toLower(name) || (!ex.exec.empty() && ex.exec == exec)) return true;
            }
            PinnedItem ni{name, wclass, icon, exec};
            if (insertIdx >= 0 && insertIdx <= static_cast<int>(pinned.size())) pinned.insert(pinned.begin() + insertIdx, ni);
            else pinned.push_back(ni);
            savePinnedConfig(pinned);
            syncDock(true);
            return true;
        } catch (...) { return false; }
    }

    bool reorderPinned(int fromIdx, int toIdx) {
        if (fromIdx == toIdx || fromIdx < 0 || fromIdx >= static_cast<int>(pinned.size()) ||
            toIdx < 0 || toIdx >= static_cast<int>(pinned.size())) return false;
        PinnedItem item = pinned[fromIdx];
        pinned.erase(pinned.begin() + fromIdx);
        pinned.insert(pinned.begin() + toIdx, item);
        savePinnedConfig(pinned);
        syncDock(true);
        return true;
    }

    void unpinIndex(int idx) {
        if (idx < 0 || idx >= static_cast<int>(pinned.size())) return;
        if (toLower(pinned[idx].exec).find("launchpad") != std::string::npos) return;
        pinned.erase(pinned.begin() + idx);
        savePinnedConfig(pinned);
        syncDock(true);
    }

    // -----------------------------------------------------------------------
    // Dock State Sync
    // -----------------------------------------------------------------------

    bool isTrashNonEmpty() const {
        std::string tr = homeDir() + "/.local/share/Trash/files";
        std::error_code ec;
        if (!fs::is_directory(tr, ec)) return false;
        return fs::directory_iterator(tr, ec) != fs::directory_iterator();
    }

    void updateFocusInPlace(const std::string& activeAddr) {
        lastActiveAddr = activeAddr;
        for (auto& it : items) {
            if (it.isSeparator || it.minimized) continue;
            it.focused = it.running && (std::find(it.addrs.begin(), it.addrs.end(), activeAddr) != it.addrs.end());
        }
        if (canvas) gtk_widget_queue_draw(canvas);
    }

    void activateAppWindows(const std::vector<WayfireClient>& wins,
                            const std::vector<WayfireClient>& minWins,
                            const std::string& execCmd,
                            const std::string& bkey,
                            bool isLaunchpad) {
        if (!wins.empty()) {
            startBounce(bkey, false);
            if (settings.dockCycleWindows && wins.size() > 1) {
                std::string liveActive = lastActiveAddr;
                std::string qActive;
                std::vector<WayfireClient> qClients;
                if (queryWayfireClients(qActive, qClients)) {
                    liveActive = qActive;
                }
                // Sort stably by wfId so Wayfire stacking changes never cause 2-window ping-pong
                std::vector<WayfireClient> ordered = wins;
                std::sort(ordered.begin(), ordered.end(),
                          [](const WayfireClient& a, const WayfireClient& b) {
                              return a.wfId < b.wfId;
                          });
                size_t targetIdx = 0;
                bool foundActive = false;
                for (size_t i = 0; i < ordered.size(); ++i) {
                    if (ordered[i].address == liveActive) {
                        targetIdx = (i + 1) % ordered.size();
                        foundActive = true;
                        break;
                    }
                }
                if (!foundActive) {
                    auto it = lastFocusedByApp.find(bkey);
                    if (it != lastFocusedByApp.end()) {
                        for (size_t i = 0; i < ordered.size(); ++i) {
                            if (ordered[i].wfId == it->second) {
                                targetIdx = i;
                                break;
                            }
                        }
                    }
                }
                const WayfireClient& target = ordered[targetIdx];
                focusOrRestoreWindow(target.wfId, target.minimized);
                lastFocusedByApp[bkey] = target.wfId;
                updateFocusInPlace(target.address);
                return;
            }
            // Bring ALL visible windows of this app to the front (keeping wins[0] focused on top)
            for (auto wit = wins.rbegin(); wit != wins.rend(); ++wit) {
                focusOrRestoreWindow(wit->wfId, wit->minimized);
            }
            lastFocusedByApp[bkey] = wins[0].wfId;
        } else if (!minWins.empty()) {
            startBounce(bkey, false);
            restoreMinimizedWithTarget(minWins[0].wfId);
        } else if (!execCmd.empty()) {
            if (!isLaunchpad) startBounce(bkey, true);
            runDetached(execCmd);
        }
    }

    void syncDock(bool force = false) {
        updateFullscreenState();
        std::string activeAddr;
        std::vector<WayfireClient> clients;
        if (!queryWayfireClients(activeAddr, clients)) {
            if (!force) return;
            clients = lastClients;
            activeAddr = lastActiveAddr;
        } else {
            lastClients = clients;
        }

        bool trashFull = isTrashNonEmpty();
        std::vector<WayfireClient> visibleClients, minimizedClients;
        updateThumbVisibilityState(clients);
        for (const auto& c : clients) {
            if (IGNORED_CLASSES.count(toLower(c.wclass))) continue;
            if (c.minimized) minimizedClients.push_back(c);
            else {
                visibleClients.push_back(c);
                if (c.activated) scheduleThumbCapture(c);
            }
        }

        // Preserve chronological minimize order (newly minimized windows always append at the end, right before Downloads)
        {
            std::unordered_map<int64_t, WayfireClient> minById;
            for (const auto& mw : minimizedClients) minById[mw.wfId] = mw;
            minOrder.erase(
                std::remove_if(minOrder.begin(), minOrder.end(),
                               [&](int64_t id) { return !minById.count(id); }),
                minOrder.end());
            for (const auto& mw : minimizedClients) {
                if (std::find(minOrder.begin(), minOrder.end(), mw.wfId) == minOrder.end()) {
                    minOrder.push_back(mw.wfId);
                }
            }
            minimizedClients.clear();
            for (int64_t id : minOrder) {
                minimizedClients.push_back(minById[id]);
            }
        }

        {
            std::set<int64_t> liveIds;
            for (const auto& c : clients) liveIds.insert(c.wfId);
            std::lock_guard<std::mutex> lk(thumbMtx);
            for (auto it = windowThumbs.begin(); it != windowThumbs.end();) {
                if (!liveIds.count(it->first)) {
                    if (it->second) g_object_unref(it->second);
                    thumbCaptureUs.erase(it->first);
                    thumbGen.erase(it->first);
                    it = windowThumbs.erase(it);
                } else ++it;
            }
        }

        // Group Spotify miniplayer (CEF Document PiP window reporting app-id "Chromium")
        // under "spotify" by checking title AND process ownership (/proc/<pid>/{comm,cmdline}).
        auto isSpotifyProcess = [](int pid) -> bool {
            int cur = pid;
            for (int depth = 0; depth < 3 && cur > 1; ++depth) {
                std::string base = "/proc/" + std::to_string(cur);
                {
                    std::ifstream comm(base + "/comm");
                    std::string s;
                    if (comm && std::getline(comm, s) && toLower(s).find("spotify") != std::string::npos)
                        return true;
                }
                {
                    std::ifstream cmd(base + "/cmdline", std::ios::binary);
                    if (cmd) {
                        std::string s((std::istreambuf_iterator<char>(cmd)), std::istreambuf_iterator<char>());
                        if (toLower(s).find("spotify") != std::string::npos) return true;
                    }
                }
                // Walk up parent PID (ppid is 4th field in /proc/<pid>/stat after last ')')
                std::ifstream statf(base + "/stat");
                std::string line;
                if (!statf || !std::getline(statf, line)) break;
                size_t rp = line.rfind(')');
                if (rp == std::string::npos || rp + 2 >= line.size()) break;
                std::istringstream iss(line.substr(rp + 2));
                char state = 0;
                int ppid = -1;
                if (!(iss >> state >> ppid)) break;
                cur = ppid;
            }
            return false;
        };

        auto effectiveClass = [&](const WayfireClient& c) -> std::string {
            std::string lc = toLower(c.wclass);
            std::string lt = toLower(c.title);
            if (lc == "chromium" || lc == "chromium-browser" || lc == "google-chrome" || lc == "chrome" || lc.empty()) {
                if (lt.find("spotify") != std::string::npos ||
                    lt.find("miniplayer") != std::string::npos ||
                    lt.find("mini player") != std::string::npos ||
                    isSpotifyProcess(c.pid)) {
                    return "spotify";
                }
            }
            return c.wclass;
        };

        std::set<std::string> matchedPinnedAddrs;
        std::vector<std::vector<WayfireClient>> pinnedWins(pinned.size());
        std::vector<std::vector<WayfireClient>> pinnedMinWins(pinned.size());
        for (size_t i = 0; i < pinned.size(); ++i) {
            if (pinned[i].wclass.empty()) continue;
            for (const auto& c : visibleClients) {
                if (classMatches(pinned[i].wclass, effectiveClass(c))) {
                    pinnedWins[i].push_back(c);
                    matchedPinnedAddrs.insert(c.address);
                }
            }
            for (const auto& c : minimizedClients) {
                if (classMatches(pinned[i].wclass, effectiveClass(c))) {
                    pinnedMinWins[i].push_back(c);
                    matchedPinnedAddrs.insert(c.address);
                }
            }
        }

        std::map<std::string, std::vector<WayfireClient>> unpinnedGroups;
        std::map<std::string, std::vector<WayfireClient>> unpinnedMinGroups;
        std::vector<std::string> unpinnedOrder;
        std::set<std::string> unpinnedSeen;
        for (const auto& c : visibleClients) {
            if (matchedPinnedAddrs.count(c.address)) continue;
            std::string k = toLower(effectiveClass(c));
            if (!unpinnedSeen.count(k)) {
                unpinnedSeen.insert(k);
                unpinnedOrder.push_back(k);
            }
            unpinnedGroups[k].push_back(c);
        }
        for (const auto& c : minimizedClients) {
            if (matchedPinnedAddrs.count(c.address)) continue;
            std::string k = toLower(effectiveClass(c));
            if (!unpinnedSeen.count(k)) {
                unpinnedSeen.insert(k);
                unpinnedOrder.push_back(k);
            }
            unpinnedMinGroups[k].push_back(c);
        }

        std::ostringstream sig;
        for (size_t i = 0; i < pinned.size(); ++i)
            sig << "P:" << pinned[i].name << ":" << pinned[i].icon << ":" << pinnedWins[i].size() << ":" << pinnedMinWins[i].size() << ";";
        for (const auto& k : unpinnedOrder)
            sig << "U:" << k << ":" << unpinnedGroups[k].size() << ":" << unpinnedMinGroups[k].size() << ";";
        for (const auto& mw : minimizedClients)
            sig << "M:" << mw.address << ":" << mw.wclass << ";";
        sig << "T:" << (trashFull ? 1 : 0) << ";SP:" << (settings.dockSearchPill ? 1 : 0);

        std::string curSig = sig.str();
        if (!force && curSig == lastStructSig) {
            if (activeAddr != lastActiveAddr) updateFocusInPlace(activeAddr);
            queueMinimizeTargetUpdate();
            return;
        }

        lastStructSig = curSig;
        lastActiveAddr = activeAddr;

        // Snapshot previous minimized AND unpinned items so new items smoothly expand in
        // and closed/restored items smoothly shrink out!
        struct PrevSlotSnap {
            double slotScale = 1.0;
            cairo_surface_t* surf = nullptr;
            std::string name;
            int64_t primaryWfId = -1;
        };
        std::map<std::string, PrevSlotSnap> prevMin;
        std::vector<std::string> prevMinOrder;
        std::map<std::string, PrevSlotSnap> prevUnpin;
        std::vector<std::string> prevUnpinOrder;
        for (const auto& it : items) {
            if (!it.animId.empty() && it.slotScale > 0.02) {
                PrevSlotSnap s;
                s.slotScale = it.slotScale;
                s.surf = it.surf ? cairo_surface_reference(it.surf) : nullptr;
                s.name = it.name;
                s.primaryWfId = it.primaryWfId;
                if (it.minimized) {
                    prevMin[it.animId] = s;
                    prevMinOrder.push_back(it.animId);
                } else if (it.animId.rfind("run:", 0) == 0) {
                    prevUnpin[it.animId] = s;
                    prevUnpinOrder.push_back(it.animId);
                } else {
                    if (s.surf) cairo_surface_destroy(s.surf);
                }
            }
        }

        clearItems();
        bool needSlotAnim = false;

        // 1. Pinned items
        for (size_t idx = 0; idx < pinned.size(); ++idx) {
            const auto& entry = pinned[idx];
            const auto& wins = pinnedWins[idx];
            const auto& minWins = pinnedMinWins[idx];
            DockItem di;
            di.name = entry.name;
            di.bounceKey = "pin:" + toLower(entry.name);
            di.pinnedIdx = static_cast<int>(idx);
            di.running = !wins.empty() || !minWins.empty();
            if (di.running) finishBounceSmoothly(di.bounceKey);
            for (const auto& w : wins) {
                di.addrs.push_back(w.address);
                if (w.address == activeAddr) {
                    di.focused = true;
                    lastFocusedByApp[di.bounceKey] = w.wfId;
                }
            }
            if (!wins.empty()) di.primaryWfId = wins[0].wfId;
            else if (!minWins.empty()) di.primaryWfId = minWins[0].wfId;
            di.surf = getCachedIconSurf(entry.icon, "application-x-executable", false);

            std::string execCmd = resolveLaunchCommand(entry.exec, entry.wclass, entry.name);
            std::string bkey = di.bounceKey;
            bool isLaunchpad = toLower(execCmd).find("launchpad") != std::string::npos;
            if (!execCmd.empty()) {
                if (isLaunchpad)
                    di.ctxActions.push_back({t("dock.open_launchpad", "Abrir Launchpad"), [execCmd]() { runDetached(execCmd); }, false});
                else
                    di.ctxActions.push_back({t("dock.new_window", "Nova Janela"), [this, execCmd, bkey]() {
                        startBounce(bkey, false);
                        runDetached(execCmd);
                    }, false});
            }
            for (const auto& dact : findDesktopActions(entry.wclass, entry.name)) {
                std::string ae = dact.exec;
                di.ctxActions.push_back({dact.label, [this, ae, bkey]() {
                    startBounce(bkey, false);
                    runDetached(ae);
                }, false});
            }
            if (!isLaunchpad) {
                if (!di.ctxActions.empty()) di.ctxActions.push_back({"---", nullptr, false});
                int pidx = static_cast<int>(idx);
                di.ctxActions.push_back({t("dock.unpin", "Remover da Dock"), [this, pidx]() { unpinIndex(pidx); }, true});
            }
            if (!wins.empty()) {
                WayfireClient w0 = wins[0];
                di.ctxActions.push_back({"---", nullptr, false});
                di.ctxActions.push_back({t("dock.focus", "Mostrar / Focar"), [w0]() { focusOrRestoreWindow(w0.wfId, w0.minimized); }, false});
                di.ctxActions.push_back({t("dock.minimize", "Minimizar"), [this, w0]() {
                    updateMinimizeTargets();
                    if (w0.activated) captureThumbWorker(w0.wfId, w0.gx, w0.gy, w0.gw, w0.gh, w0.outputName, false);
                    minimizeWindow(w0.wfId);
                }, false});
                di.ctxActions.push_back({t("dock.close", "Fechar"), [w0]() { closeWindow(w0.wfId); }, true});
            } else if (!minWins.empty()) {
                WayfireClient w0 = minWins[0];
                di.ctxActions.push_back({"---", nullptr, false});
                di.ctxActions.push_back({t("dock.restore", "Restaurar Janela"), [this, wid = w0.wfId]() { restoreMinimizedWithTarget(wid); }, false});
                di.ctxActions.push_back({t("dock.close", "Fechar"), [w0]() { closeWindow(w0.wfId); }, true});
            }
            di.onClick = [this, wins, minWins, execCmd, bkey, isLaunchpad]() {
                activateAppWindows(wins, minWins, execCmd, bkey, isLaunchpad);
            };
            di.onMiddleClick = [this, execCmd, bkey, isLaunchpad]() {
                if (!execCmd.empty()) {
                    if (!isLaunchpad) startBounce(bkey, false);
                    runDetached(execCmd);
                }
            };
            items.push_back(std::move(di));

            // Optional Frutiger Aero "Pesquisar" pill (75% H x 1.5x W) right after the first icon
            if (idx == 0 && settings.dockSearchPill) {
                DockItem sp;
                sp.isSearchPill = true;
                sp.name = (langCode.rfind("pt", 0) == 0) ? "Pesquisar" : "Search";
                sp.bounceKey = "search-pill";
                sp.onClick = []() {
                    runDetached(homeDir() + "/.local/bin/snowleopard-spotlight");
                };
                items.push_back(std::move(sp));
            }
        }

        // 2. Unpinned running apps (stays visible even when all windows are minimized, just like macOS!)
        std::set<std::string> emittedUnpinIds;
        auto makeUnpinnedItem = [&](const std::string& k, double initialSlotScale, bool isNew) {
            const auto& wins = unpinnedGroups[k];
            const auto& minWins = unpinnedMinGroups[k];
            const WayfireClient& rep = !wins.empty() ? wins[0] : minWins[0];
            const DesktopInfo* dinfo = lookupDesktopInfo(desktopIcons, k, rep.pid);
            std::string iconName = dinfo ? dinfo->icon : k;
            std::string friendly = dinfo ? dinfo->name : friendlyAppNameFromClass(k);
            if (friendly.empty()) friendly = rep.title.empty() ? k : rep.title;
            std::string realExec = (dinfo && !dinfo->exec.empty()) ? dinfo->exec : k;
            DockItem di;
            di.animId = "run:" + k;
            di.slotScale = initialSlotScale;
            if (di.slotScale < 0.995) needSlotAnim = true;
            di.name = friendly;
            di.bounceKey = "run:" + k;
            di.running = true;
            if (isNew) startBounce(di.bounceKey, false);
            for (const auto& w : wins) {
                di.addrs.push_back(w.address);
                if (w.address == activeAddr) {
                    di.focused = true;
                    lastFocusedByApp[di.bounceKey] = w.wfId;
                }
            }
            for (const auto& mw : minWins) {
                di.addrs.push_back(mw.address);
            }
            WayfireClient w0 = rep;
            di.primaryWfId = w0.wfId;
            di.surf = getCachedIconSurf(iconName, "application-x-executable", false);
            std::string bkey = di.bounceKey;
            di.onClick = [this, wins, minWins, bkey]() {
                activateAppWindows(wins, minWins, "", bkey, false);
            };
            di.ctxActions.push_back({t("dock.pin", "Fixar na Dock"), [this, friendly, k, iconName, realExec]() {
                pinned.push_back(PinnedItem{friendly, k, iconName, realExec});
                savePinnedConfig(pinned);
                syncDock(true);
            }, false});
            di.ctxActions.push_back({"---", nullptr, false});
            if (!wins.empty()) {
                di.ctxActions.push_back({t("dock.focus", "Mostrar / Focar"), [w0]() { focusOrRestoreWindow(w0.wfId, w0.minimized); }, false});
                di.ctxActions.push_back({t("dock.minimize", "Minimizar"), [this, w0]() {
                    updateMinimizeTargets();
                    if (w0.activated) captureThumbWorker(w0.wfId, w0.gx, w0.gy, w0.gw, w0.gh, w0.outputName, false);
                    minimizeWindow(w0.wfId);
                }, false});
            } else {
                di.ctxActions.push_back({t("dock.restore", "Restaurar Janela"), [this, wid = w0.wfId]() { restoreMinimizedWithTarget(wid); }, false});
            }
            di.ctxActions.push_back({t("dock.close", "Fechar Janela"), [w0]() { closeWindow(w0.wfId); }, true});
            items.push_back(std::move(di));
        };

        for (const auto& pid : prevUnpinOrder) {
            std::string k = pid.substr(4);
            if (unpinnedSeen.count(k)) {
                makeUnpinnedItem(k, prevUnpin[pid].slotScale, false);
                emittedUnpinIds.insert(pid);
            } else {
                auto& s = prevUnpin[pid];
                if (s.slotScale > 0.05) {
                    DockItem ghost;
                    ghost.animId = pid;
                    ghost.name = s.name;
                    ghost.closing = true;
                    ghost.slotScale = s.slotScale;
                    ghost.primaryWfId = s.primaryWfId;
                    ghost.surf = s.surf ? cairo_surface_reference(s.surf) : nullptr;
                    items.push_back(std::move(ghost));
                    needSlotAnim = true;
                }
            }
        }
        for (const auto& k : unpinnedOrder) {
            std::string aid = "run:" + k;
            if (!emittedUnpinIds.count(aid)) {
                makeUnpinnedItem(k, hasBuiltOnce ? 0.02 : 1.0, hasBuiltOnce);
            }
        }
        for (auto& kv : prevUnpin) {
            if (kv.second.surf) cairo_surface_destroy(kv.second.surf);
        }

        // Separator
        {
            DockItem sep;
            sep.isSeparator = true;
            items.push_back(std::move(sep));
        }

        // 3. Minimized window miniature thumbnails
        // Preserve exact slot positions: keep existing items & shrinking ghosts in prevMinOrder
        // so restoring index 0 shrinks in place without shifting right-side neighbors immediately,
        // and append any newly minimized windows at the right end (before Downloads).
        std::string minTag = t("dock.minimized_tag", "Minimizada");
        std::unordered_map<std::string, WayfireClient> liveMinByAnimId;
        for (const auto& mw : minimizedClients) {
            liveMinByAnimId["min:" + std::to_string(mw.wfId)] = mw;
        }
        std::set<std::string> emittedMinIds;

        auto makeMinimizedItem = [&](const WayfireClient& mw, double initialSlotScale) {
            std::string kl = toLower(mw.wclass);
            const DesktopInfo* dinfo = lookupDesktopInfo(desktopIcons, kl, mw.pid);
            std::string iconName = dinfo ? dinfo->icon : kl;
            std::string friendly = dinfo ? dinfo->name : friendlyAppNameFromClass(kl);
            if (friendly.empty()) friendly = mw.title.empty() ? kl : mw.title;
            DockItem di;
            di.animId = "min:" + std::to_string(mw.wfId);
            di.slotScale = initialSlotScale;
            if (di.slotScale < 0.995) needSlotAnim = true;
            di.name = formatMinimizedLabel(mw.title, friendly, minTag);
            di.running = true;
            di.minimized = true;
            di.primaryWfId = mw.wfId;
            di.addrs = {mw.address};
            di.surf = getMinimizedThumbSurf(mw.wfId, iconName, "application-x-executable");
            int64_t wid = mw.wfId;
            di.onClick = [this, wid]() { restoreMinimizedWithTarget(wid); };
            di.ctxActions = {
                {t("dock.restore", "Restaurar Janela"), [this, wid]() { restoreMinimizedWithTarget(wid); }, false},
                {t("dock.close", "Fechar Janela"), [wid]() { closeWindow(wid); }, true},
            };
            items.push_back(std::move(di));
        };

        for (const auto& pid : prevMinOrder) {
            auto lit = liveMinByAnimId.find(pid);
            if (lit != liveMinByAnimId.end()) {
                makeMinimizedItem(lit->second, prevMin[pid].slotScale);
                emittedMinIds.insert(pid);
            } else {
                auto& s = prevMin[pid];
                if (s.slotScale > 0.05) {
                    DockItem ghost;
                    ghost.animId = pid;
                    ghost.name = s.name;
                    ghost.minimized = true;
                    ghost.closing = true;
                    ghost.slotScale = s.slotScale;
                    ghost.primaryWfId = s.primaryWfId;
                    ghost.surf = s.surf ? cairo_surface_reference(s.surf) : nullptr;
                    items.push_back(std::move(ghost));
                    needSlotAnim = true;
                }
            }
        }
        for (const auto& mw : minimizedClients) {
            std::string aid = "min:" + std::to_string(mw.wfId);
            if (!emittedMinIds.count(aid)) {
                makeMinimizedItem(mw, hasBuiltOnce ? 0.02 : 1.0);
            }
        }
        for (auto& kv : prevMin) {
            if (kv.second.surf) cairo_surface_destroy(kv.second.surf);
        }

        // 4. Downloads Fan
        {
            auto resolveDownloadsDir = []() -> std::string {
                std::string home = homeDir();
                std::error_code ec;
                const char* xdg = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
                if (xdg && xdg[0] != '\0' && std::string(xdg) != home) {
                    if (fs::is_directory(xdg, ec)) return std::string(xdg);
                    fs::create_directories(xdg, ec);
                    if (fs::is_directory(xdg, ec)) return std::string(xdg);
                }
                for (const char* name : {"Downloads", "Transferências", "Descargas"}) {
                    std::string cand = home + "/" + name;
                    if (fs::is_directory(cand, ec)) return cand;
                }
                std::string fallback = home + "/Downloads";
                fs::create_directories(fallback, ec);
                return fallback;
            };
            auto openDownloadsDir = [resolveDownloadsDir]() {
                std::string p = resolveDownloadsDir();
                std::string esc;
                for (char c : p) {
                    if (c == '\'') esc += "'\\''";
                    else esc += c;
                }
                runDetached("nemo '" + esc + "'");
            };
            auto openDlFan = [this]() {
                double winLeft = (static_cast<double>(screenWidth()) - static_cast<double>(fixedWinW)) * 0.5;
                int xPos = screenWidth() / 2 + 200;
                for (const auto& it : items) {
                    if (it.isDownloads) {
                        xPos = static_cast<int>(std::round(winLeft + it.drawX - 16.0));
                        break;
                    }
                }
                xPos = std::clamp(xPos, 20, screenWidth() - 560);
                runDetached(homeDir() + "/.local/bin/snowleopard-downloads-fan --toggle " + std::to_string(xPos));
            };
            DockItem dl;
            dl.isDownloads = true;
            dl.name = t("dock.downloads", "Downloads");
            dl.surf = getCachedIconSurf("folder-download", "folder", true);
            dl.onClick = openDlFan;
            dl.onMiddleClick = openDownloadsDir;
            dl.ctxActions = {
                {t("dock.show_fan", "Mostrar Leque (5 Recentes)"), openDlFan, false},
                {t("dock.open_downloads", "Abrir Pasta Downloads"), openDownloadsDir, false},
            };
            items.push_back(std::move(dl));
        }

        // 5. Trash
        {
            DockItem tr;
            tr.name = t("dock.trash", "Lixeira");
            tr.surf = getCachedIconSurf(trashFull ? "user-trash-full" : "user-trash", "user-trash", true);
            tr.onClick = []() { runDetached("nemo trash:///"); };
            tr.ctxActions = {
                {t("dock.open_trash", "Abrir Lixeira"), []() { runDetached("nemo trash:///"); }, false},
                {t("dock.empty_trash", "Esvaziar Lixeira"), [this]() {
                    runDetached("gio trash --empty");
                    g_timeout_add(600, +[](gpointer data) -> gboolean {
                        static_cast<SnowLeopardDock*>(data)->syncDock(true);
                        return G_SOURCE_REMOVE;
                    }, this);
                }, true},
            };
            items.push_back(std::move(tr));
        }

        hasBuiltOnce = true;
        recomputeFixedSurfaceGeometry();
        if (pointerInside) updateTargetsFromPointer();
        if (needSlotAnim) ensureTickRunning();
        if (canvas) gtk_widget_queue_draw(canvas);
        queueMinimizeTargetUpdate();
    }

    void reloadThemeAndSettings() {
        std::string prevMon = settings.dockMonitor;
        std::string prevPrim = settings.primaryOutput;
        bool prevPill = settings.dockSearchPill;
        std::string prevCfgWp = settings.wallpaper;
        settings = loadSettings();
        if (!activeBlurWpOverride.empty() && settings.wallpaper == prevCfgWp) {
            settings.wallpaper = activeBlurWpOverride;
        } else if (settings.wallpaper != prevCfgWp) {
            activeBlurWpOverride.clear();
        }
        bool monChanged = (prevMon != settings.dockMonitor || prevPrim != settings.primaryOutput);
        bool pillChanged = (prevPill != settings.dockSearchPill);
        std::string newLang = resolveLocaleCode(settings);
        bool langChanged = (newLang != langCode);
        if (langChanged) {
            langCode = newLang;
            loc = loadLocaleMap(langCode);
        }
        bool iconChanged = !hasIconKey || (settings.darkMode != lastDark) ||
                           (settings.macosIcons != lastMacos) || (settings.iconTheme != lastIconTheme);
        if (iconChanged) {
            hasIconKey = true;
            lastDark = settings.darkMode;
            lastMacos = settings.macosIcons;
            lastIconTheme = settings.iconTheme;
            if (theme) g_object_unref(theme);
            theme = makeIconTheme(settings.iconTheme, settings.darkMode);
            clearIconCache();
            desktopIcons = buildDesktopIconMap();
        }
        if (monChanged) pinToPrimaryMonitor();
        applyCss();
        applyLayerMargins();
        rebuildStaticWallpaperBlur(true);
        if (langChanged || iconChanged || pillChanged || monChanged) {
            syncDock(true);
        } else {
            recomputeFixedSurfaceGeometry();
            updateTargetsFromPointer();
            if (canvas) gtk_widget_queue_draw(canvas);
        }
    }

    void startWatchers() {
        ipcWatchThread = std::thread([this]() {
            while (!stopping.load()) {
                int fd = connectUnixSocket(findWayfireSocket());
                if (fd < 0) { std::this_thread::sleep_for(std::chrono::seconds(2)); continue; }
                timeval tv{0, 0};
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                json sub = {
                    {"method", "window-rules/events/watch"},
                    {"data", {{"events", {
                        "view-focused", "view-mapped", "view-unmapped",
                        "view-minimized", "view-fullscreen", "view-geometry-changed",
                        "view-title-changed", "view-set-output", "view-workspace-changed",
                        "wset-workspace-changed", "plugin-activation-state-changed"
                    }}}}
                };
                if (!wayfireSendMsg(fd, sub)) { close(fd); continue; }
                json msg;
                while (!stopping.load() && wayfireRecvMsg(fd, msg)) {
                    std::string ev = msg.value("event", std::string());
                    if (ev == "view-focused" && !syncQueued) {
                        g_idle_add(+[](gpointer data) -> gboolean {
                            auto* self = static_cast<SnowLeopardDock*>(data);
                            self->updateFullscreenState();
                            std::string act;
                            std::vector<WayfireClient> cls;
                            if (queryWayfireClients(act, cls)) {
                                self->lastClients = std::move(cls);
                                self->updateThumbVisibilityState(self->lastClients);
                                self->updateFocusInPlace(act);
                                self->queueMinimizeTargetUpdate();
                                for (const auto& c : self->lastClients) {
                                    if (!c.minimized && c.activated && !IGNORED_CLASSES.count(toLower(c.wclass))) {
                                        self->scheduleThumbCapture(c);
                                        break;
                                    }
                                }
                            }
                            return G_SOURCE_REMOVE;
                        }, this);
                    } else if (ev == "view-mapped" || ev == "view-unmapped" || ev == "view-minimized" ||
                               ev == "view-fullscreen" || ev == "view-geometry-changed" || ev == "view-title-changed" ||
                               ev == "view-set-output" || ev == "view-workspace-changed" ||
                               ev == "wset-workspace-changed" || ev == "plugin-activation-state-changed") {
                        g_idle_add(+[](gpointer data) -> gboolean {
                            auto* self = static_cast<SnowLeopardDock*>(data);
                            if (!self->syncQueued) {
                                self->syncQueued = true;
                                g_timeout_add(30, +[](gpointer d) -> gboolean {
                                    auto* s = static_cast<SnowLeopardDock*>(d);
                                    s->syncQueued = false;
                                    s->syncDock(false);
                                    return G_SOURCE_REMOVE;
                                }, self);
                            }
                            return G_SOURCE_REMOVE;
                        }, this);
                    }
                }
                close(fd);
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
        });

        dgramThread = std::thread([this]() {
            std::string sp = sockFilePath();
            unlink(sp.c_str());
            int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
            if (fd < 0) return;
            sockaddr_un addr{};
            addr.sun_family = AF_UNIX;
            std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
            if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) { close(fd); return; }
            char buf[256];
            while (!stopping.load()) {
                ssize_t n = recv(fd, buf, sizeof(buf) - 1, 0);
                if (n <= 0) break;
                buf[n] = '\0';
                std::string cmd = trim(buf);
                if (cmd == "reload") {
                    g_idle_add(+[](gpointer data) -> gboolean {
                        static_cast<SnowLeopardDock*>(data)->reloadThemeAndSettings();
                        return G_SOURCE_REMOVE;
                    }, this);
                } else if (cmd == "sync") {
                    g_idle_add(+[](gpointer data) -> gboolean {
                        static_cast<SnowLeopardDock*>(data)->syncDock(true);
                        return G_SOURCE_REMOVE;
                    }, this);
                }
            }
            close(fd);
            unlink(sp.c_str());
        });
    }
};

static SnowLeopardDock* g_dock = nullptr;

static gboolean onSigusr2(gpointer) {
    if (g_dock) g_dock->reloadThemeAndSettings();
    return G_SOURCE_CONTINUE;
}

static void onActivate(GtkApplication* app, gpointer) {
    if (g_dock && g_dock->window) {
        gtk_window_present(GTK_WINDOW(g_dock->window));
        return;
    }

    auto* dock = new SnowLeopardDock();
    g_dock = dock;
    dock->settings = loadSettings();
    dock->langCode = resolveLocaleCode(dock->settings);
    dock->loc = loadLocaleMap(dock->langCode);
    dock->pinned = loadPinnedConfig();
    dock->desktopIcons = buildDesktopIconMap();
    dock->theme = makeIconTheme(dock->settings.iconTheme, dock->settings.darkMode);
    dock->hasIconKey = true;
    dock->lastDark = dock->settings.darkMode;
    dock->lastMacos = dock->settings.macosIcons;
    dock->lastIconTheme = dock->settings.iconTheme;

    dock->cssProv = gtk_css_provider_new();
    dock->applyCss();
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(dock->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);

    dock->window = gtk_application_window_new(app);
    gtk_widget_add_css_class(dock->window, "dock-win");
    gtk_window_set_title(GTK_WINDOW(dock->window), "Snow Leopard Dock");
    gtk_window_set_decorated(GTK_WINDOW(dock->window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(dock->window), FALSE);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(GTK_WINDOW(dock->window));
        gtk_layer_set_namespace(GTK_WINDOW(dock->window), "snowleopard-dock");
        gtk_layer_set_layer(GTK_WINDOW(dock->window), GTK_LAYER_SHELL_LAYER_OVERLAY);
        dock->pinToPrimaryMonitor();
        gtk_layer_set_anchor(GTK_WINDOW(dock->window), GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_keyboard_mode(GTK_WINDOW(dock->window), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        if (GdkDisplay* dpy = gdk_display_get_default()) {
            if (GListModel* mons = gdk_display_get_monitors(dpy)) {
                g_signal_connect(mons, "items-changed", G_CALLBACK((+[](GListModel*, guint, guint, guint, gpointer data) {
                    auto* d = static_cast<SnowLeopardDock*>(data);
                    d->pinToPrimaryMonitor();
                    d->applyLayerMargins();
                    d->rebuildStaticWallpaperBlur();
                    d->queueMinimizeTargetUpdate();
                })), dock);
            }
        }
    }
    dock->rebuildStaticWallpaperBlur();

    dock->canvas = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(dock->canvas), +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
        static_cast<SnowLeopardDock*>(data)->renderCanvas(cr, w, h);
    }, dock, nullptr);
    gtk_window_set_child(GTK_WINDOW(dock->window), dock->canvas);

    // Motion controller on fixed-size canvas -> 100% smooth subpixel magnification!
    GtkEventController* mot = gtk_event_controller_motion_new();
    g_signal_connect(mot, "enter", G_CALLBACK((+[](GtkEventControllerMotion*, gdouble x, gdouble y, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        if (d->fullscreenHidden) return;
        d->pointerInside = true;
        d->pointerX = x;
        d->pointerY = y;
        if (d->ahHideTid) { g_source_remove(d->ahHideTid); d->ahHideTid = 0; }
        d->updateTargetsFromPointer();
        if (!d->settings.dockAutohide || !d->ahHidden || d->ahShowTid) return;
        int delay = std::max(40, d->settings.dockAutohideDelay);
        d->ahShowTid = g_timeout_add(delay, +[](gpointer p) -> gboolean {
            auto* dk = static_cast<SnowLeopardDock*>(p);
            dk->ahShowTid = 0;
            if (dk->fullscreenHidden) return G_SOURCE_REMOVE;
            dk->ahHidden = false;
            dk->animateBottomMargin(static_cast<double>(dk->baseBottomMargin()));
            return G_SOURCE_REMOVE;
        }, d);
    })), dock);
    g_signal_connect(mot, "motion", G_CALLBACK((+[](GtkEventControllerMotion*, gdouble x, gdouble y, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        if (d->fullscreenHidden) return;
        d->pointerInside = true;
        d->pointerX = x;
        d->pointerY = y;
        if (d->ahHideTid) { g_source_remove(d->ahHideTid); d->ahHideTid = 0; }
        d->updateTargetsFromPointer();
        if (d->settings.dockAutohide && d->ahHidden && !d->ahShowTid) {
            int delay = std::max(40, d->settings.dockAutohideDelay);
            d->ahShowTid = g_timeout_add(delay, +[](gpointer p) -> gboolean {
                auto* dk = static_cast<SnowLeopardDock*>(p);
                dk->ahShowTid = 0;
                if (dk->fullscreenHidden) return G_SOURCE_REMOVE;
                dk->ahHidden = false;
                dk->animateBottomMargin(static_cast<double>(dk->baseBottomMargin()));
                return G_SOURCE_REMOVE;
            }, d);
        }
    })), dock);
    g_signal_connect(mot, "leave", G_CALLBACK((+[](GtkEventControllerMotion*, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        d->pointerInside = false;
        d->pressedItem = -1;
        if (!d->popoverOpen) d->updateTargetsFromPointer();
        if (d->ahShowTid) { g_source_remove(d->ahShowTid); d->ahShowTid = 0; }
        if (!d->settings.dockAutohide || d->popoverOpen || d->ahHidden) return;
        if (d->ahHideTid) { g_source_remove(d->ahHideTid); d->ahHideTid = 0; }
        d->ahHideTid = g_timeout_add(380, +[](gpointer p) -> gboolean {
            auto* dk = static_cast<SnowLeopardDock*>(p);
            dk->ahHideTid = 0;
            if (!dk->settings.dockAutohide || dk->popoverOpen || dk->pointerInside) return G_SOURCE_REMOVE;
            dk->ahHidden = true;
            dk->animateBottomMargin(static_cast<double>(dk->hiddenBottomMargin()));
            return G_SOURCE_REMOVE;
        }, d);
    })), dock);
    gtk_widget_add_controller(dock->canvas, mot);

    // Left / Middle / Right click gestures on canvas
    GtkGesture* lclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lclick), 1);
    g_signal_connect(lclick, "pressed", G_CALLBACK((+[](GtkGestureClick*, gint, gdouble x, gdouble y, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        d->pressedItem = d->hitTestItem(x, y);
        gtk_widget_queue_draw(d->canvas);
    })), dock);
    g_signal_connect(lclick, "released", G_CALLBACK((+[](GtkGestureClick*, gint, gdouble x, gdouble y, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        int idx = d->hitTestItem(x, y);
        int pressed = d->pressedItem;
        d->pressedItem = -1;
        gtk_widget_queue_draw(d->canvas);
        if (idx >= 0 && idx == pressed && idx < static_cast<int>(d->items.size()) && d->items[idx].onClick) {
            d->items[idx].onClick();
        }
    })), dock);
    gtk_widget_add_controller(dock->canvas, GTK_EVENT_CONTROLLER(lclick));

    GtkGesture* mclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(mclick), 2);
    g_signal_connect(mclick, "pressed", G_CALLBACK((+[](GtkGestureClick*, gint, gdouble x, gdouble y, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        int idx = d->hitTestItem(x, y);
        if (idx >= 0 && idx < static_cast<int>(d->items.size()) && d->items[idx].onMiddleClick) {
            d->items[idx].onMiddleClick();
        }
    })), dock);
    gtk_widget_add_controller(dock->canvas, GTK_EVENT_CONTROLLER(mclick));

    GtkGesture* rclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclick), 3);
    g_signal_connect(rclick, "pressed", G_CALLBACK((+[](GtkGestureClick* g, gint, gdouble x, gdouble y, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        int idx = d->hitTestItem(x, y);
        if (idx >= 0) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            d->openContextMenu(idx);
        } else if (x >= d->curShelfLeft && x <= d->curShelfLeft + d->curShelfW &&
                   y >= FIXED_WIN_H - d->shelfPillHeight()) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            d->openDockOptionsMenu(x);
        }
    })), dock);
    gtk_widget_add_controller(dock->canvas, GTK_EVENT_CONTROLLER(rclick));

    // DragSource on canvas: reorder pinned icons OR drag outside Dock to unpin!
    GtkDragSource* ds = gtk_drag_source_new();
    gtk_drag_source_set_actions(ds, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
    g_signal_connect(ds, "prepare", G_CALLBACK((+[](GtkDragSource*, gdouble x, gdouble y, gpointer data) -> GdkContentProvider* {
        auto* d = static_cast<SnowLeopardDock*>(data);
        int idx = d->hitTestItem(x, y);
        if (idx < 0 || idx >= static_cast<int>(d->items.size()) || d->items[idx].pinnedIdx < 0) return nullptr;
        d->draggingPinIdx = d->items[idx].pinnedIdx;
        d->pressedItem = -1;
        std::string payload = "SL_DOCK_IDX:" + std::to_string(d->draggingPinIdx);
        return gdk_content_provider_new_typed(G_TYPE_STRING, payload.c_str());
    })), dock);
    g_signal_connect(ds, "drag-begin", G_CALLBACK((+[](GtkDragSource* s, GdkDrag*, gpointer data) {
        auto* d = static_cast<SnowLeopardDock*>(data);
        for (const auto& it : d->items) {
            if (it.pinnedIdx == d->draggingPinIdx && it.surf) {
                cairo_surface_t* dragSurf = prefilterIconMip(it.surf, static_cast<int>(BASE_SZ), 1);
                if (dragSurf) {
                    if (GdkTexture* tex = cairoSurfaceToTexture(dragSurf)) {
                        int hot = static_cast<int>(BASE_SZ) / 2;
                        gtk_drag_source_set_icon(s, GDK_PAINTABLE(tex), hot, hot);
                        g_object_unref(tex);
                    }
                    cairo_surface_destroy(dragSurf);
                }
                break;
            }
        }
    })), dock);
    g_signal_connect(ds, "drag-cancel", G_CALLBACK((+[](GtkDragSource*, GdkDrag*, GdkDragCancelReason reason, gpointer data) -> gboolean {
        auto* d = static_cast<SnowLeopardDock*>(data);
        int idx = d->draggingPinIdx;
        d->draggingPinIdx = -1;
        if (reason == GDK_DRAG_CANCEL_NO_TARGET && idx >= 0) {
            struct Arg { SnowLeopardDock* dock; int idx; };
            auto* a = new Arg{d, idx};
            g_idle_add(+[](gpointer p) -> gboolean {
                auto* x = static_cast<Arg*>(p);
                x->dock->unpinIndex(x->idx);
                delete x;
                return G_SOURCE_REMOVE;
            }, a);
            return TRUE;
        }
        return FALSE;
    })), dock);
    g_signal_connect(ds, "drag-end", G_CALLBACK((+[](GtkDragSource*, GdkDrag*, gboolean, gpointer data) {
        static_cast<SnowLeopardDock*>(data)->draggingPinIdx = -1;
    })), dock);
    gtk_widget_add_controller(dock->canvas, GTK_EVENT_CONTROLLER(ds));

    // DropTarget on canvas: accept Launchpad pin (SL_APP_PIN:) & Dock reorder (SL_DOCK_IDX:)
    GtkDropTarget* dt = gtk_drop_target_new(G_TYPE_STRING, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    g_signal_connect(dt, "drop", G_CALLBACK((+[](GtkDropTarget*, const GValue* val, gdouble x, gdouble y, gpointer data) -> gboolean {
        auto* d = static_cast<SnowLeopardDock*>(data);
        if (!G_VALUE_HOLDS_STRING(val)) return FALSE;
        const char* cs = g_value_get_string(val);
        if (!cs) return FALSE;
        std::string s(cs);
        int targetItem = d->hitTestItem(x, y);
        int targetPin = (targetItem >= 0 && targetItem < static_cast<int>(d->items.size())) ? d->items[targetItem].pinnedIdx : -1;
        if (s.rfind("SL_DOCK_IDX:", 0) == 0) {
            int from = std::atoi(s.substr(12).c_str());
            if (targetPin < 0) targetPin = static_cast<int>(d->pinned.size()) - 1;
            return d->reorderPinned(from, targetPin) ? TRUE : FALSE;
        }
        if (s.rfind("SL_APP_PIN:", 0) == 0) {
            return d->pinFromPayload(s.substr(11), targetPin) ? TRUE : FALSE;
        }
        return FALSE;
    })), dock);
    gtk_widget_add_controller(dock->canvas, GTK_EVENT_CONTROLLER(dt));

    g_signal_connect(dock->window, "map", G_CALLBACK((+[](GtkWidget*, gpointer data) {
        static_cast<SnowLeopardDock*>(data)->updateInputRegion(true);
    })), dock);

    dock->syncDock(true);
    dock->applyLayerMargins();
    gtk_window_present(GTK_WINDOW(dock->window));

    g_timeout_add(160, +[](gpointer data) -> gboolean {
        auto* d = static_cast<SnowLeopardDock*>(data);
        d->applyLayerMargins();
        d->updateInputRegion(true);
        d->updateMinimizeTargets();
        return G_SOURCE_REMOVE;
    }, dock);

    g_timeout_add(2500, +[](gpointer data) -> gboolean {
        static_cast<SnowLeopardDock*>(data)->syncDock(false);
        return G_SOURCE_CONTINUE;
    }, dock);

    dock->startWatchers();
}

} // namespace

#ifdef SNOWLEOPARD_SHELL_MODULE
extern "C" void sl_dock_init(GtkApplication* app) {
    onActivate(app, nullptr);
}
extern "C" void sl_dock_transition_wallpaper(const char* path, bool fade) {
    if (!g_dock) return;
    std::string p = (path && *path) ? std::string(path) : std::string("");
    g_dock->activeBlurWpOverride = p;
    g_dock->settings.wallpaper = p;
    g_dock->rebuildStaticWallpaperBlur(fade);
}
extern "C" void sl_dock_set_wallpaper(const char* path) {
    sl_dock_transition_wallpaper(path, false);
}
extern "C" void sl_dock_reload() {
    onSigusr2(nullptr);
}
extern "C" void sl_dock_shutdown() {
    if (g_dock) {
        g_dock->stopping.store(true);
        if (g_dock->ipcWatchThread.joinable()) g_dock->ipcWatchThread.detach();
        if (g_dock->dgramThread.joinable()) g_dock->dgramThread.detach();
    }
}
#else
int main(int argc, char** argv) {
    {
        std::ofstream p(pidFilePath());
        p << getpid() << "\n";
    }
    std::signal(SIGPIPE, SIG_IGN);
    g_unix_signal_add(SIGUSR2, onSigusr2, nullptr);

    GtkApplication* app = gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), nullptr);
    int status = g_application_run(G_APPLICATION(app), argc, argv);

    if (g_dock) {
        g_dock->stopping.store(true);
        if (g_dock->ipcWatchThread.joinable()) g_dock->ipcWatchThread.detach();
        if (g_dock->dgramThread.joinable()) g_dock->dgramThread.detach();
    }
    unlink(pidFilePath().c_str());
    g_object_unref(app);
    return status;
}
#endif
