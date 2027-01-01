#pragma once
// Snow Leopard Modernized — Fonte Única de Estilo e Utilitários para Popovers
// Garante consistência visual absoluta (opacidade, grafite neutro puro R==G==B no modo escuro,
// bordas, sombras e detecção de blur_mode) entre todos os popovers do snowleopard-shell.

#include "shell.hpp"

#include <gtk4-layer-shell.h>

namespace sl {

inline const char* popoverCardBg(bool dark, bool blurOff) {
    if (dark) {
        return blurOff
            ? "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)"
            : "linear-gradient(to bottom, rgba(44, 44, 44, 0.72) 0%, rgba(30, 30, 30, 0.68) 100%)";
    }
    return blurOff
        ? "linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%)"
        : "linear-gradient(to bottom, rgba(246, 248, 252, 0.68) 0%, rgba(238, 242, 248, 0.62) 100%)";
}

inline const char* popoverCardBorder(bool dark, bool blurOff = false) {
    if (dark) return "rgba(255, 255, 255, 0.14)";
    return blurOff ? "rgba(0, 0, 0, 0.14)" : "rgba(255, 255, 255, 0.68)";
}

inline const char* popoverCardShadow(bool dark) {
    return dark
        ? "0 16px 38px rgba(0, 0, 0, 0.52), inset 0 1px 0 rgba(255, 255, 255, 0.12)"
        : "0 8px 24px rgba(0, 0, 0, 0.18), inset 0 1px 0 rgba(255, 255, 255, 0.72)";
}

inline bool isBlurOff(const json& cfg) {
    return cfg.value("blur_mode", std::string("static")) == "off";
}

inline std::string trimStr(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    return s.substr(i);
}

inline bool hasExecutable(const char* name) {
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) return false;
    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) continue;
        std::string full = dir + "/" + name;
        if (access(full.c_str(), X_OK) == 0) return true;
    }
    return false;
}

inline std::pair<int, std::string> runCmdStatus(const std::string& cmd) {
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return {-1, ""};
    std::string out;
    char buf[1024];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    int st = pclose(fp);
    int rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    return {rc, out};
}

inline std::string runCmdOut(const std::string& cmd) {
    return trimStr(runCmdStatus(cmd).second);
}

inline void signalWaybarRt(int rtOffset) {
    spawnDetached("pkill -RTMIN+" + std::to_string(rtOffset) + " waybar 2>/dev/null || true");
}

inline GdkMonitor* activeMonitorForPopover() {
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

// Configura janela overlay fullscreen transparente com namespace "snowleopard-popover"
// (captura clique fora para fechar, mantém blur no compositor e posiciona o card).
inline GtkWidget* initPopoverOverlayWindow(
    GtkApplication* app,
    const char* winCssClass,
    const char* cardCssClass,
    int marginTop,
    int marginEnd,
    GtkWidget** outCard)
{
    GtkWidget* w = gtk_application_window_new(app);
    GtkWindow* win = GTK_WINDOW(w);
    gtk_window_set_decorated(win, FALSE);
    gtk_window_set_resizable(win, TRUE);
    gtk_widget_add_css_class(w, winCssClass);

    gtk_layer_init_for_window(win);
    gtk_layer_set_namespace(win, "snowleopard-popover");
    gtk_layer_set_layer(win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(win, GTK_LAYER_SHELL_EDGE_TOP, 30);
    gtk_layer_set_exclusive_zone(win, -1);
    gtk_layer_set_keyboard_mode(win, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    GtkWidget* backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(backdrop, TRUE);
    gtk_widget_set_vexpand(backdrop, TRUE);
    gtk_window_set_child(win, backdrop);

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, cardCssClass);
    gtk_widget_set_halign(card, GTK_ALIGN_END);
    gtk_widget_set_valign(card, GTK_ALIGN_START);
    gtk_widget_set_margin_top(card, marginTop);
    gtk_widget_set_margin_end(card, marginEnd);
    gtk_box_append(GTK_BOX(backdrop), card);

    if (outCard) *outCard = card;
    return w;
}

inline int bindPopoverSocket(const std::string& sockPath, GIOFunc cb, gpointer userData) {
    unlink(sockPath.c_str());
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sockPath.c_str(), sizeof(addr.sun_path) - 1);
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
        GIOChannel* ch = g_io_channel_unix_new(fd);
        g_io_add_watch(ch, G_IO_IN, cb, userData);
        g_io_channel_unref(ch);
        return fd;
    }
    close(fd);
    return -1;
}

} // namespace sl
