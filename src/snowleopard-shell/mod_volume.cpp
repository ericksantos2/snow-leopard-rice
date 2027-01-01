// Snow Leopard Modernized — Native C++17 GTK4 Volume, Microphone & App Mixer Popover
// Hosted inside snowleopard-shell (0 Python processes, instant open, unified popover_style.hpp).

#include "popover_style.hpp"

#include <functional>
#include <pango/pango.h>
#include <pulse/pulseaudio.h>
#include <regex>
#include <set>
#include <thread>

namespace {

using namespace sl;

static const std::map<std::string, std::string> KEY_ALIASES = {
    {"zen-bin", "zen"},
    {"zen-alpha", "zen"},
    {"zen browser", "zen"},
    {"firefox-esr", "firefox"},
    {"firefox-bin", "firefox"},
    {"mozilla firefox", "firefox"},
    {"google-chrome", "chrome"},
    {"chrome", "chrome"},
    {"chromium-browser", "chromium"},
    {"antigravity", "antigravity"},
    {"discord", "discord"},
    {"vesktop", "vesktop"},
    {"spotify", "spotify"},
    {"vlc", "vlc"},
    {"mpv", "mpv"},
};

static const std::map<std::string, std::string> FRIENDLY_NAMES = {
    {"zen", "Zen Browser"},
    {"firefox", "Firefox"},
    {"chrome", "Google Chrome"},
    {"chromium", "Chromium"},
    {"antigravity", "Antigravity"},
    {"spotify", "Spotify"},
    {"discord", "Discord"},
    {"vesktop", "Vesktop"},
    {"vlc", "VLC"},
    {"mpv", "MPV"},
    {"kitty", "Kitty"},
    {"thunar", "Thunar"},
    {"nemo", "Nemo"},
    {"pengvin", "PengVIn"},
};

static const std::set<std::string> IGNORED_MIXER_APPS = {
    "dock", "audiopopover", "archmenu", "appmenu", "calendarpopover",
    "screenshotbar", "downloadsfan", "launchpad", "desktop",
    "missioncontrol", "settings", "waybar", "handy",
    "webkitwebprocess", "xdg-desktop-portal-gtk", "shell",
};

static std::string toLowerVol(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string titleCase(std::string s) {
    bool cap = true;
    for (char& c : s) {
        if (c == '-' || c == '_') c = ' ';
        if (c == ' ') {
            cap = true;
        } else if (cap) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            cap = false;
        }
    }
    return s;
}

static std::string normalizeAppKey(const std::string& raw) {
    std::string s = toLowerVol(trimStr(raw));
    if (s.empty()) return "";
    if (auto it = KEY_ALIASES.find(s); it != KEY_ALIASES.end()) return it->second;

    static const std::regex suffixRe(R"((\.bin|-bin|\.exe|\.appimage|-audio|_audio|-playback)$)");
    s = std::regex_replace(s, suffixRe, "");
    if (auto it = KEY_ALIASES.find(s); it != KEY_ALIASES.end()) return it->second;

    if (!s.empty() && s[0] != '.') {
        size_t dot = s.rfind('.');
        if (dot != std::string::npos) s = s.substr(dot + 1);
    }
    static const std::regex nonAlnum(R"([^a-z0-9]+)");
    s = std::regex_replace(s, nonAlnum, "-");
    while (!s.empty() && s.front() == '-') s.erase(s.begin());
    while (!s.empty() && s.back() == '-') s.pop_back();
    if (auto it = KEY_ALIASES.find(s); it != KEY_ALIASES.end()) return it->second;
    return s;
}

static std::string appVolCachePath() {
    return homeDir() + "/.cache/snowleopard-app-volumes.json";
}

static json loadAppVolCache() {
    std::ifstream in(appVolCachePath());
    if (!in) return json::object();
    try {
        json j;
        in >> j;
        if (j.is_object()) return j;
    } catch (...) {}
    return json::object();
}

static void saveAppVolCache(const json& data) {
    std::string p = appVolCachePath();
    std::error_code ec;
    fs::create_directories(fs::path(p).parent_path(), ec);
    std::string tmp = p + ".tmp";
    std::ofstream out(tmp);
    if (out) {
        out << data.dump(2) << "\n";
        out.close();
        rename(tmp.c_str(), p.c_str());
    }
}

struct SinkInfo {
    std::string name;
    std::string description;
    bool        mute   = false;
    int         volume = 0;
};

struct MixerEntry {
    std::string key;
    std::string name;
    int         volume  = 100;
    bool        mute    = false;
    bool        playing = false;
};

static std::pair<std::string, std::vector<SinkInfo>> getSinks() {
    std::string defSink = runCmdOut("LC_ALL=C LANG=C pactl get-default-sink 2>/dev/null");
    std::string raw = runCmdOut("LC_ALL=C LANG=C pactl --format=json list sinks 2>/dev/null");
    std::vector<SinkInfo> res;
    if (raw.empty()) return {defSink, res};
    try {
        json arr = json::parse(raw);
        if (!arr.is_array()) return {defSink, res};
        std::regex pctRe(R"((\d+)%)");
        for (const auto& s : arr) {
            if (!s.is_object()) continue;
            SinkInfo si;
            si.name = s.value("name", std::string(""));
            si.description = s.value("description", std::string(""));
            if (si.description.empty()) si.description = si.name.empty() ? "Saída" : si.name;
            si.mute = s.value("mute", false);
            int pct = 0;
            if (s.contains("volume") && s["volume"].is_object()) {
                for (auto& [ck, cv] : s["volume"].items()) {
                    if (cv.is_object()) {
                        std::string vp = cv.value("value_percent", std::string("0%"));
                        std::smatch m;
                        if (std::regex_search(vp, m, pctRe)) {
                            try { pct = std::stoi(m[1].str()); } catch (...) {}
                            break;
                        }
                    }
                }
            }
            si.volume = std::max(0, std::min(100, pct));
            res.push_back(std::move(si));
        }
    } catch (...) {}
    return {defSink, res};
}

static std::pair<int, bool> getMicStatus() {
    int vol = 100;
    bool muted = false;
    std::string rawV = runCmdOut("LC_ALL=C LANG=C pactl get-source-volume @DEFAULT_SOURCE@ 2>/dev/null");
    std::regex pctRe(R"((\d+)%)");
    std::smatch m;
    if (std::regex_search(rawV, m, pctRe)) {
        try { vol = std::max(0, std::min(100, std::stoi(m[1].str()))); } catch (...) {}
    }
    std::string rawM = toLowerVol(runCmdOut("LC_ALL=C LANG=C pactl get-source-mute @DEFAULT_SOURCE@ 2>/dev/null"));
    if (rawM.find("yes") != std::string::npos) muted = true;
    return {vol, muted};
}

static std::map<std::string, std::string> getOpenWayfireApps() {
    std::map<std::string, std::string> apps;
    json views = wfIpcCall("window-rules/list-views");
    if (!views.is_array()) return apps;
    for (const auto& v : views) {
        if (!v.is_object()) continue;
        if (!v.value("mapped", false)) continue;
        if (v.value("type", std::string("")) != "toplevel") continue;
        if (v.value("layer", std::string("workspace")) != "workspace") continue;
        std::string appId = trimStr(v.value("app-id", std::string("")));
        if (appId.empty()) continue;
        if (toLowerVol(appId).rfind("com.snowleopard.", 0) == 0) continue;
        std::string key = normalizeAppKey(appId);
        if (key.empty() || IGNORED_MIXER_APPS.count(key)) continue;
        if (!apps.count(key)) {
            auto it = FRIENDLY_NAMES.find(key);
            if (it != FRIENDLY_NAMES.end()) {
                apps[key] = it->second;
            } else {
                size_t dot = appId.rfind('.');
                std::string tail = (dot == std::string::npos) ? appId : appId.substr(dot + 1);
                apps[key] = titleCase(tail);
            }
        }
    }
    return apps;
}

static std::vector<MixerEntry> getMixerEntries() {
    json cache = loadAppVolCache();
    bool cacheDirty = false;
    std::map<std::string, MixerEntry> activeByKey;
    std::vector<std::string> activeOrder;

    std::string raw = runCmdOut("LC_ALL=C LANG=C pactl --format=json list sink-inputs 2>/dev/null");
    if (!raw.empty()) {
        try {
            json arr = json::parse(raw);
            if (arr.is_array()) {
                for (const auto& inp : arr) {
                    if (!inp.is_object() || !inp.contains("index")) continue;
                    json props = (inp.contains("properties") && inp["properties"].is_object())
                                 ? inp["properties"] : json::object();
                    std::string appName   = trimStr(props.value("application.name", std::string("")));
                    std::string binary    = trimStr(props.value("application.process.binary", std::string("")));
                    std::string nodeName  = trimStr(props.value("node.name", std::string("")));
                    std::string mediaName = trimStr(props.value("media.name", std::string("")));

                    std::string key = normalizeAppKey(binary);
                    if (key.empty()) key = normalizeAppKey(appName);
                    if (key.empty()) key = normalizeAppKey(nodeName);
                    if (key.empty()) key = normalizeAppKey(mediaName);
                    if (key.empty() || IGNORED_MIXER_APPS.count(key)) continue;

                    int vol = 100;
                    if (inp.contains("volume") && inp["volume"].is_object()) {
                        for (auto& [ck, cv] : inp["volume"].items()) {
                            if (cv.is_object()) {
                                std::string vp = trimStr(cv.value("value_percent", std::string("")));
                                if (!vp.empty() && vp.back() == '%') vp.pop_back();
                                try {
                                    vol = std::max(0, std::min(100, std::stoi(vp)));
                                    break;
                                } catch (...) {}
                            }
                        }
                    }
                    bool mute = inp.value("mute", false);
                    std::string display;
                    if (auto it = FRIENDLY_NAMES.find(key); it != FRIENDLY_NAMES.end()) display = it->second;
                    else display = !appName.empty() ? appName : titleCase(key);

                    if (!activeByKey.count(key)) {
                        MixerEntry e;
                        e.key = key; e.name = display; e.volume = vol; e.mute = mute; e.playing = true;
                        activeByKey[key] = e;
                        activeOrder.push_back(key);
                    }
                    bool changed = !cache.contains(key) || !cache[key].is_object() ||
                                   cache[key].value("volume", -1) != vol ||
                                   cache[key].value("mute", !mute) != mute;
                    if (changed) {
                        cache[key] = {{"name", display}, {"volume", vol}, {"mute", mute}};
                        cacheDirty = true;
                    }
                }
            }
        } catch (...) {}
    }

    if (cacheDirty) saveAppVolCache(cache);

    std::vector<MixerEntry> entries;
    for (const auto& k : activeOrder) entries.push_back(activeByKey[k]);

    auto openApps = getOpenWayfireApps();
    for (const auto& [key, display] : openApps) {
        if (activeByKey.count(key)) continue;
        MixerEntry e;
        e.key = key;
        e.name = display;
        e.playing = false;
        if (cache.contains(key) && cache[key].is_object()) {
            std::string cn = cache[key].value("name", std::string(""));
            if (!cn.empty()) e.name = cn;
            e.volume = cache[key].value("volume", 100);
            e.mute   = cache[key].value("mute", false);
        }
        entries.push_back(std::move(e));
    }
    return entries;
}

static std::string prettifySinkName(std::string desc) {
    for (const char* suf : {" Analog Stereo", " Digital Stereo", " Audio Controller"}) {
        size_t pos = 0;
        std::string s(suf);
        while ((pos = desc.find(s, pos)) != std::string::npos) desc.erase(pos, s.size());
    }
    static const std::regex multiSp(R"(\s+)");
    std::string cleaned = trimStr(std::regex_replace(desc, multiSp, " "));
    return cleaned.empty() ? desc : cleaned;
}

static std::string iconForSink(const std::string& desc, const std::string& name) {
    std::string txt = toLowerVol(desc + " " + name);
    for (const char* k : {"headset", "headphone", "earbud", "airpod", "bluetooth", "bluez"})
        if (txt.find(k) != std::string::npos) return "󰋋";
    for (const char* k : {"hdmi", "displayport", "dp", "monitor", "navi", "nvidia"})
        if (txt.find(k) != std::string::npos) return "󰍹";
    return "󰓃";
}

static std::string speakerIcon(int vol, bool muted) {
    if (muted || vol == 0) return "󰖁";
    if (vol < 35) return "󰕿";
    if (vol < 70) return "󰖀";
    return "󰕾";
}

static void disableScaleScroll(GtkWidget* scale) {
    GListModel* ctrls = gtk_widget_observe_controllers(scale);
    if (!ctrls) return;
    std::vector<GtkEventController*> toRemove;
    guint n = g_list_model_get_n_items(ctrls);
    for (guint i = 0; i < n; ++i) {
        gpointer obj = g_list_model_get_item(ctrls, i);
        if (GTK_IS_EVENT_CONTROLLER_SCROLL(obj)) {
            toRemove.push_back(GTK_EVENT_CONTROLLER(obj));
        }
        g_object_unref(obj);
    }
    g_object_unref(ctrls);
    for (auto* c : toRemove) gtk_widget_remove_controller(scale, c);
}

static void applyAppAudioAsync(const std::string& key, const std::string& name, int vol, bool mute) {
    std::thread([key, name, vol, mute]() {
        json cache = loadAppVolCache();
        cache[key] = {{"name", name}, {"volume", vol}, {"mute", mute}};
        saveAppVolCache(cache);

        std::string raw = runCmdOut("LC_ALL=C LANG=C pactl --format=json list sink-inputs 2>/dev/null");
        if (raw.empty()) return;
        try {
            json arr = json::parse(raw);
            if (!arr.is_array()) return;
            for (const auto& inp : arr) {
                if (!inp.is_object() || !inp.contains("index")) continue;
                std::string idx = inp["index"].is_string()
                    ? inp["index"].get<std::string>()
                    : std::to_string(inp["index"].get<int>());
                if (idx.empty()) continue;
                json props = (inp.contains("properties") && inp["properties"].is_object())
                             ? inp["properties"] : json::object();
                std::string k1 = normalizeAppKey(props.value("application.process.binary", std::string("")));
                std::string k2 = normalizeAppKey(props.value("application.name", std::string("")));
                std::string k3 = normalizeAppKey(props.value("node.name", std::string("")));
                std::string k4 = normalizeAppKey(props.value("media.name", std::string("")));
                if (key == k1 || key == k2 || key == k3 || key == k4) {
                    spawnArgv({"pactl", "set-sink-input-mute", idx, mute ? "1" : "0"});
                    spawnArgv({"pactl", "set-sink-input-volume", idx, std::to_string(vol) + "%"});
                }
            }
        } catch (...) {}
    }).detach();
}

// Cliente nativo libpulse em memória: altera volume/mudo via IPC direto (< 0.2 ms, zero fork/exec)
struct PulseVolumeClient {
    pa_threaded_mainloop* ml  = nullptr;
    pa_context*           ctx = nullptr;
    std::string           defaultSink;
    std::string           defaultSource;
    uint8_t               sinkChannels   = 2;
    uint8_t               sourceChannels = 1;

    ~PulseVolumeClient() { shutdown(); }

    static void onSinkInfo(pa_context*, const pa_sink_info* info, int eol, void* ud) {
        if (eol || !info || !ud) return;
        auto* self = static_cast<PulseVolumeClient*>(ud);
        if (info->channel_map.channels > 0 && info->channel_map.channels <= PA_CHANNELS_MAX) {
            self->sinkChannels = info->channel_map.channels;
        }
    }

    static void onSourceInfo(pa_context*, const pa_source_info* info, int eol, void* ud) {
        if (eol || !info || !ud) return;
        auto* self = static_cast<PulseVolumeClient*>(ud);
        if (info->channel_map.channels > 0 && info->channel_map.channels <= PA_CHANNELS_MAX) {
            self->sourceChannels = info->channel_map.channels;
        }
    }

    static void onServerInfo(pa_context* c, const pa_server_info* info, void* ud) {
        if (!info || !ud) return;
        auto* self = static_cast<PulseVolumeClient*>(ud);
        if (info->default_sink_name && info->default_sink_name[0]) {
            self->defaultSink = info->default_sink_name;
            if (pa_operation* op = pa_context_get_sink_info_by_name(c, info->default_sink_name, onSinkInfo, self)) {
                pa_operation_unref(op);
            }
        }
        if (info->default_source_name && info->default_source_name[0]) {
            self->defaultSource = info->default_source_name;
            if (pa_operation* op = pa_context_get_source_info_by_name(c, info->default_source_name, onSourceInfo, self)) {
                pa_operation_unref(op);
            }
        }
    }

    static void onStateChange(pa_context* c, void* ud) {
        auto* self = static_cast<PulseVolumeClient*>(ud);
        if (!self) return;
        if (pa_context_get_state(c) == PA_CONTEXT_READY) {
            if (pa_operation* op = pa_context_get_server_info(c, onServerInfo, self)) {
                pa_operation_unref(op);
            }
        }
    }

    void ensureConnectedLocked() {
        if (ctx) {
            pa_context_state_t st = pa_context_get_state(ctx);
            if (st == PA_CONTEXT_READY || st == PA_CONTEXT_CONNECTING ||
                st == PA_CONTEXT_AUTHORIZING || st == PA_CONTEXT_SETTING_NAME) {
                return;
            }
            pa_context_set_state_callback(ctx, nullptr, nullptr);
            pa_context_disconnect(ctx);
            pa_context_unref(ctx);
            ctx = nullptr;
        }
        pa_mainloop_api* api = pa_threaded_mainloop_get_api(ml);
        ctx = pa_context_new(api, "snowleopard-shell");
        if (!ctx) return;
        pa_context_set_state_callback(ctx, onStateChange, this);
        pa_context_connect(ctx, nullptr, PA_CONTEXT_NOFAIL, nullptr);
    }

    void init() {
        if (!ml) {
            ml = pa_threaded_mainloop_new();
            if (!ml) return;
            if (pa_threaded_mainloop_start(ml) != 0) {
                pa_threaded_mainloop_free(ml);
                ml = nullptr;
                return;
            }
        }
        pa_threaded_mainloop_lock(ml);
        ensureConnectedLocked();
        pa_threaded_mainloop_unlock(ml);
    }

    void refreshDefaults() {
        init();
        if (!ml) return;
        pa_threaded_mainloop_lock(ml);
        ensureConnectedLocked();
        if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY) {
            if (pa_operation* op = pa_context_get_server_info(ctx, onServerInfo, this)) {
                pa_operation_unref(op);
            }
        }
        pa_threaded_mainloop_unlock(ml);
    }

    bool setSinkVolume(int pct, bool unmute) {
        init();
        if (!ml) return false;
        bool ok = false;
        pa_threaded_mainloop_lock(ml);
        ensureConnectedLocked();
        if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY && !defaultSink.empty()) {
            pa_cvolume cv;
            pa_volume_t v = static_cast<pa_volume_t>(
                std::lround((std::clamp(pct, 0, 150) / 100.0) * static_cast<double>(PA_VOLUME_NORM)));
            pa_cvolume_set(&cv, sinkChannels > 0 ? sinkChannels : 2, v);
            if (unmute) {
                if (pa_operation* op = pa_context_set_sink_mute_by_name(ctx, defaultSink.c_str(), 0, nullptr, nullptr)) {
                    pa_operation_unref(op);
                }
            }
            if (pa_operation* op = pa_context_set_sink_volume_by_name(ctx, defaultSink.c_str(), &cv, nullptr, nullptr)) {
                pa_operation_unref(op);
                ok = true;
            }
        }
        pa_threaded_mainloop_unlock(ml);
        return ok;
    }

    bool setSourceVolume(int pct, bool unmute) {
        init();
        if (!ml) return false;
        bool ok = false;
        pa_threaded_mainloop_lock(ml);
        ensureConnectedLocked();
        if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY && !defaultSource.empty()) {
            pa_cvolume cv;
            pa_volume_t v = static_cast<pa_volume_t>(
                std::lround((std::clamp(pct, 0, 150) / 100.0) * static_cast<double>(PA_VOLUME_NORM)));
            pa_cvolume_set(&cv, sourceChannels > 0 ? sourceChannels : 1, v);
            if (unmute) {
                if (pa_operation* op = pa_context_set_source_mute_by_name(ctx, defaultSource.c_str(), 0, nullptr, nullptr)) {
                    pa_operation_unref(op);
                }
            }
            if (pa_operation* op = pa_context_set_source_volume_by_name(ctx, defaultSource.c_str(), &cv, nullptr, nullptr)) {
                pa_operation_unref(op);
                ok = true;
            }
        }
        pa_threaded_mainloop_unlock(ml);
        return ok;
    }

    void shutdown() {
        if (!ml) return;
        pa_threaded_mainloop_lock(ml);
        if (ctx) {
            pa_context_set_state_callback(ctx, nullptr, nullptr);
            pa_context_disconnect(ctx);
            pa_context_unref(ctx);
            ctx = nullptr;
        }
        pa_threaded_mainloop_unlock(ml);
        pa_threaded_mainloop_stop(ml);
        pa_threaded_mainloop_free(ml);
        ml = nullptr;
    }
};

// Desacopla a UI do slider (60–144 FPS nativos) do envio ao servidor de áudio:
// - Coalescing rápido (16 ms / ~60 Hz via libpulse para saída/mic, 80 ms para mixer por app)
// - Ao soltar o slider (mouse/toque/teclado), cancela o timer e aplica imediatamente
struct SliderThrottle {
    int   pendingVal     = -1;
    int   lastAppliedVal = -1;
    bool  dirty          = false;
    bool  dragging       = false;
    guint intervalMs     = 16;
    guint timerId        = 0;
    std::function<void(int)> applyFn;

    ~SliderThrottle() { cancel(); }

    void cancel() {
        if (timerId) {
            g_source_remove(timerId);
            timerId = 0;
        }
    }

    void sync(int val) {
        cancel();
        pendingVal = val;
        lastAppliedVal = val;
        dirty = false;
        dragging = false;
    }

    void flush() {
        cancel();
        if (dirty && pendingVal != lastAppliedVal && applyFn) {
            lastAppliedVal = pendingVal;
            dirty = false;
            applyFn(pendingVal);
        } else {
            dirty = false;
        }
    }

    void onValueChanged(int val) {
        pendingVal = val;
        if (val == lastAppliedVal) {
            dirty = false;
            return;
        }
        dirty = true;
        if (!timerId) {
            timerId = g_timeout_add(intervalMs, +[](gpointer d) -> gboolean {
                auto* t = static_cast<SliderThrottle*>(d);
                if (t->dirty && t->pendingVal != t->lastAppliedVal && t->applyFn) {
                    t->lastAppliedVal = t->pendingVal;
                    t->dirty = false;
                    t->applyFn(t->pendingVal);
                } else {
                    t->dirty = false;
                }
                if (!t->dragging && !t->dirty) {
                    t->timerId = 0;
                    return G_SOURCE_REMOVE;
                }
                return G_SOURCE_CONTINUE;
            }, this);
        }
    }

    void attachToScale(GtkWidget* scale, double knobWidth = 18.0) {
        // Arraste direto 1:1 com o ponteiro do mouse (evita drift/fine-tune do GtkRange no GTK4).
        struct DragCtx {
            SliderThrottle* throttle;
            GtkWidget*      scale;
            double          knobWidth;
            double          startX = 0.0;
        };
        auto* ctx = new DragCtx{this, scale, knobWidth, 0.0};

        auto applyPointerX = [](DragCtx* c, double x) {
            if (!c || !c->scale) return;
            double w = static_cast<double>(gtk_widget_get_width(c->scale));
            double kw = std::min(c->knobWidth, w * 0.5);
            double usable = std::max(1.0, w - kw);
            double ratio = std::clamp((x - kw * 0.5) / usable, 0.0, 1.0);
            GtkAdjustment* adj = gtk_range_get_adjustment(GTK_RANGE(c->scale));
            if (!adj) return;
            double lo = gtk_adjustment_get_lower(adj);
            double hi = gtk_adjustment_get_upper(adj);
            double val = lo + ratio * (hi - lo);
            gtk_range_set_value(GTK_RANGE(c->scale), val);
        };

        GtkGesture* drag = gtk_gesture_drag_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
        g_object_set_data_full(G_OBJECT(drag), "sl-drag-ctx", ctx, +[](gpointer p) {
            delete static_cast<DragCtx*>(p);
        });

        g_signal_connect(drag, "drag-begin", G_CALLBACK(+[](GtkGestureDrag* g, double sx, double, gpointer d) {
            auto* c = static_cast<DragCtx*>(d);
            c->startX = sx;
            c->throttle->dragging = true;
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            double w = static_cast<double>(gtk_widget_get_width(c->scale));
            double kw = std::min(c->knobWidth, w * 0.5);
            double usable = std::max(1.0, w - kw);
            double ratio = std::clamp((sx - kw * 0.5) / usable, 0.0, 1.0);
            GtkAdjustment* adj = gtk_range_get_adjustment(GTK_RANGE(c->scale));
            if (adj) {
                double lo = gtk_adjustment_get_lower(adj);
                double hi = gtk_adjustment_get_upper(adj);
                gtk_range_set_value(GTK_RANGE(c->scale), lo + ratio * (hi - lo));
            }
        }), ctx);

        g_signal_connect(drag, "drag-update", G_CALLBACK(+[](GtkGestureDrag*, double ox, double, gpointer d) {
            auto* c = static_cast<DragCtx*>(d);
            double x = c->startX + ox;
            double w = static_cast<double>(gtk_widget_get_width(c->scale));
            double kw = std::min(c->knobWidth, w * 0.5);
            double usable = std::max(1.0, w - kw);
            double ratio = std::clamp((x - kw * 0.5) / usable, 0.0, 1.0);
            GtkAdjustment* adj = gtk_range_get_adjustment(GTK_RANGE(c->scale));
            if (adj) {
                double lo = gtk_adjustment_get_lower(adj);
                double hi = gtk_adjustment_get_upper(adj);
                gtk_range_set_value(GTK_RANGE(c->scale), lo + ratio * (hi - lo));
            }
        }), ctx);

        g_signal_connect(drag, "drag-end", G_CALLBACK(+[](GtkGestureDrag*, double, double, gpointer d) {
            auto* c = static_cast<DragCtx*>(d);
            c->throttle->dragging = false;
            c->throttle->flush();
        }), ctx);

        (void)applyPointerX;
        gtk_widget_add_controller(scale, GTK_EVENT_CONTROLLER(drag));

        GtkEventController* key = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
        g_signal_connect(key, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint, guint, GdkModifierType, gpointer d) -> gboolean {
            static_cast<SliderThrottle*>(d)->dragging = true;
            return FALSE;
        }), this);
        g_signal_connect(key, "key-released", G_CALLBACK(+[](GtkEventControllerKey*, guint, guint, GdkModifierType, gpointer d) -> gboolean {
            auto* t = static_cast<SliderThrottle*>(d);
            t->dragging = false;
            t->flush();
            return FALSE;
        }), this);
        gtk_widget_add_controller(scale, key);
    }
};

struct VolumePopoverState {
    GtkApplication* app         = nullptr;
    GtkWindow*      win         = nullptr;
    GtkWidget*      card        = nullptr;
    GtkWidget*      pctLbl      = nullptr;
    GtkWidget*      muteBtn     = nullptr;
    GtkAdjustment*  adj         = nullptr;
    GtkWidget*      slider      = nullptr;
    GtkWidget*      micPctLbl   = nullptr;
    GtkWidget*      micMuteBtn  = nullptr;
    GtkAdjustment*  micAdj      = nullptr;
    GtkWidget*      micSlider   = nullptr;
    GtkWidget*      devicesBox  = nullptr;
    GtkWidget*      mixerSection = nullptr;
    GtkWidget*      mixerBox    = nullptr;
    GtkCssProvider* cssProv     = nullptr;

    bool        dark     = false;
    bool        blurOff  = false;
    AccentPal   pal      = buildAccentPal("#2080eb");

    bool isOpen     = false;
    bool updatingUi = false;
    bool outMuted   = false;
    bool micMuted   = false;
    int  sockFd     = -1;

    SliderThrottle    outThrottle;
    SliderThrottle    micThrottle;
    PulseVolumeClient paClient;
};

static VolumePopoverState* g_vol = nullptr;

static std::string volSockPath() {
    return runtimeDir() + "/snowleopard-volume.sock";
}

static void applyVolumeCss(VolumePopoverState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->dark    = cfg.value("dark_mode", false);
    st->blurOff = isBlurOff(cfg);
    st->pal     = buildAccentPal(cfg.value("accent_color", std::string("#2080eb")));

    const char* cardBg     = popoverCardBg(st->dark, st->blurOff);
    const char* cardBorder = popoverCardBorder(st->dark, st->blurOff);
    const char* cardShadow = popoverCardShadow(st->dark);
    std::string accBg = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                        std::to_string(st->pal.b) + ", 0.20)";
    std::string accBd = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                        std::to_string(st->pal.b) + ", 0.42)";

    std::ostringstream css;
    if (st->dark) {
        css << "window.sl-vol-win { background: transparent; color: #f0f0f0; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"Adwaita Sans\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-vol-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; padding: 14px 16px; }\n"
            << ".sl-vol-title { font-size: 13px; font-weight: 700; color: #f2f2f2; }\n"
            << ".sl-vol-sub { font-size: 11px; font-weight: 700; color: rgba(255, 255, 255, 0.58); letter-spacing: 0.5px; margin-top: 2px; margin-bottom: 4px; }\n"
            << ".sl-vol-pct { font-size: 12px; font-weight: 600; color: rgba(255, 255, 255, 0.72); margin-right: 4px; }\n"
            << ".sl-vol-mute { min-width: 28px; min-height: 28px; padding: 0; border-radius: 99px; "
            << "background: rgba(255, 255, 255, 0.10); background-image: none; box-shadow: none; "
            << "color: #f0f0f0; border: 1px solid rgba(255, 255, 255, 0.12); "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", sans-serif; font-size: 16px; }\n"
            << ".sl-vol-mute:hover { background: rgba(255, 255, 255, 0.18); }\n"
            << ".sl-vol-mute.muted { background: linear-gradient(to bottom, #ff7b72, #e5484d); color: #ffffff; border-color: rgba(160, 30, 35, 0.45); }\n"
            << "scale.sl-vol-slider { padding: 8px 0 6px 0; }\n"
            << "scale.sl-vol-slider trough { min-height: 8px; border-radius: 99px; background: rgba(255, 255, 255, 0.14); "
            << "box-shadow: none; border: 1px solid rgba(255, 255, 255, 0.10); }\n"
            << "scale.sl-vol-slider highlight { min-height: 8px; border-radius: 99px; "
            << "background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 52%, " << st->pal.mid << " 100%); "
            << "box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.45); }\n"
            << "scale.sl-vol-slider.muted highlight { background: linear-gradient(to bottom, #999999, #777777); }\n"
            << "scale.sl-vol-slider slider { min-width: 18px; min-height: 18px; margin: -6px 0; border-radius: 99px; "
            << "background: linear-gradient(to bottom, #ffffff 0%, #dcdcdc 100%); border: 1px solid rgba(0, 0, 0, 0.35); "
            << "box-shadow: 0 1px 3px rgba(0, 0, 0, 0.35); }\n"
            << "scale.sl-vol-mixer-slider { min-height: 16px; padding: 0; }\n"
            << "scale.sl-vol-mixer-slider trough { min-height: 4px; }\n"
            << "scale.sl-vol-mixer-slider slider { min-width: 13px; min-height: 13px; margin: -5px 0; }\n"
            << "separator.sl-vol-sep { background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 8px 0; }\n"
            << "button.sl-vol-row { background: transparent; background-image: none; box-shadow: none; "
            << "border: 1px solid transparent; border-radius: 9px; padding: 7px 9px; margin: 2px 0; color: #f0f0f0; }\n"
            << "button.sl-vol-row:hover { background: rgba(255, 255, 255, 0.10); border-color: rgba(255, 255, 255, 0.12); }\n"
            << "button.sl-vol-row.active { background: " << accBg << "; border-color: " << accBd << "; }\n"
            << ".sl-vol-badge { min-width: 28px; min-height: 28px; border-radius: 99px; background: rgba(255, 255, 255, 0.12); color: #dcdcdc; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", sans-serif; font-size: 16px; }\n"
            << ".sl-vol-badge.active { background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 52%, " << st->pal.mid << " 100%); color: #ffffff; }\n"
            << ".sl-vol-name { font-size: 12.5px; font-weight: 500; color: #e0e0e0; }\n"
            << ".sl-vol-name.active { font-weight: 600; color: #ffffff; }\n"
            << ".sl-vol-check { font-size: 13px; font-weight: 700; color: " << st->pal.light << "; }\n"
            << ".sl-vol-mixer-row { padding: 4px 2px 6px 2px; }\n"
            << ".sl-vol-app-name { font-size: 12px; font-weight: 500; color: #e0e0e0; }\n"
            << ".sl-vol-app-name.playing { font-weight: 600; color: #ffffff; }\n"
            << ".sl-vol-dot { font-size: 8px; color: " << st->pal.light << "; }\n"
            << ".sl-vol-app-mute { background: rgba(255, 255, 255, 0.08); background-image: none; box-shadow: none; "
            << "border: 1px solid rgba(255, 255, 255, 0.10); border-radius: 99px; min-width: 24px; min-height: 24px; padding: 0; font-size: 12px; color: #e0e0e0; }\n"
            << ".sl-vol-app-mute:hover { background: rgba(255, 255, 255, 0.16); }\n"
            << ".sl-vol-app-mute.muted { color: #ff7b72; }\n"
            << "window.sl-vol-win scrollbar, window.sl-vol-win scrollbar trough { background: transparent; border: none; box-shadow: none; }\n"
            << "window.sl-vol-win scrollbar slider { background: rgba(255, 255, 255, 0.22); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n"
            << "window.sl-vol-win scrollbar slider:hover { background: rgba(255, 255, 255, 0.38); min-width: 7px; }\n";
    } else {
        css << "window.sl-vol-win { background: transparent; color: #181c24; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"Adwaita Sans\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-vol-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; padding: 14px 16px; }\n"
            << ".sl-vol-title { font-size: 13px; font-weight: 700; color: #181c24; }\n"
            << ".sl-vol-sub { font-size: 11px; font-weight: 700; color: #5b6678; letter-spacing: 0.5px; margin-top: 2px; margin-bottom: 4px; }\n"
            << ".sl-vol-pct { font-size: 12px; font-weight: 600; color: #4b5565; margin-right: 4px; }\n"
            << ".sl-vol-mute { min-width: 28px; min-height: 28px; padding: 0; border-radius: 99px; "
            << "background: rgba(30, 42, 60, 0.08); background-image: none; box-shadow: none; "
            << "color: #1f2530; border: 1px solid rgba(30, 42, 60, 0.10); "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", sans-serif; font-size: 16px; }\n"
            << ".sl-vol-mute:hover { background: rgba(30, 42, 60, 0.14); }\n"
            << ".sl-vol-mute.muted { background: linear-gradient(to bottom, #ff7b72, #e5484d); color: #ffffff; border-color: rgba(160, 30, 35, 0.45); }\n"
            << "scale.sl-vol-slider { padding: 8px 0 6px 0; }\n"
            << "scale.sl-vol-slider trough { min-height: 8px; border-radius: 99px; background: rgba(0, 0, 0, 0.10); "
            << "box-shadow: none; border: 1px solid rgba(25, 36, 52, 0.10); }\n"
            << "scale.sl-vol-slider highlight { min-height: 8px; border-radius: 99px; "
            << "background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 52%, " << st->pal.mid << " 100%); "
            << "box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.55); }\n"
            << "scale.sl-vol-slider.muted highlight { background: linear-gradient(to bottom, #a9b2bf, #8892a1); }\n"
            << "scale.sl-vol-slider slider { min-width: 18px; min-height: 18px; margin: -6px 0; border-radius: 99px; "
            << "background: linear-gradient(to bottom, #ffffff 0%, #e5ebf3 100%); border: 1px solid rgba(25, 38, 56, 0.28); "
            << "box-shadow: 0 0.5px 2px rgba(0, 0, 0, 0.25); }\n"
            << "scale.sl-vol-mixer-slider { min-height: 16px; padding: 0; }\n"
            << "scale.sl-vol-mixer-slider trough { min-height: 4px; }\n"
            << "scale.sl-vol-mixer-slider slider { min-width: 13px; min-height: 13px; margin: -5px 0; }\n"
            << "separator.sl-vol-sep { background: rgba(25, 36, 52, 0.12); min-height: 1px; margin: 8px 0; }\n"
            << "button.sl-vol-row { background: transparent; background-image: none; box-shadow: none; "
            << "border: 1px solid transparent; border-radius: 9px; padding: 7px 9px; margin: 2px 0; color: #181c24; }\n"
            << "button.sl-vol-row:hover { background: rgba(255, 255, 255, 0.62); border-color: rgba(25, 38, 56, 0.10); }\n"
            << "button.sl-vol-row.active { background: rgba(255, 255, 255, 0.72); border-color: " << accBd << "; box-shadow: 0 1px 2px rgba(0, 0, 0, 0.05); }\n"
            << ".sl-vol-badge { min-width: 28px; min-height: 28px; border-radius: 99px; background: rgba(25, 38, 56, 0.10); color: #2c3545; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", sans-serif; font-size: 16px; }\n"
            << ".sl-vol-badge.active { background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 52%, " << st->pal.mid << " 100%); color: #ffffff; }\n"
            << ".sl-vol-name { font-size: 12.5px; font-weight: 500; color: #1a202a; }\n"
            << ".sl-vol-name.active { font-weight: 600; color: #10151e; }\n"
            << ".sl-vol-check { font-size: 13px; font-weight: 700; color: " << st->pal.base << "; }\n"
            << ".sl-vol-mixer-row { padding: 4px 2px 6px 2px; }\n"
            << ".sl-vol-app-name { font-size: 12px; font-weight: 500; color: #242c38; }\n"
            << ".sl-vol-app-name.playing { font-weight: 600; color: #0f1724; }\n"
            << ".sl-vol-dot { font-size: 8px; color: " << st->pal.base << "; }\n"
            << ".sl-vol-app-mute { background: rgba(0, 0, 0, 0.05); background-image: none; box-shadow: none; "
            << "border: 1px solid rgba(0, 0, 0, 0.08); border-radius: 99px; min-width: 24px; min-height: 24px; padding: 0; font-size: 12px; color: #2b3442; }\n"
            << ".sl-vol-app-mute:hover { background: rgba(0, 0, 0, 0.10); }\n"
            << ".sl-vol-app-mute.muted { color: #d94646; }\n"
            << "window.sl-vol-win scrollbar, window.sl-vol-win scrollbar trough { background: transparent; border: none; box-shadow: none; }\n"
            << "window.sl-vol-win scrollbar slider { background: rgba(40, 48, 61, 0.26); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n"
            << "window.sl-vol-win scrollbar slider:hover { background: rgba(40, 48, 61, 0.46); min-width: 7px; }\n";
    }

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(),
            GTK_STYLE_PROVIDER(st->cssProv),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
    }
    std::string cssStr = css.str();
    gtk_css_provider_load_from_string(st->cssProv, cssStr.c_str());
}

static void refreshVolumePopover(VolumePopoverState* st);

struct AppMixerRowState {
    std::string key;
    std::string name;
    int         vol  = 100;
    bool        mute = false;
    GtkWidget*  pctLbl = nullptr;
    GtkWidget*  mbtn   = nullptr;
    GtkWidget*  scale  = nullptr;
    SliderThrottle throttle;
};

static void refreshVolumePopover(VolumePopoverState* st) {
    if (!st) return;
    st->updatingUi = true;
    st->paClient.refreshDefaults();

    auto [defSink, sinks] = getSinks();
    const SinkInfo* active = nullptr;
    for (const auto& s : sinks) {
        if (s.name == defSink) { active = &s; break; }
    }
    if (!active && !sinks.empty()) active = &sinks[0];

    if (active) {
        st->outMuted = active->mute;
        st->outThrottle.sync(active->volume);
        gtk_adjustment_set_value(st->adj, active->volume);
        std::string ptxt = active->mute ? "Mudo" : (std::to_string(active->volume) + "%");
        gtk_label_set_label(GTK_LABEL(st->pctLbl), ptxt.c_str());
        gtk_button_set_label(GTK_BUTTON(st->muteBtn), speakerIcon(active->volume, active->mute).c_str());
        if (active->mute) {
            gtk_widget_add_css_class(st->muteBtn, "muted");
            gtk_widget_add_css_class(st->slider, "muted");
        } else {
            gtk_widget_remove_css_class(st->muteBtn, "muted");
            gtk_widget_remove_css_class(st->slider, "muted");
        }
    }

    auto [micVol, micMuted] = getMicStatus();
    st->micMuted = micMuted;
    st->micThrottle.sync(micVol);
    gtk_adjustment_set_value(st->micAdj, micVol);
    std::string mptxt = micMuted ? "Mudo" : (std::to_string(micVol) + "%");
    gtk_label_set_label(GTK_LABEL(st->micPctLbl), mptxt.c_str());
    gtk_button_set_label(GTK_BUTTON(st->micMuteBtn), micMuted ? "󰍭" : "󰍬");
    if (micMuted) {
        gtk_widget_add_css_class(st->micMuteBtn, "muted");
        gtk_widget_add_css_class(st->micSlider, "muted");
    } else {
        gtk_widget_remove_css_class(st->micMuteBtn, "muted");
        gtk_widget_remove_css_class(st->micSlider, "muted");
    }

    while (GtkWidget* ch = gtk_widget_get_first_child(st->devicesBox)) {
        gtk_box_remove(GTK_BOX(st->devicesBox), ch);
    }
    for (const auto& sink : sinks) {
        bool isActive = (sink.name == defSink);
        GtkWidget* btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "sl-vol-row");
        if (isActive) gtk_widget_add_css_class(btn, "active");

        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_valign(row, GTK_ALIGN_CENTER);

        GtkWidget* badge = gtk_label_new(iconForSink(sink.description, sink.name).c_str());
        gtk_widget_add_css_class(badge, "sl-vol-badge");
        if (isActive) gtk_widget_add_css_class(badge, "active");
        gtk_widget_set_halign(badge, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(badge, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(row), badge);

        GtkWidget* nm = gtk_label_new(prettifySinkName(sink.description).c_str());
        gtk_label_set_xalign(GTK_LABEL(nm), 0.0f);
        gtk_widget_add_css_class(nm, "sl-vol-name");
        if (isActive) gtk_widget_add_css_class(nm, "active");
        gtk_widget_set_hexpand(nm, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(nm), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(nm), 28);
        gtk_box_append(GTK_BOX(row), nm);

        if (isActive) {
            GtkWidget* chk = gtk_label_new("✓");
            gtk_widget_add_css_class(chk, "sl-vol-check");
            gtk_box_append(GTK_BOX(row), chk);
        }

        gtk_button_set_child(GTK_BUTTON(btn), row);
        auto* sinkNamePtr = new std::string(sink.name);
        auto onDevClick = +[](GtkButton*, gpointer d) {
            std::string sname = *static_cast<std::string*>(d);
            runCmdStatus("pactl set-default-sink " + shellQuote(sname) + " 2>/dev/null");
            std::string rawIn = runCmdOut("LC_ALL=C LANG=C pactl --format=json list sink-inputs 2>/dev/null");
            if (!rawIn.empty()) {
                try {
                    json arr = json::parse(rawIn);
                    if (arr.is_array()) {
                        for (const auto& inp : arr) {
                            if (!inp.is_object() || !inp.contains("index")) continue;
                            std::string idx = inp["index"].is_string()
                                ? inp["index"].get<std::string>()
                                : std::to_string(inp["index"].get<int>());
                            if (!idx.empty()) {
                                runCmdStatus("pactl move-sink-input " + shellQuote(idx) + " " + shellQuote(sname) + " 2>/dev/null");
                            }
                        }
                    }
                } catch (...) {}
            }
            if (g_vol) refreshVolumePopover(g_vol);
        };
        auto onDevFree = +[](gpointer d, GClosure*) { delete static_cast<std::string*>(d); };
        g_signal_connect_data(btn, "clicked", G_CALLBACK(onDevClick), sinkNamePtr, onDevFree, G_CONNECT_DEFAULT);
        gtk_box_append(GTK_BOX(st->devicesBox), btn);
    }

    bool mixerEnabled = loadSettingsJson().value("show_volume_mixer", true);
    gtk_widget_set_visible(st->mixerSection, mixerEnabled);
    if (mixerEnabled) {
        while (GtkWidget* ch = gtk_widget_get_first_child(st->mixerBox)) {
            gtk_box_remove(GTK_BOX(st->mixerBox), ch);
        }
        auto entries = getMixerEntries();
        if (entries.empty()) {
            GtkWidget* empty = gtk_label_new("Nenhum aplicativo aberto");
            gtk_label_set_xalign(GTK_LABEL(empty), 0.0f);
            gtk_widget_add_css_class(empty, "sl-vol-pct");
            gtk_box_append(GTK_BOX(st->mixerBox), empty);
        } else {
            for (const auto& entry : entries) {
                GtkWidget* item = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
                gtk_widget_add_css_class(item, "sl-vol-mixer-row");

                GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                gtk_widget_set_valign(top, GTK_ALIGN_CENTER);
                if (entry.playing) {
                    GtkWidget* dot = gtk_label_new("●");
                    gtk_widget_add_css_class(dot, "sl-vol-dot");
                    gtk_box_append(GTK_BOX(top), dot);
                }
                GtkWidget* nm = gtk_label_new(entry.name.c_str());
                gtk_label_set_xalign(GTK_LABEL(nm), 0.0f);
                gtk_widget_add_css_class(nm, "sl-vol-app-name");
                if (entry.playing) gtk_widget_add_css_class(nm, "playing");
                gtk_widget_set_hexpand(nm, TRUE);
                gtk_label_set_ellipsize(GTK_LABEL(nm), PANGO_ELLIPSIZE_END);
                gtk_label_set_max_width_chars(GTK_LABEL(nm), 22);
                gtk_box_append(GTK_BOX(top), nm);

                std::string pStr = entry.mute ? "Mudo" : (std::to_string(entry.volume) + "%");
                GtkWidget* pctLbl = gtk_label_new(pStr.c_str());
                gtk_widget_add_css_class(pctLbl, "sl-vol-pct");
                gtk_box_append(GTK_BOX(top), pctLbl);

                GtkWidget* mbtn = gtk_button_new_with_label(speakerIcon(entry.volume, entry.mute).c_str());
                gtk_widget_add_css_class(mbtn, "sl-vol-app-mute");
                if (entry.mute) gtk_widget_add_css_class(mbtn, "muted");
                gtk_box_append(GTK_BOX(top), mbtn);
                gtk_box_append(GTK_BOX(item), top);

                GtkAdjustment* aAdj = gtk_adjustment_new(entry.volume, 0, 100, 1, 5, 0);
                GtkWidget* sc = gtk_scale_new(GTK_ORIENTATION_HORIZONTAL, aAdj);
                gtk_scale_set_draw_value(GTK_SCALE(sc), FALSE);
                gtk_widget_set_hexpand(sc, TRUE);
                gtk_widget_add_css_class(sc, "sl-vol-slider");
                gtk_widget_add_css_class(sc, "sl-vol-mixer-slider");
                disableScaleScroll(sc);
                if (entry.mute) gtk_widget_add_css_class(sc, "muted");
                gtk_box_append(GTK_BOX(item), sc);

                auto* rowSt = new AppMixerRowState();
                rowSt->key    = entry.key;
                rowSt->name   = entry.name;
                rowSt->vol    = entry.volume;
                rowSt->mute   = entry.mute;
                rowSt->pctLbl = pctLbl;
                rowSt->mbtn   = mbtn;
                rowSt->scale  = sc;
                rowSt->throttle.intervalMs = 80;
                rowSt->throttle.sync(entry.volume);
                rowSt->throttle.applyFn = [rowSt](int v) {
                    applyAppAudioAsync(rowSt->key, rowSt->name, v, rowSt->mute);
                };
                rowSt->throttle.attachToScale(sc, 13.0);
                g_object_set_data_full(G_OBJECT(item), "sl-app-row", rowSt, +[](gpointer d) {
                    delete static_cast<AppMixerRowState*>(d);
                });

                g_signal_connect(sc, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
                    if (!g_vol || g_vol->updatingUi) return;
                    auto* rs = static_cast<AppMixerRowState*>(d);
                    int v = static_cast<int>(std::lround(gtk_range_get_value(r)));
                    if (rs->mute) rs->throttle.lastAppliedVal = -1;
                    rs->vol = v;
                    rs->mute = false;
                    std::string p = std::to_string(v) + "%";
                    gtk_label_set_label(GTK_LABEL(rs->pctLbl), p.c_str());
                    gtk_button_set_label(GTK_BUTTON(rs->mbtn), speakerIcon(v, false).c_str());
                    gtk_widget_remove_css_class(rs->mbtn, "muted");
                    gtk_widget_remove_css_class(rs->scale, "muted");
                    rs->throttle.onValueChanged(v);
                }), rowSt);

                g_signal_connect(mbtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                    auto* rs = static_cast<AppMixerRowState*>(d);
                    rs->mute = !rs->mute;
                    std::string p = rs->mute ? "Mudo" : (std::to_string(rs->vol) + "%");
                    gtk_label_set_label(GTK_LABEL(rs->pctLbl), p.c_str());
                    gtk_button_set_label(GTK_BUTTON(rs->mbtn), speakerIcon(rs->vol, rs->mute).c_str());
                    if (rs->mute) {
                        gtk_widget_add_css_class(rs->mbtn, "muted");
                        gtk_widget_add_css_class(rs->scale, "muted");
                    } else {
                        gtk_widget_remove_css_class(rs->mbtn, "muted");
                        gtk_widget_remove_css_class(rs->scale, "muted");
                    }
                    rs->throttle.sync(rs->vol);
                    applyAppAudioAsync(rs->key, rs->name, rs->vol, rs->mute);
                }), rowSt);

                gtk_box_append(GTK_BOX(st->mixerBox), item);
            }
        }
    }

    st->updatingUi = false;
}

static void closeVolumePopover(VolumePopoverState* st) {
    if (!st || !st->isOpen) return;
    st->outThrottle.dragging = false;
    st->outThrottle.flush();
    st->micThrottle.dragging = false;
    st->micThrottle.flush();
    if (st->mixerBox) {
        for (GtkWidget* ch = gtk_widget_get_first_child(st->mixerBox); ch; ch = gtk_widget_get_next_sibling(ch)) {
            if (auto* rs = static_cast<AppMixerRowState*>(g_object_get_data(G_OBJECT(ch), "sl-app-row"))) {
                rs->throttle.dragging = false;
                rs->throttle.flush();
            }
        }
    }
    st->isOpen = false;
    if (st->win) gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
}

static void toggleVolumePopover(VolumePopoverState* st) {
    if (!st || !st->win) return;
    if (st->isOpen) {
        closeVolumePopover(st);
        return;
    }
    closeOtherPopovers("volume");
    applyVolumeCss(st);

    if (GdkMonitor* mon = activeMonitorForPopover()) {
        gtk_layer_set_monitor(st->win, mon);
        g_object_unref(mon);
    }

    refreshVolumePopover(st);
    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "volume\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);
}

static gboolean onVolSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<VolumePopoverState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg = trimStr(std::string(buf));

    if (msg == "close")       closeVolumePopover(st);
    else if (msg == "reload") applyVolumeCss(st);
    else if (msg == "toggle") toggleVolumePopover(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" void sl_volume_init(GtkApplication* app) {
    if (g_vol) return;
    g_vol = new VolumePopoverState();
    auto* st = g_vol;
    st->app = app;
    applyVolumeCss(st);

    GtkWidget* w = initPopoverOverlayWindow(app, "sl-vol-win", "sl-vol-card", 6, 16, &st->card);
    st->win = GTK_WINDOW(w);
    gtk_box_set_spacing(GTK_BOX(st->card), 4);
    gtk_widget_set_size_request(st->card, 316, -1);

    // Header Som
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* title = gtk_label_new("Som");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "sl-vol-title");
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(hdr), title);

    st->pctLbl = gtk_label_new("0%");
    gtk_widget_add_css_class(st->pctLbl, "sl-vol-pct");
    gtk_box_append(GTK_BOX(hdr), st->pctLbl);

    st->muteBtn = gtk_button_new_with_label("󰕾");
    gtk_widget_add_css_class(st->muteBtn, "sl-vol-mute");
    g_signal_connect(st->muteBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        runCmdStatus("pactl set-sink-mute @DEFAULT_SINK@ toggle 2>/dev/null");
        refreshVolumePopover(static_cast<VolumePopoverState*>(d));
    }), st);
    gtk_box_append(GTK_BOX(hdr), st->muteBtn);
    gtk_box_append(GTK_BOX(st->card), hdr);

    st->adj = gtk_adjustment_new(50, 0, 100, 1, 5, 0);
    st->slider = gtk_scale_new(GTK_ORIENTATION_HORIZONTAL, st->adj);
    gtk_scale_set_draw_value(GTK_SCALE(st->slider), FALSE);
    gtk_widget_set_hexpand(st->slider, TRUE);
    gtk_widget_add_css_class(st->slider, "sl-vol-slider");
    disableScaleScroll(st->slider);
    st->outThrottle.intervalMs = 16;
    st->outThrottle.applyFn = [st](int val) {
        bool needUnmute = st->outMuted;
        st->outMuted = false;
        if (!st->paClient.setSinkVolume(val, needUnmute)) {
            if (needUnmute) spawnArgv({"pactl", "set-sink-mute", "@DEFAULT_SINK@", "0"});
            spawnArgv({"pactl", "set-sink-volume", "@DEFAULT_SINK@", std::to_string(val) + "%"});
        }
    };
    st->outThrottle.attachToScale(st->slider);
    g_signal_connect(st->slider, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
        auto* s = static_cast<VolumePopoverState*>(d);
        if (!s || s->updatingUi) return;
        int val = static_cast<int>(std::lround(gtk_range_get_value(r)));
        if (s->outMuted) s->outThrottle.lastAppliedVal = -1;
        std::string p = std::to_string(val) + "%";
        gtk_label_set_label(GTK_LABEL(s->pctLbl), p.c_str());
        gtk_button_set_label(GTK_BUTTON(s->muteBtn), speakerIcon(val, false).c_str());
        gtk_widget_remove_css_class(s->muteBtn, "muted");
        gtk_widget_remove_css_class(s->slider, "muted");
        s->outThrottle.onValueChanged(val);
    }), st);
    gtk_box_append(GTK_BOX(st->card), st->slider);

    // Header Microfone
    GtkWidget* micHdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_valign(micHdr, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(micHdr, 6);
    GtkWidget* micTitle = gtk_label_new("Microfone");
    gtk_label_set_xalign(GTK_LABEL(micTitle), 0.0f);
    gtk_widget_add_css_class(micTitle, "sl-vol-title");
    gtk_widget_set_hexpand(micTitle, TRUE);
    gtk_box_append(GTK_BOX(micHdr), micTitle);

    st->micPctLbl = gtk_label_new("100%");
    gtk_widget_add_css_class(st->micPctLbl, "sl-vol-pct");
    gtk_box_append(GTK_BOX(micHdr), st->micPctLbl);

    st->micMuteBtn = gtk_button_new_with_label("󰍬");
    gtk_widget_add_css_class(st->micMuteBtn, "sl-vol-mute");
    g_signal_connect(st->micMuteBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        runCmdStatus("pactl set-source-mute @DEFAULT_SOURCE@ toggle 2>/dev/null");
        refreshVolumePopover(static_cast<VolumePopoverState*>(d));
    }), st);
    gtk_box_append(GTK_BOX(micHdr), st->micMuteBtn);
    gtk_box_append(GTK_BOX(st->card), micHdr);

    st->micAdj = gtk_adjustment_new(100, 0, 100, 1, 5, 0);
    st->micSlider = gtk_scale_new(GTK_ORIENTATION_HORIZONTAL, st->micAdj);
    gtk_scale_set_draw_value(GTK_SCALE(st->micSlider), FALSE);
    gtk_widget_set_hexpand(st->micSlider, TRUE);
    gtk_widget_add_css_class(st->micSlider, "sl-vol-slider");
    disableScaleScroll(st->micSlider);
    st->micThrottle.intervalMs = 16;
    st->micThrottle.applyFn = [st](int val) {
        bool needUnmute = st->micMuted;
        st->micMuted = false;
        if (!st->paClient.setSourceVolume(val, needUnmute)) {
            if (needUnmute) spawnArgv({"pactl", "set-source-mute", "@DEFAULT_SOURCE@", "0"});
            spawnArgv({"pactl", "set-source-volume", "@DEFAULT_SOURCE@", std::to_string(val) + "%"});
        }
    };
    st->micThrottle.attachToScale(st->micSlider);
    g_signal_connect(st->micSlider, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
        auto* s = static_cast<VolumePopoverState*>(d);
        if (!s || s->updatingUi) return;
        int val = static_cast<int>(std::lround(gtk_range_get_value(r)));
        if (s->micMuted) s->micThrottle.lastAppliedVal = -1;
        std::string p = std::to_string(val) + "%";
        gtk_label_set_label(GTK_LABEL(s->micPctLbl), p.c_str());
        gtk_button_set_label(GTK_BUTTON(s->micMuteBtn), "󰍬");
        gtk_widget_remove_css_class(s->micMuteBtn, "muted");
        gtk_widget_remove_css_class(s->micSlider, "muted");
        s->micThrottle.onValueChanged(val);
    }), st);
    gtk_box_append(GTK_BOX(st->card), st->micSlider);

    GtkWidget* sep1 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep1, "sl-vol-sep");
    gtk_box_append(GTK_BOX(st->card), sep1);

    GtkWidget* outLbl = gtk_label_new("SAÍDA");
    gtk_label_set_xalign(GTK_LABEL(outLbl), 0.0f);
    gtk_widget_add_css_class(outLbl, "sl-vol-sub");
    gtk_box_append(GTK_BOX(st->card), outLbl);

    st->devicesBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_append(GTK_BOX(st->card), st->devicesBox);

    // Seção de mixer por aplicativo (mostrada/ocultada dinamicamente conforme settings.json)
    st->mixerSection = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget* sepMix = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sepMix, "sl-vol-sep");
    gtk_box_append(GTK_BOX(st->mixerSection), sepMix);

    GtkWidget* mixLbl = gtk_label_new("APLICATIVOS");
    gtk_label_set_xalign(GTK_LABEL(mixLbl), 0.0f);
    gtk_widget_add_css_class(mixLbl, "sl-vol-sub");
    gtk_box_append(GTK_BOX(st->mixerSection), mixLbl);

    GtkWidget* mixScroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(mixScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(mixScroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(mixScroll), 210);
    st->mixerBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(mixScroll), st->mixerBox);
    gtk_box_append(GTK_BOX(st->mixerSection), mixScroll);
    gtk_box_append(GTK_BOX(st->card), st->mixerSection);

    GtkWidget* sep2 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep2, "sl-vol-sep");
    gtk_box_append(GTK_BOX(st->card), sep2);

    GtkWidget* settingsBtn = gtk_button_new();
    gtk_widget_add_css_class(settingsBtn, "sl-vol-row");
    GtkWidget* sRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_valign(sRow, GTK_ALIGN_CENTER);
    GtkWidget* sIco = gtk_label_new("󰒓");
    gtk_widget_add_css_class(sIco, "sl-vol-badge");
    gtk_widget_set_halign(sIco, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(sIco, GTK_ALIGN_CENTER);
    GtkWidget* sLbl = gtk_label_new("Ajustes de Som...");
    gtk_label_set_xalign(GTK_LABEL(sLbl), 0.0f);
    gtk_widget_add_css_class(sLbl, "sl-vol-name");
    gtk_widget_set_hexpand(sLbl, TRUE);
    gtk_box_append(GTK_BOX(sRow), sIco);
    gtk_box_append(GTK_BOX(sRow), sLbl);
    gtk_button_set_child(GTK_BUTTON(settingsBtn), sRow);
    g_signal_connect(settingsBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        closeVolumePopover(static_cast<VolumePopoverState*>(d));
        spawnArgv({homeDir() + "/.local/bin/snowleopard-settings", "--tab", "sound"});
    }), st);
    gtk_box_append(GTK_BOX(st->card), settingsBtn);

    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 0);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = static_cast<VolumePopoverState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->win), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeVolumePopover(s);
    }), st);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(gClick));

    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        if (keyval == GDK_KEY_Escape) {
            closeVolumePopover(static_cast<VolumePopoverState*>(d));
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(w, kCtrl);

    st->sockFd = bindPopoverSocket(volSockPath(), onVolSocket, st);
}

extern "C" void sl_volume_reload() {
    applyVolumeCss(g_vol);
}

extern "C" void sl_volume_shutdown() {
    if (!g_vol) return;
    if (g_vol->cssProv) g_object_unref(g_vol->cssProv);
    if (g_vol->sockFd >= 0) close(g_vol->sockFd);
    unlink(volSockPath().c_str());
    delete g_vol;
    g_vol = nullptr;
}
