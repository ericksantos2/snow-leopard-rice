// Snow Leopard Modernized — Native C++17 Instant Top Bar Menus (Arch Menu + App Global Menus)
// Replaces arch-menu.py & app-menu.py with a single pre-allocated GTK4 LayerShell window inside
// snowleopard-shell (< 0.3ms toggle via snowleopard-barmenu.sock, zero Python startup lag!).

#include "shell.hpp"

#include <gtk4-layer-shell.h>
#include <pango/pango.h>
#include <sys/utsname.h>
#include <thread>
#include <unordered_map>

namespace {

using namespace sl;

struct BarMenuState {
    GtkApplication* app       = nullptr;
    GtkWindow*      win       = nullptr;
    GtkWidget*      card      = nullptr;
    GtkStack*       stack     = nullptr;
    GtkWidget*      menuBox   = nullptr;
    GtkWidget*      aboutBox  = nullptr;
    GtkWidget*      confirmBox = nullptr;
    GtkLabel*       confirmTitle = nullptr;
    GtkLabel*       confirmDesc  = nullptr;
    GtkButton*      confirmOkBtn = nullptr;
    GtkCssProvider* cssProv   = nullptr;

    bool            dark      = false;
    bool            blurOff   = false;
    AccentPal       pal       = buildAccentPal("#2080eb");
    std::string     langCode  = "pt_BR";
    std::map<std::string, std::string> loc;

    std::string     activeKind; // "" | "arch" | "app" | "file" | "edit" | "view" | "window"
    bool            isOpen    = false;
    bool            closing   = false;
    int             sockFd    = -1;
    std::function<void()> pendingConfirm;

    // Cache of the last real focused toplevel so switching between menus
    // (e.g. Janela -> Arquivo) while barmenu holds EXCLUSIVE focus never loses the app.
    int64_t         lastViewId = -1;
    std::string     lastAppId;
    bool            lastIsFs   = false;
    bool            lastIsOnTop = false;
    gint64          lastCloseUs = 0;
};

static BarMenuState* g_bm = nullptr;

static std::string sockPath() {
    return runtimeDir() + "/snowleopard-barmenu.sock";
}

static void applyBarMenuCss(BarMenuState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->dark = cfg.value("dark_mode", false);
    st->blurOff = (cfg.value("blur_mode", "static") == "off");
    st->pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));
    st->langCode = getLocaleCode(cfg);
    st->loc = loadLocaleMap(st->langCode);

    const std::string cardBg = st->dark
        ? (st->blurOff
            ? "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)"
            : "linear-gradient(to bottom, rgba(44, 44, 44, 0.74) 0%, rgba(30, 30, 30, 0.70) 100%)")
        : (st->blurOff
            ? "linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%)"
            : "linear-gradient(to bottom, rgba(246, 248, 252, 0.68) 0%, rgba(238, 242, 248, 0.62) 100%)");
    const char* cardBorder = st->dark ? "rgba(255, 255, 255, 0.14)" : "rgba(255, 255, 255, 0.70)";
    const char* cardShadow = st->dark
        ? "0 16px 40px rgba(0, 0, 0, 0.54), inset 0 1px 0 rgba(255, 255, 255, 0.10)"
        : "0 10px 28px rgba(0, 0, 0, 0.20), inset 0 1px 0 rgba(255, 255, 255, 0.75)";
    const char* fg         = st->dark ? "#f0f0f0" : "#141820";
    const char* muted      = st->dark ? "#9e9e9e" : "rgba(20, 24, 32, 0.58)";
    const char* icoCol     = st->dark ? "#b8b8b8" : "rgba(20, 24, 32, 0.78)";
    const char* sepCol     = st->dark ? "rgba(255, 255, 255, 0.11)" : "rgba(25, 38, 56, 0.13)";
    const char* silverBg   = st->dark
        ? "linear-gradient(to bottom, #3a3a3a 0%, #2b2b2b 100%)"
        : "linear-gradient(to bottom, #ffffff 0%, #e4e7ee 100%)";
    const char* silverBorder = st->dark ? "rgba(255, 255, 255, 0.18)" : "rgba(20, 30, 46, 0.22)";

    std::ostringstream css;
    css << R"CSS(
window.sl-bm-win {
    background: transparent;
    color: )CSS" << fg << R"CSS(;
    font-family: "Inter", "SF Pro Text", sans-serif;
    font-size: 13px;
}
.sl-bm-card {
    border-radius: 12px;
    background: )CSS" << cardBg << R"CSS(;
    border: 1px solid )CSS" << cardBorder << R"CSS(;
    box-shadow: )CSS" << cardShadow << R"CSS(;
}
.sl-bm-root {
    padding: 6px 5px;
    min-width: 238px;
}
.sl-bm-panel {
    padding: 16px 18px 14px 18px;
    min-width: 274px;
}
button.sl-bm-item {
    background: transparent;
    background-image: none;
    box-shadow: none;
    outline: none;
    border: none;
    border-radius: 6px;
    padding: 5px 11px;
    margin: 1px 0;
    min-height: 24px;
    color: )CSS" << fg << R"CSS(;
    font-weight: 500;
    transition: none;
}
.sl-bm-card:not(.armed) button.sl-bm-item,
.sl-bm-card:not(.armed) button.sl-bm-item:hover,
.sl-bm-card:not(.armed) button.sl-bm-item:focus,
.sl-bm-card:not(.armed) button.sl-bm-item:focus-visible,
.sl-bm-card:not(.armed) button.sl-bm-item:active,
button.sl-bm-item:focus,
button.sl-bm-item:focus-visible {
    background: transparent;
    background-image: none;
    outline: none;
    box-shadow: none;
    color: )CSS" << fg << R"CSS(;
}
.sl-bm-card.armed button.sl-bm-item:hover {
    background: )CSS" << st->pal.base << R"CSS(;
    color: #ffffff;
}
.sl-bm-card.armed button.sl-bm-item:hover .sl-bm-hint,
.sl-bm-card.armed button.sl-bm-item:hover .sl-bm-ico {
    color: #ffffff;
}
button.sl-bm-item:disabled { opacity: 0.42; }
.sl-bm-ico {
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", monospace;
    font-size: 14px;
    min-width: 18px;
    color: )CSS" << icoCol << R"CSS(;
}
.sl-bm-hint { font-size: 11px; color: )CSS" << muted << R"CSS(; font-weight: 500; }
.sl-bm-hdr { font-size: 11px; font-weight: 700; color: )CSS" << muted << R"CSS(; padding: 3px 11px 4px 11px; }
separator.sl-bm-sep { background: )CSS" << sepCol << R"CSS(; min-height: 1px; margin: 5px 8px; }
.sl-bm-logo { font-family: "JetBrainsMono Nerd Font Propo", monospace; font-size: 40px; color: )CSS" << st->pal.base << R"CSS(; }
.sl-bm-about-title { font-size: 16px; font-weight: 700; color: )CSS" << fg << R"CSS(; }
.sl-bm-about-sub { font-size: 11.5px; color: )CSS" << muted << R"CSS(; margin-bottom: 8px; }
.sl-bm-spec-k { font-size: 11.5px; font-weight: 600; color: )CSS" << muted << R"CSS(; }
.sl-bm-spec-v { font-size: 11.5px; color: )CSS" << fg << R"CSS(; }
.sl-bm-confirm-t { font-size: 13.5px; font-weight: 700; color: )CSS" << fg << R"CSS(; }
.sl-bm-confirm-d { font-size: 12px; color: )CSS" << muted << R"CSS(; margin-bottom: 10px; }
button.sl-bm-silver {
    background: )CSS" << silverBg << R"CSS(;
    border: 1px solid )CSS" << silverBorder << R"CSS(;
    border-radius: 7px;
    padding: 5px 14px;
    color: )CSS" << fg << R"CSS(;
    font-weight: 600;
}
button.sl-bm-aqua {
    background: linear-gradient(to bottom, )CSS" << st->pal.light << ", " << st->pal.base << R"CSS();
    border: 1px solid )CSS" << st->pal.dark << R"CSS(;
    border-radius: 7px;
    padding: 5px 14px;
    color: #ffffff;
    font-weight: 600;
}
)CSS";

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        if (GdkDisplay* d = gdk_display_get_default()) {
            gtk_style_context_add_provider_for_display(
                d, GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
        }
    }
    gtk_css_provider_load_from_string(st->cssProv, css.str().c_str());
}

static void closeBarMenu(BarMenuState* st) {
    if (!st || !st->win || !st->isOpen) return;
    st->isOpen = false;
    st->lastCloseUs = g_get_monotonic_time();
    st->activeKind.clear();
    if (st->card) gtk_widget_remove_css_class(st->card, "armed");
    gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    std::string flag = runtimeDir() + "/snowleopard-overlay-open";
    std::ifstream in(flag);
    std::string owner;
    if (in >> owner && owner == "barmenu") {
        unlink(flag.c_str());
    }
}

static std::string toLowerS(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string trimBm(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string friendlyAppName(const std::string& aid, bool isPt) {
    static int cachedPt = -1;
    static std::unordered_map<std::string, std::string> nameMap;
    int wantPt = isPt ? 1 : 0;
    if (cachedPt != wantPt || nameMap.empty()) {
        nameMap.clear();
        cachedPt = wantPt;
        std::vector<fs::path> dirs = {
            fs::path(homeDir()) / ".local/share/applications",
            "/usr/local/share/applications",
            "/usr/share/applications",
            "/var/lib/flatpak/exports/share/applications",
            fs::path(homeDir()) / ".local/share/flatpak/exports/share/applications",
        };
        std::error_code ec;
        for (const auto& d : dirs) {
            if (!fs::is_directory(d, ec)) continue;
            for (const auto& ent : fs::directory_iterator(d, ec)) {
                if (ent.path().extension() != ".desktop") continue;
                std::ifstream in(ent.path());
                if (!in) continue;
                std::string line, name, namePt, wmc;
                bool inEntry = false;
                while (std::getline(in, line)) {
                    std::string t = trimBm(line);
                    if (t == "[Desktop Entry]") { inEntry = true; continue; }
                    if (!t.empty() && t[0] == '[') { if (inEntry) break; continue; }
                    if (!inEntry) continue;
                    if (name.empty() && t.rfind("Name=", 0) == 0) name = trimBm(t.substr(5));
                    else if (namePt.empty() && t.rfind("Name[pt_BR]=", 0) == 0) namePt = trimBm(t.substr(12));
                    else if (namePt.empty() && t.rfind("Name[pt]=", 0) == 0) namePt = trimBm(t.substr(9));
                    else if (wmc.empty() && t.rfind("StartupWMClass=", 0) == 0) wmc = trimBm(t.substr(15));
                }
                std::string finalName = (isPt && !namePt.empty()) ? namePt : (!name.empty() ? name : namePt);
                if (finalName.empty()) continue;
                nameMap.emplace(toLowerS(ent.path().stem().string()), finalName);
                if (!wmc.empty()) nameMap.emplace(toLowerS(wmc), finalName);
            }
        }
    }
    std::string raw = trimBm(aid);
    std::string l = toLowerS(raw);
    if (l == "thunar" || l == "nemo") return isPt ? "Arquivos" : "Files";
    if (l == "kitty") return "Terminal";
    if (l == "antigravity") return "Antigravity";
    if (l == "helium" || l == "helium-browser") return "Helium";
    if (l == "zen" || l == "zen-browser" || l == "app.zen_browser.zen") return "Zen Browser";
    if (l == "firefox" || l == "org.mozilla.firefox") return "Firefox";
    if (l == "google-chrome" || l == "chromium") return "Chrome";
    if (l == "brave" || l == "brave-browser" || l == "com.brave.browser") return "Brave";
    if (l == "code-oss" || l == "code" || l == "visual-studio-code") return "VS Code";
    if (l == "discord" || l == "com.discordapp.discord" || l == "discord-canary" || l == "discord-ptb" || l == "vesktop") return "Discord";
    if (l == "spotify" || l == "com.spotify.client") return "Spotify";
    if (l == "vlc") return "VLC";
    if (l == "com.snowleopard.settings" || l == "snowleopard-settings")
        return isPt ? "Ajustes do Sistema" : "System Settings";
    if (auto it = nameMap.find(l); it != nameMap.end()) return it->second;
    if (size_t dot = l.rfind('.'); dot != std::string::npos && dot + 1 < l.size()) {
        std::string tail = l.substr(dot + 1);
        if (auto it = nameMap.find(tail); it != nameMap.end()) return it->second;
        if (!tail.empty()) {
            tail[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(tail[0])));
            return tail;
        }
    }
    return raw.empty() ? "Desktop" : raw;
}

static void getFocusedView(int64_t& outId, std::string& outAppId, bool& outFullscreen, bool& outOnTop) {
    outId = -1;
    outAppId.clear();
    outFullscreen = false;
    outOnTop = false;
    json res = wfIpcCall("window-rules/get-focused-view");
    if (res.is_object() && res.contains("info") && res["info"].is_object()) {
        const auto& info = res["info"];
        if (info.value("role", "") == "toplevel" && info.value("mapped", false)) {
            outId = info.value("id", static_cast<int64_t>(-1));
            outAppId = info.value("app-id", "");
            outFullscreen = info.value("fullscreen", false);
            outOnTop = info.value("always-on-top", false);
        }
    }
}

static GdkMonitor* cursorMonitor(int& outW) {
    outW = 1920;
    GdkDisplay* disp = gdk_display_get_default();
    if (!disp) return nullptr;
    GListModel* mons = gdk_display_get_monitors(disp);
    if (!mons || g_list_model_get_n_items(mons) == 0) return nullptr;

    json cp = wfIpcCall("window-rules/get_cursor_position");
    json outs = wfIpcCall("window-rules/list-outputs");
    if (cp.is_object() && cp.contains("pos") && cp["pos"].is_object() && outs.is_array()) {
        double cx = cp["pos"].value("x", -1.0);
        double cy = cp["pos"].value("y", -1.0);
        for (const auto& o : outs) {
            if (!o.is_object() || !o.contains("geometry")) continue;
            const auto& g = o["geometry"];
            double ox = g.value("x", 0.0), oy = g.value("y", 0.0);
            double ow = g.value("width", 0.0), oh = g.value("height", 0.0);
            if (cx >= ox && cx < ox + ow && cy >= oy && cy < oy + oh) {
                outW = std::max(640, static_cast<int>(ow));
                std::string name = o.value("name", "");
                guint n = g_list_model_get_n_items(mons);
                for (guint i = 0; i < n; ++i) {
                    GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
                    if (!m) continue;
                    const char* conn = gdk_monitor_get_connector(m);
                    if (conn && name == conn) return m;
                    g_object_unref(m);
                }
            }
        }
    }
    return GDK_MONITOR(g_list_model_get_item(mons, 0));
}

static void sendShortcut(int64_t vid, std::vector<std::string> mods, std::string key) {
    std::string wtype = homeDir() + "/.local/bin/wtype";
    std::error_code ec;
    if (!fs::exists(wtype, ec)) wtype = "wtype";
    std::thread([vid, mods = std::move(mods), key = std::move(key), wtype]() {
        if (vid >= 0) wfIpcCall("window-rules/focus-view", {{"id", vid}});
        usleep(70000);
        std::vector<std::string> argv = {wtype};
        for (const auto& m : mods) { argv.push_back("-M"); argv.push_back(m); }
        argv.push_back("-k"); argv.push_back(key);
        for (auto it = mods.rbegin(); it != mods.rend(); ++it) { argv.push_back("-m"); argv.push_back(*it); }
        spawnArgv(argv);
    }).detach();
}

static void addSep(GtkWidget* box) {
    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep, "sl-bm-sep");
    gtk_box_append(GTK_BOX(box), sep);
}

static void addHeader(GtkWidget* box, const std::string& txt) {
    GtkWidget* l = gtk_label_new(txt.c_str());
    gtk_widget_add_css_class(l, "sl-bm-hdr");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), l);
}

static void addItem(BarMenuState* st, GtkWidget* box, const std::string& icon, const std::string& label,
                    const std::string& hint, std::function<void()> cb, bool enabled = true, bool autoClose = true) {
    GtkWidget* btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "sl-bm-item");
    gtk_widget_set_focusable(btn, FALSE);
    gtk_widget_set_focus_on_click(btn, FALSE);
    gtk_widget_set_sensitive(btn, enabled);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    if (!icon.empty()) {
        GtkWidget* ic = gtk_label_new(icon.c_str());
        gtk_widget_add_css_class(ic, "sl-bm-ico");
        gtk_box_append(GTK_BOX(row), ic);
    }
    GtkWidget* lbl = gtk_label_new(label.c_str());
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_box_append(GTK_BOX(row), lbl);
    if (!hint.empty()) {
        GtkWidget* h = gtk_label_new(hint.c_str());
        gtk_widget_add_css_class(h, "sl-bm-hint");
        gtk_box_append(GTK_BOX(row), h);
    }
    gtk_button_set_child(GTK_BUTTON(btn), row);

    struct Ctx { BarMenuState* st; std::function<void()> fn; bool autoClose; };
    auto* c = new Ctx{st, std::move(cb), autoClose};
    auto onClick = +[](GtkButton*, gpointer d) {
        auto* ctx = static_cast<Ctx*>(d);
        auto fn = ctx->fn;
        if (ctx->autoClose) closeBarMenu(ctx->st);
        if (fn) fn();
    };
    g_signal_connect_data(btn, "clicked", G_CALLBACK(onClick), c,
        +[](gpointer d, GClosure*) { delete static_cast<Ctx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(box), btn);
}

static void askConfirm(BarMenuState* st, const std::string& t, const std::string& d,
                       const std::string& okLbl, std::function<void()> fn) {
    st->pendingConfirm = std::move(fn);
    gtk_label_set_text(st->confirmTitle, t.c_str());
    gtk_label_set_text(st->confirmDesc, d.c_str());
    gtk_button_set_label(st->confirmOkBtn, okLbl.c_str());
    gtk_stack_set_visible_child_name(st->stack, "confirm");
}

static void clearBox(GtkWidget* box) {
    while (GtkWidget* ch = gtk_widget_get_first_child(box)) {
        gtk_box_remove(GTK_BOX(box), ch);
    }
}

static void populateArchAbout(BarMenuState* st) {
    clearBox(st->aboutBox);
    GtkWidget* logo = gtk_label_new("󰣇");
    gtk_widget_add_css_class(logo, "sl-bm-logo");
    gtk_box_append(GTK_BOX(st->aboutBox), logo);

    GtkWidget* t = gtk_label_new("Arch Linux");
    gtk_widget_add_css_class(t, "sl-bm-about-title");
    gtk_box_append(GTK_BOX(st->aboutBox), t);

    GtkWidget* sub = gtk_label_new("Snow Leopard Modernized");
    gtk_widget_add_css_class(sub, "sl-bm-about-sub");
    gtk_box_append(GTK_BOX(st->aboutBox), sub);

    struct utsname u{};
    uname(&u);
    std::string kern = u.release;
    std::string cpu = "x86_64";
    {
        std::ifstream f("/proc/cpuinfo");
        std::string line;
        while (std::getline(f, line)) {
            if (line.rfind("model name", 0) == 0) {
                auto p = line.find(':');
                if (p != std::string::npos) {
                    cpu = line.substr(p + 1);
                    while (!cpu.empty() && cpu.front() == ' ') cpu.erase(cpu.begin());
                    break;
                }
            }
        }
    }
    std::string ram = "?";
    {
        std::ifstream f("/proc/meminfo");
        std::string k; double kb = 0;
        if (f >> k >> kb && kb > 0) {
            std::ostringstream oss;
            oss << std::fixed << std::setprecision(1) << (kb / (1024.0 * 1024.0)) << " GiB";
            ram = oss.str();
        }
    }

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_widget_set_margin_bottom(grid, 10);
    std::vector<std::pair<std::string, std::string>> rows = {
        {"Kernel", kern}, {"CPU", cpu}, {"RAM", ram}, {"Shell", "snowleopard-shell (C++17)"}
    };
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        GtkWidget* kl = gtk_label_new(rows[i].first.c_str());
        gtk_widget_add_css_class(kl, "sl-bm-spec-k");
        gtk_label_set_xalign(GTK_LABEL(kl), 1.0f);
        GtkWidget* vl = gtk_label_new(rows[i].second.c_str());
        gtk_widget_add_css_class(vl, "sl-bm-spec-v");
        gtk_label_set_xalign(GTK_LABEL(vl), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(vl), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(vl), 24);
        gtk_grid_attach(GTK_GRID(grid), kl, 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), vl, 1, i, 1, 1);
    }
    gtk_box_append(GTK_BOX(st->aboutBox), grid);

    GtkWidget* back = gtk_button_new_with_label("Voltar");
    gtk_widget_add_css_class(back, "sl-bm-silver");
    gtk_widget_set_halign(back, GTK_ALIGN_CENTER);
    g_signal_connect(back, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        gtk_stack_set_visible_child_name(static_cast<BarMenuState*>(d)->stack, "menu");
    }), st);
    gtk_box_append(GTK_BOX(st->aboutBox), back);
}

static int computeMenuX(BarMenuState* st, const std::string& kind, const std::string& appLabel, int outW) {
    if (kind == "arch") return 6;
    auto pxW = [&](const std::string& text, const char* fontStr) -> int {
        GtkWidget* probe = gtk_label_new(nullptr);
        PangoLayout* lay = gtk_widget_create_pango_layout(probe, text.c_str());
        PangoFontDescription* fd = pango_font_description_from_string(fontStr);
        pango_layout_set_font_description(lay, fd);
        int w = 0, h = 0;
        pango_layout_get_pixel_size(lay, &w, &h);
        pango_font_description_free(fd);
        g_object_unref(lay);
        g_object_ref_sink(probe);
        g_object_unref(probe);
        return w;
    };
    int x = 4 + 14 + pxW("󰣇", "JetBrainsMono Nerd Font Propo 20px") + 12 + 2;
    auto tr = [&](const char* k, const char* def) {
        auto it = st->loc.find(k);
        return (it != st->loc.end() && !it->second.empty()) ? it->second : std::string(def);
    };
    std::vector<std::tuple<const char*, std::string, const char*, int, int>> slots = {
        {"app",    appLabel,                      "Inter Bold 13.5px",   0, 10},
        {"file",   tr("menu.file", "Arquivo"),    "Inter Medium 13.5px", 1, 9},
        {"edit",   tr("menu.edit", "Editar"),     "Inter Medium 13.5px", 1, 9},
        {"view",   tr("menu.view", "Visualizar"), "Inter Medium 13.5px", 1, 9},
        {"window", tr("menu.window", "Janela"),   "Inter Medium 13.5px", 1, 9},
    };
    for (const auto& [sk, lbl, fnt, ml, pad] : slots) {
        int bw = pad + pxW(lbl, fnt) + pad;
        int boxX = x + ml;
        if (kind == sk) return std::clamp(boxX, 4, std::max(4, outW - 260));
        x += ml + bw + ml;
    }
    return 120;
}

static void populateMenu(BarMenuState* st, const std::string& kind, int64_t vid,
                         const std::string& appId, bool isFs, bool isOnTop) {
    clearBox(st->menuBox);
    bool hasWin = (vid >= 0);
    bool isPt = (st->langCode.rfind("pt", 0) == 0);
    std::string aidL = toLowerS(appId);
    std::string friendly = friendlyAppName(appId, isPt);

    if (kind == "arch") {
        addItem(st, st->menuBox, "󰣇", "Sobre Este Arch", "", [st]() {
            populateArchAbout(st);
            gtk_stack_set_visible_child_name(st->stack, "about");
        }, true, false);
        addSep(st->menuBox);
        addItem(st, st->menuBox, "󰒓", "Ajustes do Sistema...", "", []() {
            spawnArgv({homeDir() + "/.local/bin/snowleopard-settings"});
        });
        addItem(st, st->menuBox, "󰑐", "Reiniciar Painel Superior", "Super+Shift+B", []() {
            spawnArgv({homeDir() + "/.local/bin/snowleopard-restart-waybar"});
        });
        addItem(st, st->menuBox, "󰑐", "Reiniciar Shell", "", []() {
            spawnArgv({homeDir() + "/.local/bin/snowleopard-restart-dock"});
        });
        addSep(st->menuBox);
        addItem(st, st->menuBox, "󰜉", "Reiniciar...", "", [st]() {
            askConfirm(st, "Reiniciar o computador?", "Todos os aplicativos abertos serão encerrados.",
                       "Reiniciar", []() { spawnArgv({"systemctl", "reboot"}); });
        }, true, false);
        addItem(st, st->menuBox, "󰐥", "Desligar...", "", [st]() {
            askConfirm(st, "Desligar o computador?", "Todos os aplicativos abertos serão encerrados.",
                       "Desligar", []() { spawnArgv({"systemctl", "poweroff"}); });
        }, true, false);
        addSep(st->menuBox);
        addItem(st, st->menuBox, "󰌾", "Bloquear Tela", "Super+L", []() {
            spawnArgv({homeDir() + "/.local/bin/snowleopard-lock"});
        });
        addItem(st, st->menuBox, "󰍃", "Finalizar Sessão...", "", [st]() {
            askConfirm(st, "Finalizar sessão do Wayfire?", "Você voltará para a tela de login.",
                       "Sair", []() { spawnDetached("pkill -TERM wayfire"); });
        }, true, false);
        return;
    }

    if (kind == "app") {
        std::string hdr = friendly;
        for (char& c : hdr) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        addHeader(st->menuBox, hdr);
        addItem(st, st->menuBox, "", "Ocultar " + friendly, "Super+H", [vid]() {
            wfIpcCall("wm-actions/set-minimized", {{"view_id", vid}, {"state", true}});
        }, hasWin);
        addSep(st->menuBox);
        addItem(st, st->menuBox, "", "Encerrar " + friendly, "Super+Q", [vid]() {
            wfIpcCall("window-rules/close-view", {{"id", vid}});
        }, hasWin);
        return;
    }

    if (kind == "file") {
        if (aidL == "nemo" || aidL == "thunar") {
            addItem(st, st->menuBox, "", "Nova Aba", "Ctrl+T", [vid]() { sendShortcut(vid, {"ctrl"}, "t"); }, hasWin);
            addItem(st, st->menuBox, "", "Nova Janela", "Ctrl+N", [vid]() { sendShortcut(vid, {"ctrl"}, "n"); }, hasWin);
            addItem(st, st->menuBox, "", "Criar Pasta...", "Ctrl+Shift+N", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "n"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Propriedades...", "Alt+Enter", [vid]() { sendShortcut(vid, {"alt"}, "Return"); }, hasWin);
            addItem(st, st->menuBox, "", "Abrir Pasta Pessoal", "Alt+Home", [vid]() { sendShortcut(vid, {"alt"}, "Home"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Fechar Aba", "Ctrl+W", [vid]() { sendShortcut(vid, {"ctrl"}, "w"); }, hasWin);
            addItem(st, st->menuBox, "", "Fechar Janela", "Super+Q", [vid]() { wfIpcCall("window-rules/close-view", {{"id", vid}}); }, hasWin);
        } else if (aidL == "zen" || aidL == "firefox" || aidL == "google-chrome" || aidL == "helium" || aidL == "chromium") {
            addItem(st, st->menuBox, "", "Nova Aba", "Ctrl+T", [vid]() { sendShortcut(vid, {"ctrl"}, "t"); }, hasWin);
            addItem(st, st->menuBox, "", "Nova Janela", "Ctrl+N", [vid]() { sendShortcut(vid, {"ctrl"}, "n"); }, hasWin);
            addItem(st, st->menuBox, "", "Reabrir Aba Fechada", "Ctrl+Shift+T", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "t"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Abrir Arquivo...", "Ctrl+O", [vid]() { sendShortcut(vid, {"ctrl"}, "o"); }, hasWin);
            addItem(st, st->menuBox, "", "Salvar Página Como...", "Ctrl+S", [vid]() { sendShortcut(vid, {"ctrl"}, "s"); }, hasWin);
            addItem(st, st->menuBox, "", "Imprimir...", "Ctrl+P", [vid]() { sendShortcut(vid, {"ctrl"}, "p"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Fechar Aba", "Ctrl+W", [vid]() { sendShortcut(vid, {"ctrl"}, "w"); }, hasWin);
            addItem(st, st->menuBox, "", "Fechar Janela", "Super+Q", [vid]() { wfIpcCall("window-rules/close-view", {{"id", vid}}); }, hasWin);
        } else if (aidL == "antigravity" || aidL == "code-oss" || aidL == "code") {
            addItem(st, st->menuBox, "", "Novo Arquivo", "Ctrl+N", [vid]() { sendShortcut(vid, {"ctrl"}, "n"); }, hasWin);
            addItem(st, st->menuBox, "", "Nova Janela", "Ctrl+Shift+N", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "n"); }, hasWin);
            addItem(st, st->menuBox, "", "Abrir Arquivo...", "Ctrl+O", [vid]() { sendShortcut(vid, {"ctrl"}, "o"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Salvar", "Ctrl+S", [vid]() { sendShortcut(vid, {"ctrl"}, "s"); }, hasWin);
            addItem(st, st->menuBox, "", "Salvar Como...", "Ctrl+Shift+S", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "s"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Fechar Editor", "Ctrl+W", [vid]() { sendShortcut(vid, {"ctrl"}, "w"); }, hasWin);
            addItem(st, st->menuBox, "", "Fechar Janela", "Super+Q", [vid]() { wfIpcCall("window-rules/close-view", {{"id", vid}}); }, hasWin);
        } else if (aidL == "kitty") {
            addItem(st, st->menuBox, "", "Nova Aba", "Ctrl+Shift+T", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "t"); }, hasWin);
            addItem(st, st->menuBox, "", "Nova Janela", "Ctrl+Shift+N", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "n"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Fechar Aba", "Ctrl+Shift+W", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "w"); }, hasWin);
            addItem(st, st->menuBox, "", "Fechar Janela", "Super+Q", [vid]() { wfIpcCall("window-rules/close-view", {{"id", vid}}); }, hasWin);
        } else {
            addItem(st, st->menuBox, "", "Abrir Arquivos", "Super+E", []() { spawnArgv({"nemo"}); });
            addItem(st, st->menuBox, "", "Novo Terminal", "Super+T", []() { spawnArgv({"kitty"}); });
            addItem(st, st->menuBox, "", "Capturar Tela...", "Print", []() { spawnArgv({homeDir() + "/.local/bin/snowleopard-screenshot"}); });
            if (hasWin) {
                addSep(st->menuBox);
                addItem(st, st->menuBox, "", "Fechar Janela", "Super+Q", [vid]() { wfIpcCall("window-rules/close-view", {{"id", vid}}); });
            }
        }
        return;
    }

    if (kind == "edit") {
        if (aidL == "kitty") {
            addItem(st, st->menuBox, "", "Copiar", "Ctrl+Shift+C", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "c"); }, hasWin);
            addItem(st, st->menuBox, "", "Colar", "Ctrl+Shift+V", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "v"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Limpar Tela", "Ctrl+L", [vid]() { sendShortcut(vid, {"ctrl"}, "l"); }, hasWin);
        } else if (hasWin) {
            addItem(st, st->menuBox, "", "Desfazer", "Ctrl+Z", [vid]() { sendShortcut(vid, {"ctrl"}, "z"); });
            addItem(st, st->menuBox, "", "Refazer", "Ctrl+Shift+Z", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "z"); });
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Recortar", "Ctrl+X", [vid]() { sendShortcut(vid, {"ctrl"}, "x"); });
            addItem(st, st->menuBox, "", "Copiar", "Ctrl+C", [vid]() { sendShortcut(vid, {"ctrl"}, "c"); });
            addItem(st, st->menuBox, "", "Colar", "Ctrl+V", [vid]() { sendShortcut(vid, {"ctrl"}, "v"); });
            addItem(st, st->menuBox, "", "Selecionar Tudo", "Ctrl+A", [vid]() { sendShortcut(vid, {"ctrl"}, "a"); });
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Localizar...", "Ctrl+F", [vid]() { sendShortcut(vid, {"ctrl"}, "f"); });
        } else {
            addItem(st, st->menuBox, "", "Buscar no Spotlight...", "Super+Espaço", []() { spawnArgv({homeDir() + "/.local/bin/snowleopard-spotlight"}); });
            addItem(st, st->menuBox, "", "Abrir Launchpad", "Super+A", []() { sl_launchpad_reload(); sendDgram(runtimeDir() + "/snowleopard-launchpad.sock", "toggle"); });
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Limpar Área de Transferência", "", []() { spawnArgv({"wl-copy", "--clear"}); });
        }
        return;
    }

    if (kind == "view") {
        if (aidL == "nemo" || aidL == "thunar") {
            addItem(st, st->menuBox, "", "Visualizar como Ícones", "Ctrl+1", [vid]() { sendShortcut(vid, {"ctrl"}, "1"); }, hasWin);
            addItem(st, st->menuBox, "", "Lista Detalhada", "Ctrl+2", [vid]() { sendShortcut(vid, {"ctrl"}, "2"); }, hasWin);
            addItem(st, st->menuBox, "", "Lista Compacta", "Ctrl+3", [vid]() { sendShortcut(vid, {"ctrl"}, "3"); }, hasWin);
            addSep(st->menuBox);
            addItem(st, st->menuBox, "", "Mostrar Arquivos Ocultos", "Ctrl+H", [vid]() { sendShortcut(vid, {"ctrl"}, "h"); }, hasWin);
            addItem(st, st->menuBox, "", "Painel Lateral", "Ctrl+B", [vid]() { sendShortcut(vid, {"ctrl"}, "b"); }, hasWin);
            addItem(st, st->menuBox, "", "Dividir Tela", "F3", [vid]() { sendShortcut(vid, {}, "F3"); }, hasWin);
        } else if (aidL == "antigravity" || aidL == "code-oss" || aidL == "code") {
            addItem(st, st->menuBox, "", "Paleta de Comandos...", "Ctrl+Shift+P", [vid]() { sendShortcut(vid, {"ctrl", "shift"}, "p"); }, hasWin);
            addItem(st, st->menuBox, "", "Barra Lateral", "Ctrl+B", [vid]() { sendShortcut(vid, {"ctrl"}, "b"); }, hasWin);
            addItem(st, st->menuBox, "", "Terminal Integrado", "Ctrl+J", [vid]() { sendShortcut(vid, {"ctrl"}, "j"); }, hasWin);
        } else {
            addItem(st, st->menuBox, "", isFs ? "Sair da Tela Cheia" : "Entrar em Tela Cheia", "Super+Shift+F", [vid, isFs]() {
                wfIpcCall("wm-actions/set-fullscreen", {{"view_id", vid}, {"state", !isFs}});
            }, hasWin);
            addItem(st, st->menuBox, "", "Mission Control", "Super+Tab", []() {
                g_timeout_add(40, +[](gpointer) -> gboolean {
                    wfIpcCall("scale/toggle");
                    return G_SOURCE_REMOVE;
                }, nullptr);
            });
            addItem(st, st->menuBox, "", "Todos os Workspaces (Expo)", "Super+`", []() { wfIpcCall("expo/toggle"); });
        }
        addSep(st->menuBox);
        bool darkNow = st->dark;
        addItem(st, st->menuBox, "", darkNow ? "Mudar para Modo Claro" : "Mudar para Modo Escuro", "", [darkNow]() {
            json cfg = loadSettingsJson();
            cfg["dark_mode"] = !darkNow;
            std::string p = homeDir() + "/.config/snowleopard/settings.json";
            std::ofstream out(p);
            out << cfg.dump(2) << "\n";
            out.close();
            spawnArgv({homeDir() + "/.local/bin/snowleopard-apply-theme"});
        });
        return;
    }

    if (kind == "window") {
        addItem(st, st->menuBox, "", "Minimizar", "Super+H", [vid]() { wfIpcCall("wm-actions/set-minimized", {{"view_id", vid}, {"state", true}}); }, hasWin);
        addItem(st, st->menuBox, "", "Maximizar / Restaurar", "Super+F11", [vid]() { wfIpcCall("grid/slot_c", {{"view_id", vid}}); }, hasWin);
        addSep(st->menuBox);
        addItem(st, st->menuBox, "", "Encaixar à Esquerda", "Super+←", [vid]() { wfIpcCall("grid/slot_l", {{"view_id", vid}}); }, hasWin);
        addItem(st, st->menuBox, "", "Encaixar à Direita", "Super+→", [vid]() { wfIpcCall("grid/slot_r", {{"view_id", vid}}); }, hasWin);
        addItem(st, st->menuBox, "", isOnTop ? "✓ Sempre no Topo" : "Sempre no Topo", "", [vid, isOnTop]() {
            wfIpcCall("wm-actions/set-always-on-top", {{"view_id", vid}, {"state", !isOnTop}});
        }, hasWin);
        addSep(st->menuBox);
        int wsCount = 2;
        int targetOutId = 1;
        {
            json outs = wfIpcCall("window-rules/list-outputs");
            int gridW = 8, curX = 0;
            double outW = 1920.0;
            if (outs.is_array() && !outs.empty()) {
                const auto& o = outs[0];
                targetOutId = o.value("id", 1);
                if (o.contains("workspace") && o["workspace"].is_object()) {
                    curX = o["workspace"].value("x", 0);
                    gridW = std::clamp(o["workspace"].value("grid_width", 8), 2, 8);
                }
                if (o.contains("geometry") && o["geometry"].is_object()) {
                    outW = std::max(1.0, o["geometry"].value("width", 1920.0));
                }
            }
            int maxOcc = 0;
            json views = wfIpcCall("window-rules/list-views");
            if (views.is_array()) {
                for (const auto& v : views) {
                    if (!v.is_object() || !v.value("mapped", false) || v.value("type", "") != "toplevel") continue;
                    if (v.value("layer", "workspace") != "workspace" || v.value("parent", -1) > 0) continue;
                    if (v.value("output-id", -1) != targetOutId) continue;
                    double cx = 0.0;
                    if (v.contains("geometry") && v["geometry"].is_object()) {
                        cx = v["geometry"].value("x", 0.0) + v["geometry"].value("width", 0.0) * 0.5;
                    }
                    int wx = std::clamp(curX + static_cast<int>(std::floor(cx / outW)), 0, gridW - 1);
                    if (wx > maxOcc) maxOcc = wx;
                }
            }
            wsCount = std::clamp(std::max(maxOcc + 2, curX + 1), 2, gridW);
        }
        for (int ws = 1; ws <= wsCount; ++ws) {
            addItem(st, st->menuBox, "", "Mover para Workspace " + std::to_string(ws),
                    "Super+Shift+" + std::to_string(ws), [vid, ws, targetOutId]() {
                wfIpcCall("vswitch/send-view", {{"view_id", vid}, {"x", ws - 1}, {"y", 0}});
                wfIpcCall("vswitch/set-workspace", {{"x", ws - 1}, {"y", 0}, {"output-id", targetOutId}});
            }, hasWin);
        }
    }
}

static void toggleBarMenu(BarMenuState* st, const std::string& kind) {
    if (!st || !st->win) return;
    if (st->isOpen && st->activeKind == kind) {
        closeBarMenu(st);
        return;
    }

    closeOtherPopovers("barmenu");
    applyBarMenuCss(st);

    int64_t vid = -1;
    std::string appId;
    bool isFs = false, isOnTop = false;
    getFocusedView(vid, appId, isFs, isOnTop);
    bool recentClose = (st->lastCloseUs > 0 && (g_get_monotonic_time() - st->lastCloseUs) < 400000);
    if (vid >= 0) {
        st->lastViewId = vid;
        st->lastAppId = appId;
        st->lastIsFs = isFs;
        st->lastIsOnTop = isOnTop;
    } else if ((st->isOpen || recentClose) && st->lastViewId >= 0) {
        vid = st->lastViewId;
        appId = st->lastAppId;
        isFs = st->lastIsFs;
        isOnTop = st->lastIsOnTop;
    }

    int outW = 1920;
    if (GdkMonitor* m = cursorMonitor(outW)) {
        gtk_layer_set_monitor(st->win, m);
        g_object_unref(m);
    }

    bool isPt = (st->langCode.rfind("pt", 0) == 0);
    int mx = computeMenuX(st, kind, friendlyAppName(appId, isPt), outW);
    gtk_widget_set_margin_start(st->card, mx);

    populateMenu(st, kind, vid, appId, isFs, isOnTop);
    gtk_stack_set_visible_child_name(st->stack, "menu");
    gtk_widget_remove_css_class(st->card, "armed");

    st->activeKind = kind;
    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "barmenu\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);

    // Suppress hover flash on first mapped frame
    g_timeout_add(70, +[](gpointer d) -> gboolean {
        auto* s = static_cast<BarMenuState*>(d);
        if (s && s->isOpen && s->card) gtk_widget_add_css_class(s->card, "armed");
        return G_SOURCE_REMOVE;
    }, st);
}

static gboolean onBmSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<BarMenuState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();

    if (msg == "close") closeBarMenu(st);
    else if (msg == "reload") applyBarMenuCss(st);
    else if (msg == "arch" || msg == "app" || msg == "file" || msg == "edit" || msg == "view" || msg == "window") {
        toggleBarMenu(st, msg);
    }
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" void sl_barmenu_init(GtkApplication* app) {
    if (g_bm) return;
    g_bm = new BarMenuState();
    auto* st = g_bm;
    st->app = app;
    applyBarMenuCss(st);

    GtkWidget* w = gtk_application_window_new(app);
    st->win = GTK_WINDOW(w);
    gtk_window_set_decorated(st->win, FALSE);
    gtk_window_set_resizable(st->win, TRUE);
    gtk_widget_add_css_class(w, "sl-bm-win");

    gtk_layer_init_for_window(st->win);
    gtk_layer_set_namespace(st->win, "snowleopard-popover");
    gtk_layer_set_layer(st->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(st->win, GTK_LAYER_SHELL_EDGE_TOP, 30);
    gtk_layer_set_exclusive_zone(st->win, -1);
    gtk_layer_set_keyboard_mode(st->win, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    GtkWidget* backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(backdrop, TRUE);
    gtk_widget_set_vexpand(backdrop, TRUE);
    gtk_window_set_child(st->win, backdrop);

    st->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(st->card, "sl-bm-card");
    gtk_widget_set_halign(st->card, GTK_ALIGN_START);
    gtk_widget_set_valign(st->card, GTK_ALIGN_START);
    gtk_widget_set_margin_top(st->card, 6);
    gtk_widget_set_margin_start(st->card, 6);
    gtk_box_append(GTK_BOX(backdrop), st->card);

    GtkWidget* stk = gtk_stack_new();
    st->stack = GTK_STACK(stk);
    gtk_stack_set_transition_type(st->stack, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(st->stack, 110);
    gtk_stack_set_vhomogeneous(st->stack, FALSE);
    gtk_stack_set_hhomogeneous(st->stack, FALSE);
    gtk_box_append(GTK_BOX(st->card), stk);

    st->menuBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(st->menuBox, "sl-bm-root");
    gtk_stack_add_named(st->stack, st->menuBox, "menu");

    st->aboutBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(st->aboutBox, "sl-bm-panel");
    gtk_stack_add_named(st->stack, st->aboutBox, "about");

    st->confirmBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(st->confirmBox, "sl-bm-panel");
    GtkWidget* ct = gtk_label_new("");
    gtk_widget_add_css_class(ct, "sl-bm-confirm-t");
    gtk_label_set_xalign(GTK_LABEL(ct), 0.0f);
    st->confirmTitle = GTK_LABEL(ct);
    GtkWidget* cd = gtk_label_new("");
    gtk_widget_add_css_class(cd, "sl-bm-confirm-d");
    gtk_label_set_xalign(GTK_LABEL(cd), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(cd), TRUE);
    st->confirmDesc = GTK_LABEL(cd);
    GtkWidget* actRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(actRow, GTK_ALIGN_END);
    GtkWidget* btnCancel = gtk_button_new_with_label("Cancelar");
    gtk_widget_add_css_class(btnCancel, "sl-bm-silver");
    g_signal_connect(btnCancel, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        gtk_stack_set_visible_child_name(static_cast<BarMenuState*>(d)->stack, "menu");
    }), st);
    GtkWidget* btnOk = gtk_button_new_with_label("Confirmar");
    gtk_widget_add_css_class(btnOk, "sl-bm-aqua");
    st->confirmOkBtn = GTK_BUTTON(btnOk);
    g_signal_connect(btnOk, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<BarMenuState*>(d);
        auto fn = s->pendingConfirm;
        closeBarMenu(s);
        if (fn) fn();
    }), st);
    gtk_box_append(GTK_BOX(actRow), btnCancel);
    gtk_box_append(GTK_BOX(actRow), btnOk);
    gtk_box_append(GTK_BOX(st->confirmBox), ct);
    gtk_box_append(GTK_BOX(st->confirmBox), cd);
    gtk_box_append(GTK_BOX(st->confirmBox), actRow);
    gtk_stack_add_named(st->stack, st->confirmBox, "confirm");

    // Backdrop click closes menu immediately
    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 0);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = static_cast<BarMenuState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->win), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeBarMenu(s);
    }), st);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(gClick));

    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        auto* s = static_cast<BarMenuState*>(d);
        if (keyval == GDK_KEY_Escape) {
            const char* cur = gtk_stack_get_visible_child_name(s->stack);
            if (cur && std::strcmp(cur, "menu") != 0) gtk_stack_set_visible_child_name(s->stack, "menu");
            else closeBarMenu(s);
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(w, kCtrl);

    // Control socket
    std::string sp = sockPath();
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onBmSocket, st);
            g_io_channel_unref(ch);
        }
    }
}

extern "C" void sl_barmenu_reload() {
    applyBarMenuCss(g_bm);
}

extern "C" void sl_barmenu_close() {
    closeBarMenu(g_bm);
}

extern "C" void sl_barmenu_shutdown() {
    if (!g_bm) return;
    if (g_bm->cssProv) g_object_unref(g_bm->cssProv);
    if (g_bm->sockFd >= 0) close(g_bm->sockFd);
    unlink(sockPath().c_str());
    delete g_bm;
    g_bm = nullptr;
}
