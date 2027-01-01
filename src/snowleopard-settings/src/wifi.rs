use gtk4::prelude::*;
use serde_json::{json, Value};
use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::PathBuf;
use std::process::Command;
use std::rc::Rc;

fn home_dir() -> PathBuf {
    std::env::var_os("HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("/tmp"))
}

fn settings_path() -> PathBuf {
    home_dir().join(".config/snowleopard/settings.json")
}

fn tr_s(loc: &HashMap<String, String>, key: &str, fallback: &str) -> String {
    loc.get(key)
        .cloned()
        .unwrap_or_else(|| fallback.to_string())
}

fn run_nmcli(args: &[&str]) -> (bool, String) {
    match Command::new("nmcli")
        .env("LC_ALL", "C")
        .env("LANG", "C")
        .args(args)
        .output()
    {
        Ok(out) => {
            let mut txt = String::from_utf8_lossy(&out.stdout).to_string();
            if txt.trim().is_empty() {
                txt = String::from_utf8_lossy(&out.stderr).to_string();
            }
            (out.status.success(), txt.trim().to_string())
        }
        Err(e) => (false, e.to_string()),
    }
}

fn signal_waybar_wifi() {
    let _ = Command::new("pkill").args(["-RTMIN+10", "waybar"]).spawn();
}

fn read_show_wifi_menubar() -> bool {
    let Ok(raw) = fs::read_to_string(settings_path()) else {
        return true;
    };
    serde_json::from_str::<Value>(&raw)
        .ok()
        .and_then(|v| v.get("show_wifi_menubar").and_then(|b| b.as_bool()))
        .unwrap_or(true)
}

fn write_show_wifi_menubar(show: bool) {
    let p = settings_path();
    let mut cfg = fs::read_to_string(&p)
        .ok()
        .and_then(|s| serde_json::from_str::<Value>(&s).ok())
        .filter(|v| v.is_object())
        .unwrap_or_else(|| json!({}));
    if let Some(obj) = cfg.as_object_mut() {
        obj.insert("show_wifi_menubar".to_string(), Value::Bool(show));
    }
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    if let Ok(out) = serde_json::to_string_pretty(&cfg) {
        let _ = fs::write(&p, out + "\n");
    }
    signal_waybar_wifi();
}

#[derive(Clone, Debug)]
struct WifiNet {
    ssid: String,
    active: bool,
    signal: i32,
    security: String,
    saved: bool,
}

struct WifiSnapshot {
    has_wifi: bool,
    enabled: bool,
    device: String,
    networks: Vec<WifiNet>,
}

fn fetch_wifi(rescan: bool) -> WifiSnapshot {
    let (ok, devs) = run_nmcli(&["-t", "-f", "DEVICE,TYPE,STATE", "device"]);
    if !ok {
        return WifiSnapshot {
            has_wifi: false,
            enabled: false,
            device: String::new(),
            networks: Vec::new(),
        };
    }
    let mut device = String::new();
    for ln in devs.lines() {
        let parts: Vec<&str> = ln.split(':').collect();
        if parts.len() >= 2 && parts[1] == "wifi" {
            device = parts[0].to_string();
            break;
        }
    }
    if device.is_empty() {
        return WifiSnapshot {
            has_wifi: false,
            enabled: false,
            device,
            networks: Vec::new(),
        };
    }

    let (_, radio) = run_nmcli(&["radio", "wifi"]);
    let r_low = radio.trim().to_lowercase();
    let enabled = r_low == "enabled" || r_low == "habilitado";
    if !enabled {
        return WifiSnapshot {
            has_wifi: true,
            enabled: false,
            device,
            networks: Vec::new(),
        };
    }

    if rescan {
        let _ = run_nmcli(&["device", "wifi", "rescan"]);
    }

    let (_, cons) = run_nmcli(&["-t", "-f", "NAME,TYPE", "connection", "show"]);
    let mut saved: HashSet<String> = HashSet::new();
    for ln in cons.lines() {
        if let Some(name) = ln.strip_suffix(":802-11-wireless") {
            saved.insert(name.to_string());
        }
    }

    let (_, act_cons_raw) = run_nmcli(&["-t", "-f", "NAME,TYPE", "connection", "show", "--active"]);
    let mut active_conns: HashSet<String> = HashSet::new();
    for ln in act_cons_raw.lines() {
        if let Some(name) = ln.strip_suffix(":802-11-wireless") {
            active_conns.insert(name.to_string());
        }
    }

    let (_, raw) = run_nmcli(&[
        "-t",
        "-f",
        "ACTIVE,SSID,SIGNAL,SECURITY",
        "device",
        "wifi",
        "list",
        "--rescan",
        "no",
    ]);
    let mut map: HashMap<String, WifiNet> = HashMap::new();
    for ln in raw.lines() {
        let parts: Vec<&str> = ln.split(':').collect();
        if parts.len() < 4 {
            continue;
        }
        let ssid = parts[1].trim().to_string();
        if ssid.is_empty() {
            continue;
        }
        let act_tok = parts[0].trim().to_lowercase();
        let active = matches!(act_tok.as_str(), "yes" | "sim" | "*") || active_conns.contains(&ssid);
        let signal = parts[2].parse::<i32>().unwrap_or(0);
        let security = parts[3..].join(":").trim().to_string();
        let replace = match map.get(&ssid) {
            None => true,
            Some(prev) => (active && !prev.active) || (active == prev.active && signal > prev.signal),
        };
        if replace {
            let is_saved = saved.contains(&ssid);
            map.insert(
                ssid.clone(),
                WifiNet {
                    ssid,
                    active,
                    signal,
                    security,
                    saved: is_saved,
                },
            );
        }
    }

    let mut networks: Vec<WifiNet> = map.into_values().collect();
    networks.sort_by(|a, b| {
        b.active
            .cmp(&a.active)
            .then_with(|| b.signal.cmp(&a.signal))
            .then_with(|| a.ssid.to_lowercase().cmp(&b.ssid.to_lowercase()))
    });

    WifiSnapshot {
        has_wifi: true,
        enabled: true,
        device,
        networks,
    }
}

pub fn build_wifi_page(loc: &HashMap<String, String>) -> gtk4::Box {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 14);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(loc, "wifi.title", "Wi-Fi")));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);

    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "wifi.subtitle",
        "Conecte-se a redes sem fio via NetworkManager (nmcli). Em PCs sem placa Wi-Fi, o ícone na barra superior fica oculto automaticamente.",
    )));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&title);
    pane.append(&sub);

    let status_lbl = gtk4::Label::new(Some(""));
    status_lbl.add_css_class("card-desc");
    status_lbl.set_halign(gtk4::Align::Start);
    status_lbl.set_wrap(true);

    // Card 1: Controles gerais
    let ctrl_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    ctrl_card.add_css_class("card");

    let power_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
    power_row.add_css_class("card-row");
    let power_lbl = gtk4::Label::new(Some("Wi-Fi"));
    power_lbl.add_css_class("card-label");
    power_lbl.set_hexpand(true);
    power_lbl.set_halign(gtk4::Align::Start);
    let power_sw = gtk4::Switch::new();
    power_sw.set_valign(gtk4::Align::Center);
    power_row.append(&power_lbl);
    power_row.append(&power_sw);
    ctrl_card.append(&power_row);

    let sep1 = gtk4::Separator::new(gtk4::Orientation::Horizontal);
    sep1.add_css_class("card-sep");
    ctrl_card.append(&sep1);

    let bar_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
    bar_row.add_css_class("card-row");
    let bar_lbl = gtk4::Label::new(Some("Mostrar ícone na barra superior"));
    bar_lbl.add_css_class("card-label");
    bar_lbl.set_hexpand(true);
    bar_lbl.set_halign(gtk4::Align::Start);
    let bar_sw = gtk4::Switch::new();
    let show_wifi_init = read_show_wifi_menubar();
    bar_sw.set_active(show_wifi_init);
    bar_sw.set_valign(gtk4::Align::Center);
    let r_bar = {
        let sw_r = bar_sw.clone();
        crate::make_reset_btn(show_wifi_init, move || sw_r.set_active(true))
    };
    {
        let rb = r_bar.clone();
        bar_sw.connect_state_set(move |_, active| {
            rb.set_visible(!active);
            write_show_wifi_menubar(active);
            gtk4::glib::Propagation::Proceed
        });
    }
    bar_row.append(&bar_lbl);
    bar_row.append(&r_bar);
    bar_row.append(&bar_sw);
    ctrl_card.append(&bar_row);
    pane.append(&ctrl_card);

    // Cabeçalho da lista + botão Atualizar
    let hdr = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let net_title = gtk4::Label::new(Some("Redes Disponíveis"));
    net_title.add_css_class("section-title");
    net_title.set_hexpand(true);
    net_title.set_halign(gtk4::Align::Start);
    let rescan_btn = gtk4::Button::with_label("Atualizar");
    rescan_btn.add_css_class("btn-secondary");
    hdr.append(&net_title);
    hdr.append(&rescan_btn);
    pane.append(&hdr);

    // Caixa de senha inline
    let pw_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    pw_card.add_css_class("card");
    let pw_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    pw_row.add_css_class("card-row");
    let pw_entry = gtk4::PasswordEntry::new();
    pw_entry.set_property("placeholder-text", "Digite a senha do Wi-Fi...");
    pw_entry.set_show_peek_icon(true);
    pw_entry.set_hexpand(true);
    let pw_go = gtk4::Button::with_label("Conectar");
    pw_go.add_css_class("btn-primary");
    pw_row.append(&pw_entry);
    pw_row.append(&pw_go);
    pw_card.append(&pw_row);
    pw_card.set_visible(false);
    pane.append(&pw_card);

    let nets_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    nets_card.add_css_class("card");
    pane.append(&nets_card);
    pane.append(&status_lbl);

    let pw_target: Rc<RefCell<String>> = Rc::new(RefCell::new(String::new()));
    let updating: Rc<RefCell<bool>> = Rc::new(RefCell::new(false));
    let device_slot: Rc<RefCell<String>> = Rc::new(RefCell::new(String::new()));

    let refresh_fn: Rc<RefCell<Option<Rc<dyn Fn(bool)>>>> = Rc::new(RefCell::new(None));
    {
        let rf_holder = refresh_fn.clone();
        let nc = nets_card.clone();
        let psw = power_sw.clone();
        let rbtn = rescan_btn.clone();
        let st_l = status_lbl.clone();
        let pwc = pw_card.clone();
        let pwe = pw_entry.clone();
        let pwt = pw_target.clone();
        let upd = updating.clone();
        let dev_s = device_slot.clone();

        let func: Rc<dyn Fn(bool)> = Rc::new(move |rescan: bool| {
            let snap = fetch_wifi(rescan);
            *upd.borrow_mut() = true;
            *dev_s.borrow_mut() = snap.device.clone();
            psw.set_sensitive(snap.has_wifi);
            psw.set_active(snap.enabled);
            rbtn.set_sensitive(snap.has_wifi && snap.enabled);
            *upd.borrow_mut() = false;

            while let Some(c) = nc.first_child() {
                nc.remove(&c);
            }

            if !snap.has_wifi {
                let em = gtk4::Label::new(Some("Nenhum adaptador Wi-Fi detectado neste computador."));
                em.add_css_class("card-desc");
                em.set_halign(gtk4::Align::Start);
                em.set_margin_start(14);
                em.set_margin_end(14);
                em.set_margin_top(12);
                em.set_margin_bottom(12);
                nc.append(&em);
                return;
            }
            if !snap.enabled {
                let em = gtk4::Label::new(Some("Wi-Fi desativado."));
                em.add_css_class("card-desc");
                em.set_halign(gtk4::Align::Start);
                em.set_margin_start(14);
                em.set_margin_end(14);
                em.set_margin_top(12);
                em.set_margin_bottom(12);
                nc.append(&em);
                return;
            }
            if snap.networks.is_empty() {
                let em = gtk4::Label::new(Some("Nenhuma rede encontrada. Clique em Atualizar."));
                em.add_css_class("card-desc");
                em.set_halign(gtk4::Align::Start);
                em.set_margin_start(14);
                em.set_margin_end(14);
                em.set_margin_top(12);
                em.set_margin_bottom(12);
                nc.append(&em);
                return;
            }

            for (idx, net) in snap.networks.iter().enumerate() {
                if idx > 0 {
                    let sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
                    sep.add_css_class("card-sep");
                    nc.append(&sep);
                }
                let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
                row.add_css_class("card-row");

                let col = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
                col.set_hexpand(true);
                let nl = gtk4::Label::new(Some(&net.ssid));
                nl.add_css_class("card-label");
                nl.set_halign(gtk4::Align::Start);
                let meta = if net.active {
                    format!("Conectado • Sinal {}%", net.signal)
                } else {
                    let sec = if net.security.is_empty() || net.security == "--" {
                        "Aberta"
                    } else if net.saved {
                        "Salva"
                    } else {
                        "Protegida"
                    };
                    format!("Sinal {}% • {}", net.signal, sec)
                };
                let ml = gtk4::Label::new(Some(&meta));
                ml.add_css_class("card-desc");
                ml.set_halign(gtk4::Align::Start);
                col.append(&nl);
                col.append(&ml);
                row.append(&col);

                if net.saved && !net.active {
                    let forget_btn = gtk4::Button::with_label("Esquecer");
                    forget_btn.add_css_class("btn-secondary");
                    let ssid_f = net.ssid.clone();
                    let st_f = st_l.clone();
                    let rfh = rf_holder.clone();
                    forget_btn.connect_clicked(move |_| {
                        let (ok, out) = run_nmcli(&["connection", "delete", &ssid_f]);
                        st_f.set_text(&if ok {
                            format!("✓ Rede esquecida: {}", ssid_f)
                        } else {
                            out
                        });
                        if let Some(f) = rfh.borrow().as_ref() {
                            f(false);
                        }
                    });
                    row.append(&forget_btn);
                }

                let act_btn = gtk4::Button::with_label(if net.active {
                    "Desconectar"
                } else {
                    "Conectar"
                });
                act_btn.add_css_class(if net.active {
                    "btn-secondary"
                } else {
                    "btn-primary"
                });
                let net_c = net.clone();
                let dev_c = dev_s.clone();
                let st_c = st_l.clone();
                let pwc_c = pwc.clone();
                let pwe_c = pwe.clone();
                let pwt_c = pwt.clone();
                let rfh = rf_holder.clone();
                act_btn.connect_clicked(move |_| {
                    if net_c.active {
                        let dev = dev_c.borrow().clone();
                        let (ok, out) = run_nmcli(&["device", "disconnect", &dev]);
                        signal_waybar_wifi();
                        st_c.set_text(&if ok {
                            format!("✓ Desconectado de {}", net_c.ssid)
                        } else {
                            out
                        });
                        if let Some(f) = rfh.borrow().as_ref() {
                            f(false);
                        }
                        return;
                    }
                    let needs_pw = !net_c.saved && !net_c.security.is_empty() && net_c.security != "--";
                    if needs_pw {
                        *pwt_c.borrow_mut() = net_c.ssid.clone();
                        pwe_c.set_text("");
                        pwc_c.set_visible(true);
                        pwe_c.grab_focus();
                        st_c.set_text(&format!("Digite a senha para \"{}\".", net_c.ssid));
                        return;
                    }
                    let (ok, out) = run_nmcli(&["device", "wifi", "connect", &net_c.ssid]);
                    signal_waybar_wifi();
                    st_c.set_text(&if ok {
                        format!("✓ Conectado a {}", net_c.ssid)
                    } else {
                        out
                    });
                    if let Some(f) = rfh.borrow().as_ref() {
                        f(false);
                    }
                });
                row.append(&act_btn);
                nc.append(&row);
            }
        });

        *refresh_fn.borrow_mut() = Some(func.clone());
        func(false);
    }

    {
        let rfh = refresh_fn.clone();
        let upd = updating.clone();
        power_sw.connect_state_set(move |_, active| {
            if *upd.borrow() {
                return gtk4::glib::Propagation::Proceed;
            }
            let _ = run_nmcli(&["radio", "wifi", if active { "on" } else { "off" }]);
            signal_waybar_wifi();
            if let Some(f) = rfh.borrow().as_ref() {
                f(false);
            }
            gtk4::glib::Propagation::Proceed
        });
    }

    {
        let rfh = refresh_fn.clone();
        rescan_btn.connect_clicked(move |_| {
            if let Some(f) = rfh.borrow().as_ref() {
                f(true);
            }
        });
    }

    {
        let rfh = refresh_fn.clone();
        let pwt = pw_target.clone();
        let pwe = pw_entry.clone();
        let pwc = pw_card.clone();
        let st_c = status_lbl.clone();
        pw_go.connect_clicked(move |_| {
            let ssid = pwt.borrow().clone();
            let pw = pwe.text().to_string();
            if ssid.is_empty() || pw.is_empty() {
                return;
            }
            pwc.set_visible(false);
            let (ok, out) = run_nmcli(&["device", "wifi", "connect", &ssid, "password", &pw]);
            signal_waybar_wifi();
            st_c.set_text(&if ok {
                format!("✓ Conectado a {}", ssid)
            } else {
                out
            });
            if let Some(f) = rfh.borrow().as_ref() {
                f(false);
            }
        });
    }

    pane
}
