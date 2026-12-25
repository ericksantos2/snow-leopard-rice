// Snow Leopard Modernized — Native C++17 Floating macOS Spaces Strip (synced with Wayfire scale)
// Direct C++ port of snowleopard-scale-spaces inside the unified snowleopard-shell daemon.

#include "shell.hpp"

#include <atomic>
#include <gtk4-layer-shell.h>
#include <set>
#include <thread>
#include <unordered_map>

namespace {

using namespace sl;

static const std::set<std::string> IGNORED_APPS = {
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
    "com.snowleopard.scalespaces",
    "snowleopard-notification-center",
    "snowleopard-banner",
    "wofi",
};

struct ScaleWin {
    GtkWindow* win     = nullptr;
    GtkWidget* pill    = nullptr;
    int        outId   = 1;
    bool       isShown = false;
    guint      fadeId  = 0;
    gint64     fadeStartUs = 0;
};

struct ScaleSpacesState {
    GtkApplication* app     = nullptr;
    GtkCssProvider* cssProv = nullptr;
    std::unordered_map<int, ScaleWin*> wins;
    std::unordered_map<std::string, std::string> iconMap;
    std::set<int> activeOutputs;
    std::atomic<bool> stopping{false};
    std::thread watchThread;
};

static ScaleSpacesState* g_ss = nullptr;

static std::string toLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::unordered_map<std::string, std::string> buildDesktopIconMap() {
    std::unordered_map<std::string, std::string> m;
    std::vector<fs::path> dirs = {
        fs::path(homeDir()) / ".local/share/applications",
        "/usr/local/share/applications",
        "/usr/share/applications",
    };
    std::error_code ec;
    for (const auto& d : dirs) {
        if (!fs::is_directory(d, ec)) continue;
        for (const auto& ent : fs::directory_iterator(d, ec)) {
            if (ent.path().extension() != ".desktop") continue;
            std::ifstream in(ent.path());
            if (!in) continue;
            std::string line, icon, wmc;
            while (std::getline(in, line)) {
                if (icon.empty() && line.rfind("Icon=", 0) == 0) icon = line.substr(5);
                else if (wmc.empty() && line.rfind("StartupWMClass=", 0) == 0) wmc = line.substr(15);
            }
            if (!icon.empty()) {
                m[toLowerStr(ent.path().stem().string())] = icon;
                if (!wmc.empty()) m[toLowerStr(wmc)] = icon;
            }
        }
    }
    return m;
}

static std::string buildSpacesCss(const std::string& accentHex) {
    AccentPal pal = buildAccentPal(accentHex);
    std::ostringstream os;
    os << R"CSS(
window.spaces-win {
    background: transparent;
    color: #ffffff;
    font-family: "Inter", "Adwaita Sans", sans-serif;
}
.spaces-pill {
    background: rgba(24, 24, 26, 0.64);
    border: 1px solid rgba(255, 255, 255, 0.16);
    border-radius: 16px;
    padding: 9px 14px;
    box-shadow: 0 12px 32px rgba(0, 0, 0, 0.45), inset 0 1px 0 rgba(255, 255, 255, 0.10);
}
button.ws-card {
    background: rgba(255, 255, 255, 0.08);
    border: 2px solid rgba(255, 255, 255, 0.14);
    border-radius: 11px;
    padding: 7px 14px;
    min-width: 146px;
    min-height: 58px;
    color: #ffffff;
    transition: all 120ms ease;
}
button.ws-card:hover {
    background: rgba(255, 255, 255, 0.16);
    border-color: rgba(255, 255, 255, 0.30);
}
)CSS";
    os << "button.ws-card.active { background: rgba(" << pal.r << ", " << pal.g << ", " << pal.b
       << ", 0.28); border-color: rgba(" << pal.r << ", " << pal.g << ", " << pal.b << ", 0.92); }\n";
    os << R"CSS(
.ws-title {
    font-size: 12.5px;
    font-weight: 600;
    color: #f3f3f3;
}
.ws-empty {
    font-size: 11px;
    color: rgba(255, 255, 255, 0.50);
}
)CSS";
    return os.str();
}

static GtkWidget* makeAppIcon(ScaleSpacesState* st, const std::string& appId) {
    GtkIconTheme* theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    std::string low = toLowerStr(appId);
    std::vector<std::string> cands;
    if (auto it = st->iconMap.find(low); it != st->iconMap.end()) cands.push_back(it->second);
    cands.push_back(appId);
    cands.push_back(low);
    cands.push_back("application-x-executable");

    std::error_code ec;
    for (const auto& c : cands) {
        if (c.empty()) continue;
        if (fs::is_regular_file(c, ec)) {
            GtkWidget* img = gtk_image_new_from_file(c.c_str());
            gtk_image_set_pixel_size(GTK_IMAGE(img), 18);
            return img;
        }
        if (theme && gtk_icon_theme_has_icon(theme, c.c_str())) {
            GtkWidget* img = gtk_image_new_from_icon_name(c.c_str());
            gtk_image_set_pixel_size(GTK_IMAGE(img), 18);
            return img;
        }
    }
    GtkWidget* img = gtk_image_new_from_icon_name("application-x-executable");
    gtk_image_set_pixel_size(GTK_IMAGE(img), 18);
    return img;
}

static ScaleWin* createScaleWin(ScaleSpacesState* st, const std::string& outName) {
    auto* sw = new ScaleWin();
    GtkWidget* win = gtk_application_window_new(st->app);
    sw->win = GTK_WINDOW(win);
    gtk_window_set_title(sw->win, "Spaces");
    gtk_widget_add_css_class(win, "spaces-win");
    gtk_window_set_decorated(sw->win, FALSE);
    gtk_window_set_resizable(sw->win, FALSE);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(sw->win);
        gtk_layer_set_namespace(sw->win, "snowleopard-scale-spaces");
        gtk_layer_set_layer(sw->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
        if (!outName.empty()) {
            if (GdkDisplay* dpy = gdk_display_get_default()) {
                if (GListModel* mons = gdk_display_get_monitors(dpy)) {
                    guint n = g_list_model_get_n_items(mons);
                    for (guint i = 0; i < n; ++i) {
                        GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
                        if (!m) continue;
                        const char* conn = gdk_monitor_get_connector(m);
                        if (conn && outName == conn) {
                            gtk_layer_set_monitor(sw->win, m);
                            g_object_unref(m);
                            break;
                        }
                        g_object_unref(m);
                    }
                }
            }
        }
        gtk_layer_set_anchor(sw->win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_margin(sw->win, GTK_LAYER_SHELL_EDGE_TOP, 40);
        gtk_layer_set_exclusive_zone(sw->win, -1);
        gtk_layer_set_keyboard_mode(sw->win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }

    sw->pill = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(sw->pill, "spaces-pill");
    gtk_window_set_child(sw->win, sw->pill);
    return sw;
}

static void showForOutput(ScaleSpacesState* st, ScaleWin* sw, const json& outData, bool animate) {
    sw->isShown = true;
    int outId = outData.value("id", 1);
    sw->outId = outId;

    double outW = 1920.0;
    if (outData.contains("geometry") && outData["geometry"].is_object()) {
        outW = std::max(1.0, outData["geometry"].value("width", 1920.0));
    }
    int curWs = 0, gridW = 4;
    if (outData.contains("workspace") && outData["workspace"].is_object()) {
        curWs = outData["workspace"].value("x", 0);
        gridW = std::clamp(outData["workspace"].value("grid_width", 4), 1, 8);
    }

    std::vector<std::vector<std::string>> wsApps(gridW);
    json views = wfIpcCall("window-rules/list-views");
    if (views.is_array()) {
        for (const auto& v : views) {
            if (!v.is_object()) continue;
            if (!v.value("mapped", false) || v.value("type", "") != "toplevel") continue;
            if (v.value("output-id", -1) != outId) continue;
            if (v.value("layer", "workspace") != "workspace") continue;
            if (v.value("parent", -1) > 0) continue;

            std::string appId = v.value("app-id", "");
            std::string title = v.value("title", "");
            std::string aidLow = toLowerStr(appId);
            if (IGNORED_APPS.count(aidLow)) continue;
            if (aidLow == "handy") {
                std::string tLow = toLowerStr(title);
                if (tLow == "recording" || tLow == "transcribing" || tLow == "overlay") continue;
            }
            double cx = 0.0;
            if (v.contains("geometry") && v["geometry"].is_object()) {
                cx = v["geometry"].value("x", 0.0) + v["geometry"].value("width", 0.0) * 0.5;
            }
            int relWs = static_cast<int>(std::floor(cx / outW));
            int wIdx = std::clamp(curWs + relWs, 0, gridW - 1);
            if (wsApps[wIdx].size() < 5) wsApps[wIdx].push_back(appId);
        }
    }

    while (GtkWidget* ch = gtk_widget_get_first_child(sw->pill)) {
        gtk_box_remove(GTK_BOX(sw->pill), ch);
    }

    int maxOcc = 0;
    for (int idx = 0; idx < gridW; ++idx) {
        if (!wsApps[idx].empty()) maxOcc = idx;
    }
    int visibleCount = std::clamp(std::max(maxOcc + 2, curWs + 1), 2, gridW);

    for (int idx = 0; idx < visibleCount; ++idx) {
        GtkWidget* btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "ws-card");
        if (idx == curWs) gtk_widget_add_css_class(btn, "active");

        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
        gtk_widget_set_valign(col, GTK_ALIGN_CENTER);

        std::string titleTxt = "Workspace " + std::to_string(idx + 1);
        GtkWidget* tl = gtk_label_new(titleTxt.c_str());
        gtk_widget_add_css_class(tl, "ws-title");
        gtk_box_append(GTK_BOX(col), tl);

        GtkWidget* irow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
        gtk_widget_set_halign(irow, GTK_ALIGN_CENTER);
        if (!wsApps[idx].empty()) {
            for (const auto& aid : wsApps[idx]) gtk_box_append(GTK_BOX(irow), makeAppIcon(st, aid));
        } else {
            GtkWidget* em = gtk_label_new("—");
            gtk_widget_add_css_class(em, "ws-empty");
            gtk_box_append(GTK_BOX(irow), em);
        }
        gtk_box_append(GTK_BOX(col), irow);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        struct WsClick { ScaleSpacesState* st; int outId; int wsIdx; };
        auto* wc = new WsClick{st, outId, idx};
        auto onWsClick = +[](GtkButton*, gpointer d) {
            auto* c = static_cast<WsClick*>(d);
            if (c->st->activeOutputs.count(c->outId)) {
                wfIpcCall("scale/toggle", {{"output_id", c->outId}});
                struct SwitchLater { int outId; int wsIdx; };
                auto* sl = new SwitchLater{c->outId, c->wsIdx};
                g_timeout_add(30, +[](gpointer p) -> gboolean {
                    auto* q = static_cast<SwitchLater*>(p);
                    wfIpcCall("vswitch/set-workspace", {{"x", q->wsIdx}, {"y", 0}, {"output-id", q->outId}});
                    delete q;
                    return G_SOURCE_REMOVE;
                }, sl);
            } else {
                wfIpcCall("vswitch/set-workspace", {{"x", c->wsIdx}, {"y", 0}, {"output-id", c->outId}});
            }
        };
        g_signal_connect_data(
            btn, "clicked",
            G_CALLBACK(onWsClick),
            wc,
            +[](gpointer d, GClosure*) { delete static_cast<WsClick*>(d); },
            static_cast<GConnectFlags>(0));

        gtk_box_append(GTK_BOX(sw->pill), btn);
    }

    if (sw->fadeId) {
        g_source_remove(sw->fadeId);
        sw->fadeId = 0;
    }

    if (!animate && gtk_widget_get_visible(GTK_WIDGET(sw->win))) {
        gtk_widget_set_opacity(sw->pill, 1.0);
        return;
    }

    gtk_widget_set_opacity(sw->pill, 0.0);
    gtk_widget_set_visible(GTK_WIDGET(sw->win), TRUE);
    sw->fadeStartUs = g_get_monotonic_time();
    sw->fadeId = g_timeout_add(8, +[](gpointer d) -> gboolean {
        auto* w = static_cast<ScaleWin*>(d);
        if (!w->isShown) {
            w->fadeId = 0;
            return G_SOURCE_REMOVE;
        }
        double u = std::min(1.0, double(g_get_monotonic_time() - w->fadeStartUs) / 140000.0);
        gtk_widget_set_opacity(w->pill, 1.0 - std::pow(1.0 - u, 3.0));
        if (u >= 1.0) {
            w->fadeId = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, sw);
}

static void destroyScaleWin(ScaleWin* sw) {
    if (!sw) return;
    sw->isShown = false;
    if (sw->fadeId) {
        g_source_remove(sw->fadeId);
        sw->fadeId = 0;
    }
    if (sw->win) gtk_window_destroy(sw->win);
    delete sw;
}

static void onScaleOn(ScaleSpacesState* st, int outId) {
    st->activeOutputs.insert(outId);
    json cfg = loadSettingsJson();
    std::string css = buildSpacesCss(cfg.value("accent_color", "#2080eb"));
    if (st->cssProv) gtk_css_provider_load_from_string(st->cssProv, css.c_str());

    json outs = wfIpcCall("window-rules/list-outputs");
    if (!outs.is_array()) return;
    for (const auto& o : outs) {
        if (!o.is_object()) continue;
        int oid = o.value("id", 1);
        std::string oname = o.value("name", "");
        bool isNew = (st->wins.find(oid) == st->wins.end());
        if (isNew) st->wins[oid] = createScaleWin(st, oname);
        showForOutput(st, st->wins[oid], o, isNew);
    }
}

static void onScaleOff(ScaleSpacesState* st, int outId) {
    st->activeOutputs.erase(outId);
    if (st->activeOutputs.empty()) {
        for (auto& [_, w] : st->wins) destroyScaleWin(w);
        st->wins.clear();
    }
}

static void onViewsChanged(ScaleSpacesState* st) {
    if (st->activeOutputs.empty()) return;
    json outs = wfIpcCall("window-rules/list-outputs");
    if (!outs.is_array()) return;
    for (const auto& o : outs) {
        if (!o.is_object()) continue;
        int oid = o.value("id", -1);
        auto it = st->wins.find(oid);
        if (it != st->wins.end() && it->second->isShown) {
            showForOutput(st, it->second, o, false);
        }
    }
}

static void watchLoop(ScaleSpacesState* st) {
    while (!st->stopping.load()) {
        std::string sp = findWayfireSocket();
        if (sp.empty()) {
            usleep(500000);
            continue;
        }
        json outs = wfIpcCall("window-rules/list-outputs");
        if (!outs.is_array()) {
            usleep(400000);
            continue;
        }
        int fd = wfConnectSocket(sp, 2);
        if (fd < 0) {
            usleep(500000);
            continue;
        }
        json req = {
            {"method", "window-rules/events/watch"},
            {"data", {{"events", {
                "plugin-activation-state-changed",
                "view-geometry-changed",
                "view-set-output",
                "wset-workspace-changed"
            }}}}
        };
        json ack;
        if (!wfSendJson(fd, req) || !wfRecvJson(fd, ack) || ack.value("result", "") != "ok") {
            close(fd);
            usleep(500000);
            continue;
        }
        // Clear read timeout for long-lived watch
        timeval tv{0, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        json msg;
        while (!st->stopping.load() && wfRecvJson(fd, msg)) {
            if (!msg.is_object()) continue;
            std::string ev = msg.value("event", "");
            if (ev == "plugin-activation-state-changed" && msg.value("plugin", "") == "scale") {
                bool active = msg.value("state", false);
                int outId = msg.value("output", 1);
                struct Ev { ScaleSpacesState* st; int outId; bool active; };
                auto* e = new Ev{st, outId, active};
                g_idle_add(+[](gpointer d) -> gboolean {
                    auto* evp = static_cast<Ev*>(d);
                    if (evp->active) onScaleOn(evp->st, evp->outId);
                    else onScaleOff(evp->st, evp->outId);
                    delete evp;
                    return G_SOURCE_REMOVE;
                }, e);
            } else if (ev == "view-geometry-changed" || ev == "view-set-output" || ev == "wset-workspace-changed") {
                g_idle_add(+[](gpointer d) -> gboolean {
                    onViewsChanged(static_cast<ScaleSpacesState*>(d));
                    return G_SOURCE_REMOVE;
                }, st);
            }
        }
        close(fd);
        if (!st->stopping.load()) usleep(500000);
    }
}

} // namespace

extern "C" void sl_scale_spaces_init(GtkApplication* app) {
    g_ss = new ScaleSpacesState();
    g_ss->app = app;
    g_ss->cssProv = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(g_ss->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_ss->iconMap = buildDesktopIconMap();
    g_ss->watchThread = std::thread(watchLoop, g_ss);
}

extern "C" void sl_scale_spaces_reload() {
    if (!g_ss) return;
    g_ss->iconMap = buildDesktopIconMap();
}

extern "C" void sl_scale_spaces_shutdown() {
    if (!g_ss) return;
    g_ss->stopping.store(true);
    if (g_ss->watchThread.joinable()) g_ss->watchThread.detach();
    for (auto& [_, w] : g_ss->wins) destroyScaleWin(w);
    g_ss->wins.clear();
    delete g_ss;
    g_ss = nullptr;
}
