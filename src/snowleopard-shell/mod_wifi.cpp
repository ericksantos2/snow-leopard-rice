// Snow Leopard Modernized — Native C++17 GTK4 Wi-Fi Popover & Waybar Status
// Hosted inside snowleopard-shell (0 Python processes, < 1ms CLI dispatch, unified popover_style.hpp).

#include "popover_style.hpp"

#include <iostream>
#include <pango/pango.h>
#include <set>
#include <thread>

namespace {

using namespace sl;

struct WifiNet {
    std::string ssid;
    bool        active   = false;
    int         signal   = 0;
    std::string security;
    bool        saved    = false;
};

struct WifiSnapshot {
    bool                 hasWifi = false;
    bool                 enabled = false;
    std::string          device;
    std::vector<WifiNet> networks;
};

static std::string wifiSignalIcon(int sig) {
    if (sig >= 75) return "󰤨";
    if (sig >= 50) return "󰤥";
    if (sig >= 25) return "󰤢";
    return "󰤟";
}

static std::vector<std::string> splitColonEscaped(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size() && (line[i + 1] == ':' || line[i + 1] == '\\')) {
            cur.push_back(line[i + 1]);
            ++i;
        } else if (line[i] == ':') {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(line[i]);
        }
    }
    out.push_back(cur);
    return out;
}

static std::string toLowerCopy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static WifiSnapshot fetchWifiState(bool rescan) {
    WifiSnapshot snap;
    if (!hasExecutable("nmcli")) return snap;

    std::string devs = runCmdOut("LC_ALL=C LANG=C nmcli -t -f DEVICE,TYPE,STATE device 2>/dev/null");
    {
        std::istringstream iss(devs);
        std::string ln;
        while (std::getline(iss, ln)) {
            auto parts = splitColonEscaped(ln);
            if (parts.size() >= 2 && parts[1] == "wifi") {
                snap.device = parts[0];
                break;
            }
        }
    }
    if (snap.device.empty()) return snap;
    snap.hasWifi = true;

    std::string radio = toLowerCopy(runCmdOut("LC_ALL=C LANG=C nmcli radio wifi 2>/dev/null"));
    snap.enabled = (radio == "enabled" || radio == "habilitado");
    if (!snap.enabled) return snap;

    if (rescan) {
        runCmdStatus("LC_ALL=C LANG=C nmcli device wifi rescan 2>/dev/null");
    }

    std::set<std::string> saved;
    {
        std::string conOut = runCmdOut("LC_ALL=C LANG=C nmcli -t -f NAME,TYPE connection show 2>/dev/null");
        std::istringstream iss(conOut);
        std::string ln;
        const std::string suffix = ":802-11-wireless";
        while (std::getline(iss, ln)) {
            if (ln.size() > suffix.size() && ln.compare(ln.size() - suffix.size(), suffix.size(), suffix) == 0) {
                saved.insert(ln.substr(0, ln.size() - suffix.size()));
            }
        }
    }

    std::set<std::string> activeConns;
    {
        std::string actOut = runCmdOut("LC_ALL=C LANG=C nmcli -t -f NAME,TYPE connection show --active 2>/dev/null");
        std::istringstream iss(actOut);
        std::string ln;
        const std::string suffix = ":802-11-wireless";
        while (std::getline(iss, ln)) {
            if (ln.size() > suffix.size() && ln.compare(ln.size() - suffix.size(), suffix.size(), suffix) == 0) {
                activeConns.insert(ln.substr(0, ln.size() - suffix.size()));
            }
        }
    }

    std::map<std::string, WifiNet> bySsid;
    std::string raw = runCmdOut("LC_ALL=C LANG=C nmcli -t -f ACTIVE,SSID,SIGNAL,SECURITY device wifi list --rescan no 2>/dev/null");
    {
        std::istringstream iss(raw);
        std::string ln;
        while (std::getline(iss, ln)) {
            auto parts = splitColonEscaped(ln);
            if (parts.size() < 4) continue;
            std::string ssid = trimStr(parts[1]);
            if (ssid.empty()) continue;
            std::string actLow = toLowerCopy(trimStr(parts[0]));
            bool active = (actLow == "yes" || actLow == "sim" || actLow == "*") || (activeConns.count(ssid) > 0);
            int sig = 0;
            try { sig = std::stoi(trimStr(parts[2])); } catch (...) { sig = 0; }
            std::string sec = trimStr(parts[3]);
            for (size_t k = 4; k < parts.size(); ++k) sec += ":" + parts[k];

            auto it = bySsid.find(ssid);
            if (it == bySsid.end() ||
                (active && !it->second.active) ||
                (active == it->second.active && sig > it->second.signal)) {
                WifiNet net;
                net.ssid = ssid;
                net.active = active;
                net.signal = sig;
                net.security = sec;
                net.saved = (saved.count(ssid) > 0);
                bySsid[ssid] = std::move(net);
            }
        }
    }

    snap.networks.reserve(bySsid.size());
    for (auto& [k, v] : bySsid) snap.networks.push_back(std::move(v));
    std::sort(snap.networks.begin(), snap.networks.end(), [](const WifiNet& a, const WifiNet& b) {
        if (a.active != b.active) return a.active > b.active;
        if (a.signal != b.signal) return a.signal > b.signal;
        return toLowerCopy(a.ssid) < toLowerCopy(b.ssid);
    });
    return snap;
}

struct WifiPopoverState {
    GtkApplication* app       = nullptr;
    GtkWindow*      win       = nullptr;
    GtkWidget*      card      = nullptr;
    GtkWidget*      scanBtn   = nullptr;
    GtkWidget*      powerSw   = nullptr;
    GtkWidget*      pwBox     = nullptr;
    GtkWidget*      pwLbl     = nullptr;
    GtkWidget*      pwEntry   = nullptr;
    GtkWidget*      netsBox   = nullptr;
    GtkWidget*      statusLbl = nullptr;
    GtkCssProvider* cssProv   = nullptr;

    bool        dark     = false;
    bool        blurOff  = false;
    AccentPal   pal      = buildAccentPal("#2080eb");
    std::string langCode = "pt_BR";
    std::map<std::string, std::string> loc;

    bool        isOpen   = false;
    bool        updating = false;
    bool        busy     = false;
    std::string device;
    std::string pwSsid;
    int         sockFd   = -1;
};

static WifiPopoverState* g_wifi = nullptr;

static std::string wifiSockPath() {
    return runtimeDir() + "/snowleopard-wifi.sock";
}

static void applyWifiCss(WifiPopoverState* st) {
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
                        std::to_string(st->pal.b) + ", 0.42)";

    std::ostringstream css;
    if (st->dark) {
        css << "window.sl-wifi-win { background: transparent; color: #f0f0f0; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"Adwaita Sans\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-wifi-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; padding: 14px 16px; }\n"
            << ".sl-wifi-title { font-size: 13px; font-weight: 700; color: #f0f0f0; }\n"
            << ".sl-wifi-sub { font-size: 11px; font-weight: 700; color: #9a9a9a; letter-spacing: 0.5px; }\n"
            << ".sl-wifi-scan { background: rgba(54, 54, 54, 0.72); background-image: none; box-shadow: none; "
            << "color: #cccccc; border: 1px solid rgba(255, 255, 255, 0.14); border-radius: 7px; "
            << "padding: 2px 9px; min-height: 22px; font-size: 11px; font-weight: 600; }\n"
            << ".sl-wifi-scan:hover { background: rgba(64, 64, 64, 0.88); color: #f0f0f0; }\n"
            << "separator.sl-wifi-sep { background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 6px 0; }\n"
            << "window.sl-wifi-win switch { background: rgba(255, 255, 255, 0.16); border-radius: 99px; min-width: 38px; min-height: 20px; }\n"
            << "window.sl-wifi-win switch:checked { background: " << st->pal.base << "; }\n"
            << "window.sl-wifi-win switch slider { background: #f0f0f0; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }\n"
            << "button.sl-wifi-row { background: transparent; background-image: none; box-shadow: none; "
            << "border: 1px solid transparent; border-radius: 9px; padding: 6px 8px; color: #f0f0f0; }\n"
            << "button.sl-wifi-row:hover { background: rgba(255, 255, 255, 0.08); border-color: rgba(255, 255, 255, 0.10); }\n"
            << "button.sl-wifi-row.active { background: " << accBg << "; border-color: " << accBd << "; }\n"
            << ".sl-wifi-badge { min-width: 28px; min-height: 28px; border-radius: 99px; "
            << "background: rgba(255, 255, 255, 0.12); color: #dcdcdc; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; font-size: 14px; }\n"
            << ".sl-wifi-badge.active { background: " << st->pal.base << "; color: #ffffff; }\n"
            << ".sl-wifi-name { font-size: 12.5px; font-weight: 600; color: #f0f0f0; }\n"
            << ".sl-wifi-meta { font-size: 11px; color: #9a9a9a; }\n"
            << ".sl-wifi-check { font-size: 13px; font-weight: 700; color: " << st->pal.base << "; }\n"
            << ".sl-wifi-empty { font-size: 12px; color: #9a9a9a; padding: 8px 4px; }\n"
            << ".sl-wifi-status { font-size: 11.5px; color: #cccccc; padding: 4px 2px 0 2px; }\n"
            << ".sl-wifi-status.err { color: #ff7b72; }\n"
            << "entry.sl-wifi-pw { background: rgba(20, 20, 20, 0.88); border: 1px solid rgba(255, 255, 255, 0.18); "
            << "border-radius: 7px; padding: 4px 8px; color: #f0f0f0; font-size: 12px; }\n"
            << "button.sl-wifi-conn { background: " << st->pal.base << "; background-image: none; color: #ffffff; "
            << "border: none; border-radius: 7px; padding: 4px 10px; font-size: 11.5px; font-weight: 600; }\n"
            << "window.sl-wifi-win scrollbar, window.sl-wifi-win scrollbar trough { background: transparent; border: none; box-shadow: none; }\n"
            << "window.sl-wifi-win scrollbar slider { background: rgba(255, 255, 255, 0.22); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n"
            << "window.sl-wifi-win scrollbar slider:hover { background: rgba(255, 255, 255, 0.38); min-width: 7px; }\n";
    } else {
        std::string lAccBg = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                             std::to_string(st->pal.b) + ", 0.14)";
        std::string lAccBd = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                             std::to_string(st->pal.b) + ", 0.38)";
        css << "window.sl-wifi-win { background: transparent; color: #181c24; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"Adwaita Sans\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-wifi-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; padding: 14px 16px; }\n"
            << ".sl-wifi-title { font-size: 13px; font-weight: 700; color: #181c24; }\n"
            << ".sl-wifi-sub { font-size: 11px; font-weight: 700; color: #5b6678; letter-spacing: 0.5px; }\n"
            << ".sl-wifi-scan { background: rgba(255, 255, 255, 0.72); background-image: none; box-shadow: none; "
            << "color: #283040; border: 1px solid rgba(120, 134, 154, 0.35); border-radius: 7px; "
            << "padding: 2px 9px; min-height: 22px; font-size: 11px; font-weight: 600; }\n"
            << ".sl-wifi-scan:hover { background: rgba(255, 255, 255, 0.94); color: #10151e; }\n"
            << "separator.sl-wifi-sep { background: rgba(30, 42, 60, 0.12); min-height: 1px; margin: 6px 0; }\n"
            << "window.sl-wifi-win switch { background: rgba(30, 42, 60, 0.18); border-radius: 99px; min-width: 38px; min-height: 20px; }\n"
            << "window.sl-wifi-win switch:checked { background: " << st->pal.base << "; }\n"
            << "window.sl-wifi-win switch slider { background: #ffffff; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }\n"
            << "button.sl-wifi-row { background: transparent; background-image: none; box-shadow: none; "
            << "border: 1px solid transparent; border-radius: 9px; padding: 6px 8px; color: #181c24; }\n"
            << "button.sl-wifi-row:hover { background: rgba(30, 42, 60, 0.08); border-color: rgba(30, 42, 60, 0.10); }\n"
            << "button.sl-wifi-row.active { background: " << lAccBg << "; border-color: " << lAccBd << "; }\n"
            << ".sl-wifi-badge { min-width: 28px; min-height: 28px; border-radius: 99px; "
            << "background: rgba(30, 42, 60, 0.10); color: #2b3444; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; font-size: 14px; }\n"
            << ".sl-wifi-badge.active { background: " << st->pal.base << "; color: #ffffff; }\n"
            << ".sl-wifi-name { font-size: 12.5px; font-weight: 600; color: #181c24; }\n"
            << ".sl-wifi-meta { font-size: 11px; color: #5b6678; }\n"
            << ".sl-wifi-check { font-size: 13px; font-weight: 700; color: " << st->pal.base << "; }\n"
            << ".sl-wifi-empty { font-size: 12px; color: #5b6678; padding: 8px 4px; }\n"
            << ".sl-wifi-status { font-size: 11.5px; color: #364152; padding: 4px 2px 0 2px; }\n"
            << ".sl-wifi-status.err { color: #c62828; }\n"
            << "entry.sl-wifi-pw { background: rgba(255, 255, 255, 0.88); border: 1px solid rgba(120, 134, 154, 0.42); "
            << "border-radius: 7px; padding: 4px 8px; color: #181c24; font-size: 12px; }\n"
            << "button.sl-wifi-conn { background: " << st->pal.base << "; background-image: none; color: #ffffff; "
            << "border: none; border-radius: 7px; padding: 4px 10px; font-size: 11.5px; font-weight: 600; }\n"
            << "window.sl-wifi-win scrollbar, window.sl-wifi-win scrollbar trough { background: transparent; border: none; box-shadow: none; }\n"
            << "window.sl-wifi-win scrollbar slider { background: rgba(40, 48, 61, 0.26); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n"
            << "window.sl-wifi-win scrollbar slider:hover { background: rgba(40, 48, 61, 0.46); min-width: 7px; }\n";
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

static void setWifiStatus(WifiPopoverState* st, const std::string& msg, bool isErr = false) {
    if (!st || !st->statusLbl) return;
    gtk_label_set_label(GTK_LABEL(st->statusLbl), msg.c_str());
    gtk_widget_set_visible(st->statusLbl, !msg.empty());
    if (isErr) gtk_widget_add_css_class(st->statusLbl, "err");
    else       gtk_widget_remove_css_class(st->statusLbl, "err");
}

static void refreshWifiAsync(WifiPopoverState* st, bool rescan);
static void connectWifiNetwork(WifiPopoverState* st, const std::string& ssid, const std::string& password);

static void closeWifiPopover(WifiPopoverState* st) {
    if (!st || !st->isOpen) return;
    st->isOpen = false;
    if (st->pwBox) gtk_widget_set_visible(st->pwBox, FALSE);
    if (st->win)   gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
}

struct WifiActionResult {
    std::string msg;
    bool        isErr = false;
};

static gboolean finishWifiActionIdle(gpointer d) {
    auto* res = static_cast<WifiActionResult*>(d);
    if (g_wifi) {
        g_wifi->busy = false;
        setWifiStatus(g_wifi, res->msg, res->isErr);
        if (g_wifi->isOpen) refreshWifiAsync(g_wifi, false);
    }
    delete res;
    return G_SOURCE_REMOVE;
}

static void connectWifiNetwork(WifiPopoverState* st, const std::string& ssid, const std::string& password) {
    if (!st) return;
    st->busy = true;
    setWifiStatus(st, "Conectando a " + ssid + "...", false);

    std::thread([ssid, password]() {
        std::string cmd = "LC_ALL=C LANG=C nmcli device wifi connect " + shellQuote(ssid);
        if (!password.empty()) cmd += " password " + shellQuote(password);
        cmd += " 2>&1";
        auto [rc, out] = runCmdStatus(cmd);
        signalWaybarRt(10);
        auto* res = new WifiActionResult();
        res->isErr = (rc != 0);
        if (rc != 0) {
            std::string trimmed = trimStr(out);
            size_t pos = trimmed.find_last_of('\n');
            std::string last = (pos == std::string::npos) ? trimmed : trimmed.substr(pos + 1);
            res->msg = "Falha ao conectar: " + (last.empty() ? "erro" : last);
        }
        g_idle_add(finishWifiActionIdle, res);
    }).detach();
}

static void submitWifiPassword(WifiPopoverState* st) {
    if (!st || !st->pwEntry) return;
    const char* pw = gtk_editable_get_text(GTK_EDITABLE(st->pwEntry));
    if (st->pwSsid.empty() || !pw || !*pw) return;
    std::string pass(pw);
    gtk_widget_set_visible(st->pwBox, FALSE);
    connectWifiNetwork(st, st->pwSsid, pass);
}

static void applyWifiSnapshot(WifiPopoverState* st, const WifiSnapshot& snap) {
    if (!st || !st->netsBox) return;
    st->updating = true;
    st->device = snap.device;

    gtk_widget_set_sensitive(st->powerSw, snap.hasWifi && !st->busy);
    gtk_switch_set_active(GTK_SWITCH(st->powerSw), snap.enabled);
    gtk_widget_set_sensitive(st->scanBtn, snap.hasWifi && snap.enabled && !st->busy);

    while (GtkWidget* ch = gtk_widget_get_first_child(st->netsBox)) {
        gtk_box_remove(GTK_BOX(st->netsBox), ch);
    }

    auto addEmpty = [&](const char* txt) {
        GtkWidget* lbl = gtk_label_new(txt);
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
        gtk_widget_add_css_class(lbl, "sl-wifi-empty");
        gtk_box_append(GTK_BOX(st->netsBox), lbl);
    };

    if (!snap.hasWifi) {
        addEmpty("Nenhum adaptador Wi-Fi encontrado.");
    } else if (!snap.enabled) {
        addEmpty("Wi-Fi desativado.");
    } else if (snap.networks.empty()) {
        addEmpty("Nenhuma rede encontrada. Clique em Atualizar.");
    } else {
        for (const auto& net : snap.networks) {
            GtkWidget* btn = gtk_button_new();
            gtk_widget_add_css_class(btn, "sl-wifi-row");
            if (net.active) gtk_widget_add_css_class(btn, "active");

            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            GtkWidget* ico = gtk_label_new(wifiSignalIcon(net.signal).c_str());
            gtk_widget_add_css_class(ico, "sl-wifi-badge");
            if (net.active) gtk_widget_add_css_class(ico, "active");
            gtk_box_append(GTK_BOX(row), ico);

            GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
            gtk_widget_set_hexpand(col, TRUE);
            GtkWidget* nm = gtk_label_new(net.ssid.c_str());
            gtk_label_set_xalign(GTK_LABEL(nm), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(nm), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(nm), 22);
            gtk_widget_add_css_class(nm, "sl-wifi-name");

            bool isProtected = (!net.security.empty() && net.security != "--");
            std::string secTxt = net.active
                ? "Conectado"
                : (std::to_string(net.signal) + "% • " + (net.saved ? "Salva" : (isProtected ? "Protegida" : "Aberta")));
            GtkWidget* meta = gtk_label_new(secTxt.c_str());
            gtk_label_set_xalign(GTK_LABEL(meta), 0.0f);
            gtk_widget_add_css_class(meta, "sl-wifi-meta");
            gtk_box_append(GTK_BOX(col), nm);
            gtk_box_append(GTK_BOX(col), meta);
            gtk_box_append(GTK_BOX(row), col);

            if (net.active) {
                GtkWidget* chk = gtk_label_new("✓");
                gtk_widget_add_css_class(chk, "sl-wifi-check");
                gtk_box_append(GTK_BOX(row), chk);
            } else if (isProtected) {
                GtkWidget* lk = gtk_label_new("󰌾");
                gtk_widget_add_css_class(lk, "sl-wifi-meta");
                gtk_box_append(GTK_BOX(row), lk);
            }

            gtk_button_set_child(GTK_BUTTON(btn), row);

            auto* pay = new WifiNet(net);
            auto onClick = +[](GtkButton*, gpointer d) {
                auto* n = static_cast<WifiNet*>(d);
                if (!g_wifi || g_wifi->busy) return;
                if (n->active) {
                    g_wifi->busy = true;
                    gtk_widget_set_visible(g_wifi->pwBox, FALSE);
                    setWifiStatus(g_wifi, "Desconectando de " + n->ssid + "...", false);
                    std::string dev = g_wifi->device;
                    std::thread([dev]() {
                        auto [rc, out] = runCmdStatus("LC_ALL=C LANG=C nmcli device disconnect " + shellQuote(dev) + " 2>&1");
                        signalWaybarRt(10);
                        auto* res = new WifiActionResult();
                        res->isErr = (rc != 0);
                        if (rc != 0) res->msg = trimStr(out);
                        g_idle_add(finishWifiActionIdle, res);
                    }).detach();
                    return;
                }
                bool needsPw = (!n->security.empty() && n->security != "--") && !n->saved;
                if (needsPw) {
                    g_wifi->pwSsid = n->ssid;
                    std::string lbl = "Senha para \"" + n->ssid + "\":";
                    gtk_label_set_label(GTK_LABEL(g_wifi->pwLbl), lbl.c_str());
                    gtk_editable_set_text(GTK_EDITABLE(g_wifi->pwEntry), "");
                    gtk_widget_set_visible(g_wifi->pwBox, TRUE);
                    gtk_widget_grab_focus(g_wifi->pwEntry);
                    return;
                }
                connectWifiNetwork(g_wifi, n->ssid, "");
            };
            auto onFree = +[](gpointer d, GClosure*) { delete static_cast<WifiNet*>(d); };
            g_signal_connect_data(btn, "clicked", G_CALLBACK(onClick), pay, onFree, G_CONNECT_DEFAULT);
            gtk_box_append(GTK_BOX(st->netsBox), btn);
        }
    }
    st->updating = false;
}

struct WifiRefreshPayload {
    WifiSnapshot snap;
    bool         clearBusy = false;
};

static gboolean onWifiRefreshDone(gpointer d) {
    auto* p = static_cast<WifiRefreshPayload*>(d);
    if (g_wifi) {
        if (p->clearBusy) {
            g_wifi->busy = false;
            setWifiStatus(g_wifi, "", false);
        }
        applyWifiSnapshot(g_wifi, p->snap);
    }
    delete p;
    return G_SOURCE_REMOVE;
}

static void refreshWifiAsync(WifiPopoverState* st, bool rescan) {
    if (!st) return;
    std::thread([rescan]() {
        auto* p = new WifiRefreshPayload();
        p->snap = fetchWifiState(rescan);
        p->clearBusy = rescan;
        g_idle_add(onWifiRefreshDone, p);
    }).detach();
}

static void toggleWifiPopover(WifiPopoverState* st) {
    if (!st || !st->win) return;
    if (st->isOpen) {
        closeWifiPopover(st);
        return;
    }
    closeOtherPopovers("wifi");
    applyWifiCss(st);
    setWifiStatus(st, "", false);
    gtk_widget_set_visible(st->pwBox, FALSE);

    if (GdkMonitor* mon = activeMonitorForPopover()) {
        gtk_layer_set_monitor(st->win, mon);
        g_object_unref(mon);
    }

    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "wifi\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);
    refreshWifiAsync(st, false);
}

static gboolean onWifiSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<WifiPopoverState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg = trimStr(std::string(buf));

    if (msg == "close")       closeWifiPopover(st);
    else if (msg == "reload") applyWifiCss(st);
    else if (msg == "toggle") toggleWifiPopover(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" int sl_wifi_cli_status() {
    json cfg = loadSettingsJson();
    if (!cfg.value("show_wifi_menubar", true) || !hasExecutable("nmcli")) {
        std::cout << "{\"text\":\"\",\"class\":\"hidden\"}\n";
        return 0;
    }

    std::string devs = runCmdOut("LC_ALL=C LANG=C nmcli -t -f TYPE,STATE device 2>/dev/null");
    bool hasWifi = false;
    {
        std::istringstream iss(devs);
        std::string ln;
        while (std::getline(iss, ln)) {
            if (ln.rfind("wifi:", 0) == 0) { hasWifi = true; break; }
        }
    }
    if (!hasWifi) {
        std::cout << "{\"text\":\"\",\"class\":\"hidden\"}\n";
        return 0;
    }

    std::string radio = toLowerCopy(runCmdOut("LC_ALL=C LANG=C nmcli radio wifi 2>/dev/null"));
    if (radio != "enabled" && radio != "habilitado") {
        json out = {{"text", "󰤭"}, {"class", "off"}};
        std::cout << out.dump() << "\n";
        return 0;
    }

    std::string activeOut = runCmdOut("LC_ALL=C LANG=C nmcli -t -f ACTIVE,SIGNAL device wifi list --rescan no 2>/dev/null");
    std::istringstream iss(activeOut);
    std::string ln;
    while (std::getline(iss, ln)) {
        auto parts = splitColonEscaped(ln);
        if (parts.size() >= 2) {
            std::string act = toLowerCopy(trimStr(parts[0]));
            if (act == "yes" || act == "sim" || act == "*") {
                int sig = 80;
                try { sig = std::stoi(trimStr(parts[1])); } catch (...) {}
                json out = {{"text", wifiSignalIcon(sig)}, {"class", "connected"}};
                std::cout << out.dump() << "\n";
                return 0;
            }
        }
    }

    json out = {{"text", "󰤯"}, {"class", "disconnected"}};
    std::cout << out.dump() << "\n";
    return 0;
}

extern "C" void sl_wifi_init(GtkApplication* app) {
    if (g_wifi) return;
    g_wifi = new WifiPopoverState();
    auto* st = g_wifi;
    st->app = app;
    applyWifiCss(st);

    GtkWidget* w = initPopoverOverlayWindow(app, "sl-wifi-win", "sl-wifi-card", 6, 54, &st->card);
    st->win = GTK_WINDOW(w);
    gtk_box_set_spacing(GTK_BOX(st->card), 6);
    gtk_widget_set_size_request(st->card, 310, -1);

    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* title = gtk_label_new("Wi-Fi");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "sl-wifi-title");
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(hdr), title);

    st->scanBtn = gtk_button_new_with_label("Atualizar");
    gtk_widget_add_css_class(st->scanBtn, "sl-wifi-scan");
    g_signal_connect(st->scanBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<WifiPopoverState*>(d);
        if (!s || s->busy) return;
        s->busy = true;
        setWifiStatus(s, "Buscando redes...", false);
        refreshWifiAsync(s, true);
    }), st);
    gtk_box_append(GTK_BOX(hdr), st->scanBtn);

    st->powerSw = gtk_switch_new();
    gtk_widget_set_valign(st->powerSw, GTK_ALIGN_CENTER);
    g_signal_connect(st->powerSw, "state-set", G_CALLBACK(+[](GtkSwitch*, gboolean active, gpointer d) -> gboolean {
        auto* s = static_cast<WifiPopoverState*>(d);
        if (!s || s->updating) return FALSE;
        s->busy = true;
        gtk_widget_set_visible(s->pwBox, FALSE);
        setWifiStatus(s, active ? "Ativando Wi-Fi..." : "Desativando Wi-Fi...", false);
        bool on = static_cast<bool>(active);
        std::thread([on]() {
            runCmdStatus(std::string("LC_ALL=C LANG=C nmcli radio wifi ") + (on ? "on" : "off") + " 2>/dev/null");
            signalWaybarRt(10);
            g_idle_add(finishWifiActionIdle, new WifiActionResult());
        }).detach();
        return FALSE;
    }), st);
    gtk_box_append(GTK_BOX(hdr), st->powerSw);
    gtk_box_append(GTK_BOX(st->card), hdr);

    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep, "sl-wifi-sep");
    gtk_box_append(GTK_BOX(st->card), sep);

    GtkWidget* sub = gtk_label_new("REDES");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0f);
    gtk_widget_add_css_class(sub, "sl-wifi-sub");
    gtk_box_append(GTK_BOX(st->card), sub);

    // Caixa de senha inline
    st->pwBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    st->pwLbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st->pwLbl), 0.0f);
    gtk_widget_add_css_class(st->pwLbl, "sl-wifi-meta");
    GtkWidget* pwRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    st->pwEntry = gtk_password_entry_new();
    gtk_widget_add_css_class(st->pwEntry, "sl-wifi-pw");
    g_object_set(st->pwEntry, "placeholder-text", "Senha do Wi-Fi", nullptr);
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(st->pwEntry), TRUE);
    gtk_widget_set_hexpand(st->pwEntry, TRUE);
    g_signal_connect(st->pwEntry, "activate", G_CALLBACK(+[](GtkPasswordEntry*, gpointer d) {
        submitWifiPassword(static_cast<WifiPopoverState*>(d));
    }), st);
    GtkWidget* pwBtn = gtk_button_new_with_label("Conectar");
    gtk_widget_add_css_class(pwBtn, "sl-wifi-conn");
    g_signal_connect(pwBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        submitWifiPassword(static_cast<WifiPopoverState*>(d));
    }), st);
    gtk_box_append(GTK_BOX(pwRow), st->pwEntry);
    gtk_box_append(GTK_BOX(pwRow), pwBtn);
    gtk_box_append(GTK_BOX(st->pwBox), st->pwLbl);
    gtk_box_append(GTK_BOX(st->pwBox), pwRow);
    gtk_widget_set_visible(st->pwBox, FALSE);
    gtk_box_append(GTK_BOX(st->card), st->pwBox);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 260);
    st->netsBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), st->netsBox);
    gtk_box_append(GTK_BOX(st->card), scroll);

    st->statusLbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st->statusLbl), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(st->statusLbl), TRUE);
    gtk_widget_add_css_class(st->statusLbl, "sl-wifi-status");
    gtk_widget_set_visible(st->statusLbl, FALSE);
    gtk_box_append(GTK_BOX(st->card), st->statusLbl);

    GtkWidget* sep2 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep2, "sl-wifi-sep");
    gtk_box_append(GTK_BOX(st->card), sep2);

    GtkWidget* settingsBtn = gtk_button_new();
    gtk_widget_add_css_class(settingsBtn, "sl-wifi-row");
    GtkWidget* sRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget* sIco = gtk_label_new("󰒓");
    gtk_widget_add_css_class(sIco, "sl-wifi-badge");
    GtkWidget* sLbl = gtk_label_new("Ajustes de Wi-Fi...");
    gtk_label_set_xalign(GTK_LABEL(sLbl), 0.0f);
    gtk_widget_add_css_class(sLbl, "sl-wifi-name");
    gtk_box_append(GTK_BOX(sRow), sIco);
    gtk_box_append(GTK_BOX(sRow), sLbl);
    gtk_button_set_child(GTK_BUTTON(settingsBtn), sRow);
    g_signal_connect(settingsBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        closeWifiPopover(static_cast<WifiPopoverState*>(d));
        spawnArgv({homeDir() + "/.local/bin/snowleopard-settings", "--tab", "wifi"});
    }), st);
    gtk_box_append(GTK_BOX(st->card), settingsBtn);

    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 0);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = static_cast<WifiPopoverState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->win), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeWifiPopover(s);
    }), st);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(gClick));

    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        if (keyval == GDK_KEY_Escape) {
            closeWifiPopover(static_cast<WifiPopoverState*>(d));
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(w, kCtrl);

    st->sockFd = bindPopoverSocket(wifiSockPath(), onWifiSocket, st);
}

extern "C" void sl_wifi_reload() {
    applyWifiCss(g_wifi);
}

extern "C" void sl_wifi_shutdown() {
    if (!g_wifi) return;
    if (g_wifi->cssProv) g_object_unref(g_wifi->cssProv);
    if (g_wifi->sockFd >= 0) close(g_wifi->sockFd);
    unlink(wifiSockPath().c_str());
    delete g_wifi;
    g_wifi = nullptr;
}
