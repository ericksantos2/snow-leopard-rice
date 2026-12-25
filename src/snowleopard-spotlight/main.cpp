// Snow Leopard Modernized — Native C++23 macOS Spotlight Launcher (GTK4 + LayerShell)

#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

struct DesktopApp {
    std::string name;
    std::string desc;
    std::string keywords;
    std::string icon;
    std::string exec;
    bool        terminal = false;
};

static std::string g_pidFile;
static bool        g_isPt = true;

static std::string toLower(const std::string& s) {
    std::string out = s;
    for (auto& ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
        return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string stripFieldCodes(const std::string& execStr) {
    std::string out;
    out.reserve(execStr.size());
    for (size_t i = 0; i < execStr.size(); ++i) {
        if (execStr[i] == '%' && i + 1 < execStr.size()) {
            char nxt = execStr[i + 1];
            if (nxt == '%') {
                out.push_back('%');
            }
            ++i;
            continue;
        }
        out.push_back(execStr[i]);
    }
    return trim(out);
}

static std::vector<DesktopApp> loadDesktopApps() {
    const char* homeEnv = std::getenv("HOME");
    std::string home    = homeEnv ? homeEnv : "";

    std::vector<std::string> dirs = {
        home + "/.local/share/applications",
        "/usr/local/share/applications",
        "/usr/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        home + "/.local/share/flatpak/exports/share/applications",
    };

    std::set<std::string>   seenFiles;
    std::set<std::string>   seenNames;
    std::vector<DesktopApp> apps;

    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
            continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec))
                continue;
            const auto path = entry.path();
            if (path.extension() != ".desktop")
                continue;
            const std::string fname = path.filename().string();
            if (!seenFiles.insert(fname).second)
                continue;

            std::ifstream in(path);
            if (!in)
                continue;

            bool        inMain = false;
            std::string type, noDisplay, hidden, terminal;
            std::string name, namePtBr, namePt;
            std::string desc, descPtBr, gen, genPtBr;
            std::string keywords, icon, exec;

            std::string line;
            while (std::getline(in, line)) {
                line = trim(line);
                if (line.empty() || line[0] == '#')
                    continue;
                if (line[0] == '[') {
                    inMain = (line == "[Desktop Entry]");
                    continue;
                }
                if (!inMain)
                    continue;
                auto eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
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

            if (type != "Application")
                continue;
            if (toLower(noDisplay) == "true" || toLower(hidden) == "true")
                continue;

            std::string finalName = !namePtBr.empty() ? namePtBr : (!namePt.empty() ? namePt : name);
            if (finalName.empty() || exec.empty())
                continue;
            if (!seenNames.insert(toLower(finalName)).second)
                continue;

            std::string finalDesc = !descPtBr.empty() ? descPtBr
                                  : !genPtBr.empty()  ? genPtBr
                                  : !desc.empty()     ? desc
                                                      : gen;

            apps.push_back(DesktopApp{
                .name     = finalName,
                .desc     = finalDesc,
                .keywords = keywords,
                .icon     = icon,
                .exec     = exec,
                .terminal = (toLower(terminal) == "true"),
            });
        }
    }

    std::sort(apps.begin(), apps.end(), [](const DesktopApp& a, const DesktopApp& b) {
        return toLower(a.name) < toLower(b.name);
    });
    return apps;
}

static int scoreApp(const DesktopApp& app, const std::string& q) {
    if (q.empty())
        return 10;
    const std::string nl = toLower(app.name);
    const std::string dl = toLower(app.desc);
    const std::string kl = toLower(app.keywords);
    if (nl == q) return 100;
    if (nl.rfind(q, 0) == 0) return 80;
    if (nl.find(q) != std::string::npos) return 60;
    if (kl.find(q) != std::string::npos) return 40;
    if (dl.find(q) != std::string::npos) return 25;

    // Fuzzy subsequence
    size_t qi = 0;
    for (char c : nl) {
        if (qi < q.size() && c == q[qi])
            ++qi;
    }
    if (qi == q.size())
        return 15;
    return 0;
}

static void launchDesktopApp(const DesktopApp& app) {
    std::string cmd = stripFieldCodes(app.exec);
    if (cmd.empty())
        return;

    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (app.terminal) {
            execlp("kitty", "kitty", "-e", "sh", "-c", cmd.c_str(), nullptr);
        } else {
            execl("/bin/sh", "sh", "-c", cmd.c_str(), nullptr);
        }
        _exit(127);
    }
}

static const char* CSS = R"CSS(
window.sl-spotlight-win {
    background-color: transparent;
    background-image: none;
    color: #161b24;
    font-family: "Inter", "JetBrainsMono Nerd Font", monospace;
}

box.spotlight-card {
    background-image: linear-gradient(
        to bottom,
        rgba(232, 238, 248, 0.78) 0%,
        rgba(210, 220, 235, 0.74) 100%
    );
    background-color: transparent;
    backdrop-filter: blur(28px);
    border-radius: 18px;
    border: 1px solid rgba(255, 255, 255, 0.78);
    box-shadow:
        0 18px 46px rgba(0, 0, 0, 0.34),
        inset 0 1px 0 rgba(255, 255, 255, 0.90),
        inset 0 -1px 0 rgba(30, 42, 62, 0.16);
    padding: 0;
}

box.search-header {
    padding: 13px 18px 12px 18px;
    background: rgba(252, 253, 255, 0.92);
    border-top-left-radius: 17px;
    border-top-right-radius: 17px;
    border-bottom: 1px solid rgba(30, 42, 62, 0.14);
}

label.search-icon {
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", monospace;
    font-size: 20px;
    color: #1e7ae6;
    margin-right: 10px;
}

entry.spotlight-entry,
entry.spotlight-entry:focus,
entry.spotlight-entry text {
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

entry.spotlight-entry text placeholder {
    color: rgba(35, 46, 66, 0.56);
}

box.results-wrap {
    padding: 10px 12px 8px 12px;
    background: transparent;
}

list.results-list {
    background-color: transparent;
    background-image: none;
    border: none;
}

list.results-list > row {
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

list.results-list > row:hover {
    background-color: #ffffff;
    border-color: rgba(30, 46, 72, 0.18);
    box-shadow: 0 4px 10px rgba(18, 28, 45, 0.12);
}

list.results-list > row:selected {
    background-color: transparent;
    background-image: linear-gradient(
        to bottom,
        #6bc2ff 0%,
        #3898f6 48%,
        #2080eb 52%,
        #4caafa 100%
    );
    border: 1px solid rgba(18, 84, 168, 0.55);
    box-shadow:
        inset 0 1px 0 rgba(255, 255, 255, 0.52),
        0 3px 10px rgba(24, 108, 215, 0.30);
}

label.app-name {
    font-size: 13.5px;
    font-weight: 700;
    color: #111622;
}

label.app-desc {
    font-size: 11.5px;
    font-weight: 500;
    color: #3b4659;
}

list.results-list > row:selected label.app-name {
    color: #ffffff;
    text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.25);
}

list.results-list > row:selected label.app-desc {
    color: rgba(255, 255, 255, 0.94);
}

image.app-icon {
    -gtk-icon-shadow: 0 2px 5px rgba(0, 0, 0, 0.20);
}

label.empty-label {
    font-size: 13px;
    font-weight: 600;
    color: #364152;
    padding: 18px 0;
}

box.spotlight-footer {
    padding: 7px 16px 8px 16px;
    border-top: 1px solid rgba(30, 42, 62, 0.12);
    background: rgba(244, 247, 253, 0.84);
    border-bottom-left-radius: 17px;
    border-bottom-right-radius: 17px;
}

label.footer-hint {
    font-size: 11px;
    font-weight: 600;
    color: #465368;
}
)CSS";

struct SpotlightState {
    GtkWindow*              window  = nullptr;
    GtkWidget*              card    = nullptr;
    GtkEntry*               entry   = nullptr;
    GtkListBox*             listbox = nullptr;
    GtkIconTheme*           theme   = nullptr;
    std::vector<DesktopApp> allApps;
    std::vector<DesktopApp> filtered;
};

static GtkWidget* makeIconWidget(GtkIconTheme* theme, const std::string& iconName) {
    GtkWidget* img = nullptr;
    std::error_code ec;
    if (!iconName.empty() && fs::is_regular_file(iconName, ec)) {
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

static void populateList(SpotlightState* st, const std::string& rawQuery) {
    std::string q = toLower(trim(rawQuery));

    std::vector<std::pair<int, const DesktopApp*>> scored;
    scored.reserve(st->allApps.size());
    for (const auto& a : st->allApps) {
        int s = scoreApp(a, q);
        if (s > 0)
            scored.emplace_back(s, &a);
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return toLower(a.second->name) < toLower(b.second->name);
    });

    st->filtered.clear();
    for (size_t i = 0; i < scored.size() && i < 7; ++i)
        st->filtered.push_back(*scored[i].second);

    while (GtkWidget* child = gtk_widget_get_first_child(GTK_WIDGET(st->listbox)))
        gtk_list_box_remove(st->listbox, child);

    if (st->filtered.empty()) {
        GtkWidget* lbl = gtk_label_new(g_isPt ? "Nenhum aplicativo encontrado" : "No applications found");
        gtk_widget_add_css_class(lbl, "empty-label");
        gtk_list_box_append(st->listbox, lbl);
        return;
    }

    for (const auto& app : st->filtered) {
        GtkWidget* row  = gtk_list_box_row_new();
        GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_valign(hbox, GTK_ALIGN_CENTER);

        gtk_box_append(GTK_BOX(hbox), makeIconWidget(st->theme, app.icon));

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

static void activateSelected(SpotlightState* st) {
    GtkListBoxRow* row = gtk_list_box_get_selected_row(st->listbox);
    if (!row)
        return;
    int idx = gtk_list_box_row_get_index(row);
    if (idx >= 0 && static_cast<size_t>(idx) < st->filtered.size()) {
        DesktopApp chosen = st->filtered[idx];
        gtk_window_close(st->window);
        launchDesktopApp(chosen);
    }
}

static void onRowActivated(GtkListBox*, GtkListBoxRow* row, gpointer userData) {
    auto* st = static_cast<SpotlightState*>(userData);
    if (!row)
        return;
    int idx = gtk_list_box_row_get_index(row);
    if (idx >= 0 && static_cast<size_t>(idx) < st->filtered.size()) {
        DesktopApp chosen = st->filtered[idx];
        gtk_window_close(st->window);
        launchDesktopApp(chosen);
    }
}

static void onEntryChanged(GtkEditable* editable, gpointer userData) {
    auto* st = static_cast<SpotlightState*>(userData);
    const char* txt = gtk_editable_get_text(editable);
    populateList(st, txt ? txt : "");
}

static void onEntryActivate(GtkEntry*, gpointer userData) {
    activateSelected(static_cast<SpotlightState*>(userData));
}

static gboolean onKeyPressed(GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer userData) {
    auto* st = static_cast<SpotlightState*>(userData);
    if (keyval == GDK_KEY_Escape) {
        gtk_window_close(st->window);
        return TRUE;
    }
    if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up) {
        if (st->filtered.empty())
            return TRUE;
        GtkListBoxRow* cur = gtk_list_box_get_selected_row(st->listbox);
        int idx = cur ? gtk_list_box_row_get_index(cur) : 0;
        int delta = (keyval == GDK_KEY_Down) ? 1 : -1;
        int nxt = std::clamp(idx + delta, 0, static_cast<int>(st->filtered.size()) - 1);
        if (GtkListBoxRow* r = gtk_list_box_get_row_at_index(st->listbox, nxt))
            gtk_list_box_select_row(st->listbox, r);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        activateSelected(st);
        return TRUE;
    }
    return FALSE;
}

static void onBackdropPressed(GtkGestureClick*, gint, gdouble x, gdouble y, gpointer userData) {
    auto* st = static_cast<SpotlightState*>(userData);
    GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(st->window), x, y, GTK_PICK_DEFAULT);
    bool inside = (picked == st->card) || (picked && gtk_widget_is_ancestor(picked, st->card));
    if (!inside)
        gtk_window_close(st->window);
}

struct SpotlightSettings {
    bool        darkMode = false;
    std::string accent   = "#2080eb";
    bool        isPt     = true;
};

static std::string extractJsonString(const std::string& content, const std::string& key, const std::string& defVal) {
    auto pos = content.find("\"" + key + "\"");
    if (pos == std::string::npos) return defVal;
    auto colon = content.find(':', pos);
    if (colon == std::string::npos) return defVal;
    auto q1 = content.find('"', colon + 1);
    if (q1 == std::string::npos) return defVal;
    auto q2 = content.find('"', q1 + 1);
    if (q2 == std::string::npos) return defVal;
    return content.substr(q1 + 1, q2 - q1 - 1);
}

static SpotlightSettings loadSpotlightSettings() {
    SpotlightSettings s;
    const char* home = std::getenv("HOME");
    if (!home) return s;
    std::ifstream in(std::string(home) + "/.config/snowleopard/settings.json");
    if (!in) return s;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto pos = content.find("\"dark_mode\"");
    if (pos != std::string::npos) {
        auto colon = content.find(':', pos);
        if (colon != std::string::npos) {
            auto tpos = content.find("true", colon);
            auto fpos = content.find("false", colon);
            s.darkMode = tpos != std::string::npos && (fpos == std::string::npos || tpos < fpos);
        }
    }
    std::string acc = extractJsonString(content, "accent_color", "#2080eb");
    if (acc.size() == 7 && acc[0] == '#') s.accent = acc;
    std::string lang = extractJsonString(content, "language", "auto");
    if (lang == "en_US") {
        s.isPt = false;
    } else if (lang == "pt_BR") {
        s.isPt = true;
    } else {
        const char* envLang = std::getenv("LANG");
        s.isPt = envLang && std::string(envLang).rfind("pt", 0) == 0;
    }
    return s;
}

static std::string buildAccentCss(const std::string& hex) {
    int r = 32, g = 128, b = 235;
    if (hex.size() == 7 && hex[0] == '#') {
        sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    }
    auto mix = [](int c, int target, double f) {
        return std::clamp(int(c + (target - c) * f), 0, 255);
    };
    char light[16], mid[16], base[16], dark[16];
    snprintf(light, sizeof(light), "#%02x%02x%02x", mix(r, 255, 0.34), mix(g, 255, 0.34), mix(b, 255, 0.34));
    snprintf(mid, sizeof(mid), "#%02x%02x%02x", mix(r, 255, 0.14), mix(g, 255, 0.14), mix(b, 255, 0.14));
    snprintf(base, sizeof(base), "#%02x%02x%02x", r, g, b);
    snprintf(dark, sizeof(dark), "#%02x%02x%02x", mix(r, 0, 0.18), mix(g, 0, 0.18), mix(b, 0, 0.18));
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "label.search-icon { color: %s; }\n"
        "list.results-list > row:selected {\n"
        "    background-color: transparent;\n"
        "    background-image: linear-gradient(to bottom, %s 0%%, %s 48%%, %s 52%%, %s 100%%);\n"
        "    border: 1px solid rgba(%d, %d, %d, 0.55);\n"
        "    box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.45), 0 2px 8px rgba(%d, %d, %d, 0.34);\n"
        "}\n",
        base, light, mid, base, dark, r, g, b, r, g, b);
    return std::string(buf);
}

static const char* CSS_DARK_OVERRIDES = R"CSS(
window.sl-spotlight-win { color: #f0f0f0; }
box.spotlight-card {
    background-image: linear-gradient(to bottom, rgba(34, 34, 34, 0.86) 0%, rgba(20, 20, 20, 0.84) 100%);
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 16px 40px rgba(0, 0, 0, 0.56), inset 0 1px 0 rgba(255, 255, 255, 0.12);
}
box.search-header {
    background: rgba(40, 40, 40, 0.92);
    border-bottom: 1px solid rgba(255, 255, 255, 0.12);
}
label.search-icon { color: #5eb8ff; }
entry.spotlight-entry, entry.spotlight-entry text { color: #f4f4f4; }
entry.spotlight-entry text placeholder { color: rgba(210, 210, 210, 0.55); }
list.results-list > row {
    background-color: rgba(44, 44, 44, 0.94);
    border: 1px solid rgba(255, 255, 255, 0.11);
    box-shadow: 0 2px 8px rgba(0, 0, 0, 0.30), inset 0 1px 0 rgba(255, 255, 255, 0.06);
}
list.results-list > row:hover {
    background-color: rgba(58, 58, 58, 0.98);
    border-color: rgba(255, 255, 255, 0.20);
}
label.app-name { color: #f4f4f4; }
label.app-desc { color: #bebebe; }
label.empty-label { color: #bebebe; }
box.spotlight-footer {
    background: rgba(30, 30, 30, 0.90);
    border-top: 1px solid rgba(255, 255, 255, 0.10);
}
label.footer-hint { color: #a8a8a8; }
)CSS";

static void onActivate(GtkApplication* app, gpointer userData) {
    auto* st = static_cast<SpotlightState*>(userData);

    SpotlightSettings scfg = loadSpotlightSettings();
    g_isPt = scfg.isPt;
    GdkDisplay* display = gdk_display_get_default();
    GtkCssProvider* provider = gtk_css_provider_new();
    std::string finalCss = CSS;
    if (scfg.darkMode) {
        finalCss += "\n";
        finalCss += CSS_DARK_OVERRIDES;
    }
    finalCss += "\n" + buildAccentCss(scfg.accent);
    gtk_css_provider_load_from_string(provider, finalCss.c_str());
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_unref(provider);

    st->theme = gtk_icon_theme_get_for_display(display);
    const char* homeEnv = std::getenv("HOME");
    std::string home    = homeEnv ? homeEnv : "";
    for (const auto& p : {std::string("/var/lib/flatpak/exports/share/icons"), std::string("/usr/share/pixmaps"), home + "/.local/share/icons"}) {
        std::error_code ec;
        if (fs::is_directory(p, ec))
            gtk_icon_theme_add_search_path(st->theme, p.c_str());
    }

    GtkWidget* win = gtk_application_window_new(app);
    st->window     = GTK_WINDOW(win);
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
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(onKeyPressed), st);
    gtk_widget_add_controller(win, keyCtrl);

    GtkGesture* clickCtrl = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(clickCtrl), 0);
    g_signal_connect(clickCtrl, "pressed", G_CALLBACK(onBackdropPressed), st);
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

    // Search header
    GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(header, "search-header");
    GtkWidget* iconLbl = gtk_label_new("󰍉");
    gtk_widget_add_css_class(iconLbl, "search-icon");
    gtk_box_append(GTK_BOX(header), iconLbl);

    GtkWidget* entry = gtk_entry_new();
    st->entry        = GTK_ENTRY(entry);
    gtk_widget_add_css_class(entry, "spotlight-entry");
    gtk_entry_set_placeholder_text(st->entry, g_isPt ? "Busca no Spotlight..." : "Spotlight Search...");
    gtk_widget_set_hexpand(entry, TRUE);
    g_signal_connect(entry, "changed", G_CALLBACK(onEntryChanged), st);
    g_signal_connect(entry, "activate", G_CALLBACK(onEntryActivate), st);
    gtk_box_append(GTK_BOX(header), entry);
    gtk_box_append(GTK_BOX(st->card), header);

    // Results list
    GtkWidget* resWrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(resWrap, "results-wrap");

    GtkWidget* lb = gtk_list_box_new();
    st->listbox   = GTK_LIST_BOX(lb);
    gtk_widget_add_css_class(lb, "results-list");
    gtk_list_box_set_selection_mode(st->listbox, GTK_SELECTION_SINGLE);
    g_signal_connect(lb, "row-activated", G_CALLBACK(onRowActivated), st);
    gtk_box_append(GTK_BOX(resWrap), lb);
    gtk_box_append(GTK_BOX(st->card), resWrap);

    // Subtle footer hint
    GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(footer, "spotlight-footer");
    GtkWidget* hint = gtk_label_new(g_isPt ? "↵ Abrir    ↑↓ Navegar    Esc Fechar" : "↵ Open    ↑↓ Navigate    Esc Close");
    gtk_widget_add_css_class(hint, "footer-hint");
    gtk_widget_set_hexpand(hint, TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 1.0f);
    gtk_box_append(GTK_BOX(footer), hint);
    gtk_box_append(GTK_BOX(st->card), footer);

    st->allApps = loadDesktopApps();
    populateList(st, "");

    gtk_window_present(st->window);
    gtk_widget_grab_focus(entry);
}

static bool toggleExisting() {
    std::ifstream in(g_pidFile);
    if (!in)
        return false;
    pid_t oldPid = 0;
    in >> oldPid;
    in.close();
    if (oldPid > 0 && oldPid != getpid()) {
        if (kill(oldPid, SIGTERM) == 0) {
            std::remove(g_pidFile.c_str());
            return true;
        }
    }
    std::remove(g_pidFile.c_str());
    return false;
}

static void cleanupPid(int) {
    std::remove(g_pidFile.c_str());
    _exit(0);
}

int main(int argc, char** argv) {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    g_pidFile      = std::string(rt ? rt : "/tmp") + "/snowleopard-spotlight.pid";

    if (toggleExisting())
        return 0;

    {
        std::ofstream out(g_pidFile);
        if (out)
            out << getpid();
    }
    std::signal(SIGTERM, cleanupPid);
    std::signal(SIGINT, cleanupPid);

    SpotlightState st;
    GtkApplication* app = gtk_application_new("com.snowleopard.spotlight", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), &st);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);

    std::remove(g_pidFile.c_str());
    return status;
}
