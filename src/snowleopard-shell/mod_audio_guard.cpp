// Snow Leopard Modernized — Native C++17 PipeWire/PulseAudio Per-App Volume Guard
// Replaces snowleopard-audio-mixer-guard Python daemon (0% CPU while idle, ~0 extra RAM).

#include "shell.hpp"

#include <atomic>
#include <regex>
#include <thread>
#include <unordered_map>

namespace {

using namespace sl;

static std::atomic<bool> g_stop{false};
static std::thread g_thread;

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

static bool isVolumePopoverOpen() {
    std::ifstream in(runtimeDir() + "/snowleopard-volume-popover.pid");
    pid_t pid = 0;
    if (in >> pid && pid > 0) {
        return (kill(pid, 0) == 0);
    }
    return false;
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
}

extern "C" void sl_audio_guard_stop() {
    g_stop.store(true);
    if (g_thread.joinable()) g_thread.detach();
}
