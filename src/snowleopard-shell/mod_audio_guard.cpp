// Snow Leopard Modernized — Native C++17 PipeWire/PulseAudio Per-App Volume Guard
// Replaces snowleopard-audio-mixer-guard Python daemon (0% CPU while idle, ~0 extra RAM).

#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <linux/netlink.h>
#include <poll.h>
#include <regex>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <thread>
#include <unordered_map>

namespace {

using namespace sl;
namespace fs = std::filesystem;

static std::atomic<bool> g_stop{false};
static std::thread g_thread;
static std::thread g_brightThread;

static std::string normalizeAppKey(const std::string& raw) {
    static const std::unordered_map<std::string, std::string> aliases = {
        {"zen-bin", "zen"}, {"zen-alpha", "zen"}, {"zen browser", "zen"},
        {"firefox-esr", "firefox"}, {"firefox-bin", "firefox"}, {"mozilla firefox", "firefox"},
        {"google-chrome", "chrome"}, {"chrome", "chrome"}, {"chromium-browser", "chromium"},
        {"electron", "electron"}, {"antigravity", "antigravity"}, {"discord", "discord"},
        {"vesktop", "vesktop"}, {"spotify", "spotify"}, {"vlc", "vlc"}, {"mpv", "mpv"},
    };
    std::string s = raw;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s.empty()) return "";
    if (auto it = aliases.find(s); it != aliases.end()) return it->second;

    for (const char* suf : {".bin", "-bin", ".exe", ".appimage"}) {
        size_t slen = std::strlen(suf);
        if (s.size() > slen && s.substr(s.size() - slen) == suf) {
            s.resize(s.size() - slen);
            break;
        }
    }
    if (auto it = aliases.find(s); it != aliases.end()) return it->second;

    auto dot = s.rfind('.');
    if (dot != std::string::npos && dot > 0) s = s.substr(dot + 1);

    std::string clean;
    bool prevDash = false;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            clean.push_back(c);
            prevDash = false;
        } else if (!prevDash && !clean.empty()) {
            clean.push_back('-');
            prevDash = true;
        }
    }
    while (!clean.empty() && clean.back() == '-') clean.pop_back();
    if (auto it = aliases.find(clean); it != aliases.end()) return it->second;
    return clean;
}

static std::string runCapture(const char* cmd) {
    FILE* fp = popen(cmd, "r");
    if (!fp) return "";
    std::string out;
    char buf[4096];
    while (size_t n = fread(buf, 1, sizeof(buf), fp)) out.append(buf, n);
    pclose(fp);
    return out;
}

static void applySavedForIndex(const std::string& idxStr) {
    std::ifstream in(homeDir() + "/.cache/snowleopard-app-volumes.json");
    if (!in) return;
    json cache;
    try { in >> cache; } catch (...) { return; }
    if (!cache.is_object() || cache.empty()) return;

    std::string raw = runCapture("pactl --format=json list sink-inputs 2>/dev/null");
    if (raw.empty()) return;
    json arr;
    try { arr = json::parse(raw); } catch (...) { return; }
    if (!arr.is_array()) return;

    for (const auto& inp : arr) {
        if (!inp.is_object()) continue;
        std::string curIdx;
        if (inp.contains("index")) {
            if (inp["index"].is_number()) curIdx = std::to_string(inp["index"].get<int>());
            else if (inp["index"].is_string()) curIdx = inp["index"].get<std::string>();
        }
        if (curIdx != idxStr) continue;

        std::string appName, binary, nodeName, mediaName;
        if (inp.contains("properties") && inp["properties"].is_object()) {
            const auto& props = inp["properties"];
            appName   = props.value("application.name", "");
            binary    = props.value("application.process.binary", "");
            nodeName  = props.value("node.name", "");
            mediaName = props.value("media.name", "");
        }
        std::string k1 = normalizeAppKey(binary);
        std::string k2 = normalizeAppKey(appName);
        std::string k3 = normalizeAppKey(nodeName);
        std::string k4 = normalizeAppKey(mediaName);
        const json* matched = nullptr;
        if (!k1.empty() && cache.contains(k1) && cache[k1].is_object()) matched = &cache[k1];
        else if (!k2.empty() && cache.contains(k2) && cache[k2].is_object()) matched = &cache[k2];
        else if (!k3.empty() && cache.contains(k3) && cache[k3].is_object()) matched = &cache[k3];
        else if (!k4.empty() && cache.contains(k4) && cache[k4].is_object()) matched = &cache[k4];

        if (matched) {
            int vol = std::clamp(matched->value("volume", 100), 0, 150);
            bool mute = matched->value("mute", false);
            spawnArgv({"pactl", "set-sink-input-volume", idxStr, std::to_string(vol) + "%"});
            spawnArgv({"pactl", "set-sink-input-mute", idxStr, mute ? "1" : "0"});
        }
        break;
    }
}

static bool readDefaultSinkVolume(int& outPct, bool& outMuted) {
    std::string raw = runCapture("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null");
    if (!raw.empty()) {
        // Expected format: "Volume: 0.30" or "Volume: 0.30 [MUTED]"
        auto pos = raw.find(':');
        if (pos != std::string::npos) {
            // Locale-independent float parse (LC_ALL=pt_BR.UTF-8 uses ',' while wpctl prints '.')
            std::istringstream iss(raw.substr(pos + 1));
            iss.imbue(std::locale::classic());
            double val = 0.0;
            if (iss >> val) {
                outPct = std::clamp(static_cast<int>(std::lround(val * 100.0)), 0, 150);
                outMuted = (raw.find("MUTED") != std::string::npos);
                return true;
            }
        }
    }

    // Fallback universal para PulseAudio (e PipeWire via pipewire-pulse)
    std::string vRaw = runCapture("LC_ALL=C pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
    if (vRaw.empty()) return false;
    std::smatch m;
    std::regex pctPat(R"((\d+)%)");
    if (!std::regex_search(vRaw, m, pctPat)) return false;
    outPct = std::clamp(std::stoi(m[1].str()), 0, 150);
    std::string mRaw = runCapture("LC_ALL=C pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null");
    outMuted = (mRaw.find("yes") != std::string::npos);
    return true;
}

static bool isOverlayOpen(const char* name) {
    std::ifstream in(runtimeDir() + "/snowleopard-overlay-open");
    std::string cur;
    if (std::getline(in, cur)) {
        while (!cur.empty() && std::isspace(static_cast<unsigned char>(cur.back()))) cur.pop_back();
        if (cur == name) return true;
    }
    return false;
}

static bool isVolumePopoverOpen() {
    return isOverlayOpen("volume");
}

static long long readBacklightInt(const fs::path& p) {
    std::ifstream in(p);
    long long v = -1;
    if (in >> v) return v;
    return -1;
}

static fs::path findPrimaryBacklight() {
    const fs::path dir("/sys/class/backlight");
    std::error_code ec;
    if (!fs::exists(dir, ec)) return {};
    fs::path chosen;
    int bestPrio = -1;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (!fs::exists(ent.path() / "max_brightness", ec)) continue;
        std::string nm = ent.path().filename().string();
        int prio = 1;
        if (nm.find("intel") != std::string::npos || nm.find("amdgpu") != std::string::npos) prio = 3;
        else if (nm.find("nvidia") != std::string::npos || nm.find("acpi") != std::string::npos) prio = 2;
        if (prio > bestPrio) {
            bestPrio = prio;
            chosen = ent.path();
        }
    }
    return chosen;
}

static int readBacklightPct(const fs::path& devPath) {
    long long mx = readBacklightInt(devPath / "max_brightness");
    if (mx <= 0) return -1;
    long long cur = readBacklightInt(devPath / "brightness");
    if (cur < 0) cur = readBacklightInt(devPath / "actual_brightness");
    if (cur < 0) return -1;
    return std::clamp(static_cast<int>(std::lround((static_cast<double>(cur) / static_cast<double>(mx)) * 100.0)), 0, 100);
}

static void brightnessWatcherLoop() {
    fs::path devPath = findPrimaryBacklight();
    if (devPath.empty()) return; // Desktop sem backlight: encerra sem custo

    int lastPct = readBacklightPct(devPath);
    std::string brightFile = (devPath / "brightness").string();

    int inoFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inoFd >= 0) {
        inotify_add_watch(inoFd, brightFile.c_str(), IN_MODIFY | IN_CLOSE_WRITE);
    }

    int nlFd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (nlFd >= 0) {
        sockaddr_nl sa{};
        sa.nl_family = AF_NETLINK;
        sa.nl_pid    = 0;
        sa.nl_groups = 1; // kernel uevents
        if (bind(nlFd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) < 0) {
            close(nlFd);
            nlFd = -1;
        }
    }

    if (inoFd < 0 && nlFd < 0) return;

    while (!g_stop.load()) {
        pollfd fds[2];
        int nfds = 0;
        int inoIdx = -1, nlIdx = -1;
        if (inoFd >= 0) { inoIdx = nfds; fds[nfds++] = {inoFd, POLLIN, 0}; }
        if (nlFd  >= 0) { nlIdx  = nfds; fds[nfds++] = {nlFd,  POLLIN, 0}; }

        int r = poll(fds, nfds, 1000);
        if (r <= 0) continue;

        bool changed = false;
        if (inoIdx >= 0 && (fds[inoIdx].revents & POLLIN)) {
            char buf[512];
            while (read(inoFd, buf, sizeof(buf)) > 0) changed = true;
        }
        if (nlIdx >= 0 && (fds[nlIdx].revents & POLLIN)) {
            char buf[4096];
            ssize_t n;
            while ((n = recv(nlFd, buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
                std::string msg(buf, static_cast<size_t>(n));
                if (msg.find("SUBSYSTEM=backlight") != std::string::npos) {
                    changed = true;
                }
            }
        }

        if (changed) {
            int pct = readBacklightPct(devPath);
            if (pct >= 0 && pct != lastPct) {
                lastPct = pct;
                if (!isOverlayOpen("battery")) {
                    sl_osd_show_brightness(pct);
                }
            }
        }
    }

    if (inoFd >= 0) close(inoFd);
    if (nlFd  >= 0) close(nlFd);
}

static void watcherLoop() {
    std::regex newInputPat(R"(Event 'new' on sink-input #(\d+))");
    std::regex sinkChangePat(R"(Event 'change' on (sink|server))");

    int lastPct = -1;
    bool lastMuted = false;
    readDefaultSinkVolume(lastPct, lastMuted);

    while (!g_stop.load()) {
        FILE* fp = popen("LC_ALL=C LANG=C pactl subscribe 2>/dev/null", "r");
        if (!fp) {
            sleep(2);
            continue;
        }
        char line[512];
        while (!g_stop.load() && fgets(line, sizeof(line), fp)) {
            std::string s(line);
            std::smatch m;
            if (std::regex_search(s, m, newInputPat) && m.size() >= 2) {
                applySavedForIndex(m[1].str());
            } else if (std::regex_search(s, sinkChangePat)) {
                int pct = -1;
                bool muted = false;
                if (readDefaultSinkVolume(pct, muted)) {
                    if (lastPct >= 0 && (pct != lastPct || muted != lastMuted)) {
                        if (!isVolumePopoverOpen()) {
                            sl_osd_show_volume(pct, muted);
                        }
                    }
                    lastPct = pct;
                    lastMuted = muted;
                }
            }
        }
        pclose(fp);
        if (!g_stop.load()) sleep(2);
    }
}

} // namespace

extern "C" void sl_audio_guard_start() {
    g_stop.store(false);
    g_thread = std::thread(watcherLoop);
    g_brightThread = std::thread(brightnessWatcherLoop);
}

extern "C" void sl_audio_guard_stop() {
    g_stop.store(true);
    if (g_thread.joinable()) g_thread.detach();
    if (g_brightThread.joinable()) g_brightThread.detach();
}
