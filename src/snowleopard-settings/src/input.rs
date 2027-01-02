use gtk4::prelude::*;
use std::cell::RefCell;
use std::collections::HashMap;
use std::fs;
use std::path::PathBuf;
use std::process::{Command, Stdio};
use std::rc::Rc;

fn home_dir() -> PathBuf {
    std::env::var_os("HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("/tmp"))
}

fn wayfire_ini_path() -> PathBuf {
    home_dir().join(".config/wayfire.ini")
}

fn tr_s(loc: &HashMap<String, String>, key: &str, fallback: &str) -> String {
    loc.get(key)
        .cloned()
        .unwrap_or_else(|| fallback.to_string())
}

#[derive(Debug, Clone)]
struct InputConfig {
    natural_scroll: bool,
    mouse_natural_scroll: bool,
    tap_to_click: bool,
    mouse_accel_flat: bool,
    touchpad_scroll_speed: f64,
    mouse_scroll_speed: f64,
    xkb_layout: String,
    xkb_variant: String,
}

impl Default for InputConfig {
    fn default() -> Self {
        Self {
            natural_scroll: false,
            mouse_natural_scroll: false,
            tap_to_click: true,
            mouse_accel_flat: false,
            touchpad_scroll_speed: 1.0,
            mouse_scroll_speed: 1.0,
            xkb_layout: "us".to_string(),
            xkb_variant: "intl".to_string(),
        }
    }
}

fn read_wayfire_input_config() -> InputConfig {
    let mut cfg = InputConfig::default();
    let Ok(raw) = fs::read_to_string(wayfire_ini_path()) else {
        return cfg;
    };

    let mut in_input = false;
    let mut saw_variant = false;
    for line in raw.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            in_input = t == "[input]";
            continue;
        }
        if !in_input || t.is_empty() || t.starts_with('#') || t.starts_with(';') {
            continue;
        }
        if let Some((k, v)) = t.split_once('=') {
            let key = k.trim();
            let val = v.trim();
            match key {
                "natural_scroll" => cfg.natural_scroll = val.eq_ignore_ascii_case("true") || val == "1",
                "mouse_natural_scroll" => {
                    cfg.mouse_natural_scroll = val.eq_ignore_ascii_case("true") || val == "1";
                }
                "tap_to_click" => cfg.tap_to_click = val.eq_ignore_ascii_case("true") || val == "1",
                "mouse_accel_profile" => {
                    cfg.mouse_accel_flat = val.eq_ignore_ascii_case("flat");
                }
                "touchpad_scroll_speed" => {
                    if let Ok(v) = val.parse::<f64>() {
                        cfg.touchpad_scroll_speed = v.clamp(0.02, 2.5);
                    }
                }
                "mouse_scroll_speed" => {
                    if let Ok(v) = val.parse::<f64>() {
                        cfg.mouse_scroll_speed = v.clamp(0.02, 3.0);
                    }
                }
                "xkb_layout" => cfg.xkb_layout = val.to_string(),
                "xkb_variant" => {
                    cfg.xkb_variant = val.to_string();
                    saw_variant = true;
                }
                _ => {}
            }
        }
    }
    if !saw_variant && cfg.xkb_layout != "us" {
        cfg.xkb_variant.clear();
    }
    cfg
}

fn write_wayfire_input_keys(updates: &[(&str, String)]) -> Result<(), String> {
    let path = wayfire_ini_path();
    let raw = fs::read_to_string(&path).unwrap_or_default();

    let mut out_lines: Vec<String> = Vec::new();
    let mut in_input = false;
    let mut found_input = false;
    let mut written: HashMap<&str, bool> = HashMap::new();

    for line in raw.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            if in_input {
                for (k, v) in updates {
                    if !written.contains_key(*k) {
                        out_lines.push(format!("{k} = {v}"));
                        written.insert(*k, true);
                    }
                }
            }
            in_input = t == "[input]";
            if in_input {
                found_input = true;
            }
            out_lines.push(line.to_string());
            continue;
        }

        if in_input && !t.starts_with('#') && !t.starts_with(';') {
            if let Some((k, _)) = t.split_once('=') {
                let kt = k.trim();
                if let Some((_, new_val)) = updates.iter().find(|(uk, _)| *uk == kt) {
                    out_lines.push(format!("{kt} = {new_val}"));
                    written.insert(kt, true);
                    continue;
                }
            }
        }

        out_lines.push(line.to_string());
    }

    if in_input {
        for (k, v) in updates {
            if !written.contains_key(*k) {
                out_lines.push(format!("{k} = {v}"));
            }
        }
    } else if !found_input {
        out_lines.push(String::new());
        out_lines.push("[input]".to_string());
        for (k, v) in updates {
            out_lines.push(format!("{k} = {v}"));
        }
    }

    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    fs::write(&path, format!("{}\n", out_lines.join("\n")))
        .map_err(|e| format!("Falha ao salvar wayfire.ini: {e}"))
}

/// Se o usuário tiver fcitx5 configurado (~/.config/fcitx5/profile), sincroniza o layout para
/// que o IME não sobrescreva o novo esquema de teclado escolhido (ex.: ABNT2).
fn sync_fcitx5_layout(layout: &str, variant: &str) {
    let profile_path = home_dir().join(".config/fcitx5/profile");
    if !profile_path.exists() {
        return;
    }
    let fcitx_layout = if variant.is_empty() {
        layout.to_string()
    } else {
        format!("{layout}-{variant}")
    };
    let im_name = format!("keyboard-{fcitx_layout}");

    let content = format!(
        "[Groups/0]\nName=\"Group 1\"\nDefault Layout={fcitx_layout}\nDefaultIM={im_name}\n\n[Groups/0/Items/0]\nName={im_name}\n\n[GroupOrder]\n0=\"Group 1\"\n"
    );
    if fs::write(&profile_path, content).is_ok() {
        let _ = Command::new("fcitx5-remote")
            .arg("-r")
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn();
    }
}

struct LayoutPreset {
    label_key: &'static str,
    label_fallback: &'static str,
    layout: &'static str,
    variant: &'static str,
}

const LAYOUT_PRESETS: &[LayoutPreset] = &[
    LayoutPreset {
        label_key: "input.kb.br_abnt2",
        label_fallback: "Português (Brasil — ABNT2)",
        layout: "br",
        variant: "",
    },
    LayoutPreset {
        label_key: "input.kb.us_intl",
        label_fallback: "Inglês (EUA — Internacional)",
        layout: "us",
        variant: "intl",
    },
    LayoutPreset {
        label_key: "input.kb.us",
        label_fallback: "Inglês (EUA — Padrão)",
        layout: "us",
        variant: "",
    },
    LayoutPreset {
        label_key: "input.kb.pt",
        label_fallback: "Português (Portugal)",
        layout: "pt",
        variant: "",
    },
    LayoutPreset {
        label_key: "input.kb.es",
        label_fallback: "Espanhol (Espanha)",
        layout: "es",
        variant: "",
    },
    LayoutPreset {
        label_key: "input.kb.latam",
        label_fallback: "Espanhol (América Latina)",
        layout: "latam",
        variant: "",
    },
];

pub fn build_input_page(loc: &HashMap<String, String>) -> (gtk4::Box, Rc<dyn Fn()>) {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(loc, "input.title", "Teclado & Mouse")));
    title.add_css_class("pane-title");
    title.set_halign(gtk4::Align::Start);
    pane.append(&title);

    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "input.subtitle",
        "Configure rolagem natural (estilo macOS) para touchpad e mouse, e escolha o esquema do teclado (ABNT2, US Internacional, etc.).",
    )));
    sub.add_css_class("pane-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&sub);

    let status_lbl = gtk4::Label::new(None);
    status_lbl.add_css_class("card-desc");
    status_lbl.set_halign(gtk4::Align::Start);

    let updating = Rc::new(RefCell::new(false));

    // ============================================================
    // CARD 1: ROLAGEM NATURAL & TOUCHPAD
    // ============================================================
    let scroll_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    scroll_card.add_css_class("pref-card");

    let sc_hdr = gtk4::Label::new(Some(&tr_s(
        loc,
        "input.scroll_card_title",
        "Rolagem Natural e Touchpad",
    )));
    sc_hdr.add_css_class("card-label");
    sc_hdr.set_halign(gtk4::Align::Start);
    scroll_card.append(&sc_hdr);

    let make_switch_row = |title_txt: &str, desc_txt: &str, default_val: bool| -> (gtk4::Box, gtk4::Switch, gtk4::Button) {
        let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
        let left = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        left.set_hexpand(true);
        let l1 = gtk4::Label::new(Some(title_txt));
        l1.add_css_class("card-label");
        l1.set_halign(gtk4::Align::Start);
        let l2 = gtk4::Label::new(Some(desc_txt));
        l2.add_css_class("card-desc");
        l2.set_halign(gtk4::Align::Start);
        l2.set_wrap(true);
        left.append(&l1);
        left.append(&l2);
        let sw = gtk4::Switch::new();
        sw.set_valign(gtk4::Align::Center);
        let r_btn = {
            let sw_r = sw.clone();
            crate::make_reset_btn(true, move || sw_r.set_active(default_val))
        };
        row.append(&left);
        row.append(&r_btn);
        row.append(&sw);
        (row, sw, r_btn)
    };

    let (tp_row, sw_tp_natural, r_tp_natural) = make_switch_row(
        &tr_s(loc, "input.touchpad_natural", "Rolagem natural no Touchpad (estilo macOS)"),
        &tr_s(
            loc,
            "input.touchpad_natural_desc",
            "Inverte a direção da rolagem no touchpad para acompanhar o movimento dos dedos.",
        ),
        false,
    );
    scroll_card.append(&tp_row);

    let (ms_row, sw_ms_natural, r_ms_natural) = make_switch_row(
        &tr_s(loc, "input.mouse_natural", "Inverter rolagem também no Mouse"),
        &tr_s(
            loc,
            "input.mouse_natural_desc",
            "Desative para manter a rolagem invertida somente no touchpad e tradicional no mouse.",
        ),
        false,
    );
    scroll_card.append(&ms_row);

    let (tap_row, sw_tap, r_tap) = make_switch_row(
        &tr_s(loc, "input.tap_to_click", "Tocar para clicar no Touchpad"),
        &tr_s(
            loc,
            "input.tap_to_click_desc",
            "Permite clicar dando um toque leve no touchpad sem pressionar o botão físico.",
        ),
        true,
    );
    scroll_card.append(&tap_row);

    let (accel_row, sw_accel_flat, r_accel_flat) = make_switch_row(
        &tr_s(loc, "input.mouse_accel_flat", "Desativar aceleração do mouse"),
        &tr_s(
            loc,
            "input.mouse_accel_flat_desc",
            "Usa perfil linear (flat) no libinput para resposta 1:1 sem aceleração dinâmica.",
        ),
        false,
    );
    scroll_card.append(&accel_row);

    let make_speed_row = |title_txt: &str, desc_txt: &str, max_v: f64, default_val: f64| -> (gtk4::Box, gtk4::Scale, gtk4::Label, gtk4::Button) {
        let box_v = gtk4::Box::new(gtk4::Orientation::Vertical, 4);
        let top = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        let l1 = gtk4::Label::new(Some(title_txt));
        l1.add_css_class("card-label");
        l1.set_halign(gtk4::Align::Start);
        l1.set_hexpand(true);
        let val_lbl = gtk4::Label::new(Some("1.00×"));
        val_lbl.add_css_class("card-desc");
        val_lbl.set_width_chars(6);
        val_lbl.set_xalign(1.0);

        let l2 = gtk4::Label::new(Some(desc_txt));
        l2.add_css_class("card-desc");
        l2.set_halign(gtk4::Align::Start);
        l2.set_wrap(true);

        let sc = gtk4::Scale::with_range(gtk4::Orientation::Horizontal, 0.02, max_v, 0.02);
        sc.set_draw_value(false);
        sc.set_hexpand(true);
        crate::disable_scale_scroll(&sc);

        let r_btn = {
            let sc_r = sc.clone();
            crate::make_reset_btn(true, move || sc_r.set_value(default_val))
        };

        top.append(&l1);
        top.append(&val_lbl);
        top.append(&r_btn);

        box_v.append(&top);
        box_v.append(&l2);
        box_v.append(&sc);
        (box_v, sc, val_lbl, r_btn)
    };

    let (tp_spd_row, sc_tp_speed, lbl_tp_speed, r_tp_speed) = make_speed_row(
        &tr_s(loc, "input.touchpad_scroll_speed", "Velocidade da rolagem no Touchpad"),
        &tr_s(
            loc,
            "input.touchpad_scroll_speed_desc",
            "Reduza (ex.: 0.4× a 0.6×) para uma rolagem mais suave e controlada parecida com o macOS.",
        ),
        2.5,
        1.0,
    );
    scroll_card.append(&tp_spd_row);

    let (ms_spd_row, sc_ms_speed, lbl_ms_speed, r_ms_speed) = make_speed_row(
        &tr_s(loc, "input.mouse_scroll_speed", "Velocidade da rolagem no Mouse"),
        &tr_s(
            loc,
            "input.mouse_scroll_speed_desc",
            "Ajusta o multiplicador de velocidade da rodinha do mouse (padrão: 1.0×).",
        ),
        3.0,
        1.0,
    );
    scroll_card.append(&ms_spd_row);

    pane.append(&scroll_card);

    // ============================================================
    // CARD 2: ESQUEMA DO TECLADO (LAYOUT XKB)
    // ============================================================
    let kb_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    kb_card.add_css_class("pref-card");

    let kb_hdr = gtk4::Label::new(Some(&tr_s(
        loc,
        "input.kb_card_title",
        "Esquema do Teclado (Layout)",
    )));
    kb_hdr.add_css_class("card-label");
    kb_hdr.set_halign(gtk4::Align::Start);
    kb_card.append(&kb_hdr);

    let kb_desc = gtk4::Label::new(Some(&tr_s(
        loc,
        "input.kb_card_desc",
        "Selecione o layout do seu teclado. A alteração é aplicada imediatamente no Wayfire (e sincronizada com o fcitx5 se estiver ativo).",
    )));
    kb_desc.add_css_class("card-desc");
    kb_desc.set_halign(gtk4::Align::Start);
    kb_desc.set_wrap(true);
    kb_card.append(&kb_desc);

    let mut preset_labels: Vec<String> = LAYOUT_PRESETS
        .iter()
        .map(|p| tr_s(loc, p.label_key, p.label_fallback))
        .collect();
    preset_labels.push(tr_s(loc, "input.kb.custom", "Personalizado (XKB)"));
    let preset_refs: Vec<&str> = preset_labels.iter().map(|s| s.as_str()).collect();

    let kb_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let kb_lbl = gtk4::Label::new(Some(&tr_s(loc, "input.kb_layout_lbl", "Layout atual")));
    kb_lbl.add_css_class("card-label");
    kb_lbl.set_halign(gtk4::Align::Start);
    kb_lbl.set_hexpand(true);
    let dd_layout = gtk4::DropDown::from_strings(&preset_refs);
    dd_layout.set_size_request(260, -1);
    kb_row.append(&kb_lbl);
    kb_row.append(&dd_layout);
    kb_card.append(&kb_row);

    // Campos personalizados (visíveis quando "Personalizado" está selecionado)
    let custom_box = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let e_layout = gtk4::Entry::new();
    e_layout.set_placeholder_text(Some("xkb_layout (ex.: br, us, de)"));
    e_layout.set_hexpand(true);
    let e_variant = gtk4::Entry::new();
    e_variant.set_placeholder_text(Some("xkb_variant (opcional, ex.: intl)"));
    e_variant.set_hexpand(true);
    let btn_apply_kb = gtk4::Button::with_label(&tr_s(loc, "input.apply", "Aplicar"));
    btn_apply_kb.add_css_class("aqua-btn");
    custom_box.append(&e_layout);
    custom_box.append(&e_variant);
    custom_box.append(&btn_apply_kb);
    custom_box.set_visible(false);
    kb_card.append(&custom_box);

    pane.append(&kb_card);
    pane.append(&status_lbl);

    // ---- Sync UI from wayfire.ini ----
    let sync_from_disk: Rc<dyn Fn()> = {
        let updating = updating.clone();
        let sw_tp_natural = sw_tp_natural.clone();
        let sw_ms_natural = sw_ms_natural.clone();
        let sw_tap = sw_tap.clone();
        let sw_accel_flat = sw_accel_flat.clone();
        let r_tp_natural = r_tp_natural.clone();
        let r_ms_natural = r_ms_natural.clone();
        let r_tap = r_tap.clone();
        let r_accel_flat = r_accel_flat.clone();
        let r_tp_speed = r_tp_speed.clone();
        let r_ms_speed = r_ms_speed.clone();
        let sc_tp_speed = sc_tp_speed.clone();
        let lbl_tp_speed = lbl_tp_speed.clone();
        let sc_ms_speed = sc_ms_speed.clone();
        let lbl_ms_speed = lbl_ms_speed.clone();
        let dd_layout = dd_layout.clone();
        let custom_box = custom_box.clone();
        let e_layout = e_layout.clone();
        let e_variant = e_variant.clone();
        Rc::new(move || {
            *updating.borrow_mut() = true;
            let cfg = read_wayfire_input_config();
            sw_tp_natural.set_active(cfg.natural_scroll);
            r_tp_natural.set_visible(cfg.natural_scroll);
            sw_ms_natural.set_active(cfg.mouse_natural_scroll);
            r_ms_natural.set_visible(cfg.mouse_natural_scroll);
            sw_tap.set_active(cfg.tap_to_click);
            r_tap.set_visible(!cfg.tap_to_click);
            sw_accel_flat.set_active(cfg.mouse_accel_flat);
            r_accel_flat.set_visible(cfg.mouse_accel_flat);
            sc_tp_speed.set_value(cfg.touchpad_scroll_speed);
            lbl_tp_speed.set_text(&format!("{:.2}×", cfg.touchpad_scroll_speed));
            r_tp_speed.set_visible((cfg.touchpad_scroll_speed - 1.0).abs() >= 0.005);
            sc_ms_speed.set_value(cfg.mouse_scroll_speed);
            lbl_ms_speed.set_text(&format!("{:.2}×", cfg.mouse_scroll_speed));
            r_ms_speed.set_visible((cfg.mouse_scroll_speed - 1.0).abs() >= 0.005);
            e_layout.set_text(&cfg.xkb_layout);
            e_variant.set_text(&cfg.xkb_variant);

            let matched = LAYOUT_PRESETS
                .iter()
                .position(|p| p.layout == cfg.xkb_layout && p.variant == cfg.xkb_variant);
            if let Some(idx) = matched {
                dd_layout.set_selected(idx as u32);
                custom_box.set_visible(false);
            } else {
                dd_layout.set_selected(LAYOUT_PRESETS.len() as u32);
                custom_box.set_visible(true);
            }
            *updating.borrow_mut() = false;
        })
    };

    sync_from_disk();

    let saved_msg = tr_s(loc, "input.saved", "✓ Alteração aplicada ao vivo no Wayfire.");

    // ---- Signals ----
    {
        let updating = updating.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        let rb = r_tp_natural.clone();
        sw_tp_natural.connect_state_set(move |_, active| {
            rb.set_visible(active);
            if !*updating.borrow() {
                match write_wayfire_input_keys(&[("natural_scroll", if active { "true" } else { "false" }.into())]) {
                    Ok(()) => status_lbl.set_text(&msg),
                    Err(e) => status_lbl.set_text(&e),
                }
            }
            gtk4::glib::Propagation::Proceed
        });
    }

    {
        let updating = updating.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        let rb = r_ms_natural.clone();
        sw_ms_natural.connect_state_set(move |_, active| {
            rb.set_visible(active);
            if !*updating.borrow() {
                match write_wayfire_input_keys(&[(
                    "mouse_natural_scroll",
                    if active { "true" } else { "false" }.into(),
                )]) {
                    Ok(()) => status_lbl.set_text(&msg),
                    Err(e) => status_lbl.set_text(&e),
                }
            }
            gtk4::glib::Propagation::Proceed
        });
    }

    {
        let updating = updating.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        let rb = r_tap.clone();
        sw_tap.connect_state_set(move |_, active| {
            rb.set_visible(!active);
            if !*updating.borrow() {
                match write_wayfire_input_keys(&[("tap_to_click", if active { "true" } else { "false" }.into())]) {
                    Ok(()) => status_lbl.set_text(&msg),
                    Err(e) => status_lbl.set_text(&e),
                }
            }
            gtk4::glib::Propagation::Proceed
        });
    }

    {
        let updating = updating.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        let rb = r_accel_flat.clone();
        sw_accel_flat.connect_state_set(move |_, active| {
            rb.set_visible(active);
            if !*updating.borrow() {
                match write_wayfire_input_keys(&[(
                    "mouse_accel_profile",
                    if active { "flat" } else { "default" }.into(),
                )]) {
                    Ok(()) => status_lbl.set_text(&msg),
                    Err(e) => status_lbl.set_text(&e),
                }
            }
            gtk4::glib::Propagation::Proceed
        });
    }

    {
        let updating = updating.clone();
        let lbl_tp_speed = lbl_tp_speed.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        let rb = r_tp_speed.clone();
        sc_tp_speed.connect_value_changed(move |sc| {
            let v = (sc.value() * 50.0).round() / 50.0;
            lbl_tp_speed.set_text(&format!("{v:.2}×"));
            rb.set_visible((v - 1.0).abs() >= 0.005);
            if !*updating.borrow() {
                match write_wayfire_input_keys(&[("touchpad_scroll_speed", format!("{v:.2}"))]) {
                    Ok(()) => status_lbl.set_text(&msg),
                    Err(e) => status_lbl.set_text(&e),
                }
            }
        });
    }

    {
        let updating = updating.clone();
        let lbl_ms_speed = lbl_ms_speed.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        let rb = r_ms_speed.clone();
        sc_ms_speed.connect_value_changed(move |sc| {
            let v = (sc.value() * 50.0).round() / 50.0;
            lbl_ms_speed.set_text(&format!("{v:.2}×"));
            rb.set_visible((v - 1.0).abs() >= 0.005);
            if !*updating.borrow() {
                match write_wayfire_input_keys(&[("mouse_scroll_speed", format!("{v:.2}"))]) {
                    Ok(()) => status_lbl.set_text(&msg),
                    Err(e) => status_lbl.set_text(&e),
                }
            }
        });
    }

    {
        let updating = updating.clone();
        let custom_box = custom_box.clone();
        let e_layout = e_layout.clone();
        let e_variant = e_variant.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        dd_layout.connect_selected_notify(move |dd| {
            if *updating.borrow() {
                return;
            }
            let idx = dd.selected() as usize;
            if let Some(preset) = LAYOUT_PRESETS.get(idx) {
                custom_box.set_visible(false);
                e_layout.set_text(preset.layout);
                e_variant.set_text(preset.variant);
                match write_wayfire_input_keys(&[
                    ("xkb_layout", preset.layout.to_string()),
                    ("xkb_variant", preset.variant.to_string()),
                ]) {
                    Ok(()) => {
                        sync_fcitx5_layout(preset.layout, preset.variant);
                        status_lbl.set_text(&msg);
                    }
                    Err(e) => status_lbl.set_text(&e),
                }
            } else {
                custom_box.set_visible(true);
            }
        });
    }

    {
        let e_layout = e_layout.clone();
        let e_variant = e_variant.clone();
        let status_lbl = status_lbl.clone();
        let msg = saved_msg.clone();
        btn_apply_kb.connect_clicked(move |_| {
            let layout = e_layout.text().trim().to_string();
            let variant = e_variant.text().trim().to_string();
            if layout.is_empty() {
                status_lbl.set_text("Informe um código de layout XKB válido (ex.: br, us, pt).");
                return;
            }
            match write_wayfire_input_keys(&[
                ("xkb_layout", layout.clone()),
                ("xkb_variant", variant.clone()),
            ]) {
                Ok(()) => {
                    sync_fcitx5_layout(&layout, &variant);
                    status_lbl.set_text(&msg);
                }
                Err(e) => status_lbl.set_text(&e),
            }
        });
    }

    (pane, sync_from_disk)
}
