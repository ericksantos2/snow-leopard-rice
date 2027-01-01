use gtk4::prelude::*;
use serde_json::Value;
use std::cell::Cell;
use std::process::{Command, Stdio};
use std::rc::Rc;

#[derive(Debug, Clone)]
struct AudioDevice {
    name: String,
    description: String,
    volume: i32,
    mute: bool,
}

#[derive(Debug, Clone)]
struct AppStream {
    index: u32,
    label: String,
    volume: i32,
    mute: bool,
}

fn run_cmd(args: &[&str]) -> String {
    Command::new("pactl")
        .args(args)
        .stderr(Stdio::null())
        .output()
        .ok()
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .unwrap_or_default()
        .trim()
        .to_string()
}

fn spawn_pactl(args: &[&str]) {
    let _ = Command::new("pactl")
        .args(args)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn();
}

fn run_pactl_sync(args: &[&str]) {
    let _ = Command::new("pactl")
        .args(args)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status();
}

fn extract_volume_pct(obj: &Value) -> i32 {
    if let Some(vol_map) = obj.get("volume").and_then(|v| v.as_object()) {
        for (_ch, info) in vol_map {
            if let Some(pct_str) = info.get("value_percent").and_then(|v| v.as_str()) {
                if let Ok(n) = pct_str.trim().trim_end_matches('%').parse::<i32>() {
                    return n.clamp(0, 150);
                }
            }
        }
    }
    0
}

fn prettify_device_name(desc: &str) -> String {
    let mut s = desc.trim().to_string();
    for suffix in [
        " Analog Stereo",
        " Digital Stereo (HDMI)",
        " Digital Stereo (IEC958)",
        " Pro",
    ] {
        if s.ends_with(suffix) && s.len() > suffix.len() + 3 {
            s.truncate(s.len() - suffix.len());
        }
    }
    if s.is_empty() {
        "Dispositivo de Áudio".to_string()
    } else {
        s
    }
}

fn list_sinks() -> (String, Vec<AudioDevice>) {
    let default_sink = run_cmd(&["get-default-sink"]);
    let raw = run_cmd(&["--format=json", "list", "sinks"]);
    let mut out = Vec::new();
    if let Ok(Value::Array(arr)) = serde_json::from_str::<Value>(&raw) {
        for item in arr {
            let name = item.get("name").and_then(|v| v.as_str()).unwrap_or("").to_string();
            if name.is_empty() {
                continue;
            }
            let desc = item
                .get("description")
                .and_then(|v| v.as_str())
                .unwrap_or(&name);
            let description = prettify_device_name(desc);
            out.push(AudioDevice {
                name,
                description,
                volume: extract_volume_pct(&item),
                mute: item.get("mute").and_then(|v| v.as_bool()).unwrap_or(false),
            });
        }
    }
    (default_sink, out)
}

fn list_sources() -> (String, Vec<AudioDevice>) {
    let default_src = run_cmd(&["get-default-source"]);
    let raw = run_cmd(&["--format=json", "list", "sources"]);
    let mut out = Vec::new();
    if let Ok(Value::Array(arr)) = serde_json::from_str::<Value>(&raw) {
        for item in arr {
            let name = item.get("name").and_then(|v| v.as_str()).unwrap_or("").to_string();
            if name.is_empty() || name.ends_with(".monitor") {
                continue;
            }
            let desc = item
                .get("description")
                .and_then(|v| v.as_str())
                .unwrap_or(&name);
            let description = prettify_device_name(desc);
            out.push(AudioDevice {
                name,
                description,
                volume: extract_volume_pct(&item),
                mute: item.get("mute").and_then(|v| v.as_bool()).unwrap_or(false),
            });
        }
    }
    (default_src, out)
}

fn list_sink_inputs() -> Vec<AppStream> {
    let raw = run_cmd(&["--format=json", "list", "sink-inputs"]);
    let mut out = Vec::new();
    if let Ok(Value::Array(arr)) = serde_json::from_str::<Value>(&raw) {
        for item in arr {
            let idx = item.get("index").and_then(|v| v.as_u64()).unwrap_or(0) as u32;
            let props = item.get("properties");
            let app_name = props
                .and_then(|p| p.get("application.name"))
                .and_then(|v| v.as_str())
                .unwrap_or("Aplicativo");
            let media_name = props
                .and_then(|p| p.get("media.name"))
                .and_then(|v| v.as_str())
                .unwrap_or("");
            let label = if !media_name.is_empty()
                && !media_name.eq_ignore_ascii_case(app_name)
                && media_name.len() <= 36
            {
                format!("{app_name} — {media_name}")
            } else {
                app_name.to_string()
            };
            out.push(AppStream {
                index: idx,
                label,
                volume: extract_volume_pct(&item),
                mute: item.get("mute").and_then(|v| v.as_bool()).unwrap_or(false),
            });
        }
    }
    out
}

fn clear_box(b: &gtk4::Box) {
    while let Some(child) = b.first_child() {
        b.remove(&child);
    }
}

fn disable_scale_scroll(scale: &gtk4::Scale) {
    let ctrls = scale.observe_controllers();
    let mut to_rm = Vec::new();
    for i in 0..ctrls.n_items() {
        if let Some(obj) = ctrls.item(i) {
            if let Ok(c) = obj.downcast::<gtk4::EventControllerScroll>() {
                to_rm.push(c);
            }
        }
    }
    for c in to_rm {
        scale.remove_controller(&c);
    }
}

pub fn build_sound_pane(
    show_mixer_init: bool,
    on_toggle_mixer: Rc<dyn Fn(bool)>,
) -> (gtk4::Box, Rc<dyn Fn()>) {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
    pane.add_css_class("content-pane");

    // Header row with title + refresh + pavucontrol shortcut
    let hdr_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let title = gtk4::Label::new(Some("Som"));
    title.add_css_class("pane-title");
    title.set_halign(gtk4::Align::Start);
    title.set_hexpand(true);
    hdr_row.append(&title);

    let btn_refresh = gtk4::Button::with_label("Atualizar");
    btn_refresh.add_css_class("sec-btn");
    btn_refresh.set_valign(gtk4::Align::Center);
    hdr_row.append(&btn_refresh);

    let btn_pavu = gtk4::Button::with_label("Mixer Avançado");
    btn_pavu.add_css_class("sec-btn");
    btn_pavu.set_valign(gtk4::Align::Center);
    btn_pavu.connect_clicked(|_| {
        let _ = Command::new("pavucontrol")
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn();
    });
    hdr_row.append(&btn_pavu);
    pane.append(&hdr_row);

    let sub = gtk4::Label::new(Some(
        "Controle o volume de saída, microfone, dispositivos e o áudio de cada aplicativo.",
    ));
    sub.add_css_class("pane-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&sub);

    // ---- Card 0: Menu Bar Mixer Toggle ----
    let mix_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    mix_card.add_css_class("pref-card");
    let mix_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
    mix_txt.set_hexpand(true);
    let mix_lbl = gtk4::Label::new(Some("Mixer no Menu de Volume"));
    mix_lbl.add_css_class("card-label");
    mix_lbl.set_halign(gtk4::Align::Start);
    let mix_desc = gtk4::Label::new(Some(
        "Mostra o controle de volume por aplicativo ao clicar no ícone de som da barra superior.",
    ));
    mix_desc.add_css_class("card-desc");
    mix_desc.set_halign(gtk4::Align::Start);
    mix_desc.set_wrap(true);
    mix_txt.append(&mix_lbl);
    mix_txt.append(&mix_desc);
    mix_card.append(&mix_txt);

    let mix_sw = gtk4::Switch::new();
    mix_sw.set_active(show_mixer_init);
    mix_sw.set_valign(gtk4::Align::Center);
    let r_mix = {
        let sw_r = mix_sw.clone();
        crate::make_reset_btn(show_mixer_init, move || sw_r.set_active(true))
    };
    {
        let rb = r_mix.clone();
        mix_sw.connect_state_set(move |_, active| {
            rb.set_visible(!active);
            on_toggle_mixer(active);
            gtk4::glib::Propagation::Proceed
        });
    }
    mix_card.append(&r_mix);
    mix_card.append(&mix_sw);
    pane.append(&mix_card);

    let updating = Rc::new(Cell::new(false));

    // ---- Card 1: Output ----
    let out_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    out_card.add_css_class("pref-card");

    let out_hdr = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let out_lbl = gtk4::Label::new(Some("Saída de Áudio"));
    out_lbl.add_css_class("card-label");
    out_lbl.set_halign(gtk4::Align::Start);
    out_lbl.set_hexpand(true);
    out_hdr.append(&out_lbl);

    let out_pct = gtk4::Label::new(Some("0%"));
    out_pct.add_css_class("card-desc");
    out_hdr.append(&out_pct);

    let out_mute_btn = gtk4::Button::with_label("Silenciar");
    out_mute_btn.add_css_class("sec-btn");
    out_hdr.append(&out_mute_btn);
    out_card.append(&out_hdr);

    let out_scale = gtk4::Scale::with_range(gtk4::Orientation::Horizontal, 0.0, 100.0, 2.0);
    out_scale.set_draw_value(false);
    out_scale.set_hexpand(true);
    disable_scale_scroll(&out_scale);
    out_card.append(&out_scale);

    let out_dev_lbl = gtk4::Label::new(Some("Dispositivos de saída"));
    out_dev_lbl.add_css_class("card-desc");
    out_dev_lbl.set_halign(gtk4::Align::Start);
    out_card.append(&out_dev_lbl);

    let out_devices_box = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
    out_card.append(&out_devices_box);
    pane.append(&out_card);

    // ---- Card 2: Input (Microphone) ----
    let in_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    in_card.add_css_class("pref-card");

    let in_hdr = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let in_lbl = gtk4::Label::new(Some("Entrada (Microfone)"));
    in_lbl.add_css_class("card-label");
    in_lbl.set_halign(gtk4::Align::Start);
    in_lbl.set_hexpand(true);
    in_hdr.append(&in_lbl);

    let in_pct = gtk4::Label::new(Some("0%"));
    in_pct.add_css_class("card-desc");
    in_hdr.append(&in_pct);

    let in_mute_btn = gtk4::Button::with_label("Silenciar");
    in_mute_btn.add_css_class("sec-btn");
    in_hdr.append(&in_mute_btn);
    in_card.append(&in_hdr);

    let in_scale = gtk4::Scale::with_range(gtk4::Orientation::Horizontal, 0.0, 100.0, 2.0);
    in_scale.set_draw_value(false);
    in_scale.set_hexpand(true);
    disable_scale_scroll(&in_scale);
    in_card.append(&in_scale);

    let in_dev_lbl = gtk4::Label::new(Some("Dispositivos de entrada"));
    in_dev_lbl.add_css_class("card-desc");
    in_dev_lbl.set_halign(gtk4::Align::Start);
    in_card.append(&in_dev_lbl);

    let in_devices_box = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
    in_card.append(&in_devices_box);
    pane.append(&in_card);

    // ---- Card 3: Per-Application Volume ----
    let apps_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    apps_card.add_css_class("pref-card");

    let apps_lbl = gtk4::Label::new(Some("Volume por Aplicativo"));
    apps_lbl.add_css_class("card-label");
    apps_lbl.set_halign(gtk4::Align::Start);
    apps_card.append(&apps_lbl);

    let apps_box = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
    apps_card.append(&apps_box);
    pane.append(&apps_card);

    // Slider callbacks
    {
        let upd = updating.clone();
        let pct = out_pct.clone();
        let mbtn = out_mute_btn.clone();
        out_scale.connect_value_changed(move |sc| {
            if upd.get() {
                return;
            }
            let val = sc.value().round() as i32;
            let val_s = format!("{val}%");
            spawn_pactl(&["set-sink-mute", "@DEFAULT_SINK@", "0"]);
            spawn_pactl(&["set-sink-volume", "@DEFAULT_SINK@", &val_s]);
            pct.set_text(&val_s);
            mbtn.set_label("Silenciar");
        });
    }
    {
        let upd = updating.clone();
        let pct = in_pct.clone();
        let mbtn = in_mute_btn.clone();
        in_scale.connect_value_changed(move |sc| {
            if upd.get() {
                return;
            }
            let val = sc.value().round() as i32;
            let val_s = format!("{val}%");
            spawn_pactl(&["set-source-mute", "@DEFAULT_SOURCE@", "0"]);
            spawn_pactl(&["set-source-volume", "@DEFAULT_SOURCE@", &val_s]);
            pct.set_text(&val_s);
            mbtn.set_label("Silenciar");
        });
    }

    // Refresh function (self-referential via Rc<RefCell<Option<Rc<dyn Fn()>>>>)
    let refresh_slot: Rc<std::cell::RefCell<Option<Rc<dyn Fn()>>>> =
        Rc::new(std::cell::RefCell::new(None));
    let refresh_slot_inner = refresh_slot.clone();

    let out_mute_btn_rf = out_mute_btn.clone();
    let in_mute_btn_rf = in_mute_btn.clone();
    let refresh_fn: Rc<dyn Fn()> = Rc::new(move || {
        updating.set(true);

        // 1. Sinks
        let (def_sink, sinks) = list_sinks();
        let active_sink = sinks
            .iter()
            .find(|s| s.name == def_sink)
            .or_else(|| sinks.first());
        if let Some(s) = active_sink {
            out_scale.set_value(s.volume.min(100) as f64);
            let txt = if s.mute { "Mudo".to_string() } else { format!("{}%", s.volume) };
            out_pct.set_text(&txt);
            out_mute_btn_rf.set_label(if s.mute { "Ativar som" } else { "Silenciar" });
        } else {
            out_pct.set_text("Sem dispositivo");
        }

        clear_box(&out_devices_box);
        for sink in &sinks {
            let is_active = sink.name == def_sink;
            let btn = gtk4::Button::new();
            btn.add_css_class("choice-card");
            if is_active {
                btn.add_css_class("selected");
            }
            let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
            let ico = gtk4::Label::new(Some(if is_active { "󰕾" } else { "󰖀" }));
            let lbl = gtk4::Label::new(Some(&sink.description));
            lbl.set_halign(gtk4::Align::Start);
            lbl.set_hexpand(true);
            lbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
            row.append(&ico);
            row.append(&lbl);
            if is_active {
                let chk = gtk4::Label::new(Some("✓"));
                row.append(&chk);
            }
            btn.set_child(Some(&row));

            let sname = sink.name.clone();
            let rslot = refresh_slot_inner.clone();
            btn.connect_clicked(move |_| {
                run_pactl_sync(&["set-default-sink", &sname]);
                for st in list_sink_inputs() {
                    let id_s = st.index.to_string();
                    run_pactl_sync(&["move-sink-input", &id_s, &sname]);
                }
                if let Some(rf) = rslot.borrow().as_ref() {
                    rf();
                }
            });
            out_devices_box.append(&btn);
        }

        // 2. Sources
        let (def_src, sources) = list_sources();
        let active_src = sources
            .iter()
            .find(|s| s.name == def_src)
            .or_else(|| sources.first());
        if let Some(s) = active_src {
            in_scale.set_value(s.volume.min(100) as f64);
            let txt = if s.mute { "Mudo".to_string() } else { format!("{}%", s.volume) };
            in_pct.set_text(&txt);
            in_mute_btn_rf.set_label(if s.mute { "Ativar mic" } else { "Silenciar" });
        } else {
            in_pct.set_text("Sem microfone");
        }

        clear_box(&in_devices_box);
        for src in &sources {
            let is_active = src.name == def_src;
            let btn = gtk4::Button::new();
            btn.add_css_class("choice-card");
            if is_active {
                btn.add_css_class("selected");
            }
            let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
            let ico = gtk4::Label::new(Some(if is_active { "󰍬" } else { "󰍭" }));
            let lbl = gtk4::Label::new(Some(&src.description));
            lbl.set_halign(gtk4::Align::Start);
            lbl.set_hexpand(true);
            lbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
            row.append(&ico);
            row.append(&lbl);
            if is_active {
                let chk = gtk4::Label::new(Some("✓"));
                row.append(&chk);
            }
            btn.set_child(Some(&row));

            let sname = src.name.clone();
            let rslot = refresh_slot_inner.clone();
            btn.connect_clicked(move |_| {
                run_pactl_sync(&["set-default-source", &sname]);
                if let Some(rf) = rslot.borrow().as_ref() {
                    rf();
                }
            });
            in_devices_box.append(&btn);
        }

        // 3. Per-app streams
        clear_box(&apps_box);
        let streams = list_sink_inputs();
        if streams.is_empty() {
            let empty = gtk4::Label::new(Some("Nenhum aplicativo reproduzindo áudio no momento."));
            empty.add_css_class("card-desc");
            empty.set_halign(gtk4::Align::Start);
            apps_box.append(&empty);
        } else {
            for st in streams {
                let item_box = gtk4::Box::new(gtk4::Orientation::Vertical, 4);
                let top = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);

                let lbl = gtk4::Label::new(Some(&st.label));
                lbl.set_halign(gtk4::Align::Start);
                lbl.set_hexpand(true);
                lbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
                top.append(&lbl);

                let pct_txt = if st.mute {
                    "Mudo".to_string()
                } else {
                    format!("{}%", st.volume)
                };
                let pct_l = gtk4::Label::new(Some(&pct_txt));
                pct_l.add_css_class("card-desc");
                top.append(&pct_l);

                let mbtn = gtk4::Button::with_label(if st.mute { "Ativar" } else { "Mudo" });
                mbtn.add_css_class("sec-btn");
                let idx_s = st.index.to_string();
                let rslot = refresh_slot_inner.clone();
                mbtn.connect_clicked(move |_| {
                    run_pactl_sync(&["set-sink-input-mute", &idx_s, "toggle"]);
                    if let Some(rf) = rslot.borrow().as_ref() {
                        rf();
                    }
                });
                top.append(&mbtn);
                item_box.append(&top);

                let sc = gtk4::Scale::with_range(gtk4::Orientation::Horizontal, 0.0, 100.0, 2.0);
                sc.set_draw_value(false);
                sc.set_hexpand(true);
                disable_scale_scroll(&sc);
                sc.set_value(st.volume.min(100) as f64);

                let idx_s2 = st.index.to_string();
                let pct_c = pct_l.clone();
                let mbtn_c = mbtn.clone();
                sc.connect_value_changed(move |s| {
                    let v = s.value().round() as i32;
                    let vs = format!("{v}%");
                    spawn_pactl(&["set-sink-input-mute", &idx_s2, "0"]);
                    spawn_pactl(&["set-sink-input-volume", &idx_s2, &vs]);
                    pct_c.set_text(&vs);
                    mbtn_c.set_label("Mudo");
                });
                item_box.append(&sc);
                apps_box.append(&item_box);
            }
        }

        updating.set(false);
    });

    *refresh_slot.borrow_mut() = Some(refresh_fn.clone());

    {
        let rf = refresh_fn.clone();
        btn_refresh.connect_clicked(move |_| rf());
    }
    {
        let rf = refresh_fn.clone();
        out_mute_btn.connect_clicked(move |_| {
            run_pactl_sync(&["set-sink-mute", "@DEFAULT_SINK@", "toggle"]);
            rf();
        });
    }
    {
        let rf = refresh_fn.clone();
        in_mute_btn.connect_clicked(move |_| {
            run_pactl_sync(&["set-source-mute", "@DEFAULT_SOURCE@", "toggle"]);
            rf();
        });
    }

    refresh_fn();
    (pane, refresh_fn)
}
