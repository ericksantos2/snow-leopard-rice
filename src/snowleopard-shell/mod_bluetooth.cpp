// Snow Leopard Modernized — Native C++17 GTK4 Bluetooth Popover & Waybar Status
// Hosted inside snowleopard-shell (0 Python processes, < 1ms CLI dispatch, unified popover_style.hpp).

#include "popover_style.hpp"

#include <iostream>
#include <pango/pango.h>
#include <regex>
#include <thread>

namespace {

using namespace sl;

struct BtDevice {
    std::string mac;
    std::string name;
    bool        paired    = false;
    bool        connected = false;
    std::string icon;
    int         battery   = -1; // -1 if unavailable
};

struct BtSnapshot {
    bool                  hasController = false;
    bool                  powered       = false;
    bool                  discovering   = false;
    std::vector<BtDevice> devices;
};

static std::string toLowerBt(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string iconForBtDevice(const std::string& iconName, const std::string& name) {
    std::string txt = toLowerBt(iconName + " " + name);
    auto hasAny = [&](std::initializer_list<const char*> keys) {
        for (const char* k : keys) if (txt.find(k) != std::string::npos) return true;
        return false;
    };
    if (hasAny({"audio", "headset", "headphone", "earbud", "buds", "airpod", "speaker"})) return "󰋋";
    if (hasAny({"mouse", "trackpad"})) return "󰍽";
    if (txt.find("keyboard") != std::string::npos) return "󰌌";
    if (hasAny({"gaming", "joystick", "gamepad", "controller", "dualsense", "xbox"})) return "󰊗";
    if (hasAny({"phone", "android", "iphone", "galaxy"})) return "󰏲";
    if (hasAny({"watch", "band"})) return "󰖉";
    return "󰂯";
}

static BtSnapshot fetchBtState() {
    BtSnapshot snap;
    if (!hasExecutable("bluetoothctl")) return snap;

    std::string showOut = runCmdOut("LC_ALL=C LANG=C timeout 3 bluetoothctl show 2>/dev/null");
    if (showOut.empty() || showOut.find("No default controller") != std::string::npos) return snap;

    snap.hasController = true;
    snap.powered       = (showOut.find("Powered: yes") != std::string::npos);
    snap.discovering   = (showOut.find("Discovering: yes") != std::string::npos);

    if (snap.powered) {
        std::string devOut = runCmdOut("LC_ALL=C LANG=C timeout 3 bluetoothctl devices 2>/dev/null");
        std::regex devRe(R"(Device\s+([0-9A-Fa-f:]{17})\s*(.*)$)");
        std::regex iconRe(R"(Icon:\s*(.+))");
        std::regex batRe(R"(Battery Percentage:.*\((\d+)\))");

        std::istringstream iss(devOut);
        std::string line;
        while (std::getline(iss, line)) {
            std::string trimmed = trimStr(line);
            std::smatch m;
            if (!std::regex_match(trimmed, m, devRe)) continue;
            BtDevice d;
            d.mac  = m[1].str();
            d.name = trimStr(m[2].str());
            if (d.name.empty()) d.name = d.mac;

            std::string info = runCmdOut("LC_ALL=C LANG=C timeout 2.5 bluetoothctl info " + shellQuote(d.mac) + " 2>/dev/null");
            d.paired    = (info.find("Paired: yes") != std::string::npos);
            d.connected = (info.find("Connected: yes") != std::string::npos);

            std::smatch im;
            if (std::regex_search(info, im, iconRe)) d.icon = trimStr(im[1].str());
            std::smatch bm;
            if (std::regex_search(info, bm, batRe)) {
                try { d.battery = std::stoi(bm[1].str()); } catch (...) { d.battery = -1; }
            }
            snap.devices.push_back(std::move(d));
        }
        std::sort(snap.devices.begin(), snap.devices.end(), [](const BtDevice& a, const BtDevice& b) {
            if (a.connected != b.connected) return a.connected > b.connected;
            if (a.paired != b.paired)       return a.paired > b.paired;
            return toLowerBt(a.name) < toLowerBt(b.name);
        });
    }
    return snap;
}

struct BtPopoverState {
    GtkApplication* app        = nullptr;
    GtkWindow*      win        = nullptr;
    GtkWidget*      card       = nullptr;
    GtkWidget*      titleLbl   = nullptr;
    GtkWidget*      devHdrLbl  = nullptr;
    GtkWidget*      powerSw    = nullptr;
    GtkWidget*      scanBtn    = nullptr;
    GtkWidget*      devicesBox = nullptr;
    GtkWidget*      statusLbl  = nullptr;
    GtkWidget*      settingsLbl = nullptr;
    GtkCssProvider* cssProv    = nullptr;

    bool        dark     = false;
    bool        blurOff  = false;
    AccentPal   pal      = buildAccentPal("#2080eb");
    std::string langCode = "pt_BR";
    std::map<std::string, std::string> loc;

    bool  isOpen    = false;
    bool  updating  = false;
    bool  busy      = false;
    pid_t scanPid   = -1;
    guint pollId    = 0;
    int   sockFd    = -1;
};

static BtPopoverState* g_bt = nullptr;

static std::string btSockPath() {
    return runtimeDir() + "/snowleopard-bluetooth.sock";
}

static std::string trBt(BtPopoverState* st, const std::string& key, const std::string& fallback) {
    if (!st) return fallback;
    auto it = st->loc.find(key);
    return (it != st->loc.end() && !it->second.empty()) ? it->second : fallback;
}

static bool isScanPidAlive(BtPopoverState* st) {
    if (!st || st->scanPid <= 0) return false;
    int status = 0;
    pid_t r = waitpid(st->scanPid, &status, WNOHANG);
    if (r == 0) return true;
    st->scanPid = -1;
    return false;
}

static void stopScanProc(BtPopoverState* st) {
    if (!st || st->scanPid <= 0) return;
    kill(st->scanPid, SIGTERM);
    waitpid(st->scanPid, nullptr, WNOHANG);
    st->scanPid = -1;
}

static void applyBtCss(BtPopoverState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->dark     = cfg.value("dark_mode", false);
    st->blurOff  = isBlurOff(cfg);
    st->pal      = buildAccentPal(cfg.value("accent_color", std::string("#2080eb")));
    st->langCode = getLocaleCode(cfg);
    st->loc      = loadLocaleMap(st->langCode);

    const char* cardBg     = popoverCardBg(st->dark, st->blurOff);
    const char* cardBorder = popoverCardBorder(st->dark, st->blurOff);
    const char* cardShadow = popoverCardShadow(st->dark);
    std::string accBg = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                        std::to_string(st->pal.b) + ", 0.18)";
    std::string accBd = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                        std::to_string(st->pal.b) + ", 0.40)";

    std::ostringstream css;
    if (st->dark) {
        css << "window.sl-bt-win { background: transparent; color: #f0f0f0; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"Adwaita Sans\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-bt-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; padding: 14px 16px; }\n"
            << ".sl-bt-title { font-size: 13px; font-weight: 700; color: #f0f0f0; }\n"
            << ".sl-bt-sub { font-size: 11px; font-weight: 700; color: #9a9a9a; letter-spacing: 0.5px; }\n"
            << ".sl-bt-scan { background: rgba(54, 54, 54, 0.72); background-image: none; box-shadow: none; "
            << "color: #cccccc; border: 1px solid rgba(255, 255, 255, 0.14); border-radius: 7px; "
            << "padding: 2px 9px; min-height: 22px; font-size: 11px; font-weight: 600; }\n"
            << ".sl-bt-scan:hover { background: rgba(64, 64, 64, 0.88); color: #f0f0f0; }\n"
            << ".sl-bt-scan.scanning { background: " << accBg << "; border-color: " << accBd << "; color: #f0f0f0; }\n"
            << "separator.sl-bt-sep { background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 6px 0; }\n"
            << "window.sl-bt-win switch { background: rgba(255, 255, 255, 0.16); border-radius: 99px; min-width: 38px; min-height: 20px; }\n"
            << "window.sl-bt-win switch:checked { background: " << st->pal.base << "; }\n"
            << "window.sl-bt-win switch slider { background: #f0f0f0; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }\n"
            << "button.sl-bt-row { background: transparent; background-image: none; box-shadow: none; "
            << "border: 1px solid transparent; border-radius: 9px; padding: 6px 8px; color: #f0f0f0; }\n"
            << "button.sl-bt-row:hover { background: rgba(255, 255, 255, 0.10); border-color: rgba(255, 255, 255, 0.12); }\n"
            << "button.sl-bt-row.active { background: " << accBg << "; border-color: " << accBd << "; }\n"
            << ".sl-bt-badge { min-width: 28px; min-height: 28px; border-radius: 99px; "
            << "background: rgba(255, 255, 255, 0.12); color: #dcdcdc; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", sans-serif; font-size: 14px; }\n"
            << ".sl-bt-badge.active { background: linear-gradient(to bottom, " << st->pal.light << " 0%, "
            << st->pal.base << " 55%, " << st->pal.dark << " 100%); color: #ffffff; }\n"
            << ".sl-bt-name { font-size: 12.5px; font-weight: 500; color: #e0e0e0; }\n"
            << ".sl-bt-name.active { font-weight: 600; color: #ffffff; }\n"
            << ".sl-bt-state { font-size: 11px; color: #9a9a9a; }\n"
            << ".sl-bt-state.connected { color: " << st->pal.light << "; font-weight: 600; }\n"
            << ".sl-bt-empty { font-size: 12px; color: #9a9a9a; padding: 10px 4px; }\n"
            << ".sl-bt-status { font-size: 11.5px; color: #cccccc; padding: 4px 2px 0 2px; }\n"
            << ".sl-bt-status.err { color: #ff7b72; }\n"
            << "window.sl-bt-win scrollbar, window.sl-bt-win scrollbar trough { background: transparent; border: none; box-shadow: none; }\n"
            << "window.sl-bt-win scrollbar slider { background: rgba(255, 255, 255, 0.22); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n"
            << "window.sl-bt-win scrollbar slider:hover { background: rgba(255, 255, 255, 0.38); min-width: 7px; }\n";
    } else {
        css << "window.sl-bt-win { background: transparent; color: #181c24; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"Adwaita Sans\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-bt-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; padding: 14px 16px; }\n"
            << ".sl-bt-title { font-size: 13px; font-weight: 700; color: #181c24; }\n"
            << ".sl-bt-sub { font-size: 11px; font-weight: 700; color: #5b6678; letter-spacing: 0.5px; }\n"
            << ".sl-bt-scan { background: rgba(30, 42, 60, 0.08); background-image: none; box-shadow: none; "
            << "color: #1f2530; border: 1px solid rgba(30, 42, 60, 0.12); border-radius: 7px; "
            << "padding: 2px 9px; min-height: 22px; font-size: 11px; font-weight: 600; }\n"
            << ".sl-bt-scan:hover { background: rgba(30, 42, 60, 0.14); }\n"
            << ".sl-bt-scan.scanning { background: " << accBg << "; border-color: " << accBd << "; color: " << st->pal.dark << "; }\n"
            << "separator.sl-bt-sep { background: rgba(25, 36, 52, 0.12); min-height: 1px; margin: 6px 0; }\n"
            << "window.sl-bt-win switch { background: rgba(30, 42, 60, 0.18); border-radius: 99px; min-width: 38px; min-height: 20px; }\n"
            << "window.sl-bt-win switch:checked { background: " << st->pal.base << "; }\n"
            << "window.sl-bt-win switch slider { background: #ffffff; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }\n"
            << "button.sl-bt-row { background: transparent; background-image: none; box-shadow: none; "
            << "border: 1px solid transparent; border-radius: 9px; padding: 6px 8px; color: #1a202a; }\n"
            << "button.sl-bt-row:hover { background: rgba(30, 42, 60, 0.08); border-color: rgba(30, 42, 60, 0.10); }\n"
            << "button.sl-bt-row.active { background: " << accBg << "; border-color: " << accBd << "; }\n"
            << ".sl-bt-badge { min-width: 28px; min-height: 28px; border-radius: 99px; "
            << "background: rgba(30, 42, 60, 0.09); color: #2b3444; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", sans-serif; font-size: 14px; }\n"
            << ".sl-bt-badge.active { background: linear-gradient(to bottom, " << st->pal.light << " 0%, "
            << st->pal.base << " 55%, " << st->pal.dark << " 100%); color: #ffffff; }\n"
            << ".sl-bt-name { font-size: 12.5px; font-weight: 500; color: #1a202a; }\n"
            << ".sl-bt-name.active { font-weight: 600; color: #10151e; }\n"
            << ".sl-bt-state { font-size: 11px; color: #5b6678; }\n"
            << ".sl-bt-state.connected { color: " << st->pal.dark << "; font-weight: 600; }\n"
            << ".sl-bt-empty { font-size: 12px; color: #5b6678; padding: 10px 4px; }\n"
            << ".sl-bt-status { font-size: 11.5px; color: #364152; padding: 4px 2px 0 2px; }\n"
            << ".sl-bt-status.err { color: #c62828; }\n"
            << "window.sl-bt-win scrollbar, window.sl-bt-win scrollbar trough { background: transparent; border: none; box-shadow: none; }\n"
            << "window.sl-bt-win scrollbar slider { background: rgba(40, 48, 61, 0.26); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n"
            << "window.sl-bt-win scrollbar slider:hover { background: rgba(40, 48, 61, 0.46); min-width: 7px; }\n";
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

    if (st->titleLbl)    gtk_label_set_label(GTK_LABEL(st->titleLbl), trBt(st, "bt.title", "Bluetooth").c_str());
    if (st->devHdrLbl)   gtk_label_set_label(GTK_LABEL(st->devHdrLbl), trBt(st, "bt.devices_header", "DISPOSITIVOS").c_str());
    if (st->settingsLbl) gtk_label_set_label(GTK_LABEL(st->settingsLbl), trBt(st, "bt.open_settings", "Ajustes de Bluetooth...").c_str());
}

static void setBtStatus(BtPopoverState* st, const std::string& msg, bool isErr = false) {
    if (!st || !st->statusLbl) return;
    gtk_label_set_label(GTK_LABEL(st->statusLbl), msg.c_str());
    gtk_widget_set_visible(st->statusLbl, !msg.empty());
    if (isErr) gtk_widget_add_css_class(st->statusLbl, "err");
    else       gtk_widget_remove_css_class(st->statusLbl, "err");
}

static void refreshBtAsync(BtPopoverState* st);

struct BtActionResult {
    std::string msg;
    bool        isErr = false;
};

static gboolean finishBtActionIdle(gpointer d) {
    auto* res = static_cast<BtActionResult*>(d);
    if (g_bt) {
        g_bt->busy = false;
        setBtStatus(g_bt, res->msg, res->isErr);
        if (g_bt->isOpen) refreshBtAsync(g_bt);
    }
    delete res;
    return G_SOURCE_REMOVE;
}

static void closeBtPopover(BtPopoverState* st) {
    if (!st || !st->isOpen) return;
    st->isOpen = false;
    if (st->pollId) {
        g_source_remove(st->pollId);
        st->pollId = 0;
    }
    stopScanProc(st);
    if (st->win) gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
}

static void applyBtSnapshot(BtPopoverState* st, const BtSnapshot& snap) {
    if (!st || !st->devicesBox) return;
    st->updating = true;

    bool scanning = snap.discovering || isScanPidAlive(st);
    gtk_widget_set_sensitive(st->powerSw, snap.hasController);
    gtk_switch_set_active(GTK_SWITCH(st->powerSw), snap.powered);
    gtk_widget_set_sensitive(st->scanBtn, snap.hasController && snap.powered && !st->busy);

    if (scanning) {
        gtk_button_set_label(GTK_BUTTON(st->scanBtn), trBt(st, "bt.scanning", "Buscando...").c_str());
        gtk_widget_add_css_class(st->scanBtn, "scanning");
    } else {
        gtk_button_set_label(GTK_BUTTON(st->scanBtn), trBt(st, "bt.scan", "Buscar").c_str());
        gtk_widget_remove_css_class(st->scanBtn, "scanning");
    }

    while (GtkWidget* ch = gtk_widget_get_first_child(st->devicesBox)) {
        gtk_box_remove(GTK_BOX(st->devicesBox), ch);
    }

    auto addEmpty = [&](const std::string& txt) {
        GtkWidget* lbl = gtk_label_new(txt.c_str());
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
        gtk_widget_add_css_class(lbl, "sl-bt-empty");
        gtk_box_append(GTK_BOX(st->devicesBox), lbl);
    };

    if (!snap.hasController) {
        addEmpty(trBt(st, "bt.no_adapter", "Nenhum adaptador Bluetooth encontrado."));
    } else if (!snap.powered) {
        addEmpty(trBt(st, "bt.off_msg", "Bluetooth desativado."));
    } else if (snap.devices.empty()) {
        addEmpty(scanning
            ? trBt(st, "bt.searching_msg", "Procurando dispositivos próximos...")
            : trBt(st, "bt.empty_msg", "Nenhum dispositivo encontrado. Clique em Buscar."));
    } else {
        for (const auto& dev : snap.devices) {
            GtkWidget* btn = gtk_button_new();
            gtk_widget_add_css_class(btn, "sl-bt-row");
            if (dev.connected) gtk_widget_add_css_class(btn, "active");

            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            gtk_widget_set_valign(row, GTK_ALIGN_CENTER);

            GtkWidget* ico = gtk_label_new(iconForBtDevice(dev.icon, dev.name).c_str());
            gtk_widget_add_css_class(ico, "sl-bt-badge");
            if (dev.connected) gtk_widget_add_css_class(ico, "active");
            gtk_widget_set_halign(ico, GTK_ALIGN_CENTER);
            gtk_widget_set_valign(ico, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(row), ico);

            GtkWidget* txtBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
            gtk_widget_set_hexpand(txtBox, TRUE);

            GtkWidget* nm = gtk_label_new(dev.name.c_str());
            gtk_label_set_xalign(GTK_LABEL(nm), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(nm), PANGO_ELLIPSIZE_END);
            gtk_widget_add_css_class(nm, "sl-bt-name");
            if (dev.connected) gtk_widget_add_css_class(nm, "active");
            gtk_box_append(GTK_BOX(txtBox), nm);

            std::string stTxt;
            if (dev.connected) {
                stTxt = trBt(st, "bt.connected", "Conectado");
                if (dev.battery >= 0) stTxt += " • " + std::to_string(dev.battery) + "%";
            } else if (dev.paired) {
                stTxt = trBt(st, "bt.paired", "Pareado");
            } else {
                stTxt = trBt(st, "bt.available", "Disponível");
            }
            GtkWidget* stLbl = gtk_label_new(stTxt.c_str());
            gtk_label_set_xalign(GTK_LABEL(stLbl), 0.0f);
            gtk_widget_add_css_class(stLbl, "sl-bt-state");
            if (dev.connected) gtk_widget_add_css_class(stLbl, "connected");
            gtk_box_append(GTK_BOX(txtBox), stLbl);
            gtk_box_append(GTK_BOX(row), txtBox);

            gtk_button_set_child(GTK_BUTTON(btn), row);

            auto* pay = new BtDevice(dev);
            auto onClick = +[](GtkButton*, gpointer d) {
                auto* dv = static_cast<BtDevice*>(d);
                if (!g_bt || g_bt->busy) return;
                g_bt->busy = true;
                std::string mac = dv->mac;
                bool wasConn = dv->connected;
                bool wasPaired = dv->paired;
                std::string failFallback = trBt(g_bt, "bt.action_failed", "Falha na conexão.");

                if (wasConn) setBtStatus(g_bt, trBt(g_bt, "bt.disconnecting", "Desconectando") + " " + dv->name + "...", false);
                else         setBtStatus(g_bt, trBt(g_bt, "bt.connecting", "Conectando a") + " " + dv->name + "...", false);

                std::thread([mac, wasConn, wasPaired, failFallback]() {
                    bool ok = false;
                    std::string out;
                    if (wasConn) {
                        auto [rc, o] = runCmdStatus("LC_ALL=C LANG=C timeout 10 bluetoothctl disconnect " + shellQuote(mac) + " 2>&1");
                        ok = (rc == 0);
                        out = o;
                    } else {
                        if (!wasPaired) {
                            runCmdStatus("LC_ALL=C LANG=C timeout 18 bluetoothctl pair " + shellQuote(mac) + " 2>&1");
                        }
                        runCmdStatus("LC_ALL=C LANG=C timeout 4 bluetoothctl trust " + shellQuote(mac) + " 2>&1");
                        auto [rc, o] = runCmdStatus("LC_ALL=C LANG=C timeout 15 bluetoothctl connect " + shellQuote(mac) + " 2>&1");
                        out = o;
                        ok = (rc == 0) && (o.find("Connection successful") != std::string::npos ||
                                           o.find("Connected: yes") != std::string::npos);
                    }
                    signalWaybarRt(9);
                    auto* res = new BtActionResult();
                    res->isErr = !ok;
                    if (!ok) {
                        std::string trimmed = trimStr(out);
                        size_t pos = trimmed.find_last_of('\n');
                        std::string last = (pos == std::string::npos) ? trimmed : trimmed.substr(pos + 1);
                        res->msg = last.empty() ? failFallback : last;
                    }
                    g_idle_add(finishBtActionIdle, res);
                }).detach();
            };
            auto onFree = +[](gpointer d, GClosure*) { delete static_cast<BtDevice*>(d); };
            g_signal_connect_data(btn, "clicked", G_CALLBACK(onClick), pay, onFree, G_CONNECT_DEFAULT);
            gtk_box_append(GTK_BOX(st->devicesBox), btn);
        }
    }

    st->updating = false;
}

static gboolean onBtRefreshDone(gpointer d) {
    auto* snap = static_cast<BtSnapshot*>(d);
    if (g_bt && g_bt->isOpen) applyBtSnapshot(g_bt, *snap);
    delete snap;
    return G_SOURCE_REMOVE;
}

static void refreshBtAsync(BtPopoverState* st) {
    if (!st) return;
    std::thread([]() {
        auto* snap = new BtSnapshot(fetchBtState());
        g_idle_add(onBtRefreshDone, snap);
    }).detach();
}

static void toggleBtPopover(BtPopoverState* st) {
    if (!st || !st->win) return;
    if (st->isOpen) {
        closeBtPopover(st);
        return;
    }
    closeOtherPopovers("bluetooth");
    applyBtCss(st);
    setBtStatus(st, "", false);

    if (GdkMonitor* mon = activeMonitorForPopover()) {
        gtk_layer_set_monitor(st->win, mon);
        g_object_unref(mon);
    }

    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "bluetooth\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);
    refreshBtAsync(st);

    if (st->pollId) g_source_remove(st->pollId);
    st->pollId = g_timeout_add(2500, +[](gpointer d) -> gboolean {
        auto* s = static_cast<BtPopoverState*>(d);
        if (!s || !s->isOpen) return G_SOURCE_REMOVE;
        if (!s->busy) refreshBtAsync(s);
        return G_SOURCE_CONTINUE;
    }, st);
}

static gboolean onBtSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<BtPopoverState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg = trimStr(std::string(buf));

    if (msg == "close")       closeBtPopover(st);
    else if (msg == "reload") applyBtCss(st);
    else if (msg == "toggle") toggleBtPopover(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" int sl_bluetooth_cli_status() {
    json cfg = loadSettingsJson();
    if (!cfg.value("show_bluetooth_menubar", true)) {
        std::cout << "{\"text\":\"\",\"class\":\"hidden\"}\n";
        return 0;
    }
    bool onlyWhenAvail = cfg.value("bluetooth_menubar_only_when_available", false);

    if (!hasExecutable("bluetoothctl")) {
        json out = onlyWhenAvail ? json{{"text", ""}, {"class", "hidden"}} : json{{"text", "󰂲"}, {"class", "off"}};
        std::cout << out.dump() << "\n";
        return 0;
    }

    std::string showOut = runCmdOut("LC_ALL=C LANG=C timeout 2 bluetoothctl show 2>/dev/null");
    bool hasCtrl = !showOut.empty() && showOut.find("No default controller") == std::string::npos;
    if (!hasCtrl) {
        json out = onlyWhenAvail ? json{{"text", ""}, {"class", "hidden"}} : json{{"text", "󰂲"}, {"class", "off"}};
        std::cout << out.dump() << "\n";
        return 0;
    }

    if (showOut.find("Powered: yes") == std::string::npos) {
        json out = {{"text", "󰂲"}, {"class", "off"}};
        std::cout << out.dump() << "\n";
        return 0;
    }

    std::string connOut = runCmdOut("LC_ALL=C LANG=C timeout 2 bluetoothctl devices Connected 2>/dev/null");
    bool hasConn = false;
    {
        std::istringstream iss(connOut);
        std::string ln;
        while (std::getline(iss, ln)) {
            if (trimStr(ln).rfind("Device ", 0) == 0) { hasConn = true; break; }
        }
    }
    json out = hasConn ? json{{"text", "󰂱"}, {"class", "connected"}} : json{{"text", "󰂯"}, {"class", "on"}};
    std::cout << out.dump() << "\n";
    return 0;
}

extern "C" void sl_bluetooth_init(GtkApplication* app) {
    if (g_bt) return;
    g_bt = new BtPopoverState();
    auto* st = g_bt;
    st->app = app;

    GtkWidget* w = initPopoverOverlayWindow(app, "sl-bt-win", "sl-bt-card", 6, 54, &st->card);
    st->win = GTK_WINDOW(w);
    gtk_box_set_spacing(GTK_BOX(st->card), 4);
    gtk_widget_set_size_request(st->card, 316, -1);

    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    st->titleLbl = gtk_label_new("Bluetooth");
    gtk_label_set_xalign(GTK_LABEL(st->titleLbl), 0.0f);
    gtk_widget_add_css_class(st->titleLbl, "sl-bt-title");
    gtk_widget_set_hexpand(st->titleLbl, TRUE);
    gtk_box_append(GTK_BOX(hdr), st->titleLbl);

    st->powerSw = gtk_switch_new();
    gtk_widget_set_valign(st->powerSw, GTK_ALIGN_CENTER);
    g_signal_connect(st->powerSw, "state-set", G_CALLBACK(+[](GtkSwitch*, gboolean active, gpointer d) -> gboolean {
        auto* s = static_cast<BtPopoverState*>(d);
        if (!s || s->updating) return FALSE;
        s->busy = true;
        if (!active) stopScanProc(s);
        bool on = static_cast<bool>(active);
        std::thread([on]() {
            runCmdStatus(std::string("LC_ALL=C LANG=C timeout 5 bluetoothctl power ") + (on ? "on" : "off") + " 2>/dev/null");
            signalWaybarRt(9);
            g_idle_add(finishBtActionIdle, new BtActionResult());
        }).detach();
        return FALSE;
    }), st);
    gtk_box_append(GTK_BOX(hdr), st->powerSw);
    gtk_box_append(GTK_BOX(st->card), hdr);

    GtkWidget* sep1 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep1, "sl-bt-sep");
    gtk_box_append(GTK_BOX(st->card), sep1);

    GtkWidget* devHdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    st->devHdrLbl = gtk_label_new("DISPOSITIVOS");
    gtk_label_set_xalign(GTK_LABEL(st->devHdrLbl), 0.0f);
    gtk_widget_add_css_class(st->devHdrLbl, "sl-bt-sub");
    gtk_widget_set_hexpand(st->devHdrLbl, TRUE);
    gtk_box_append(GTK_BOX(devHdr), st->devHdrLbl);

    st->scanBtn = gtk_button_new_with_label("Buscar");
    gtk_widget_add_css_class(st->scanBtn, "sl-bt-scan");
    g_signal_connect(st->scanBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<BtPopoverState*>(d);
        if (!s) return;
        if (isScanPidAlive(s)) {
            stopScanProc(s);
            spawnDetached("bluetoothctl scan off >/dev/null 2>&1");
            refreshBtAsync(s);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) {
                dup2(dn, STDIN_FILENO);
                dup2(dn, STDOUT_FILENO);
                dup2(dn, STDERR_FILENO);
                if (dn > 2) close(dn);
            }
            execlp("bluetoothctl", "bluetoothctl", "--timeout", "12", "scan", "on", nullptr);
            _exit(127);
        } else if (pid > 0) {
            s->scanPid = pid;
        }
        refreshBtAsync(s);
    }), st);
    gtk_box_append(GTK_BOX(devHdr), st->scanBtn);
    gtk_box_append(GTK_BOX(st->card), devHdr);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 260);
    st->devicesBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), st->devicesBox);
    gtk_box_append(GTK_BOX(st->card), scroll);

    st->statusLbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st->statusLbl), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(st->statusLbl), TRUE);
    gtk_widget_add_css_class(st->statusLbl, "sl-bt-status");
    gtk_widget_set_visible(st->statusLbl, FALSE);
    gtk_box_append(GTK_BOX(st->card), st->statusLbl);

    GtkWidget* sep2 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep2, "sl-bt-sep");
    gtk_box_append(GTK_BOX(st->card), sep2);

    GtkWidget* settingsBtn = gtk_button_new();
    gtk_widget_add_css_class(settingsBtn, "sl-bt-row");
    GtkWidget* sRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_valign(sRow, GTK_ALIGN_CENTER);
    GtkWidget* sIco = gtk_label_new("󰒓");
    gtk_widget_add_css_class(sIco, "sl-bt-badge");
    gtk_widget_set_halign(sIco, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(sIco, GTK_ALIGN_CENTER);
    st->settingsLbl = gtk_label_new("Ajustes de Bluetooth...");
    gtk_label_set_xalign(GTK_LABEL(st->settingsLbl), 0.0f);
    gtk_widget_add_css_class(st->settingsLbl, "sl-bt-name");
    gtk_widget_set_hexpand(st->settingsLbl, TRUE);
    gtk_box_append(GTK_BOX(sRow), sIco);
    gtk_box_append(GTK_BOX(sRow), st->settingsLbl);
    gtk_button_set_child(GTK_BUTTON(settingsBtn), sRow);
    g_signal_connect(settingsBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        closeBtPopover(static_cast<BtPopoverState*>(d));
        spawnArgv({homeDir() + "/.local/bin/snowleopard-settings", "--tab", "bluetooth"});
    }), st);
    gtk_box_append(GTK_BOX(st->card), settingsBtn);

    applyBtCss(st);

    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 0);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = static_cast<BtPopoverState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->win), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeBtPopover(s);
    }), st);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(gClick));

    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        if (keyval == GDK_KEY_Escape) {
            closeBtPopover(static_cast<BtPopoverState*>(d));
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(w, kCtrl);

    st->sockFd = bindPopoverSocket(btSockPath(), onBtSocket, st);
}

extern "C" void sl_bluetooth_reload() {
    applyBtCss(g_bt);
}

extern "C" void sl_bluetooth_shutdown() {
    if (!g_bt) return;
    if (g_bt->pollId) g_source_remove(g_bt->pollId);
    stopScanProc(g_bt);
    if (g_bt->cssProv) g_object_unref(g_bt->cssProv);
    if (g_bt->sockFd >= 0) close(g_bt->sockFd);
    unlink(btSockPath().c_str());
    delete g_bt;
    g_bt = nullptr;
}
