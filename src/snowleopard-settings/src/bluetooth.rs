use gtk4::glib;
use gtk4::prelude::*;
use std::cell::{Cell, RefCell};
use std::process::{Child, Command, Stdio};
use std::rc::Rc;
use std::sync::mpsc;
use std::time::Duration;

#[derive(Debug, Clone)]
struct BtDevice {
    mac: String,
    name: String,
    paired: bool,
    connected: bool,
    battery: Option<i32>,
}

#[derive(Debug, Clone)]
struct BtState {
    has_controller: bool,
    controller_name: String,
    controller_mac: String,
    powered: bool,
    discovering: bool,
    devices: Vec<BtDevice>,
}

fn strip_ansi(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let mut chars = input.chars().peekable();
    while let Some(c) = chars.next() {
        if c == '\x1b' && chars.peek() == Some(&'[') {
            chars.next();
            while let Some(nc) = chars.next() {
                if nc.is_ascii_alphabetic() {
                    break;
                }
            }
        } else {
            out.push(c);
        }
    }
    out
}

fn run_bt(args: &[&str]) -> (bool, String) {
    match Command::new("bluetoothctl")
        .args(args)
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .output()
    {
        Ok(o) => {
            let mut combined = String::from_utf8_lossy(&o.stdout).to_string();
            let err = String::from_utf8_lossy(&o.stderr);
            if !err.trim().is_empty() {
                if !combined.is_empty() {
                    combined.push('\n');
                }
                combined.push_str(&err);
            }
            (o.status.success(), strip_ansi(combined.trim()))
        }
        Err(e) => (false, e.to_string()),
    }
}

fn signal_waybar_bluetooth() {
    let _ = Command::new("pkill")
        .args(["-RTMIN+9", "waybar"])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn();
}

fn parse_battery(info: &str) -> Option<i32> {
    for line in info.lines() {
        let trimmed = line.trim();
        if trimmed.starts_with("Battery Percentage:") {
            if let Some(start) = trimmed.rfind('(') {
                if let Some(end) = trimmed[start + 1..].find(')') {
                    if let Ok(pct) = trimmed[start + 1..start + 1 + end].trim().parse::<i32>() {
                        return Some(pct);
                    }
                }
            }
        }
    }
    None
}

fn fetch_bt_state() -> BtState {
    let (ok, show_out) = run_bt(&["show"]);
    if !ok || show_out.is_empty() || show_out.contains("No default controller") {
        return BtState {
            has_controller: false,
            controller_name: String::new(),
            controller_mac: String::new(),
            powered: false,
            discovering: false,
            devices: Vec::new(),
        };
    }

    let mut controller_mac = String::new();
    let mut controller_name = String::from("Bluetooth");
    let mut powered = false;
    let mut discovering = false;

    for line in show_out.lines() {
        let t = line.trim();
        if let Some(rest) = t.strip_prefix("Controller ") {
            if let Some(mac) = rest.split_whitespace().next() {
                controller_mac = mac.to_string();
            }
        } else if let Some(rest) = t.strip_prefix("Alias:") {
            let v = rest.trim();
            if !v.is_empty() {
                controller_name = v.to_string();
            }
        } else if t == "Powered: yes" {
            powered = true;
        } else if t == "Discovering: yes" {
            discovering = true;
        }
    }

    let mut devices = Vec::new();
    if powered {
        let (_, dev_out) = run_bt(&["devices"]);
        for line in dev_out.lines() {
            let t = line.trim();
            if let Some(rest) = t.strip_prefix("Device ") {
                let mut parts = rest.splitn(2, ' ');
                let mac = parts.next().unwrap_or("").trim().to_string();
                if mac.len() != 17 {
                    continue;
                }
                let raw_name = parts.next().unwrap_or("").trim();
                let name = if raw_name.is_empty() {
                    mac.clone()
                } else {
                    raw_name.to_string()
                };
                let (_, info) = run_bt(&["info", &mac]);
                let paired = info.contains("Paired: yes");
                let connected = info.contains("Connected: yes");
                let battery = parse_battery(&info);
                devices.push(BtDevice {
                    mac,
                    name,
                    paired,
                    connected,
                    battery,
                });
            }
        }
        devices.sort_by(|a, b| {
            b.connected
                .cmp(&a.connected)
                .then_with(|| b.paired.cmp(&a.paired))
                .then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase()))
        });
    }

    BtState {
        has_controller: true,
        controller_name,
        controller_mac,
        powered,
        discovering,
        devices,
    }
}

pub fn build_bluetooth_pane(
    show_menubar_init: bool,
    only_when_available_init: bool,
    on_toggle_menubar: Rc<dyn Fn(bool)>,
    on_toggle_only_when_available: Rc<dyn Fn(bool)>,
) -> (gtk4::Box, Rc<dyn Fn()>) {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some("Bluetooth"));
    title.add_css_class("pane-title");
    title.set_halign(gtk4::Align::Start);
    pane.append(&title);

    let sub = gtk4::Label::new(Some(
        "Gerencie o adaptador Bluetooth, conecte dispositivos próximos e controle o ícone na barra superior.",
    ));
    sub.add_css_class("pane-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&sub);

    // ---- Card 1: Estado do Adaptador ----
    let power_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    power_card.add_css_class("pref-card");

    let power_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
    power_txt.set_hexpand(true);
    let power_lbl = gtk4::Label::new(Some("Bluetooth"));
    power_lbl.add_css_class("card-label");
    power_lbl.set_halign(gtk4::Align::Start);
    let power_desc = gtk4::Label::new(Some("Verificando adaptador..."));
    power_desc.add_css_class("card-desc");
    power_desc.set_halign(gtk4::Align::Start);
    power_desc.set_wrap(true);
    power_txt.append(&power_lbl);
    power_txt.append(&power_desc);
    power_card.append(&power_txt);

    let power_sw = gtk4::Switch::new();
    power_sw.set_valign(gtk4::Align::Center);
    power_card.append(&power_sw);
    pane.append(&power_card);

    // ---- Card 2: Ícone na Barra Superior ----
    let bar_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    bar_card.add_css_class("pref-card");

    let bar_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let bar_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
    bar_txt.set_hexpand(true);
    let bar_lbl = gtk4::Label::new(Some("Mostrar ícone na barra superior"));
    bar_lbl.add_css_class("card-label");
    bar_lbl.set_halign(gtk4::Align::Start);
    let bar_desc = gtk4::Label::new(Some(
        "Exibe o ícone de Bluetooth no painel superior para acesso rápido aos dispositivos.",
    ));
    bar_desc.add_css_class("card-desc");
    bar_desc.set_halign(gtk4::Align::Start);
    bar_desc.set_wrap(true);
    bar_txt.append(&bar_lbl);
    bar_txt.append(&bar_desc);
    bar_row.append(&bar_txt);

    let bar_sw = gtk4::Switch::new();
    bar_sw.set_active(show_menubar_init);
    bar_sw.set_valign(gtk4::Align::Center);
    let r_bar = {
        let sw_r = bar_sw.clone();
        crate::make_reset_btn(show_menubar_init, move || sw_r.set_active(true))
    };
    bar_row.append(&r_bar);
    bar_row.append(&bar_sw);
    bar_card.append(&bar_row);

    let avail_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let avail_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
    avail_txt.set_hexpand(true);
    let avail_lbl = gtk4::Label::new(Some("Mostrar somente quando disponível"));
    avail_lbl.add_css_class("card-label");
    avail_lbl.set_halign(gtk4::Align::Start);
    let avail_desc = gtk4::Label::new(Some(
        "Oculta o ícone da barra superior quando nenhum adaptador Bluetooth estiver conectado.",
    ));
    avail_desc.add_css_class("card-desc");
    avail_desc.set_halign(gtk4::Align::Start);
    avail_desc.set_wrap(true);
    avail_txt.append(&avail_lbl);
    avail_txt.append(&avail_desc);
    avail_row.append(&avail_txt);

    let avail_sw = gtk4::Switch::new();
    avail_sw.set_active(only_when_available_init);
    avail_sw.set_sensitive(show_menubar_init);
    avail_sw.set_valign(gtk4::Align::Center);
    let r_avail = {
        let sw_r = avail_sw.clone();
        crate::make_reset_btn(!only_when_available_init, move || sw_r.set_active(false))
    };
    {
        let rb = r_avail.clone();
        avail_sw.connect_state_set(move |_, active| {
            rb.set_visible(active);
            on_toggle_only_when_available(active);
            signal_waybar_bluetooth();
            glib::Propagation::Proceed
        });
    }
    avail_row.append(&r_avail);
    avail_row.append(&avail_sw);
    bar_card.append(&avail_row);

    {
        let avail_sw_c = avail_sw.clone();
        let rb = r_bar.clone();
        bar_sw.connect_state_set(move |_, active| {
            rb.set_visible(!active);
            avail_sw_c.set_sensitive(active);
            on_toggle_menubar(active);
            signal_waybar_bluetooth();
            glib::Propagation::Proceed
        });
    }
    pane.append(&bar_card);

    // ---- Card 3: Dispositivos Próximos e Pareados ----
    let dev_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    dev_card.add_css_class("pref-card");

    let dev_hdr = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let dev_lbl = gtk4::Label::new(Some("Dispositivos"));
    dev_lbl.add_css_class("card-label");
    dev_lbl.set_halign(gtk4::Align::Start);
    dev_lbl.set_hexpand(true);
    dev_hdr.append(&dev_lbl);

    let scan_btn = gtk4::Button::with_label("Buscar dispositivos");
    scan_btn.add_css_class("sec-btn");
    dev_hdr.append(&scan_btn);

    let refresh_btn = gtk4::Button::with_label("Atualizar");
    refresh_btn.add_css_class("sec-btn");
    dev_hdr.append(&refresh_btn);
    dev_card.append(&dev_hdr);

    let status_lbl = gtk4::Label::new(None);
    status_lbl.add_css_class("card-desc");
    status_lbl.set_halign(gtk4::Align::Start);
    status_lbl.set_wrap(true);
    status_lbl.set_visible(false);
    dev_card.append(&status_lbl);

    let devices_box = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
    dev_card.append(&devices_box);
    pane.append(&dev_card);

    // Estado compartilhado
    let updating = Rc::new(Cell::new(false));
    let busy = Rc::new(Cell::new(false));
    let scan_proc: Rc<RefCell<Option<Child>>> = Rc::new(RefCell::new(None));
    let refresh_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));

    let is_local_scanning = {
        let sp = scan_proc.clone();
        Rc::new(move || -> bool {
            let mut guard = sp.borrow_mut();
            if let Some(child) = guard.as_mut() {
                match child.try_wait() {
                    Ok(None) => return true,
                    _ => {
                        *guard = None;
                        return false;
                    }
                }
            }
            false
        })
    };

    let render_state: Rc<dyn Fn(BtState)> = {
        let updating = updating.clone();
        let busy = busy.clone();
        let power_desc = power_desc.clone();
        let power_sw = power_sw.clone();
        let scan_btn = scan_btn.clone();
        let devices_box = devices_box.clone();
        let status_lbl = status_lbl.clone();
        let is_local_scanning = is_local_scanning.clone();
        let refresh_slot = refresh_slot.clone();

        Rc::new(move |st: BtState| {
            updating.set(true);

            let scanning = st.discovering || is_local_scanning();
            power_sw.set_sensitive(st.has_controller && !busy.get());
            power_sw.set_active(st.powered);

            if !st.has_controller {
                power_desc.set_text("Nenhum adaptador Bluetooth encontrado no sistema.");
            } else if st.powered {
                power_desc.set_text(&format!(
                    "{} ({}) • Ativado",
                    st.controller_name, st.controller_mac
                ));
            } else {
                power_desc.set_text(&format!(
                    "{} ({}) • Desativado",
                    st.controller_name, st.controller_mac
                ));
            }

            scan_btn.set_sensitive(st.has_controller && st.powered && !busy.get());
            scan_btn.set_label(if scanning {
                "Parar busca"
            } else {
                "Buscar dispositivos"
            });

            while let Some(c) = devices_box.first_child() {
                devices_box.remove(&c);
            }

            if !st.has_controller {
                let l = gtk4::Label::new(Some("Conecte um adaptador Bluetooth para buscar dispositivos."));
                l.add_css_class("card-desc");
                l.set_halign(gtk4::Align::Start);
                devices_box.append(&l);
            } else if !st.powered {
                let l = gtk4::Label::new(Some("Ative o Bluetooth acima para listar e conectar dispositivos."));
                l.add_css_class("card-desc");
                l.set_halign(gtk4::Align::Start);
                devices_box.append(&l);
            } else if st.devices.is_empty() {
                let msg = if scanning {
                    "Procurando dispositivos Bluetooth próximos..."
                } else {
                    "Nenhum dispositivo encontrado. Clique em \"Buscar dispositivos\"."
                };
                let l = gtk4::Label::new(Some(msg));
                l.add_css_class("card-desc");
                l.set_halign(gtk4::Align::Start);
                devices_box.append(&l);
            } else {
                for dev in st.devices {
                    let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
                    row.set_margin_top(2);
                    row.set_margin_bottom(2);

                    let info_box = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
                    info_box.set_hexpand(true);

                    let name_lbl = gtk4::Label::new(Some(&dev.name));
                    name_lbl.add_css_class("card-label");
                    name_lbl.set_halign(gtk4::Align::Start);
                    info_box.append(&name_lbl);

                    let state_str = if dev.connected {
                        if let Some(bat) = dev.battery {
                            format!("Conectado • Bateria {}% • {}", bat, dev.mac)
                        } else {
                            format!("Conectado • {}", dev.mac)
                        }
                    } else if dev.paired {
                        format!("Pareado • {}", dev.mac)
                    } else {
                        format!("Disponível • {}", dev.mac)
                    };
                    let meta_lbl = gtk4::Label::new(Some(&state_str));
                    meta_lbl.add_css_class("card-desc");
                    meta_lbl.set_halign(gtk4::Align::Start);
                    info_box.append(&meta_lbl);
                    row.append(&info_box);

                    let actions = gtk4::Box::new(gtk4::Orientation::Horizontal, 6);
                    actions.set_valign(gtk4::Align::Center);

                    let spawn_action = |action: &'static str, mac: String, label: String| {
                        let busy_c = busy.clone();
                        let status_c = status_lbl.clone();
                        let rslot = refresh_slot.clone();
                        move |_: &gtk4::Button| {
                            if busy_c.get() {
                                return;
                            }
                            busy_c.set(true);
                            status_c.set_text(&label);
                            status_c.set_visible(true);

                            let (tx, rx) = mpsc::channel::<(bool, String)>();
                            let mac_bg = mac.clone();
                            std::thread::spawn(move || {
                                let res = match action {
                                    "connect" => {
                                        let _ = run_bt(&["trust", &mac_bg]);
                                        let (ok, out) = run_bt(&["connect", &mac_bg]);
                                        let good = ok
                                            && (out.contains("Connection successful")
                                                || out.contains("Connected: yes"));
                                        (good, out)
                                    }
                                    "pair" => {
                                        let (ok, out) = run_bt(&["pair", &mac_bg]);
                                        if ok {
                                            let _ = run_bt(&["trust", &mac_bg]);
                                        }
                                        (ok, out)
                                    }
                                    "disconnect" => run_bt(&["disconnect", &mac_bg]),
                                    "remove" => run_bt(&["remove", &mac_bg]),
                                    _ => (false, "Ação inválida".to_string()),
                                };
                                signal_waybar_bluetooth();
                                let _ = tx.send(res);
                            });

                            let busy_done = busy_c.clone();
                            let status_done = status_c.clone();
                            let rslot_done = rslot.clone();
                            glib::timeout_add_local(Duration::from_millis(80), move || {
                                match rx.try_recv() {
                                    Ok((ok, out)) => {
                                        busy_done.set(false);
                                        if ok {
                                            status_done.set_visible(false);
                                        } else {
                                            let msg = out
                                                .lines()
                                                .last()
                                                .unwrap_or("Falha ao executar ação Bluetooth.")
                                                .to_string();
                                            status_done.set_text(&msg);
                                            status_done.set_visible(true);
                                        }
                                        if let Some(rf) = rslot_done.borrow().as_ref() {
                                            rf();
                                        }
                                        glib::ControlFlow::Break
                                    }
                                    Err(mpsc::TryRecvError::Empty) => glib::ControlFlow::Continue,
                                    Err(mpsc::TryRecvError::Disconnected) => {
                                        busy_done.set(false);
                                        glib::ControlFlow::Break
                                    }
                                }
                            });
                        }
                    };

                    if dev.connected {
                        let disc_btn = gtk4::Button::with_label("Desconectar");
                        disc_btn.add_css_class("sec-btn");
                        disc_btn.connect_clicked(spawn_action(
                            "disconnect",
                            dev.mac.clone(),
                            format!("Desconectando {}...", dev.name),
                        ));
                        actions.append(&disc_btn);
                    } else {
                        if !dev.paired {
                            let pair_btn = gtk4::Button::with_label("Parear");
                            pair_btn.add_css_class("sec-btn");
                            pair_btn.connect_clicked(spawn_action(
                                "pair",
                                dev.mac.clone(),
                                format!("Pareando com {}...", dev.name),
                            ));
                            actions.append(&pair_btn);
                        }
                        let conn_btn = gtk4::Button::with_label("Conectar");
                        conn_btn.add_css_class("primary-btn");
                        conn_btn.connect_clicked(spawn_action(
                            "connect",
                            dev.mac.clone(),
                            format!("Conectando a {}...", dev.name),
                        ));
                        actions.append(&conn_btn);
                    }

                    if dev.paired {
                        let rem_btn = gtk4::Button::with_label("Esquecer");
                        rem_btn.add_css_class("sec-btn");
                        rem_btn.connect_clicked(spawn_action(
                            "remove",
                            dev.mac.clone(),
                            format!("Removendo {}...", dev.name),
                        ));
                        actions.append(&rem_btn);
                    }

                    row.append(&actions);
                    devices_box.append(&row);
                }
            }

            updating.set(false);
        })
    };

    let refresh_fn: Rc<dyn Fn()> = {
        let render = render_state.clone();
        Rc::new(move || {
            let (tx, rx) = mpsc::channel::<BtState>();
            std::thread::spawn(move || {
                let _ = tx.send(fetch_bt_state());
            });
            let render_c = render.clone();
            glib::timeout_add_local(Duration::from_millis(60), move || match rx.try_recv() {
                Ok(st) => {
                    render_c(st);
                    glib::ControlFlow::Break
                }
                Err(mpsc::TryRecvError::Empty) => glib::ControlFlow::Continue,
                Err(mpsc::TryRecvError::Disconnected) => glib::ControlFlow::Break,
            });
        })
    };
    *refresh_slot.borrow_mut() = Some(refresh_fn.clone());

    // Switch de energia do adaptador
    {
        let upd = updating.clone();
        let busy_c = busy.clone();
        let sp = scan_proc.clone();
        let rfn = refresh_fn.clone();
        power_sw.connect_state_set(move |_, active| {
            if upd.get() {
                return glib::Propagation::Proceed;
            }
            if !active {
                if let Some(mut child) = sp.borrow_mut().take() {
                    let _ = child.kill();
                }
            }
            busy_c.set(true);
            let (tx, rx) = mpsc::channel::<()>();
            std::thread::spawn(move || {
                let _ = run_bt(&["power", if active { "on" } else { "off" }]);
                signal_waybar_bluetooth();
                let _ = tx.send(());
            });
            let busy_done = busy_c.clone();
            let rfn_done = rfn.clone();
            glib::timeout_add_local(Duration::from_millis(80), move || match rx.try_recv() {
                Ok(()) => {
                    busy_done.set(false);
                    rfn_done();
                    glib::ControlFlow::Break
                }
                Err(mpsc::TryRecvError::Empty) => glib::ControlFlow::Continue,
                Err(mpsc::TryRecvError::Disconnected) => {
                    busy_done.set(false);
                    glib::ControlFlow::Break
                }
            });
            glib::Propagation::Proceed
        });
    }

    // Botão Buscar / Parar busca
    {
        let sp = scan_proc.clone();
        let is_scan = is_local_scanning.clone();
        let rfn = refresh_fn.clone();
        let status_c = status_lbl.clone();
        scan_btn.connect_clicked(move |_| {
            if is_scan() {
                if let Some(mut child) = sp.borrow_mut().take() {
                    let _ = child.kill();
                }
                std::thread::spawn(|| {
                    let _ = run_bt(&["scan", "off"]);
                });
                status_c.set_visible(false);
                rfn();
                return;
            }

            match Command::new("bluetoothctl")
                .args(["--timeout", "15", "scan", "on"])
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .spawn()
            {
                Ok(child) => {
                    *sp.borrow_mut() = Some(child);
                    status_c.set_text("Buscando dispositivos próximos por 15 segundos...");
                    status_c.set_visible(true);
                    rfn();

                    let is_scan_poll = is_scan.clone();
                    let rfn_poll = rfn.clone();
                    let status_poll = status_c.clone();
                    glib::timeout_add_local(Duration::from_millis(2500), move || {
                        rfn_poll();
                        if is_scan_poll() {
                            glib::ControlFlow::Continue
                        } else {
                            status_poll.set_visible(false);
                            glib::ControlFlow::Break
                        }
                    });
                }
                Err(e) => {
                    status_c.set_text(&format!("Erro ao iniciar busca: {}", e));
                    status_c.set_visible(true);
                }
            }
        });
    }

    // Botão Atualizar
    {
        let rfn = refresh_fn.clone();
        refresh_btn.connect_clicked(move |_| {
            rfn();
        });
    }

    refresh_fn();
    (pane, refresh_fn)
}
