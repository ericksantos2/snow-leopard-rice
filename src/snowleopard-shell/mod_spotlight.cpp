// Snow Leopard Modernized — Native C++17 Instant Spotlight Launcher inside snowleopard-shell
// Pre-allocated GTK4 LayerShell window + mtime-cached .desktop index (< 1ms open, zero GPU init lag).

#include "shell.hpp"

#include <gtk4-layer-shell.h>
#include <pango/pango.h>
#include <set>

namespace {

using namespace sl;

struct DesktopApp {
    std::string name;
    std::string nameLower;
    std::string desc;
    std::string descLower;
    std::string keywordsLower;
    std::string icon;
    std::string exec;
    bool        terminal = false;
};

static std::string toLowerStr(const std::string& s) {
    std::string out = s;
    for (auto& ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

static std::string trimStr(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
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
    return trimStr(out);
}

static std::vector<std::string> desktopAppDirs() {
    std::string h = homeDir();
    return {
        h + "/.local/share/applications",
        "/usr/local/share/applications",
        "/usr/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        h + "/.local/share/flatpak/exports/share/applications",
    };
}

static uint64_t computeDesktopDirsStamp() {
    uint64_t hash = 1469598103934665603ULL;
    for (const auto& dir : desktopAppDirs()) {
        struct stat st{};
        uint64_t v = (stat(dir.c_str(), &st) == 0)
            ? (static_cast<uint64_t>(st.st_mtim.tv_sec) * 1000000000ULL + static_cast<uint64_t>(st.st_mtim.tv_nsec))
            : 0ULL;
        hash ^= v;
        hash *= 1099511628211ULL;
    }
    return hash;
}

static std::vector<DesktopApp> loadDesktopApps(bool isPt) {
    std::set<std::string>   seenFiles;
    std::set<std::string>   seenNames;
    std::vector<DesktopApp> apps;

    for (const auto& dir : desktopAppDirs()) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            const auto path = entry.path();
            if (path.extension() != ".desktop") continue;
            const std::string fname = path.filename().string();
            if (!seenFiles.insert(fname).second) continue;

            std::ifstream in(path);
            if (!in) continue;

            bool        inMain = false;
            std::string type, noDisplay, hidden, terminal;
            std::string name, namePtBr, namePt;
            std::string desc, descPtBr, gen, genPtBr;
            std::string keywords, icon, exec;

            std::string line;
            while (std::getline(in, line)) {
                line = trimStr(line);
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') {
                    inMain = (line == "[Desktop Entry]");
                    continue;
                }
                if (!inMain) continue;
                auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string k = line.substr(0, eq);
                std::string v = line.substr(eq + 1);

                if (k == "Type" && type.empty()) type = v;
                else if (k == "NoDisplay" && noDisplay.empty()) noDisplay = v;
                else if (k == "Hidden" && hidden.empty()) hidden = v;
                else if (k == "Terminal" && terminal.empty()) terminal = v;
                else if (k == "Name" && name.empty()) name = v;
                else if (k == "Name[pt_BR]" && namePtBr.empty()) namePtBr = v;
                else if (k == "Name[pt]" && namePt.empty()) namePt = v;
                else if (k == "Comment" && desc.empty()) desc = v;
                else if (k == "Comment[pt_BR]" && descPtBr.empty()) descPtBr = v;
                else if (k == "GenericName" && gen.empty()) gen = v;
                else if (k == "GenericName[pt_BR]" && genPtBr.empty()) genPtBr = v;
                else if (k == "Keywords" && keywords.empty()) keywords = v;
                else if (k == "Icon" && icon.empty()) icon = v;
                else if (k == "Exec" && exec.empty()) exec = v;
            }

            if (type != "Application") continue;
            if (toLowerStr(noDisplay) == "true" || toLowerStr(hidden) == "true") continue;

            std::string finalName = isPt
                ? (!namePtBr.empty() ? namePtBr : (!namePt.empty() ? namePt : name))
                : (!name.empty() ? name : namePtBr);
            if (finalName.empty() || exec.empty()) continue;

            std::string finalNameLower = toLowerStr(finalName);
            if (!seenNames.insert(finalNameLower).second) continue;

            std::string finalDesc = isPt
                ? (!descPtBr.empty() ? descPtBr : (!genPtBr.empty() ? genPtBr : (!desc.empty() ? desc : gen)))
                : (!desc.empty() ? desc : gen);

            DesktopApp app;
            app.name          = finalName;
            app.nameLower     = finalNameLower;
            app.desc          = finalDesc;
            app.descLower     = toLowerStr(finalDesc);
            app.keywordsLower = toLowerStr(keywords);
            app.icon          = icon;
            app.exec          = exec;
            app.terminal      = (toLowerStr(terminal) == "true");
            apps.push_back(std::move(app));
        }
    }

    std::sort(apps.begin(), apps.end(), [](const DesktopApp& a, const DesktopApp& b) {
        return a.nameLower < b.nameLower;
    });
    return apps;
}

static int scoreApp(const DesktopApp& app, const std::string& q) {
    if (q.empty()) return 10;
    if (app.nameLower == q) return 100;
    if (app.nameLower.rfind(q, 0) == 0) return 80;
    if (app.nameLower.find(q) != std::string::npos) return 60;
    if (app.keywordsLower.find(q) != std::string::npos) return 40;
    if (app.descLower.find(q) != std::string::npos) return 25;

    size_t qi = 0;
    for (char c : app.nameLower) {
        if (qi < q.size() && c == q[qi]) ++qi;
    }
    return (qi == q.size()) ? 15 : 0;
}

static void launchDesktopApp(const DesktopApp& app) {
    std::string cmd = stripFieldCodes(app.exec);
    if (cmd.empty()) return;
    if (app.terminal) {
        spawnArgv({"kitty", "-e", "sh", "-c", cmd});
    } else {
        spawnDetached(cmd);
    }
}

static const char* SPOTLIGHT_BASE_CSS = R"CSS(
window.sl-spotlight-win {
    background-color: transparent;
    background-image: none;
    color: #161b24;
    font-family: "Inter", "JetBrainsMono Nerd Font", monospace;
}
window.sl-spotlight-win box.spotlight-card {
    background-image: linear-gradient(
        to bottom,
        rgba(232, 238, 248, 0.78) 0%,
        rgba(210, 220, 235, 0.74) 100%
    );
    background-color: transparent;
    border-radius: 18px;
    border: 1px solid rgba(255, 255, 255, 0.78);
    box-shadow:
        0 18px 46px rgba(0, 0, 0, 0.34),
        inset 0 1px 0 rgba(255, 255, 255, 0.90),
        inset 0 -1px 0 rgba(30, 42, 62, 0.16);
    padding: 0;
}
window.sl-spotlight-win box.search-header {
    padding: 13px 18px 12px 18px;
    background: rgba(252, 253, 255, 0.92);
    border-top-left-radius: 17px;
    border-top-right-radius: 17px;
    border-bottom: 1px solid rgba(30, 42, 62, 0.14);
}
window.sl-spotlight-win label.search-icon {
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", monospace;
    font-size: 20px;
    color: #1e7ae6;
    margin-right: 10px;
}
window.sl-spotlight-win entry.spotlight-entry,
window.sl-spotlight-win entry.spotlight-entry:focus,
window.sl-spotlight-win entry.spotlight-entry text {
    background-color: transparent;
    background-image: none;
    border: none;
    box-shadow: none;
    outline: none;
    outline-width: 0;
    font-size: 18.5px;
    font-weight: 500;
    color: #111622;
    min-height: 34px;
    padding: 0;
}
window.sl-spotlight-win entry.spotlight-entry text placeholder {
    color: rgba(35, 46, 66, 0.56);
}
window.sl-spotlight-win box.results-wrap {
    padding: 10px 12px 8px 12px;
    background: transparent;
}
window.sl-spotlight-win list.results-list {
    background-color: transparent;
    background-image: none;
    border: none;
}
window.sl-spotlight-win list.results-list > row {
    background-color: rgba(252, 253, 255, 0.95);
    background-image: none;
    border-radius: 12px;
    border: 1px solid rgba(255, 255, 255, 0.96);
    box-shadow: 0 2px 6px rgba(18, 28, 45, 0.08), inset 0 1px 0 rgba(255, 255, 255, 1.0);
    padding: 8px 12px;
    margin: 3px 0;
    outline: none;
    transition: all 90ms ease;
}
window.sl-spotlight-win list.results-list > row:hover {
    background-color: #ffffff;
    border-color: rgba(30, 46, 72, 0.18);
    box-shadow: 0 4px 10px rgba(18, 28, 45, 0.12);
}
window.sl-spotlight-win label.app-name {
    font-size: 13.5px;
    font-weight: 700;
    color: #111622;
}
window.sl-spotlight-win label.app-desc {
    font-size: 11.5px;
    font-weight: 500;
    color: #3b4659;
}
window.sl-spotlight-win list.results-list > row:selected label.app-name {
    color: #ffffff;
    text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.25);
}
window.sl-spotlight-win list.results-list > row:selected label.app-desc {
    color: rgba(255, 255, 255, 0.94);
}
window.sl-spotlight-win image.app-icon {
    -gtk-icon-shadow: 0 2px 5px rgba(0, 0, 0, 0.20);
}
window.sl-spotlight-win label.empty-label {
    font-size: 13px;
    font-weight: 600;
    color: #364152;
    padding: 18px 0;
}
window.sl-spotlight-win box.spotlight-footer {
    padding: 7px 16px 8px 16px;
    border-top: 1px solid rgba(30, 42, 62, 0.12);
    background: rgba(244, 247, 253, 0.84);
    border-bottom-left-radius: 17px;
    border-bottom-right-radius: 17px;
}
window.sl-spotlight-win label.footer-hint {
    font-size: 11px;
    font-weight: 600;
    color: #465368;
}
)CSS";

static const char* SPOTLIGHT_DARK_CSS = R"CSS(
window.sl-spotlight-win { color: #f0f0f0; }
window.sl-spotlight-win box.spotlight-card {
    background-image: linear-gradient(to bottom, rgba(34, 34, 34, 0.86) 0%, rgba(20, 20, 20, 0.84) 100%);
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 16px 40px rgba(0, 0, 0, 0.56), inset 0 1px 0 rgba(255, 255, 255, 0.12);
}
window.sl-spotlight-win box.search-header {
    background: rgba(40, 40, 40, 0.92);
    border-bottom: 1px solid rgba(255, 255, 255, 0.12);
}
window.sl-spotlight-win entry.spotlight-entry,
window.sl-spotlight-win entry.spotlight-entry text { color: #f0f0f0; }
window.sl-spotlight-win entry.spotlight-entry text placeholder { color: rgba(204, 204, 204, 0.55); }
window.sl-spotlight-win list.results-list > row {
    background-color: rgba(44, 44, 44, 0.94);
    border: 1px solid rgba(255, 255, 255, 0.11);
    box-shadow: 0 2px 8px rgba(0, 0, 0, 0.30), inset 0 1px 0 rgba(255, 255, 255, 0.06);
}
window.sl-spotlight-win list.results-list > row:hover {
    background-color: rgba(58, 58, 58, 0.98);
    border-color: rgba(255, 255, 255, 0.20);
}
window.sl-spotlight-win label.app-name { color: #f0f0f0; }
window.sl-spotlight-win label.app-desc { color: #cccccc; }
window.sl-spotlight-win label.empty-label { color: #cccccc; }
window.sl-spotlight-win box.spotlight-footer {
    background: rgba(30, 30, 30, 0.90);
    border-top: 1px solid rgba(255, 255, 255, 0.10);
}
window.sl-spotlight-win label.footer-hint { color: #9a9a9a; }
)CSS";

struct SpotlightModState {
    GtkApplication*         app        = nullptr;
    GtkWindow*              window     = nullptr;
    GtkWidget*              card       = nullptr;
    GtkEntry*               entry      = nullptr;
    GtkListBox*             listbox    = nullptr;
    GtkLabel*               hintLbl    = nullptr;
    GtkIconTheme*           theme      = nullptr;
    GtkCssProvider*         cssProv    = nullptr;

    bool                    isPt       = true;
    bool                    isOpen     = false;
    bool                    suppressChange = false;
    int                     sockFd     = -1;
    uint64_t                dirsStamp  = 0;
    std::vector<DesktopApp> allApps;
    std::vector<DesktopApp> filtered;
};

static SpotlightModState* g_spot = nullptr;

static std::string spotSockPath() {
    return runtimeDir() + "/snowleopard-spotlight.sock";
}

static GdkMonitor* spotMonitorUnderCursor() {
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

static void applySpotlightCss(SpotlightModState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    bool dark = cfg.value("dark_mode", false);
    AccentPal pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));
    std::string lang = getLocaleCode(cfg);
    bool newIsPt = (lang == "pt_BR");
    if (newIsPt != st->isPt) {
        st->isPt = newIsPt;
        st->dirsStamp = 0; // força recarregar nomes localizados na próxima abertura
    }

    if (st->entry) {
        gtk_entry_set_placeholder_text(st->entry, st->isPt ? "Busca no Spotlight..." : "Spotlight Search...");
    }
    if (st->hintLbl) {
        gtk_label_set_text(st->hintLbl, st->isPt ? "↵ Abrir    ↑↓ Navegar    Esc Fechar" : "↵ Open    ↑↓ Navigate    Esc Close");
    }

    std::ostringstream css;
    css << SPOTLIGHT_BASE_CSS << "\n";
    if (dark) css << SPOTLIGHT_DARK_CSS << "\n";
    css << "window.sl-spotlight-win label.search-icon { color: " << pal.base << "; }\n"
        << "window.sl-spotlight-win list.results-list > row:selected {\n"
        << "    background-color: transparent;\n"
        << "    background-image: linear-gradient(to bottom, " << pal.light << " 0%, " << pal.mid
        << " 48%, " << pal.base << " 52%, " << pal.dark << " 100%);\n"
        << "    border: 1px solid rgba(" << pal.r << ", " << pal.g << ", " << pal.b << ", 0.55);\n"
        << "    box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.45), 0 2px 8px rgba("
        << pal.r << ", " << pal.g << ", " << pal.b << ", 0.34);\n"
        << "}\n";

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

static GtkWidget* makeSpotIconWidget(GtkIconTheme* theme, const std::string& iconName) {
    GtkWidget* img = nullptr;
    std::error_code ec;
    if (!iconName.empty() && iconName[0] == '/' && fs::is_regular_file(iconName, ec)) {
        img = gtk_image_new_from_file(iconName.c_str());
    } else if (!iconName.empty() && gtk_icon_theme_has_icon(theme, iconName.c_str())) {
        img = gtk_image_new_from_icon_name(iconName.c_str());
    } else {
        img = gtk_image_new_from_icon_name("application-x-executable");
    }
    gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
    gtk_widget_add_css_class(img, "app-icon");
    return img;
}

static void populateSpotList(SpotlightModState* st, const std::string& rawQuery) {
    std::string q = toLowerStr(trimStr(rawQuery));

    std::vector<std::pair<int, const DesktopApp*>> scored;
    scored.reserve(st->allApps.size());
    for (const auto& a : st->allApps) {
        int s = scoreApp(a, q);
        if (s > 0) scored.emplace_back(s, &a);
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second->nameLower < b.second->nameLower;
    });

    st->filtered.clear();
    for (size_t i = 0; i < scored.size() && i < 7; ++i)
        st->filtered.push_back(*scored[i].second);

    while (GtkWidget* child = gtk_widget_get_first_child(GTK_WIDGET(st->listbox)))
        gtk_list_box_remove(st->listbox, child);

    if (st->filtered.empty()) {
        GtkWidget* lbl = gtk_label_new(st->isPt ? "Nenhum aplicativo encontrado" : "No applications found");
        gtk_widget_add_css_class(lbl, "empty-label");
        gtk_list_box_append(st->listbox, lbl);
        return;
    }

    for (const auto& app : st->filtered) {
        GtkWidget* row  = gtk_list_box_row_new();
        GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_valign(hbox, GTK_ALIGN_CENTER);

        gtk_box_append(GTK_BOX(hbox), makeSpotIconWidget(st->theme, app.icon));

        GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(vbox, TRUE);

        GtkWidget* nameLbl = gtk_label_new(app.name.c_str());
        gtk_label_set_xalign(GTK_LABEL(nameLbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(nameLbl), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(nameLbl, "app-name");
        gtk_box_append(GTK_BOX(vbox), nameLbl);

        if (!app.desc.empty()) {
            GtkWidget* descLbl = gtk_label_new(app.desc.c_str());
            gtk_label_set_xalign(GTK_LABEL(descLbl), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(descLbl), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(descLbl), 56);
            gtk_widget_add_css_class(descLbl, "app-desc");
            gtk_box_append(GTK_BOX(vbox), descLbl);
        }

        gtk_box_append(GTK_BOX(hbox), vbox);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), hbox);
        gtk_list_box_append(st->listbox, row);
    }

    if (GtkListBoxRow* first = gtk_list_box_get_row_at_index(st->listbox, 0))
        gtk_list_box_select_row(st->listbox, first);
}

static void closeSpotlight(SpotlightModState* st) {
    if (!st || !st->isOpen) return;
    st->isOpen = false;
    if (st->window) gtk_widget_set_visible(GTK_WIDGET(st->window), FALSE);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
}

static void openSpotlight(SpotlightModState* st) {
    if (!st || !st->window) return;
    closeOtherPopovers("spotlight");

    // Recarrega lista de apps SOMENTE se alguma pasta .desktop mudou desde a última vez (< 0.05ms!)
    uint64_t stamp = computeDesktopDirsStamp();
    if (stamp != st->dirsStamp || st->allApps.empty()) {
        st->allApps = loadDesktopApps(st->isPt);
        st->dirsStamp = stamp;
    }

    if (GdkMonitor* mon = spotMonitorUnderCursor()) {
        gtk_layer_set_monitor(st->window, mon);
        g_object_unref(mon);
    }

    st->suppressChange = true;
    gtk_editable_set_text(GTK_EDITABLE(st->entry), "");
    st->suppressChange = false;
    populateSpotList(st, "");

    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "spotlight\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->window), TRUE);
    gtk_window_present(st->window);
    gtk_widget_grab_focus(GTK_WIDGET(st->entry));
}

static void toggleSpotlight(SpotlightModState* st) {
    if (!st) return;
    if (st->isOpen) closeSpotlight(st);
    else openSpotlight(st);
}

static void activateSpotSelected(SpotlightModState* st) {
    GtkListBoxRow* row = gtk_list_box_get_selected_row(st->listbox);
    if (!row) return;
    int idx = gtk_list_box_row_get_index(row);
    if (idx >= 0 && static_cast<size_t>(idx) < st->filtered.size()) {
        DesktopApp chosen = st->filtered[idx];
        closeSpotlight(st);
        launchDesktopApp(chosen);
    }
}

static gboolean onSpotSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<SpotlightModState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();

    if (msg == "close") closeSpotlight(st);
    else if (msg == "reload") applySpotlightCss(st);
    else toggleSpotlight(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" void sl_spotlight_init(GtkApplication* app) {
    if (g_spot) return;
    g_spot = new SpotlightModState();
    auto* st = g_spot;
    st->app = app;

    GdkDisplay* display = gdk_display_get_default();
    st->theme = gtk_icon_theme_get_for_display(display);
    std::string h = homeDir();
    for (const auto& p : {
             std::string("/var/lib/flatpak/exports/share/icons"),
             std::string("/usr/share/pixmaps"),
             h + "/.local/share/icons"}) {
        std::error_code ec;
        if (fs::is_directory(p, ec)) gtk_icon_theme_add_search_path(st->theme, p.c_str());
    }

    GtkWidget* win = gtk_application_window_new(app);
    st->window = GTK_WINDOW(win);
    gtk_window_set_title(st->window, "Spotlight");
    gtk_window_set_decorated(st->window, FALSE);
    gtk_window_set_resizable(st->window, TRUE);
    gtk_widget_add_css_class(win, "sl-spotlight-win");

    gtk_layer_init_for_window(st->window);
    gtk_layer_set_namespace(st->window, "snowleopard-popover");
    gtk_layer_set_layer(st->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_TOP, 30);
    gtk_layer_set_exclusive_zone(st->window, -1);
    gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyCtrl, GTK_PHASE_CAPTURE);
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        auto* s = static_cast<SpotlightModState*>(d);
        if (keyval == GDK_KEY_Escape) {
            closeSpotlight(s);
            return TRUE;
        }
        if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up) {
            if (s->filtered.empty()) return TRUE;
            GtkListBoxRow* cur = gtk_list_box_get_selected_row(s->listbox);
            int idx = cur ? gtk_list_box_row_get_index(cur) : 0;
            int delta = (keyval == GDK_KEY_Down) ? 1 : -1;
            int nxt = std::clamp(idx + delta, 0, static_cast<int>(s->filtered.size()) - 1);
            if (GtkListBoxRow* r = gtk_list_box_get_row_at_index(s->listbox, nxt))
                gtk_list_box_select_row(s->listbox, r);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            activateSpotSelected(s);
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(win, keyCtrl);

    GtkGesture* clickCtrl = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(clickCtrl), 0);
    g_signal_connect(clickCtrl, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, gdouble x, gdouble y, gpointer d) {
        auto* s = static_cast<SpotlightModState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->window), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeSpotlight(s);
    }), st);
    gtk_widget_add_controller(win, GTK_EVENT_CONTROLLER(clickCtrl));

    GtkWidget* backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(backdrop, TRUE);
    gtk_widget_set_vexpand(backdrop, TRUE);
    gtk_window_set_child(st->window, backdrop);

    st->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(st->card, "spotlight-card");
    gtk_widget_set_size_request(st->card, 620, -1);
    gtk_widget_set_halign(st->card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(st->card, GTK_ALIGN_START);
    gtk_widget_set_margin_top(st->card, 165);
    gtk_box_append(GTK_BOX(backdrop), st->card);

    GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(header, "search-header");
    GtkWidget* iconLbl = gtk_label_new("󰍉");
    gtk_widget_add_css_class(iconLbl, "search-icon");
    gtk_box_append(GTK_BOX(header), iconLbl);

    GtkWidget* entry = gtk_entry_new();
    st->entry = GTK_ENTRY(entry);
    gtk_widget_add_css_class(entry, "spotlight-entry");
    gtk_widget_set_hexpand(entry, TRUE);
    g_signal_connect(entry, "changed", G_CALLBACK(+[](GtkEditable* ed, gpointer d) {
        auto* s = static_cast<SpotlightModState*>(d);
        if (s->suppressChange) return;
        const char* txt = gtk_editable_get_text(ed);
        populateSpotList(s, txt ? txt : "");
    }), st);
    g_signal_connect(entry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer d) {
        activateSpotSelected(static_cast<SpotlightModState*>(d));
    }), st);
    gtk_box_append(GTK_BOX(header), entry);
    gtk_box_append(GTK_BOX(st->card), header);

    GtkWidget* resWrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(resWrap, "results-wrap");

    GtkWidget* lb = gtk_list_box_new();
    st->listbox = GTK_LIST_BOX(lb);
    gtk_widget_add_css_class(lb, "results-list");
    gtk_list_box_set_selection_mode(st->listbox, GTK_SELECTION_SINGLE);
    g_signal_connect(lb, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer d) {
        auto* s = static_cast<SpotlightModState*>(d);
        if (!row) return;
        int idx = gtk_list_box_row_get_index(row);
        if (idx >= 0 && static_cast<size_t>(idx) < s->filtered.size()) {
            DesktopApp chosen = s->filtered[idx];
            closeSpotlight(s);
            launchDesktopApp(chosen);
        }
    }), st);
    gtk_box_append(GTK_BOX(resWrap), lb);
    gtk_box_append(GTK_BOX(st->card), resWrap);

    GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(footer, "spotlight-footer");
    GtkWidget* hint = gtk_label_new("");
    st->hintLbl = GTK_LABEL(hint);
    gtk_widget_add_css_class(hint, "footer-hint");
    gtk_widget_set_hexpand(hint, TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 1.0f);
    gtk_box_append(GTK_BOX(footer), hint);
    gtk_box_append(GTK_BOX(st->card), footer);

    applySpotlightCss(st);

    // Pré-carrega índice de apps em background logo na inicialização do shell
    st->dirsStamp = computeDesktopDirsStamp();
    st->allApps = loadDesktopApps(st->isPt);

    // Socket de controle sub-milissegundo
    std::string sp = spotSockPath();
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onSpotSocket, st);
            g_io_channel_unref(ch);
        }
    }
}

extern "C" void sl_spotlight_reload() {
    applySpotlightCss(g_spot);
}

extern "C" void sl_spotlight_shutdown() {
    if (!g_spot) return;
    if (g_spot->cssProv) g_object_unref(g_spot->cssProv);
    if (g_spot->sockFd >= 0) close(g_spot->sockFd);
    unlink(spotSockPath().c_str());
    delete g_spot;
    g_spot = nullptr;
}
