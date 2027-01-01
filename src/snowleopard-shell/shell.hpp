#pragma once
// Snow Leopard Modernized — Unified Native C++17 GTK4 Shell Daemon
// Hosts all resident desktop surfaces in ONE GtkApplication / GPU context.

#include <gtk/gtk.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <clocale>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <tuple>
#include <unistd.h>
#include <vector>

namespace sl {

using json = nlohmann::json;
namespace fs = std::filesystem;

inline std::string homeDir() {
    const char* h = std::getenv("HOME");
    return (h && *h) ? std::string(h) : "/tmp";
}

inline std::string runtimeDir() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) return std::string(rt);
    return "/run/user/" + std::to_string(getuid());
}

inline std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

inline void spawnDetached(const std::string& cmd) {
    if (cmd.empty()) return;
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            std::signal(SIGPIPE, SIG_DFL);
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            execl("/bin/sh", "sh", "-c", cmd.c_str(), nullptr);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
}

inline void spawnArgv(const std::vector<std::string>& args) {
    if (args.empty()) return;
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            std::signal(SIGPIPE, SIG_DFL);
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
}

inline bool sendDgram(const std::string& sockPath, const std::string& msg) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sockPath.c_str(), sizeof(addr.sun_path) - 1);
    ssize_t n = sendto(fd, msg.data(), msg.size(), MSG_DONTWAIT,
                       reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    close(fd);
    return n == static_cast<ssize_t>(msg.size());
}

inline void closeOtherPopovers(const std::string& keep = "") {
    std::string rt = runtimeDir();
    const std::pair<const char*, const char*> socks[] = {
        {"launchpad",     "snowleopard-launchpad.sock"},
        {"downloads-fan", "snowleopard-downloads-fan.sock"},
        {"mc",            "snowleopard-mc.sock"},
        {"notifications", "snowleopard-nc.sock"},
        {"barmenu",       "snowleopard-barmenu.sock"},
        {"battery",       "snowleopard-battery.sock"},
        {"spotlight",     "snowleopard-spotlight.sock"},
        {"wifi",          "snowleopard-wifi.sock"},
        {"bluetooth",     "snowleopard-bluetooth.sock"},
        {"calendar",      "snowleopard-calendar.sock"},
        {"volume",        "snowleopard-volume.sock"},
    };
    for (const auto& [tag, sock] : socks) {
        if (keep == tag) continue;
        sendDgram(rt + "/" + sock, "close");
    }
    const std::pair<const char*, const char*> pids[] = {
        {"arch-menu",        "snowleopard-arch-menu.pid"},
        {"app-menu",         "snowleopard-app-menu.pid"},
        {"volume-popover",   "snowleopard-volume-popover.pid"},
        {"bluetooth-popover","snowleopard-bluetooth-popover.pid"},
        {"wifi-popover",     "snowleopard-wifi-popover.pid"},
        {"calendar-popover", "snowleopard-calendar-popover.pid"},
    };
    for (const auto& [tag, pf] : pids) {
        if (keep == tag) continue;
        std::ifstream in(rt + "/" + pf);
        int pid = 0;
        if (in >> pid && pid > 1) kill(pid, SIGTERM);
    }
}

inline json loadSettingsJson() {
    json j = json::object();
    std::ifstream in(homeDir() + "/.config/snowleopard/settings.json");
    if (in) {
        try { in >> j; } catch (...) { j = json::object(); }
    }
    return j;
}

inline std::string getLocaleCode(const json& cfg) {
    std::string lang = cfg.value("language", "auto");
    if (lang == "pt_BR" || lang == "en_US") return lang;
    const char* env = std::getenv("LC_ALL");
    if (!env || !*env) env = std::getenv("LANG");
    std::string s = env ? env : "";
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s.rfind("pt", 0) == 0) return "pt_BR";
    return "en_US";
}

inline std::string applyProcessLocale(const json& cfg) {
    std::string code = getLocaleCode(cfg);
    std::string target = (code == "pt_BR") ? "pt_BR.UTF-8" : "en_US.UTF-8";
    setenv("LANG", target.c_str(), 1);
    setenv("LC_TIME", target.c_str(), 1);
    setenv("LC_MESSAGES", target.c_str(), 1);
    std::setlocale(LC_ALL, target.c_str());
    return code;
}

inline std::map<std::string, std::string> loadLocaleMap(const std::string& langCode) {
    std::map<std::string, std::string> m;
    std::string p = homeDir() + "/.config/snowleopard/locales/" + langCode + ".json";
    std::ifstream in(p);
    if (!in) return m;
    try {
        json j;
        in >> j;
        if (j.is_object()) {
            for (auto& [k, v] : j.items()) {
                if (v.is_string()) m[k] = v.get<std::string>();
            }
        }
    } catch (...) {}
    return m;
}

struct AccentPal {
    std::string base, light, mid, dark, rgba45;
    int r = 32, g = 128, b = 235;
};

inline AccentPal buildAccentPal(const std::string& hexIn) {
    std::string h = hexIn;
    if (!h.empty() && h[0] == '#') h = h.substr(1);
    int r = 32, g = 128, b = 235;
    if (h.size() == 6) {
        try {
            r = std::stoi(h.substr(0, 2), nullptr, 16);
            g = std::stoi(h.substr(2, 2), nullptr, 16);
            b = std::stoi(h.substr(4, 2), nullptr, 16);
        } catch (...) {}
    }
    auto clamp255 = [](double v) { return std::max(0, std::min(255, static_cast<int>(std::round(v)))); };
    auto toHex = [](int rr, int gg, int bb) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", rr, gg, bb);
        return std::string(buf);
    };
    AccentPal p;
    p.r = r; p.g = g; p.b = b;
    p.base  = toHex(r, g, b);
    p.light = toHex(clamp255(r + (255 - r) * 0.34), clamp255(g + (255 - g) * 0.34), clamp255(b + (255 - b) * 0.34));
    p.mid   = toHex(clamp255(r + (255 - r) * 0.14), clamp255(g + (255 - g) * 0.14), clamp255(b + (255 - b) * 0.14));
    p.dark  = toHex(clamp255(r * 0.72), clamp255(g * 0.72), clamp255(b * 0.72));
    p.rgba45 = "rgba(" + std::to_string(r) + ", " + std::to_string(g) + ", " + std::to_string(b) + ", 0.45)";
    return p;
}

inline std::string findWayfireSocket() {
    std::string rt = runtimeDir();
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    if (wd && *wd) {
        std::string cand = rt + "/wayfire-" + std::string(wd) + "-.socket";
        struct stat st{};
        if (stat(cand.c_str(), &st) == 0) return cand;
    }
    const char* env = std::getenv("WAYFIRE_SOCKET");
    if (env && *env) {
        struct stat st{};
        if (stat(env, &st) == 0) return std::string(env);
    }
    DIR* dir = opendir(rt.c_str());
    if (!dir) return "";
    std::string best;
    time_t bestMtime = 0;
    while (struct dirent* ent = readdir(dir)) {
        std::string nm = ent->d_name;
        if (nm.rfind("wayfire-", 0) == 0 && nm.size() > 7 && nm.substr(nm.size() - 7) == ".socket") {
            std::string full = rt + "/" + nm;
            struct stat st{};
            if (stat(full.c_str(), &st) == 0 && st.st_mtime >= bestMtime) {
                bestMtime = st.st_mtime;
                best = full;
            }
        }
    }
    closedir(dir);
    return best;
}

inline bool wfSendJson(int fd, const json& obj) {
    std::string payload = obj.dump();
    uint32_t len = static_cast<uint32_t>(payload.size());
    auto writeAll = [fd](const void* buf, size_t n) -> bool {
        const char* p = static_cast<const char*>(buf);
        size_t sent = 0;
        while (sent < n) {
            ssize_t w = send(fd, p + sent, n - sent, MSG_NOSIGNAL);
            if (w <= 0) return false;
            sent += static_cast<size_t>(w);
        }
        return true;
    };
    return writeAll(&len, 4) && writeAll(payload.data(), payload.size());
}

inline bool wfRecvJson(int fd, json& out) {
    auto readAll = [fd](void* buf, size_t n) -> bool {
        char* p = static_cast<char*>(buf);
        size_t got = 0;
        while (got < n) {
            ssize_t r = recv(fd, p + got, n - got, 0);
            if (r <= 0) return false;
            got += static_cast<size_t>(r);
        }
        return true;
    };
    uint32_t len = 0;
    if (!readAll(&len, 4)) return false;
    if (len == 0 || len > 16u * 1024u * 1024u) return false;
    std::string buf(len, '\0');
    if (!readAll(buf.data(), len)) return false;
    try {
        out = json::parse(buf);
        return true;
    } catch (...) {
        return false;
    }
}

inline int wfConnectSocket(const std::string& sockPath, int timeoutSec = 1) {
    if (sockPath.empty()) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (timeoutSec > 0) {
        timeval tv{timeoutSec, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sockPath.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

inline json wfIpcCall(const std::string& method, const json& data = json::object()) {
    std::string sp = findWayfireSocket();
    int fd = wfConnectSocket(sp, 1);
    if (fd < 0) return json();
    json req = {{"method", method}, {"data", data}};
    json resp;
    bool ok = wfSendJson(fd, req) && wfRecvJson(fd, resp);
    close(fd);
    return ok ? resp : json();
}

} // namespace sl

// Module lifecycle entrypoints hosted inside the single GtkApplication
extern "C" {
void sl_wallpaper_init(GtkApplication* app, const char* initial_path);
void sl_wallpaper_set(const char* image_path);
void sl_wallpaper_next();
void sl_wallpaper_reload();
void sl_wallpaper_shutdown();

void sl_dock_init(GtkApplication* app);
void sl_dock_set_wallpaper(const char* path);
void sl_dock_transition_wallpaper(const char* path, bool fade);
void sl_dock_reload();
void sl_dock_shutdown();

void sl_launchpad_init(GtkApplication* app);
void sl_launchpad_reload();
void sl_launchpad_shutdown();

void sl_downloads_fan_init(GtkApplication* app);
void sl_downloads_fan_shutdown();

void sl_mission_control_init(GtkApplication* app);
void sl_mission_control_reload();
void sl_mission_control_shutdown();

void sl_desktop_init(GtkApplication* app);
void sl_desktop_reload();
void sl_desktop_shutdown();

void sl_scale_spaces_init(GtkApplication* app);
void sl_scale_spaces_reload();
void sl_scale_spaces_shutdown();

void sl_notifications_init(GtkApplication* app);
void sl_notifications_toggle();
void sl_notifications_reload();
void sl_notifications_shutdown();

void sl_osd_init(GtkApplication* app);
void sl_osd_show_volume(int pct, bool muted);
void sl_osd_show_brightness(int pct);
void sl_osd_reload();
void sl_osd_shutdown();

void sl_barmenu_init(GtkApplication* app);
void sl_barmenu_reload();
void sl_barmenu_close();
void sl_barmenu_shutdown();

void sl_clipboard_init(GtkApplication* app);
void sl_clipboard_toggle();
void sl_clipboard_close();
void sl_clipboard_reload();
void sl_clipboard_shutdown();

int  sl_battery_cli_status();
void sl_battery_init(GtkApplication* app);
void sl_battery_reload();
void sl_battery_shutdown();

void sl_spotlight_init(GtkApplication* app);
void sl_spotlight_reload();
void sl_spotlight_shutdown();

int  sl_wifi_cli_status();
void sl_wifi_init(GtkApplication* app);
void sl_wifi_reload();
void sl_wifi_shutdown();

int  sl_bluetooth_cli_status();
void sl_bluetooth_init(GtkApplication* app);
void sl_bluetooth_reload();
void sl_bluetooth_shutdown();

void sl_calendar_init(GtkApplication* app);
void sl_calendar_reload();
void sl_calendar_shutdown();

void sl_volume_init(GtkApplication* app);
void sl_volume_reload();
void sl_volume_shutdown();

void sl_audio_guard_start();
void sl_audio_guard_stop();
}
