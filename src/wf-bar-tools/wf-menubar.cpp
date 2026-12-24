#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>

using json = nlohmann::json;

static std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string runtime_dir() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return (rt && *rt) ? std::string(rt) : ("/run/user/" + std::to_string(getuid()));
}

static std::string find_socket() {
    const char* env = std::getenv("WAYFIRE_SOCKET");
    if (!env || !*env) env = std::getenv("_WAYFIRE_SOCKET");
    struct stat st{};
    if (env && *env && stat(env, &st) == 0) return env;

    std::string dir = runtime_dir();
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    if (wd && *wd) {
        std::string cand = dir + "/wayfire-" + wd + "-.socket";
        if (stat(cand.c_str(), &st) == 0) return cand;
    }
    DIR* d = opendir(dir.c_str());
    if (!d) return "";
    std::string best;
    time_t best_m = 0;
    while (auto* e = readdir(d)) {
        std::string n = e->d_name;
        if (n.rfind("wayfire-", 0) == 0 && n.size() > 7 && n.substr(n.size() - 7) == ".socket") {
            std::string p = dir + "/" + n;
            if (stat(p.c_str(), &st) == 0 && st.st_mtime >= best_m) {
                best_m = st.st_mtime;
                best = p;
            }
        }
    }
    closedir(d);
    return best;
}

static int connect_wf(const std::string& path, int timeout_sec) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (timeout_sec > 0) {
        timeval tv{timeout_sec, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool send_all(int fd, const void* buf, size_t n) {
    const char* p = static_cast<const char*>(buf);
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0) return false;
        p += w;
        n -= static_cast<size_t>(w);
    }
    return true;
}

static bool recv_all(int fd, void* buf, size_t n) {
    char* p = static_cast<char*>(buf);
    while (n > 0) {
        ssize_t r = recv(fd, p, n, 0);
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

static bool send_json(int fd, const json& j) {
    std::string s = j.dump();
    uint32_t len = static_cast<uint32_t>(s.size());
    return send_all(fd, &len, 4) && send_all(fd, s.data(), s.size());
}

static bool recv_json(int fd, json& out) {
    uint32_t len = 0;
    if (!recv_all(fd, &len, 4) || len == 0 || len > 16 * 1024 * 1024) return false;
    std::string buf(len, '\0');
    if (!recv_all(fd, buf.data(), len)) return false;
    try {
        out = json::parse(buf);
        return true;
    } catch (...) {
        return false;
    }
}

static json ipc_call(const std::string& sock, const std::string& method) {
    int fd = connect_wf(sock, 2);
    if (fd < 0) return nullptr;
    json req = {{"method", method}, {"data", json::object()}};
    json resp;
    bool ok = send_json(fd, req) && recv_json(fd, resp);
    close(fd);
    return ok ? resp : json(nullptr);
}

static bool any_popover_open() {
    static const char* pids[] = {
        "snowleopard-app-menu.pid",
        "snowleopard-appmenu.pid",
        "snowleopard-arch-menu.pid",
        "snowleopard-calendar-popover.pid",
        "snowleopard-volume-popover.pid",
    };
    std::string rt = runtime_dir();
    {
        std::ifstream flag(rt + "/snowleopard-overlay-open");
        std::string owner;
        if (flag >> owner && owner == "barmenu") return true;
    }
    for (const char* fn : pids) {
        std::ifstream f(rt + "/" + fn);
        int pid = 0;
        if (f >> pid && pid > 1 && kill(pid, 0) == 0) return true;
    }
    return false;
}

static std::string load_lang_code() {
    const char* home = std::getenv("HOME");
    std::string p = (home ? std::string(home) : "/tmp") + "/.config/snowleopard/settings.json";
    try {
        std::ifstream f(p);
        if (f) {
            json j = json::parse(f);
            return j.value("language", "pt_BR");
        }
    } catch (...) {}
    return "pt_BR";
}

static std::unordered_map<std::string, std::string> build_desktop_name_map(const std::string& lang) {
    std::unordered_map<std::string, std::string> m;
    bool is_pt = (lang.rfind("pt", 0) == 0);
    const char* home = std::getenv("HOME");
    std::string dirs[] = {
        (home ? std::string(home) : std::string("/tmp")) + "/.local/share/applications",
        "/usr/local/share/applications",
        "/usr/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        (home ? std::string(home) : std::string("/tmp")) + "/.local/share/flatpak/exports/share/applications",
    };
    for (const auto& dir : dirs) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (auto* e = readdir(d)) {
            std::string fn = e->d_name;
            if (fn.size() < 9 || fn.substr(fn.size() - 8) != ".desktop") continue;
            std::ifstream in(dir + "/" + fn);
            if (!in) continue;
            std::string line, name, name_pt, wmc;
            bool in_entry = false;
            while (std::getline(in, line)) {
                std::string t = trim(line);
                if (t == "[Desktop Entry]") { in_entry = true; continue; }
                if (!t.empty() && t[0] == '[') { if (in_entry) break; continue; }
                if (!in_entry) continue;
                if (name.empty() && t.rfind("Name=", 0) == 0) name = trim(t.substr(5));
                else if (name_pt.empty() && t.rfind("Name[pt_BR]=", 0) == 0) name_pt = trim(t.substr(12));
                else if (name_pt.empty() && t.rfind("Name[pt]=", 0) == 0) name_pt = trim(t.substr(9));
                else if (wmc.empty() && t.rfind("StartupWMClass=", 0) == 0) wmc = trim(t.substr(15));
            }
            std::string final_name = (is_pt && !name_pt.empty()) ? name_pt : (!name.empty() ? name : name_pt);
            if (final_name.empty()) continue;
            std::string stem = to_lower(fn.substr(0, fn.size() - 8));
            m.emplace(stem, final_name);
            if (!wmc.empty()) m.emplace(to_lower(wmc), final_name);
        }
        closedir(d);
    }
    return m;
}

static std::string friendly_app_name(const std::string& aid, const std::string& lang) {
    static std::string cached_lang;
    static std::unordered_map<std::string, std::string> name_map;
    if (cached_lang != lang || name_map.empty()) {
        name_map = build_desktop_name_map(lang);
        cached_lang = lang;
    }
    std::string raw = trim(aid);
    std::string low = to_lower(raw);
    bool is_pt = (lang.rfind("pt", 0) == 0);
    if (low.empty()) return "";
    if (low == "kitty") return "Terminal";
    if (low == "thunar" || low == "nemo") return is_pt ? "Arquivos" : "Files";
    if (low == "antigravity") return "Antigravity";
    if (low == "helium" || low == "helium-browser") return "Helium";
    if (low == "zen" || low == "zen-browser" || low == "app.zen_browser.zen") return "Zen Browser";
    if (low == "code-oss" || low == "code" || low == "visual-studio-code") return "VS Code";
    if (low == "discord" || low == "com.discordapp.discord" || low == "discord-canary" || low == "discord-ptb" || low == "vesktop") return "Discord";
    if (low == "spotify" || low == "com.spotify.client") return "Spotify";
    if (low == "brave" || low == "brave-browser" || low == "com.brave.browser") return "Brave";
    if (low == "vlc") return "VLC";
    if (low == "firefox" || low == "org.mozilla.firefox") return "Firefox";
    if (low == "google-chrome" || low == "chromium") return "Google Chrome";
    if (low == "com.snowleopard.settings" || low == "snowleopard-settings")
        return is_pt ? "Ajustes do Sistema" : "System Settings";
    if (auto it = name_map.find(low); it != name_map.end()) return it->second;
    // Also check last segment of reverse-DNS app-id (e.g. "com.discordapp.Discord" -> "discord")
    if (size_t dot = low.rfind('.'); dot != std::string::npos && dot + 1 < low.size()) {
        std::string tail = low.substr(dot + 1);
        if (auto it = name_map.find(tail); it != name_map.end()) return it->second;
        if (!tail.empty()) {
            tail[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(tail[0])));
            return tail;
        }
    }
    return raw;
}

static std::string slot_label(const std::string& slot, const std::string& lang) {
    bool is_pt = (lang.rfind("pt", 0) == 0);
    if (slot == "file") return is_pt ? "Arquivo" : "File";
    if (slot == "edit") return is_pt ? "Editar" : "Edit";
    if (slot == "view") return is_pt ? "Visualizar" : "View";
    if (slot == "window") return is_pt ? "Janela" : "Window";
    return slot;
}

static std::string query_app_state(const std::string& sock, const std::string& prev_app, const std::string& lang) {
    json res = ipc_call(sock, "window-rules/get-focused-view");
    if (!res.is_object()) return prev_app;
    if (!res.contains("info") || !res["info"].is_object() || !res["info"].contains("id")) {
        return any_popover_open() ? prev_app : "";
    }
    const auto& info = res["info"];
    std::string vtype = to_lower(info.value("type", ""));
    std::string layer = to_lower(info.value("layer", ""));
    std::string aid = trim(info.value("app-id", ""));
    std::string aid_low = to_lower(aid);

    if (layer == "bottom" || layer == "background" || aid_low.find("desktop") != std::string::npos) {
        return "";
    }
    if (vtype == "toplevel") {
        if (aid.empty()) return "";
        return friendly_app_name(aid, lang);
    }
    return prev_app;
}

static void emit(const std::string& slot, const std::string& app_name, const std::string& lang) {
    if (app_name.empty()) {
        std::puts("{\"text\":\"\",\"class\":\"empty\"}");
        std::fflush(stdout);
        return;
    }
    std::string txt = (slot == "app") ? app_name : slot_label(slot, lang);
    json out = {{"text", txt}, {"class", "active"}};
    std::puts(out.dump().c_str());
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[1]) != "watch") return 1;
    std::string slot = argv[2];

    while (true) {
        std::string sock = find_socket();
        std::string lang = load_lang_code();
        if (sock.empty()) {
            emit(slot, "", lang);
            sleep(1);
            continue;
        }
        std::string cur = query_app_state(sock, "", lang);
        emit(slot, cur, lang);
        std::string last_app = cur;
        std::string last_lang = lang;

        int fd = connect_wf(sock, 0);
        if (fd < 0) {
            usleep(500000);
            continue;
        }
        json watch_req = {
            {"method", "window-rules/events/watch"},
            {"data", {{"events", {"view-focused", "view-mapped", "view-unmapped", "view-minimized"}}}}
        };
        json ack;
        if (!send_json(fd, watch_req) || !recv_json(fd, ack) || ack.value("result", "") != "ok") {
            close(fd);
            usleep(500000);
            continue;
        }
        json ev;
        while (recv_json(fd, ev)) {
            lang = load_lang_code();
            cur = query_app_state(sock, last_app, lang);
            if (cur != last_app || lang != last_lang) {
                emit(slot, cur, lang);
                last_app = cur;
                last_lang = lang;
            }
        }
        close(fd);
        usleep(500000);
    }
}
