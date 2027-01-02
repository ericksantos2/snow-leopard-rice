// Snow Leopard Modernized — Unified Native C++17 GTK4 Shell Daemon (snowleopard-shell)
// Hosts Wallpaper, Dock, Launchpad, Downloads Fan, Mission Control, Desktop, Scale Spaces,
// Notification Center (D-Bus), and Audio Mixer Guard inside ONE single GTK4 GPU context!
//
// Also acts as a sub-millisecond multi-call CLI client when invoked via symlinks or flags:
//   snowleopard-wallpaper <img_path>        -> hot-swaps wallpaper live via socket
//   snowleopard-launchpad --toggle|--close  -> toggles Launchpad (< 0.3ms)
//   snowleopard-downloads-fan --toggle [X]  -> toggles Downloads Fan (< 0.3ms)
//   snowleopard-mission-control --toggle    -> toggles Mission Control (< 0.3ms)
//   snowleopard-notifications --toggle      -> toggles Notification Center (< 0.3ms)
//   snowleopard-dock --reload               -> reloads Dock (< 0.3ms)
//   snowleopard-shell --reload              -> hot-reloads ALL modules (< 0.3ms)

#include "shell.hpp"

#include <fcntl.h>
#include <glib-unix.h>

namespace {

using namespace sl;

static int g_shellSockFd = -1;
static bool g_isPrimaryInstance = false;
static std::string g_initialWallpaper;

static std::string shellSockPath() {
    return runtimeDir() + "/snowleopard-shell.sock";
}

static std::string baseName(const char* p) {
    if (!p) return "";
    const char* slash = std::strrchr(p, '/');
    return slash ? std::string(slash + 1) : std::string(p);
}

static void writePidFiles() {
    std::string rt = runtimeDir();
    pid_t pid = getpid();
    for (const char* f : {
             "snowleopard-shell.pid",
             "snowleopard-dock.pid",
             "snowleopard-desktop.pid",
             "snowleopard-notifications.pid"}) {
        std::ofstream out(rt + "/" + f);
        out << pid << "\n";
    }
}

static void removePidFiles() {
    std::string rt = runtimeDir();
    for (const char* f : {
             "snowleopard-shell.pid",
             "snowleopard-dock.pid",
             "snowleopard-desktop.pid",
             "snowleopard-notifications.pid"}) {
        unlink((rt + "/" + f).c_str());
    }
}

static void reloadAllModules() {
    json cfg = loadSettingsJson();
    applyProcessLocale(cfg);
    sl_wallpaper_reload();
    sl_dock_reload();
    sl_launchpad_reload();
    sl_mission_control_reload();
    sl_desktop_reload();
    sl_scale_spaces_reload();
    sl_notifications_reload();
    sl_osd_reload();
    sl_barmenu_reload();
    sl_clipboard_reload();
    sl_battery_reload();
    sl_spotlight_reload();
    sl_wifi_reload();
    sl_bluetooth_reload();
    sl_calendar_reload();
    sl_volume_reload();
}

static gboolean onSigusr1(gpointer) {
    sl_notifications_toggle();
    return G_SOURCE_CONTINUE;
}

static gboolean onSigusr2(gpointer) {
    reloadAllModules();
    return G_SOURCE_CONTINUE;
}

static gboolean onShellSocket(GIOChannel*, GIOCondition, gpointer) {
    char buf[2048];
    ssize_t n = recv(g_shellSockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' '))
        msg.pop_back();

    if (msg.rfind("wallpaper:", 0) == 0) {
        std::string wp = msg.substr(10);
        sl_wallpaper_set(wp.c_str());
    } else if (msg == "wallpaper-next") {
        sl_wallpaper_next();
    } else if (msg == "wallpaper-reload") {
        sl_wallpaper_reload();
    } else if (msg == "reload") {
        reloadAllModules();
    } else if (msg == "toggle-nc") {
        sl_notifications_toggle();
    } else if (msg == "quit") {
        if (GApplication* app = g_application_get_default()) {
            g_application_quit(app);
        }
    }
    return G_SOURCE_CONTINUE;
}

static void onActivate(GtkApplication* app, gpointer) {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;
    g_isPrimaryInstance = true;

    g_application_hold(G_APPLICATION(app));
    writePidFiles();
    g_unix_signal_add(SIGUSR1, onSigusr1, nullptr);
    g_unix_signal_add(SIGUSR2, onSigusr2, nullptr);

    // Bind shell control socket
    std::string sp = shellSockPath();
    unlink(sp.c_str());
    g_shellSockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (g_shellSockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(g_shellSockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(g_shellSockFd);
            g_io_add_watch(ch, G_IO_IN, onShellSocket, nullptr);
            g_io_channel_unref(ch);
        }
    }

    // Initialize all modules inside ONE shared GTK4 GPU context!
    sl_wallpaper_init(app, g_initialWallpaper.empty() ? nullptr : g_initialWallpaper.c_str());
    sl_desktop_init(app);
    sl_dock_init(app);
    sl_launchpad_init(app);
    sl_downloads_fan_init(app);
    sl_mission_control_init(app);
    sl_scale_spaces_init(app);
    sl_notifications_init(app);
    sl_osd_init(app);
    sl_barmenu_init(app);
    sl_clipboard_init(app);
    sl_battery_init(app);
    sl_spotlight_init(app);
    sl_wifi_init(app);
    sl_bluetooth_init(app);
    sl_calendar_init(app);
    sl_volume_init(app);
    sl_audio_guard_start();
}

// Fast sub-millisecond client dispatch BEFORE initializing GTK!
static int tryFastClientDispatch(int argc, char** argv) {
    std::string prog = baseName(argv[0]);
    std::string rt = runtimeDir();

    auto hasFlag = [&](const char* f) {
        for (int i = 1; i < argc; ++i)
            if (std::strcmp(argv[i], f) == 0) return true;
        return false;
    };

    // 1. Multi-call symlink dispatch
    if (prog == "snowleopard-launchpad") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-launchpad.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-launchpad.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-launchpad.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-downloads-fan") {
        if (hasFlag("--close")) { sendDgram(rt + "/snowleopard-downloads-fan.sock", "close"); return 0; }
        std::string msg = "toggle";
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--toggle") == 0 && i + 1 < argc) {
                msg += " ";
                msg += argv[i + 1];
                break;
            }
        }
        sendDgram(rt + "/snowleopard-downloads-fan.sock", msg);
        return 0;
    }
    if (prog == "snowleopard-mission-control") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-mc.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-mc.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-mc.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-notifications") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-nc.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-nc.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-nc.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-wallpaper") {
        if (argc >= 2 && argv[1][0] != '-') {
            if (sendDgram(shellSockPath(), std::string("wallpaper:") + argv[1])) return 0;
            g_initialWallpaper = argv[1];
            return -1; // shell not running yet; start daemon with this wallpaper
        }
        return 0;
    }
    if (prog == "snowleopard-dock") {
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-dock.sock", "reload"); return 0; }
        // If shell is already alive, just reload dock instead of spawning duplicate daemon
        if (sendDgram(rt + "/snowleopard-dock.sock", "reload")) return 0;
        return -1;
    }
    if (prog == "snowleopard-desktop" || prog == "snowleopard-scale-spaces") {
        if (sendDgram(shellSockPath(), "reload")) return 0;
        return -1;
    }
    if (prog == "snowleopard-barmenu") {
        std::string kind = (argc >= 2) ? argv[1] : "arch";
        sendDgram(rt + "/snowleopard-barmenu.sock", kind);
        return 0;
    }
    if (prog == "snowleopard-clipboard") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-clipboard.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-clipboard.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-clipboard.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-battery") {
        if (argc >= 2 && std::strcmp(argv[1], "status") == 0) return sl_battery_cli_status();
        if (hasFlag("--status")) return sl_battery_cli_status();
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-battery.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-battery.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-battery.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-spotlight") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-spotlight.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-spotlight.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-spotlight.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-wifi") {
        if (argc >= 2 && std::strcmp(argv[1], "status") == 0) return sl_wifi_cli_status();
        if (hasFlag("--status")) return sl_wifi_cli_status();
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-wifi.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-wifi.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-wifi.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-bluetooth") {
        if (argc >= 2 && std::strcmp(argv[1], "status") == 0) return sl_bluetooth_cli_status();
        if (hasFlag("--status")) return sl_bluetooth_cli_status();
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-bluetooth.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-bluetooth.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-bluetooth.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-calendar") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-calendar.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-calendar.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-calendar.sock", "toggle");
        return 0;
    }
    if (prog == "snowleopard-volume") {
        if (hasFlag("--close"))  { sendDgram(rt + "/snowleopard-volume.sock", "close");  return 0; }
        if (hasFlag("--reload")) { sendDgram(rt + "/snowleopard-volume.sock", "reload"); return 0; }
        sendDgram(rt + "/snowleopard-volume.sock", "toggle");
        return 0;
    }

    // 2. Direct snowleopard-shell CLI flags
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--reload") == 0) {
            return sendDgram(shellSockPath(), "reload") ? 0 : 1;
        }
        if (std::strcmp(argv[i], "--wallpaper") == 0 && i + 1 < argc) {
            if (sendDgram(shellSockPath(), std::string("wallpaper:") + argv[i + 1])) return 0;
            g_initialWallpaper = argv[i + 1];
            ++i;
        }
        if (std::strcmp(argv[i], "--toggle-notifications") == 0) {
            return sendDgram(rt + "/snowleopard-nc.sock", "toggle") ? 0 : 1;
        }
        if (std::strcmp(argv[i], "--toggle-launchpad") == 0) {
            return sendDgram(rt + "/snowleopard-launchpad.sock", "toggle") ? 0 : 1;
        }
        if (std::strcmp(argv[i], "--toggle-mission-control") == 0) {
            return sendDgram(rt + "/snowleopard-mc.sock", "toggle") ? 0 : 1;
        }
        if (std::strcmp(argv[i], "--minimize-all") == 0) {
            json views = wfIpcCall("window-rules/list-views");
            if (views.is_array()) {
                for (const auto& v : views) {
                    if (!v.is_object()) continue;
                    if (!v.value("mapped", false)) continue;
                    if (v.value("minimized", false)) continue;
                    if (v.value("type", std::string("")) != "toplevel") continue;
                    if (v.value("layer", std::string("workspace")) != "workspace") continue;
                    std::string appId = v.value("app-id", std::string(""));
                    if (appId.rfind("snowleopard-", 0) == 0 || appId.rfind("com.snowleopard.", 0) == 0) continue;
                    int64_t id = v.value("id", static_cast<int64_t>(-1));
                    if (id >= 0) {
                        wfIpcCall("wm-actions/set-minimized", {{"view_id", id}, {"state", true}});
                    }
                }
            }
            return 0;
        }
        if (std::strcmp(argv[i], "--quit") == 0) {
            return sendDgram(shellSockPath(), "quit") ? 0 : 0;
        }
    }
    return -1; // proceed to start daemon
}

} // namespace

int main(int argc, char** argv) {
    int fastRc = tryFastClientDispatch(argc, argv);
    if (fastRc >= 0) return fastRc;

    // Child launches use double-fork (zero <defunct> zombies without breaking system/popen/waitpid!)
    std::signal(SIGPIPE, SIG_IGN);

    // Apply locale BEFORE GTK initializes so GtkCalendar uses pt_BR / en_US!
    json initCfg = loadSettingsJson();
    applyProcessLocale(initCfg);

    GtkApplication* app = gtk_application_new("com.snowleopard.shell", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), nullptr);
    int status = g_application_run(G_APPLICATION(app), 0, nullptr);

    if (g_isPrimaryInstance) {
        sl_audio_guard_stop();
        sl_volume_shutdown();
        sl_calendar_shutdown();
        sl_bluetooth_shutdown();
        sl_wifi_shutdown();
        sl_spotlight_shutdown();
        sl_battery_shutdown();
        sl_clipboard_shutdown();
        sl_barmenu_shutdown();
        sl_osd_shutdown();
        sl_notifications_shutdown();
        sl_scale_spaces_shutdown();
        sl_desktop_shutdown();
        sl_mission_control_shutdown();
        sl_downloads_fan_shutdown();
        sl_launchpad_shutdown();
        sl_dock_shutdown();
        sl_wallpaper_shutdown();

        if (g_shellSockFd >= 0) close(g_shellSockFd);
        unlink(shellSockPath().c_str());
        removePidFiles();
    }
    g_object_unref(app);
    return status;
}
