// Snow Leopard Modernized — Native C++17 Interactive Desktop Icons & Context Menus
// Direct C++ port of snowleopard-desktop.py inside the unified snowleopard-shell daemon.

#include "shell.hpp"

#include <gio/gio.h>
#include <gtk4-layer-shell.h>
#include <pango/pango.h>

namespace {

using namespace sl;

struct DesktopState {
    GtkWindow*      window      = nullptr;
    GtkWidget*      root        = nullptr;
    GtkFlowBox*     flow        = nullptr;
    GtkWidget*      selectedBtn = nullptr;
    GtkIconTheme*   theme       = nullptr;
    GtkCssProvider* cssProv     = nullptr;
    GFileMonitor*   monitor     = nullptr;
    fs::path        desktopDir;
    std::map<std::string, std::string> loc;
    int             sockFd      = -1;
};

static DesktopState* g_desk = nullptr;

static const char* DESKTOP_CSS = R"CSS(
window.desktop-win {
    background: transparent;
    font-family: "Inter", sans-serif;
}
.desktop-grid {
    padding: 18px 22px;
}
button.desk-item {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 12px;
    padding: 8px 6px;
    min-width: 92px;
    transition: background 120ms ease;
}
button.desk-item:hover {
    background: rgba(255, 255, 255, 0.16);
    border-color: rgba(255, 255, 255, 0.28);
}
button.desk-item.selected {
    background: rgba(32, 128, 235, 0.34);
    border-color: rgba(120, 195, 255, 0.72);
}
.desk-label {
    color: #ffffff;
    font-size: 12px;
    font-weight: 600;
    text-shadow: 0 1px 4px rgba(0, 0, 0, 0.92), 0 0 2px rgba(0, 0, 0, 0.85);
}
popover.desk-popover > contents {
    background: linear-gradient(to bottom, rgba(44, 48, 58, 0.94), rgba(26, 29, 36, 0.94));
    border: 1px solid rgba(255, 255, 255, 0.18);
    border-radius: 11px;
    padding: 4px;
    color: #edf1f8;
    box-shadow: 0 14px 34px rgba(0, 0, 0, 0.50);
}
button.desk-ctx-item {
    background: transparent;
    border: none;
    border-radius: 6px;
    padding: 5px 12px;
    color: #edf1f8;
    font-size: 12.5px;
    font-weight: 500;
}
button.desk-ctx-item:hover {
    background: linear-gradient(to bottom, #54aefb, #2080eb);
    color: #ffffff;
}
button.desk-ctx-item.danger:hover {
    background: linear-gradient(to bottom, #ff7b72, #e03e36);
}
separator.desk-sep {
    background: rgba(255, 255, 255, 0.14);
    min-height: 1px;
    margin: 4px 6px;
}
.desk-prompt-box {
    padding: 10px 12px;
    min-width: 240px;
}
entry.desk-entry {
    background: rgba(20, 23, 30, 0.85);
    border: 1px solid rgba(255, 255, 255, 0.24);
    border-radius: 7px;
    color: #ffffff;
    padding: 5px 10px;
}
)CSS";

static std::string tr(DesktopState* st, const std::string& key, const std::string& def) {
    auto it = st->loc.find(key);
    return (it != st->loc.end() && !it->second.empty()) ? it->second : def;
}

static fs::path resolveDesktopDir() {
    std::string home = homeDir();
    std::error_code ec;
    const char* xdg = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
    if (xdg && xdg[0] != '\0' && std::string(xdg) != home && fs::is_directory(xdg, ec)) {
        return fs::path(xdg);
    }
    fs::path pt = fs::path(home) / "Área de Trabalho";
    if (fs::is_directory(pt, ec)) return pt;
    fs::path en = fs::path(home) / "Desktop";
    if (fs::is_directory(en, ec)) return en;
    fs::create_directories(en, ec);
    return en;
}

static void refreshItems(DesktopState* st);

static void openPath(const fs::path& p) {
    std::error_code ec;
    if (fs::is_directory(p, ec)) {
        spawnArgv({"thunar", p.string()});
    } else {
        spawnArgv({"xdg-open", p.string()});
    }
}

static void createFolder(DesktopState* st, const std::string& name) {
    std::error_code ec;
    fs::path target = st->desktopDir / name;
    int idx = 2;
    while (fs::exists(target, ec)) {
        target = st->desktopDir / (name + " (" + std::to_string(idx++) + ")");
    }
    fs::create_directories(target, ec);
    refreshItems(st);
}

static void renameItem(DesktopState* st, const fs::path& p, const std::string& newName) {
    std::error_code ec;
    fs::path dst = p.parent_path() / newName;
    if (dst != p && !fs::exists(dst, ec)) {
        fs::rename(p, dst, ec);
        refreshItems(st);
    }
}

static void showPromptName(DesktopState* st, const std::string& title, const std::string& initial,
                           std::function<void(const std::string&)> onOk,
                           double x, double y, GtkWidget* anchor) {
    GtkWidget* pop = gtk_popover_new();
    gtk_widget_add_css_class(pop, "desk-popover");
    if (anchor) {
        gtk_widget_set_parent(pop, anchor);
    } else {
        gtk_widget_set_parent(pop, st->root);
        GdkRectangle rect{static_cast<int>(x), static_cast<int>(y), 1, 1};
        gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    }

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(box, "desk-prompt-box");
    GtkWidget* lbl = gtk_label_new(title.c_str());
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_append(GTK_BOX(box), lbl);

    GtkWidget* ent = gtk_entry_new();
    gtk_widget_add_css_class(ent, "desk-entry");
    gtk_editable_set_text(GTK_EDITABLE(ent), initial.c_str());
    gtk_box_append(GTK_BOX(box), ent);

    GtkWidget* okBtn = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(okBtn, "desk-ctx-item");
    gtk_box_append(GTK_BOX(box), okBtn);

    struct PromptCtx {
        GtkWidget* pop;
        GtkWidget* ent;
        std::function<void(const std::string&)> fn;
    };
    auto* ctx = new PromptCtx{pop, ent, std::move(onOk)};

    auto submitCb = +[](GtkWidget*, gpointer d) {
        auto* c = static_cast<PromptCtx*>(d);
        const char* raw = gtk_editable_get_text(GTK_EDITABLE(c->ent));
        std::string val = raw ? raw : "";
        while (!val.empty() && std::isspace(static_cast<unsigned char>(val.front()))) val.erase(val.begin());
        while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back()))) val.pop_back();
        gtk_popover_popdown(GTK_POPOVER(c->pop));
        if (!val.empty() && c->fn) c->fn(val);
    };

    g_signal_connect(ent, "activate", G_CALLBACK(submitCb), ctx);
    g_signal_connect(okBtn, "clicked", G_CALLBACK(submitCb), ctx);
    g_signal_connect_data(
        pop, "closed",
        G_CALLBACK(+[](GtkPopover* p, gpointer) { gtk_widget_unparent(GTK_WIDGET(p)); }),
        ctx,
        +[](gpointer d, GClosure*) { delete static_cast<PromptCtx*>(d); },
        static_cast<GConnectFlags>(0));

    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_popover_popup(GTK_POPOVER(pop));
    gtk_widget_grab_focus(ent);
}

static void addCtxAction(GtkWidget* box, GtkWidget* pop, const std::string& lbl,
                         std::function<void()> cb, bool danger = false) {
    GtkWidget* b = gtk_button_new_with_label(lbl.c_str());
    gtk_widget_add_css_class(b, "desk-ctx-item");
    if (danger) gtk_widget_add_css_class(b, "danger");
    if (GtkWidget* ch = gtk_button_get_child(GTK_BUTTON(b)); ch && GTK_IS_LABEL(ch)) {
        gtk_widget_set_halign(ch, GTK_ALIGN_START);
    }
    struct ActCtx { GtkWidget* pop; std::function<void()> fn; };
    auto* ac = new ActCtx{pop, std::move(cb)};
    g_signal_connect_data(
        b, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            auto* c = static_cast<ActCtx*>(d);
            gtk_popover_popdown(GTK_POPOVER(c->pop));
            if (c->fn) c->fn();
        }),
        ac,
        +[](gpointer d, GClosure*) { delete static_cast<ActCtx*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(box), b);
}

static void openDesktopMenu(DesktopState* st, double x, double y) {
    GtkWidget* pop = gtk_popover_new();
    gtk_widget_add_css_class(pop, "desk-popover");
    gtk_widget_set_parent(pop, st->root);
    GdkRectangle rect{static_cast<int>(x), static_cast<int>(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    addCtxAction(box, pop, tr(st, "desktop.new_folder", "Nova Pasta"), [st, x, y]() {
        showPromptName(st,
                       tr(st, "desktop.folder_prompt", "Nome da Nova Pasta"),
                       tr(st, "desktop.default_folder", "Nova Pasta"),
                       [st](const std::string& nm) { createFolder(st, nm); },
                       x, y, nullptr);
    });
    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep, "desk-sep");
    gtk_box_append(GTK_BOX(box), sep);
    addCtxAction(box, pop, tr(st, "desktop.open_files", "Abrir nos Arquivos"), [st]() {
        openPath(st->desktopDir);
    });
    addCtxAction(box, pop, tr(st, "desktop.open_terminal", "Abrir Terminal Aqui"), [st]() {
        spawnArgv({"kitty", "--directory", st->desktopDir.string()});
    });
    addCtxAction(box, pop, tr(st, "desktop.change_wp", "Alterar Plano de Fundo..."), []() {
        spawnArgv({homeDir() + "/.local/bin/snowleopard-settings"});
    });
    addCtxAction(box, pop, tr(st, "desktop.refresh", "Atualizar"), [st]() {
        refreshItems(st);
    });

    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover* p, gpointer) {
        gtk_widget_unparent(GTK_WIDGET(p));
    }), nullptr);
    gtk_popover_popup(GTK_POPOVER(pop));
}

static void openItemMenu(DesktopState* st, GtkWidget* anchor, const fs::path& p) {
    GtkWidget* pop = gtk_popover_new();
    gtk_widget_add_css_class(pop, "desk-popover");
    gtk_widget_set_parent(pop, anchor);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    addCtxAction(box, pop, tr(st, "desktop.open", "Abrir"), [p]() { openPath(p); });
    addCtxAction(box, pop, tr(st, "desktop.rename", "Renomear"), [st, anchor, p]() {
        showPromptName(st,
                       tr(st, "desktop.rename", "Renomear"),
                       p.filename().string(),
                       [st, p](const std::string& nm) { renameItem(st, p, nm); },
                       0, 0, anchor);
    });
    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep, "desk-sep");
    gtk_box_append(GTK_BOX(box), sep);
    addCtxAction(box, pop, tr(st, "desktop.trash", "Mover para a Lixeira"), [p]() {
        spawnArgv({"gio", "trash", p.string()});
    }, true);

    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover* pp, gpointer) {
        gtk_widget_unparent(GTK_WIDGET(pp));
    }), nullptr);
    gtk_popover_popup(GTK_POPOVER(pop));
}

static GtkWidget* resolveItemIcon(DesktopState* st, const fs::path& p) {
    std::error_code ec;
    bool isDir = fs::is_directory(p, ec);
    std::vector<std::string> cands;
    if (isDir) {
        cands.push_back("folder");
    } else {
        gboolean uncertain = FALSE;
        gchar* ctype = g_content_type_guess(p.filename().string().c_str(), nullptr, 0, &uncertain);
        if (ctype) {
            GIcon* gicon = g_content_type_get_icon(ctype);
            if (gicon && G_IS_THEMED_ICON(gicon)) {
                const gchar* const* names = g_themed_icon_get_names(G_THEMED_ICON(gicon));
                if (names) {
                    for (int i = 0; names[i]; ++i) cands.push_back(names[i]);
                }
            }
            if (gicon) g_object_unref(gicon);
            g_free(ctype);
        }
        cands.push_back("text-x-generic");
        cands.push_back("application-octet-stream");
    }

    if (st->theme) {
        for (const auto& ic : cands) {
            if (gtk_icon_theme_has_icon(st->theme, ic.c_str())) {
                GtkIconPaintable* paint = gtk_icon_theme_lookup_icon(
                    st->theme, ic.c_str(), nullptr, 64, 2, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0));
                if (paint) {
                    GtkWidget* img = gtk_image_new_from_paintable(GDK_PAINTABLE(paint));
                    gtk_image_set_pixel_size(GTK_IMAGE(img), 54);
                    g_object_unref(paint);
                    return img;
                }
            }
        }
    }
    GtkWidget* img = gtk_image_new_from_icon_name(isDir ? "folder" : "text-x-generic");
    gtk_image_set_pixel_size(GTK_IMAGE(img), 54);
    return img;
}

static void refreshItems(DesktopState* st) {
    if (!st || !st->flow) return;
    while (GtkWidget* ch = gtk_widget_get_first_child(GTK_WIDGET(st->flow))) {
        gtk_flow_box_remove(st->flow, ch);
    }
    st->selectedBtn = nullptr;

    std::error_code ec;
    if (!fs::is_directory(st->desktopDir, ec)) return;

    std::vector<fs::path> items;
    for (const auto& ent : fs::directory_iterator(st->desktopDir, ec)) {
        std::string nm = ent.path().filename().string();
        if (nm.empty() || nm[0] == '.') continue;
        items.push_back(ent.path());
    }
    std::sort(items.begin(), items.end(), [](const fs::path& a, const fs::path& b) {
        std::error_code e1, e2;
        bool da = fs::is_directory(a, e1);
        bool db = fs::is_directory(b, e2);
        if (da != db) return da > db;
        std::string sa = a.filename().string(), sb = b.filename().string();
        for (char& c : sa) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : sb) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return sa < sb;
    });

    for (const auto& p : items) {
        GtkWidget* btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "desk-item");

        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_halign(col, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(col), resolveItemIcon(st, p));

        GtkWidget* lbl = gtk_label_new(p.filename().string().c_str());
        gtk_widget_add_css_class(lbl, "desk-label");
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 13);
        gtk_label_set_lines(GTK_LABEL(lbl), 2);
        gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
        gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
        gtk_box_append(GTK_BOX(col), lbl);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        struct ItemCtx { DesktopState* st; GtkWidget* btn; fs::path path; };
        auto* lc = new ItemCtx{st, btn, p};
        GtkGesture* gLeft = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gLeft), 1);
        g_signal_connect_data(
            gLeft, "pressed",
            G_CALLBACK(+[](GtkGestureClick*, int nPress, double, double, gpointer d) {
                auto* c = static_cast<ItemCtx*>(d);
                if (c->st->selectedBtn && c->st->selectedBtn != c->btn) {
                    gtk_widget_remove_css_class(c->st->selectedBtn, "selected");
                }
                gtk_widget_add_css_class(c->btn, "selected");
                c->st->selectedBtn = c->btn;
                if (nPress >= 2) openPath(c->path);
            }),
            lc,
            +[](gpointer d, GClosure*) { delete static_cast<ItemCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(gLeft));

        auto* rc = new ItemCtx{st, btn, p};
        GtkGesture* gRight = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gRight), 3);
        g_signal_connect_data(
            gRight, "pressed",
            G_CALLBACK(+[](GtkGestureClick*, int, double, double, gpointer d) {
                auto* c = static_cast<ItemCtx*>(d);
                openItemMenu(c->st, c->btn, c->path);
            }),
            rc,
            +[](gpointer d, GClosure*) { delete static_cast<ItemCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(gRight));

        gtk_flow_box_append(st->flow, btn);
    }
}

static void reloadDesktop(DesktopState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->loc = loadLocaleMap(getLocaleCode(cfg));
    st->desktopDir = resolveDesktopDir();

    std::string themeName = cfg.value("icon_theme", "WhiteSur");
    bool dark = cfg.value("dark_mode", false);
    if (themeName == "WhiteSur") themeName = dark ? "WhiteSur-dark" : "WhiteSur-light";
    if (!st->theme) {
        st->theme = gtk_icon_theme_new();
        gtk_icon_theme_add_search_path(st->theme, (homeDir() + "/.local/share/icons").c_str());
        gtk_icon_theme_add_search_path(st->theme, "/usr/share/icons");
    }
    gtk_icon_theme_set_theme_name(st->theme, themeName.c_str());
    refreshItems(st);
}

static gboolean onDeskSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<DesktopState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    if (msg.rfind("reload", 0) == 0) reloadDesktop(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" void sl_desktop_init(GtkApplication* app) {
    g_desk = new DesktopState();
    auto* st = g_desk;

    st->cssProv = gtk_css_provider_new();
    gtk_css_provider_load_from_string(st->cssProv, DESKTOP_CSS);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);

    GtkWidget* win = gtk_application_window_new(app);
    st->window = GTK_WINDOW(win);
    gtk_window_set_title(st->window, "Desktop");
    gtk_widget_add_css_class(win, "desktop-win");
    gtk_window_set_decorated(st->window, FALSE);
    gtk_window_set_resizable(st->window, TRUE);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(st->window);
        gtk_layer_set_namespace(st->window, "snowleopard-desktop");
        gtk_layer_set_layer(st->window, GTK_LAYER_SHELL_LAYER_BACKGROUND);
        gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
        gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_TOP, 32);
        gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, 66);
        gtk_layer_set_exclusive_zone(st->window, -1);
        gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    }

    st->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(st->root, TRUE);
    gtk_widget_set_vexpand(st->root, TRUE);
    gtk_window_set_child(st->window, st->root);

    GtkWidget* fb = gtk_flow_box_new();
    st->flow = GTK_FLOW_BOX(fb);
    gtk_widget_add_css_class(fb, "desktop-grid");
    gtk_flow_box_set_selection_mode(st->flow, GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(st->flow, TRUE);
    gtk_flow_box_set_min_children_per_line(st->flow, 1);
    gtk_flow_box_set_max_children_per_line(st->flow, 14);
    gtk_flow_box_set_row_spacing(st->flow, 12);
    gtk_flow_box_set_column_spacing(st->flow, 12);
    gtk_widget_set_valign(fb, GTK_ALIGN_START);
    gtk_widget_set_halign(fb, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(st->root), fb);

    GtkGesture* bgLeft = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bgLeft), 1);
    g_signal_connect(bgLeft, "pressed", G_CALLBACK(+[](GtkGestureClick* g, int, double x, double y, gpointer d) {
        auto* s = static_cast<DesktopState*>(d);
        closeOtherPopovers("desktop");
        GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
        GtkWidget* cur = gtk_widget_pick(w, x, y, GTK_PICK_DEFAULT);
        while (cur) {
            if (GTK_IS_BUTTON(cur)) return;
            cur = gtk_widget_get_parent(cur);
        }
        if (s->selectedBtn) {
            gtk_widget_remove_css_class(s->selectedBtn, "selected");
            s->selectedBtn = nullptr;
        }
    }), st);
    gtk_widget_add_controller(st->root, GTK_EVENT_CONTROLLER(bgLeft));

    GtkGesture* bgRight = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bgRight), 3);
    g_signal_connect(bgRight, "pressed", G_CALLBACK(+[](GtkGestureClick* g, int, double x, double y, gpointer d) {
        auto* s = static_cast<DesktopState*>(d);
        closeOtherPopovers("desktop");
        GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
        GtkWidget* cur = gtk_widget_pick(w, x, y, GTK_PICK_DEFAULT);
        while (cur) {
            if (GTK_IS_BUTTON(cur)) return;
            cur = gtk_widget_get_parent(cur);
        }
        openDesktopMenu(s, x, y);
    }), st);
    gtk_widget_add_controller(st->root, GTK_EVENT_CONTROLLER(bgRight));

    reloadDesktop(st);

    GFile* gdir = g_file_new_for_path(st->desktopDir.c_str());
    st->monitor = g_file_monitor_directory(gdir, G_FILE_MONITOR_NONE, nullptr, nullptr);
    g_object_unref(gdir);
    if (st->monitor) {
        g_signal_connect(st->monitor, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer d) {
            refreshItems(static_cast<DesktopState*>(d));
        }), st);
    }

    std::string sp = runtimeDir() + "/snowleopard-desktop.sock";
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onDeskSocket, st);
            g_io_channel_unref(ch);
        }
    }

    gtk_window_present(st->window);
}

extern "C" void sl_desktop_reload() {
    reloadDesktop(g_desk);
}

extern "C" void sl_desktop_shutdown() {
    if (!g_desk) return;
    if (g_desk->monitor) g_object_unref(g_desk->monitor);
    if (g_desk->theme) g_object_unref(g_desk->theme);
    if (g_desk->sockFd >= 0) close(g_desk->sockFd);
    unlink((runtimeDir() + "/snowleopard-desktop.sock").c_str());
    delete g_desk;
    g_desk = nullptr;
}
