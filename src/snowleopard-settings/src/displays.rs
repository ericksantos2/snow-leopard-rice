use gtk4::gdk;
use gtk4::glib;
use gtk4::prelude::*;
use serde_json::Value;
use std::cell::RefCell;
use std::collections::{BTreeMap, HashMap};
use std::fs;
use std::path::PathBuf;
use std::process::{Command, Stdio};
use std::rc::Rc;

#[derive(Debug, Clone)]
pub struct DisplayMode {
    pub width: i32,
    pub height: i32,
    pub refresh_hz: f64,
    pub preferred: bool,
    pub current: bool,
    pub custom: bool,
}

#[derive(Debug, Clone)]
pub struct OutputInfo {
    pub name: String,
    pub description: String,
    pub enabled: bool,
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
    pub refresh_hz: f64,
    pub scale: f64,
    pub transform: String, // "normal", "90", "180", "270"
    pub modes: Vec<DisplayMode>,
}

impl OutputInfo {
    /// Logical size taking rotation and scale into account (for arrangement layout).
    pub fn logical_size(&self) -> (i32, i32) {
        let sc = if self.scale > 0.1 { self.scale } else { 1.0 };
        let (w, h) = if self.transform == "90" || self.transform == "270" {
            (self.height, self.width)
        } else {
            (self.width, self.height)
        };
        (((w as f64) / sc).round().max(320.0) as i32, ((h as f64) / sc).round().max(240.0) as i32)
    }

    pub fn unique_resolutions(&self) -> Vec<(i32, i32, bool)> {
        let mut by_res: BTreeMap<(i32, i32), bool> = BTreeMap::new();
        for m in &self.modes {
            let entry = by_res.entry((m.width, m.height)).or_insert(false);
            if m.preferred {
                *entry = true;
            }
        }
        if by_res.is_empty() && self.width > 0 && self.height > 0 {
            by_res.insert((self.width, self.height), true);
        }
        let mut list: Vec<(i32, i32, bool)> = by_res.into_iter().map(|((w, h), pref)| (w, h, pref)).collect();
        list.sort_by(|a, b| (b.0 * b.1).cmp(&(a.0 * a.1)).then(b.0.cmp(&a.0)));
        list
    }

    pub fn all_hardware_refresh_rates(&self) -> Vec<f64> {
        let mut rates: Vec<f64> = self
            .modes
            .iter()
            .filter(|m| !m.custom && m.refresh_hz > 1.0)
            .map(|m| (m.refresh_hz * 100.0).round() / 100.0)
            .collect();
        rates.sort_by(|a, b| b.partial_cmp(a).unwrap_or(std::cmp::Ordering::Equal));
        rates.dedup_by(|a, b| (*a - *b).abs() < 0.05);
        if rates.is_empty() {
            if self.refresh_hz > 1.0 {
                rates.push((self.refresh_hz * 100.0).round() / 100.0);
            } else {
                rates.push(60.0);
            }
        }
        rates
    }

    pub fn refresh_rates_for(&self, w: i32, h: i32) -> Vec<f64> {
        let mut rates: Vec<f64> = self
            .modes
            .iter()
            .filter(|m| !m.custom && m.width == w && m.height == h && m.refresh_hz > 1.0)
            .map(|m| (m.refresh_hz * 100.0).round() / 100.0)
            .collect();
        rates.sort_by(|a, b| b.partial_cmp(a).unwrap_or(std::cmp::Ordering::Equal));
        rates.dedup_by(|a, b| (*a - *b).abs() < 0.05);
        if rates.is_empty() {
            rates = self.all_hardware_refresh_rates();
        }
        rates
    }

    pub fn is_native_mode(&self, w: i32, h: i32, hz: f64) -> bool {
        self.modes.iter().any(|m| {
            !m.custom && m.width == w && m.height == h && (m.refresh_hz - hz).abs() < 0.25
        })
    }
}

fn home_dir() -> PathBuf {
    PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/tmp".into()))
}

fn tr_s<'a>(loc: &'a HashMap<String, String>, key: &'a str, fallback: &'a str) -> String {
    loc.get(key).cloned().unwrap_or_else(|| fallback.to_string())
}

fn has_wlr_randr() -> bool {
    Command::new("wlr-randr")
        .arg("--version")
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .is_ok()
}

fn normalize_transform(raw: &str) -> String {
    match raw.trim().to_lowercase().as_str() {
        "90" | "270" | "180" | "normal" => raw.trim().to_lowercase(),
        "flipped" => "normal".to_string(),
        "flipped-90" => "90".to_string(),
        "flipped-180" => "180".to_string(),
        "flipped-270" => "270".to_string(),
        _ => "normal".to_string(),
    }
}

fn parse_wlr_randr_json() -> Option<Vec<OutputInfo>> {
    let out = Command::new("wlr-randr")
        .arg("--json")
        .stderr(Stdio::null())
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    let val: Value = serde_json::from_slice(&out.stdout).ok()?;
    let arr = val.as_array()?;
    let mut outputs = Vec::new();
    for item in arr {
        let name = item.get("name").and_then(|v| v.as_str()).unwrap_or("").to_string();
        if name.is_empty() {
            continue;
        }
        let desc = item
            .get("description")
            .and_then(|v| v.as_str())
            .filter(|s| !s.is_empty())
            .map(|s| s.to_string())
            .unwrap_or_else(|| {
                let make = item.get("make").and_then(|v| v.as_str()).unwrap_or("");
                let model = item.get("model").and_then(|v| v.as_str()).unwrap_or("");
                format!("{make} {model}").trim().to_string()
            });
        let enabled = item.get("enabled").and_then(|v| v.as_bool()).unwrap_or(true);
        let pos = item.get("position");
        let x = pos.and_then(|p| p.get("x")).and_then(|v| v.as_i64()).unwrap_or(0) as i32;
        let y = pos.and_then(|p| p.get("y")).and_then(|v| v.as_i64()).unwrap_or(0) as i32;
        let scale = item.get("scale").and_then(|v| v.as_f64()).unwrap_or(1.0);
        let transform = normalize_transform(
            item.get("transform").and_then(|v| v.as_str()).unwrap_or("normal"),
        );

        let mut modes = Vec::new();
        let mut cur_w = 1920;
        let mut cur_h = 1080;
        let mut cur_hz = 60.0;
        if let Some(m_arr) = item.get("modes").and_then(|v| v.as_array()) {
            for m in m_arr {
                let mw = m.get("width").and_then(|v| v.as_i64()).unwrap_or(0) as i32;
                let mh = m.get("height").and_then(|v| v.as_i64()).unwrap_or(0) as i32;
                let mhz = m.get("refresh").and_then(|v| v.as_f64()).unwrap_or(60.0);
                let pref = m.get("preferred").and_then(|v| v.as_bool()).unwrap_or(false);
                let cur = m.get("current").and_then(|v| v.as_bool()).unwrap_or(false);
                if mw > 0 && mh > 0 {
                    if cur {
                        cur_w = mw;
                        cur_h = mh;
                        cur_hz = mhz;
                    }
                    modes.push(DisplayMode {
                        width: mw,
                        height: mh,
                        refresh_hz: mhz,
                        preferred: pref,
                        current: cur,
                        custom: false,
                    });
                }
            }
        }
        if !modes.iter().any(|m| m.current) {
            if let Some(pref) = modes.iter().find(|m| m.preferred).or_else(|| modes.first()) {
                cur_w = pref.width;
                cur_h = pref.height;
                cur_hz = pref.refresh_hz;
            }
        }

        outputs.push(OutputInfo {
            name,
            description: desc,
            enabled,
            x,
            y,
            width: cur_w,
            height: cur_h,
            refresh_hz: cur_hz,
            scale,
            transform,
            modes,
        });
    }
    if outputs.is_empty() { None } else { Some(outputs) }
}

fn read_drm_modes(connector: &str) -> Vec<DisplayMode> {
    let mut modes = Vec::new();
    let drm_dir = PathBuf::from("/sys/class/drm");
    if let Ok(entries) = fs::read_dir(&drm_dir) {
        for entry in entries.flatten() {
            let fname = entry.file_name().to_string_lossy().to_string();
            if fname.ends_with(&format!("-{connector}")) {
                let modes_path = entry.path().join("modes");
                if let Ok(raw) = fs::read_to_string(modes_path) {
                    let mut first = true;
                    for line in raw.lines() {
                        let line = line.trim();
                        if let Some((ws, hs)) = line.split_once('x') {
                            let hs_clean = hs.trim_end_matches(|c: char| !c.is_ascii_digit());
                            if let (Ok(w), Ok(h)) = (ws.parse::<i32>(), hs_clean.parse::<i32>()) {
                                if !modes.iter().any(|m: &DisplayMode| m.width == w && m.height == h) {
                                    modes.push(DisplayMode {
                                        width: w,
                                        height: h,
                                        refresh_hz: 60.0,
                                        preferred: first,
                                        current: first,
                                        custom: false,
                                    });
                                    first = false;
                                }
                            }
                        }
                    }
                }
                break;
            }
        }
    }
    modes
}

fn read_wayfire_output_overrides() -> HashMap<String, (Option<String>, Option<(i32, i32)>, Option<String>, Option<f64>)> {
    let mut map = HashMap::new();
    let ini = home_dir().join(".config/wayfire.ini");
    let Ok(raw) = fs::read_to_string(&ini) else {
        return map;
    };
    let mut cur_out: Option<String> = None;
    for line in raw.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            let sec = &t[1..t.len() - 1];
            if let Some(name) = sec.strip_prefix("output:") {
                cur_out = Some(name.trim().to_string());
                map.entry(name.trim().to_string()).or_insert((None, None, None, None));
            } else {
                cur_out = None;
            }
            continue;
        }
        if let Some(ref name) = cur_out {
            if let Some((k, v)) = t.split_once('=') {
                let k = k.trim();
                let v = v.trim();
                if let Some(entry) = map.get_mut(name) {
                    match k {
                        "mode" => entry.0 = Some(v.to_string()),
                        "position" => {
                            if let Some((xs, ys)) = v.split_once(',') {
                                if let (Ok(x), Ok(y)) = (xs.trim().parse::<i32>(), ys.trim().parse::<i32>()) {
                                    entry.1 = Some((x, y));
                                }
                            }
                        }
                        "transform" => entry.2 = Some(normalize_transform(v)),
                        "scale" => {
                            if let Ok(sc) = v.parse::<f64>() {
                                entry.3 = Some(sc);
                            }
                        }
                        _ => {}
                    }
                }
            }
        }
    }
    map
}

fn detect_outputs_fallback() -> Vec<OutputInfo> {
    let mut outputs = Vec::new();
    let wf_ov = read_wayfire_output_overrides();
    if let Some(display) = gdk::Display::default() {
        let monitors = display.monitors();
        for i in 0..monitors.n_items() {
            let Some(obj) = monitors.item(i) else { continue };
            let Ok(mon) = obj.downcast::<gdk::Monitor>() else { continue };
            let name = mon
                .connector()
                .map(|s| s.to_string())
                .unwrap_or_else(|| format!("Monitor-{}", i + 1));
            let desc = mon
                .description()
                .map(|s| s.to_string())
                .unwrap_or_else(|| mon.model().map(|s| s.to_string()).unwrap_or_default());
            let geom = mon.geometry();
            let scale = (mon.scale_factor().max(1)) as f64;
            let hz = if mon.refresh_rate() > 0 {
                (mon.refresh_rate() as f64) / 1000.0
            } else {
                60.0
            };
            let mut modes = read_drm_modes(&name);
            let cur_w = (geom.width() as f64 * scale).round() as i32;
            let cur_h = (geom.height() as f64 * scale).round() as i32;
            // Ensure current mode with real Hz is present
            if let Some(existing) = modes.iter_mut().find(|m| m.width == cur_w && m.height == cur_h) {
                existing.refresh_hz = hz;
                existing.current = true;
            } else {
                modes.insert(
                    0,
                    DisplayMode {
                        width: cur_w,
                        height: cur_h,
                        refresh_hz: hz,
                        preferred: true,
                        current: true,
                        custom: false,
                    },
                );
            }
            let (mut x, mut y) = (geom.x(), geom.y());
            let mut transform = "normal".to_string();
            let mut final_scale = scale;
            if let Some((_, pos_ov, tr_ov, sc_ov)) = wf_ov.get(&name) {
                if let Some((px, py)) = pos_ov {
                    x = *px;
                    y = *py;
                }
                if let Some(tr) = tr_ov {
                    transform = tr.clone();
                }
                if let Some(sc) = sc_ov {
                    final_scale = *sc;
                }
            }
            outputs.push(OutputInfo {
                name,
                description: desc,
                enabled: true,
                x,
                y,
                width: cur_w,
                height: cur_h,
                refresh_hz: hz,
                scale: final_scale,
                transform,
                modes,
            });
        }
    }
    outputs
}

fn enrich_output_modes(o: &mut OutputInfo) {
    // 1. Mescla modos adicionais do DRM (/sys/class/drm/card*-<connector>/modes)
    let drm_modes = read_drm_modes(&o.name);
    let hw_rates = o.all_hardware_refresh_rates();
    let default_hz = hw_rates.first().copied().unwrap_or(60.0);

    for dm in drm_modes {
        if !o.modes.iter().any(|m| m.width == dm.width && m.height == dm.height) {
            o.modes.push(DisplayMode {
                width: dm.width,
                height: dm.height,
                refresh_hz: default_hz,
                preferred: false,
                current: false,
                custom: false,
            });
        }
    }

    // 2. Painéis eDP de notebooks frequentemente expõem apenas 1 resolução nativa no EDID.
    // Complementa com resoluções padrão menores (usando SOMENTE os Hz reais reportados pelo hardware).
    let max_w = o
        .modes
        .iter()
        .map(|m| m.width)
        .max()
        .unwrap_or(o.width)
        .max(o.width);
    let max_h = o
        .modes
        .iter()
        .map(|m| m.height)
        .max()
        .unwrap_or(o.height)
        .max(o.height);

    let standard_res: &[(i32, i32)] = &[
        (3840, 2160),
        (2560, 1600),
        (2560, 1440),
        (1920, 1200),
        (1920, 1080),
        (1680, 1050),
        (1600, 900),
        (1440, 900),
        (1366, 768),
        (1280, 800),
        (1280, 720),
        (1024, 768),
        (800, 600),
    ];

    let real_rates = o.all_hardware_refresh_rates();
    for &(sw, sh) in standard_res {
        if sw <= max_w && sh <= max_h && (sw < max_w || sh < max_h) {
            if !o.modes.iter().any(|m| m.width == sw && m.height == sh) {
                for &hz in &real_rates {
                    o.modes.push(DisplayMode {
                        width: sw,
                        height: sh,
                        refresh_hz: hz,
                        preferred: false,
                        current: false,
                        custom: true,
                    });
                }
            }
        }
    }
}

pub fn detect_outputs() -> Vec<OutputInfo> {
    let mut outs = parse_wlr_randr_json().unwrap_or_else(detect_outputs_fallback);
    for o in &mut outs {
        enrich_output_modes(o);
    }
    outs
}

fn normalize_positions(outputs: &mut [OutputInfo]) {
    let enabled_min_x = outputs
        .iter()
        .filter(|o| o.enabled)
        .map(|o| o.x)
        .min()
        .unwrap_or(0);
    let enabled_min_y = outputs
        .iter()
        .filter(|o| o.enabled)
        .map(|o| o.y)
        .min()
        .unwrap_or(0);
    if enabled_min_x != 0 || enabled_min_y != 0 {
        for o in outputs.iter_mut() {
            if o.enabled {
                o.x -= enabled_min_x;
                o.y -= enabled_min_y;
            }
        }
    }
}

fn save_outputs_to_wayfire_ini(outputs: &[OutputInfo]) -> Result<(), String> {
    let ini_path = home_dir().join(".config/wayfire.ini");
    let raw = fs::read_to_string(&ini_path).unwrap_or_default();

    let mut target_map: HashMap<&str, &OutputInfo> = HashMap::new();
    for o in outputs {
        target_map.insert(o.name.as_str(), o);
    }

    let mut written: HashMap<String, bool> = HashMap::new();
    let mut out_lines: Vec<String> = Vec::new();
    let mut in_managed_output: Option<String> = None;

    let format_output_block = |o: &OutputInfo| -> Vec<String> {
        let mut blk = Vec::new();
        blk.push(format!("[output:{}]", o.name));
        if !o.enabled {
            blk.push("mode = off".to_string());
        } else {
            let mhz = (o.refresh_hz * 1000.0).round() as i64;
            if mhz > 1000 {
                blk.push(format!("mode = {}x{}@{}", o.width, o.height, mhz));
            } else {
                blk.push(format!("mode = {}x{}", o.width, o.height));
            }
            blk.push(format!("position = {},{}", o.x, o.y));
            blk.push(format!("transform = {}", o.transform));
            blk.push(format!("scale = {:.6}", o.scale));
        }
        blk
    };

    for line in raw.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            let sec = &t[1..t.len() - 1];
            if let Some(oname) = sec.strip_prefix("output:") {
                let oname_t = oname.trim();
                if let Some(o) = target_map.get(oname_t) {
                    in_managed_output = Some(oname_t.to_string());
                    for bl in format_output_block(o) {
                        out_lines.push(bl);
                    }
                    written.insert(oname_t.to_string(), true);
                    continue;
                }
            }
            in_managed_output = None;
            out_lines.push(line.to_string());
        } else if in_managed_output.is_some() {
            // Skip old keys in replaced [output:...] section (keep blank separator lines at end)
            if t.is_empty() {
                in_managed_output = None;
                out_lines.push(String::new());
            }
        } else {
            out_lines.push(line.to_string());
        }
    }

    // Append any newly detected outputs not yet present in wayfire.ini
    for o in outputs {
        if !written.contains_key(&o.name) {
            out_lines.push(String::new());
            for bl in format_output_block(o) {
                out_lines.push(bl);
            }
        }
    }

    fs::write(&ini_path, format!("{}\n", out_lines.join("\n")))
        .map_err(|e| format!("Falha ao salvar wayfire.ini: {e}"))
}

fn apply_outputs_live_wlr_randr(outputs: &[OutputInfo]) {
    if !has_wlr_randr() {
        return;
    }
    let build_args = |allow_custom: bool| -> Vec<String> {
        let mut args: Vec<String> = Vec::new();
        for o in outputs {
            args.push("--output".into());
            args.push(o.name.clone());
            if !o.enabled {
                args.push("--off".into());
            } else {
                args.push("--on".into());
                let is_native = o.is_native_mode(o.width, o.height, o.refresh_hz);
                if allow_custom && !is_native {
                    args.push("--custom-mode".into());
                } else {
                    args.push("--mode".into());
                }
                if o.refresh_hz > 1.0 {
                    args.push(format!("{}x{}@{:.3}Hz", o.width, o.height, o.refresh_hz));
                } else {
                    args.push(format!("{}x{}", o.width, o.height));
                }
                args.push("--pos".into());
                args.push(format!("{},{}", o.x, o.y));
                args.push("--transform".into());
                args.push(o.transform.clone());
                args.push("--scale".into());
                args.push(format!("{:.2}", o.scale));
            }
        }
        args
    };

    let args = build_args(true);
    let ok = Command::new("wlr-randr")
        .args(&args)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map(|s| s.success())
        .unwrap_or(false);

    if !ok {
        let fallback_args = build_args(false);
        let _ = Command::new("wlr-randr")
            .args(&fallback_args)
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .status();
    }
}

/// Computes mapping transform from logical monitor coordinates into canvas pixel coordinates.
fn canvas_transform(outputs: &[OutputInfo], cw: f64, ch: f64) -> (f64, f64, f64, f64, f64) {
    let mut min_x = f64::INFINITY;
    let mut min_y = f64::INFINITY;
    let mut max_x = f64::NEG_INFINITY;
    let mut max_y = f64::NEG_INFINITY;

    for o in outputs {
        let (lw, lh) = o.logical_size();
        min_x = min_x.min(o.x as f64);
        min_y = min_y.min(o.y as f64);
        max_x = max_x.max((o.x + lw) as f64);
        max_y = max_y.max((o.y + lh) as f64);
    }
    if !min_x.is_finite() {
        return (0.0, 0.0, 0.1, cw / 2.0, ch / 2.0);
    }
    let span_w = (max_x - min_x).max(640.0);
    let span_h = (max_y - min_y).max(480.0);
    let pad = 28.0;
    let sc = ((cw - pad * 2.0) / span_w)
        .min((ch - pad * 2.0) / span_h)
        .clamp(0.03, 0.18);
    let ox = (cw - span_w * sc) / 2.0;
    let oy = (ch - span_h * sc) / 2.0;
    (min_x, min_y, sc, ox, oy)
}

pub fn build_displays_page(
    loc: &HashMap<String, String>,
) -> (gtk4::Box, Rc<dyn Fn()>) {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
    pane.add_css_class("content-pane");

    let hdr_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
    let hdr_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
    hdr_txt.set_hexpand(true);
    let title = gtk4::Label::new(Some(&tr_s(loc, "disp.title", "Telas & Monitores")));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);
    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "disp.subtitle",
        "Ajuste resolução, taxa de atualização (Hz), escala, orientação e a posição entre seus monitores.",
    )));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    hdr_txt.append(&title);
    hdr_txt.append(&sub);
    hdr_row.append(&hdr_txt);

    let btn_refresh = gtk4::Button::with_label(&tr_s(loc, "disp.refresh", "Detectar Novamente"));
    btn_refresh.add_css_class("sec-btn");
    btn_refresh.set_valign(gtk4::Align::Start);
    hdr_row.append(&btn_refresh);
    pane.append(&hdr_row);

    if !has_wlr_randr() {
        let tip_card = gtk4::Box::new(gtk4::Orientation::Vertical, 4);
        tip_card.add_css_class("pref-card");
        let tip_lbl = gtk4::Label::new(Some(&tr_s(
            loc,
            "disp.wlr_tip",
            "Dica: instale 'wlr-randr' (sudo pacman -S wlr-randr) para listar todas as taxas de Hz suportadas e aplicar instantaneamente sem recarregar.",
        )));
        tip_lbl.add_css_class("card-desc");
        tip_lbl.set_halign(gtk4::Align::Start);
        tip_lbl.set_wrap(true);
        tip_lbl.set_selectable(true);
        tip_card.append(&tip_lbl);
        pane.append(&tip_card);
    }

    let outputs_rc: Rc<RefCell<Vec<OutputInfo>>> = Rc::new(RefCell::new(detect_outputs()));
    let selected_idx: Rc<RefCell<usize>> = Rc::new(RefCell::new(0));
    let updating_ui: Rc<RefCell<bool>> = Rc::new(RefCell::new(false));

    // --- 1. Interactive Arrangement Canvas Card ---
    let arr_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
    arr_card.add_css_class("pref-card");
    let arr_title = gtk4::Label::new(Some(&tr_s(loc, "disp.arrangement", "Organização das Telas")));
    arr_title.add_css_class("card-label");
    arr_title.set_halign(gtk4::Align::Start);
    let arr_desc = gtk4::Label::new(Some(&tr_s(
        loc,
        "disp.arrangement_desc",
        "Clique em um monitor para selecioná-lo, arraste para reposicionar ou use os botões de alinhamento abaixo.",
    )));
    arr_desc.add_css_class("card-desc");
    arr_desc.set_halign(gtk4::Align::Start);
    arr_desc.set_wrap(true);
    arr_card.append(&arr_title);
    arr_card.append(&arr_desc);

    let canvas = gtk4::DrawingArea::new();
    canvas.set_content_height(180);
    canvas.set_hexpand(true);
    arr_card.append(&canvas);

    // Quick relative positioning row (for multi-monitor setups)
    let align_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    align_row.set_margin_top(4);
    let align_lbl = gtk4::Label::new(Some(&tr_s(loc, "disp.quick_pos", "Posição rápida:")));
    align_lbl.add_css_class("card-desc");
    align_row.append(&align_lbl);

    let btn_left = gtk4::Button::with_label(&tr_s(loc, "disp.pos_left", "← À Esquerda"));
    let btn_right = gtk4::Button::with_label(&tr_s(loc, "disp.pos_right", "→ À Direita"));
    let btn_above = gtk4::Button::with_label(&tr_s(loc, "disp.pos_above", "↑ Acima"));
    let btn_below = gtk4::Button::with_label(&tr_s(loc, "disp.pos_below", "↓ Abaixo"));
    for b in [&btn_left, &btn_right, &btn_above, &btn_below] {
        b.add_css_class("sec-btn");
        align_row.append(b);
    }
    arr_card.append(&align_row);
    pane.append(&arr_card);

    // --- 2. Monitor Selector Pills ---
    let selector_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    pane.append(&selector_row);

    // --- 2b. Primary Monitor Card ---
    let prim_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    prim_card.add_css_class("pref-card");
    let prim_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
    prim_tcol.set_hexpand(true);
    let prim_t = gtk4::Label::new(Some(&tr_s(loc, "disp.primary", "Monitor Principal")));
    prim_t.add_css_class("card-label");
    prim_t.set_halign(gtk4::Align::Start);
    let prim_d = gtk4::Label::new(Some(&tr_s(
        loc,
        "disp.primary_desc",
        "Define qual tela recebe a Dock (no modo Principal) e serve de referência para XWayland.",
    )));
    prim_d.add_css_class("card-desc");
    prim_d.set_halign(gtk4::Align::Start);
    prim_d.set_wrap(true);
    prim_tcol.append(&prim_t);
    prim_tcol.append(&prim_d);
    prim_card.append(&prim_tcol);

    let mut prim_keys: Vec<String> = vec![String::new()];
    let mut prim_labels: Vec<String> = vec![tr_s(loc, "disp.primary_auto", "Automático")];
    for o in outputs_rc.borrow().iter() {
        prim_keys.push(o.name.clone());
        prim_labels.push(o.name.clone());
    }
    let prim_refs: Vec<&str> = prim_labels.iter().map(|s| s.as_str()).collect();
    let dd_primary = gtk4::DropDown::from_strings(&prim_refs);
    dd_primary.set_valign(gtk4::Align::Center);
    dd_primary.set_size_request(180, -1);
    {
        let cfg_path = home_dir().join(".config/snowleopard/settings.json");
        let cur_p = fs::read_to_string(&cfg_path)
            .ok()
            .and_then(|s| serde_json::from_str::<serde_json::Value>(&s).ok())
            .and_then(|v| v.get("primary_output").and_then(|x| x.as_str()).map(|s| s.to_string()))
            .unwrap_or_default();
        if let Some(pos) = prim_keys.iter().position(|k| k == &cur_p) {
            dd_primary.set_selected(pos as u32);
        }
    }
    {
        let pkeys = prim_keys.clone();
        dd_primary.connect_selected_notify(move |dd| {
            let idx = dd.selected() as usize;
            if let Some(sel) = pkeys.get(idx) {
                let cfg_path = home_dir().join(".config/snowleopard/settings.json");
                let mut val: serde_json::Value = fs::read_to_string(&cfg_path)
                    .ok()
                    .and_then(|s| serde_json::from_str(&s).ok())
                    .unwrap_or_else(|| serde_json::json!({}));
                if let Some(obj) = val.as_object_mut() {
                    obj.insert("primary_output".to_string(), serde_json::json!(sel));
                }
                if let Ok(txt) = serde_json::to_string_pretty(&val) {
                    let _ = fs::write(&cfg_path, format!("{txt}\n"));
                }
                if !sel.is_empty() {
                    let _ = Command::new("xrandr").args(["--output", sel, "--primary"]).spawn();
                }
                let _ = Command::new(home_dir().join(".local/bin/snowleopard-shell"))
                    .arg("--reload")
                    .spawn();
            }
        });
    }
    prim_card.append(&dd_primary);
    pane.append(&prim_card);

    // --- 3. Selected Monitor Settings Card ---
    let cfg_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    cfg_card.add_css_class("pref-card");

    let mon_hdr_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
    let mon_title = gtk4::Label::new(None);
    mon_title.add_css_class("card-label");
    mon_title.set_halign(gtk4::Align::Start);
    mon_title.set_hexpand(true);
    let en_lbl = gtk4::Label::new(Some(&tr_s(loc, "disp.enabled", "Ativado")));
    en_lbl.add_css_class("card-desc");
    let sw_enabled = gtk4::Switch::new();
    sw_enabled.set_valign(gtk4::Align::Center);
    mon_hdr_row.append(&mon_title);
    mon_hdr_row.append(&en_lbl);
    mon_hdr_row.append(&sw_enabled);
    cfg_card.append(&mon_hdr_row);

    let make_row = |label_txt: &str| -> (gtk4::Box, gtk4::Label) {
        let r = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let l = gtk4::Label::new(Some(label_txt));
        l.add_css_class("card-label");
        l.set_halign(gtk4::Align::Start);
        l.set_hexpand(true);
        r.append(&l);
        (r, l)
    };

    // Resolution
    let (res_row, _) = make_row(&tr_s(loc, "disp.resolution", "Resolução"));
    let dd_res = gtk4::DropDown::from_strings(&[]);
    dd_res.set_size_request(220, -1);
    res_row.append(&dd_res);
    cfg_card.append(&res_row);

    // Refresh rate (Hz)
    let (hz_row, _) = make_row(&tr_s(loc, "disp.refresh_rate", "Taxa de Atualização (Hz)"));
    let dd_hz = gtk4::DropDown::from_strings(&[]);
    dd_hz.set_size_request(220, -1);
    hz_row.append(&dd_hz);
    cfg_card.append(&hz_row);

    // Scale
    let (sc_row, _) = make_row(&tr_s(loc, "disp.scale", "Escala (Zoom da Interface)"));
    let scale_values: [f64; 5] = [1.0, 1.25, 1.5, 1.75, 2.0];
    let dd_scale = gtk4::DropDown::from_strings(&["100% (1.0×)", "125% (1.25×)", "150% (1.5×)", "175% (1.75×)", "200% (2.0×)"]);
    dd_scale.set_size_request(220, -1);
    sc_row.append(&dd_scale);
    cfg_card.append(&sc_row);

    // Orientation / Transform
    let (tr_row, _) = make_row(&tr_s(loc, "disp.orientation", "Orientação / Rotação"));
    let transform_keys = ["normal", "90", "180", "270"];
    let tr_labels = [
        tr_s(loc, "disp.rot_0", "Paisagem — Normal (0°)"),
        tr_s(loc, "disp.rot_90", "Retrato — 90°"),
        tr_s(loc, "disp.rot_180", "Paisagem Invertida — 180°"),
        tr_s(loc, "disp.rot_270", "Retrato Invertido — 270°"),
    ];
    let tr_refs: Vec<&str> = tr_labels.iter().map(|s| s.as_str()).collect();
    let dd_transform = gtk4::DropDown::from_strings(&tr_refs);
    dd_transform.set_size_request(220, -1);
    tr_row.append(&dd_transform);
    cfg_card.append(&tr_row);

    // Exact Position (X, Y)
    let (pos_row, _) = make_row(&tr_s(loc, "disp.position", "Posição Manual (X, Y px)"));
    let pos_box = gtk4::Box::new(gtk4::Orientation::Horizontal, 6);
    let lx = gtk4::Label::new(Some("X:"));
    lx.add_css_class("card-desc");
    let sp_x = gtk4::SpinButton::with_range(-10000.0, 10000.0, 10.0);
    sp_x.set_size_request(92, -1);
    let ly = gtk4::Label::new(Some("Y:"));
    ly.add_css_class("card-desc");
    let sp_y = gtk4::SpinButton::with_range(-10000.0, 10000.0, 10.0);
    sp_y.set_size_request(92, -1);
    pos_box.append(&lx);
    pos_box.append(&sp_x);
    pos_box.append(&ly);
    pos_box.append(&sp_y);
    pos_row.append(&pos_box);
    cfg_card.append(&pos_row);

    pane.append(&cfg_card);

    // --- 4. Apply Button + Status ---
    let foot_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let btn_apply = gtk4::Button::with_label(&tr_s(loc, "disp.apply", "Aplicar e Salvar"));
    btn_apply.add_css_class("aqua-btn");
    let status_lbl = gtk4::Label::new(None);
    status_lbl.add_css_class("card-desc");
    status_lbl.set_halign(gtk4::Align::Start);
    status_lbl.set_hexpand(true);
    foot_row.append(&btn_apply);
    foot_row.append(&status_lbl);
    pane.append(&foot_row);

    // Track current dropdown backing data for the selected monitor
    let cur_res_list: Rc<RefCell<Vec<(i32, i32)>>> = Rc::new(RefCell::new(Vec::new()));
    let cur_hz_list: Rc<RefCell<Vec<f64>>> = Rc::new(RefCell::new(Vec::new()));

    // Helper: populate Hz dropdown for a given (w, h)
    let populate_hz_for: Rc<dyn Fn(&OutputInfo, i32, i32)> = {
        let dd_hz = dd_hz.clone();
        let cur_hz_list = cur_hz_list.clone();
        Rc::new(move |o: &OutputInfo, w: i32, h: i32| {
            let rates = o.refresh_rates_for(w, h);
            let labels: Vec<String> = rates.iter().map(|r| format!("{r:.2} Hz")).collect();
            let strs: Vec<&str> = labels.iter().map(|s| s.as_str()).collect();
            dd_hz.set_model(Some(&gtk4::StringList::new(&strs)));
            let mut best_idx = 0u32;
            let mut best_diff = f64::INFINITY;
            for (idx, r) in rates.iter().enumerate() {
                let d = (*r - o.refresh_hz).abs();
                if d < best_diff {
                    best_diff = d;
                    best_idx = idx as u32;
                }
            }
            dd_hz.set_selected(best_idx);
            *cur_hz_list.borrow_mut() = rates;
        })
    };

    // Helper: sync all controls from outputs_rc[selected_idx]
    let sync_controls: Rc<dyn Fn()> = {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let mon_title = mon_title.clone();
        let sw_enabled = sw_enabled.clone();
        let dd_res = dd_res.clone();
        let dd_scale = dd_scale.clone();
        let dd_transform = dd_transform.clone();
        let sp_x = sp_x.clone();
        let sp_y = sp_y.clone();
        let cur_res_list = cur_res_list.clone();
        let populate_hz_for = populate_hz_for.clone();
        let canvas = canvas.clone();
        let align_row = align_row.clone();
        let native_tag = tr_s(loc, "disp.native_tag", "Nativa");
        Rc::new(move || {
            *updating_ui.borrow_mut() = true;
            let outs = outputs_rc.borrow();
            align_row.set_visible(outs.len() > 1);
            if outs.is_empty() {
                mon_title.set_text("Nenhum monitor detectado");
                *updating_ui.borrow_mut() = false;
                canvas.queue_draw();
                return;
            }
            let idx = (*selected_idx.borrow()).min(outs.len() - 1);
            *selected_idx.borrow_mut() = idx;
            let o = &outs[idx];

            let header = if o.description.is_empty() {
                o.name.clone()
            } else {
                format!("{} — {}", o.name, o.description)
            };
            mon_title.set_text(&header);
            sw_enabled.set_active(o.enabled);

            // Resolutions
            let res_specs = o.unique_resolutions();
            let res_labels: Vec<String> = res_specs
                .iter()
                .map(|(w, h, pref)| {
                    if *pref {
                        format!("{w} × {h} ({native_tag})")
                    } else {
                        format!("{w} × {h}")
                    }
                })
                .collect();
            let res_strs: Vec<&str> = res_labels.iter().map(|s| s.as_str()).collect();
            dd_res.set_model(Some(&gtk4::StringList::new(&res_strs)));
            let res_pos = res_specs
                .iter()
                .position(|(w, h, _)| *w == o.width && *h == o.height)
                .unwrap_or(0);
            dd_res.set_selected(res_pos as u32);
            *cur_res_list.borrow_mut() = res_specs.iter().map(|(w, h, _)| (*w, *h)).collect();

            populate_hz_for(o, o.width, o.height);

            // Scale
            let mut best_sc = 0u32;
            let mut best_d = f64::INFINITY;
            for (i, s) in scale_values.iter().enumerate() {
                let d = (*s - o.scale).abs();
                if d < best_d {
                    best_d = d;
                    best_sc = i as u32;
                }
            }
            dd_scale.set_selected(best_sc);

            // Transform
            let tr_pos = transform_keys
                .iter()
                .position(|k| *k == o.transform)
                .unwrap_or(0);
            dd_transform.set_selected(tr_pos as u32);

            sp_x.set_value(o.x as f64);
            sp_y.set_value(o.y as f64);

            *updating_ui.borrow_mut() = false;
            canvas.queue_draw();
        })
    };

    // Helper: rebuild monitor selector pills
    let rebuild_selector: Rc<dyn Fn()> = {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let selector_row = selector_row.clone();
        let sync_controls = sync_controls.clone();
        Rc::new(move || {
            while let Some(c) = selector_row.first_child() {
                selector_row.remove(&c);
            }
            let outs = outputs_rc.borrow();
            let cur = *selected_idx.borrow();
            let btns_rc: Rc<RefCell<Vec<gtk4::Button>>> = Rc::new(RefCell::new(Vec::new()));
            for (idx, o) in outs.iter().enumerate() {
                let lbl = format!("{}  ({}×{})", o.name, o.width, o.height);
                let b = gtk4::Button::with_label(&lbl);
                b.add_css_class("choice-card");
                if idx == cur {
                    b.add_css_class("selected");
                }
                let sel_c = selected_idx.clone();
                let sync_c = sync_controls.clone();
                let btns_c = btns_rc.clone();
                b.connect_clicked(move |_| {
                    *sel_c.borrow_mut() = idx;
                    for (j, b2) in btns_c.borrow().iter().enumerate() {
                        if j == idx {
                            b2.add_css_class("selected");
                        } else {
                            b2.remove_css_class("selected");
                        }
                    }
                    sync_c();
                });
                selector_row.append(&b);
                btns_rc.borrow_mut().push(b);
            }
        })
    };

    // Draw interactive monitor arrangement
    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        canvas.set_draw_func(move |_area, cr, w, h| {
            let cw = w as f64;
            let ch = h as f64;
            // Subtle backdrop
            cr.set_source_rgba(0.5, 0.54, 0.62, 0.10);
            let _ = cr.rectangle(0.0, 0.0, cw, ch);
            let _ = cr.fill();

            let outs = outputs_rc.borrow();
            if outs.is_empty() {
                return;
            }
            let sel = *selected_idx.borrow();
            let (min_x, min_y, sc, ox, oy) = canvas_transform(&outs, cw, ch);

            for (idx, o) in outs.iter().enumerate() {
                let (lw, lh) = o.logical_size();
                let rx = ox + (o.x as f64 - min_x) * sc;
                let ry = oy + (o.y as f64 - min_y) * sc;
                let rw = (lw as f64 * sc).max(56.0);
                let rh = (lh as f64 * sc).max(38.0);
                let is_sel = idx == sel;

                // Rounded monitor body
                let r = 8.0_f64.min(rw * 0.15).min(rh * 0.15);
                cr.new_sub_path();
                cr.arc(rx + rw - r, ry + r, r, -std::f64::consts::FRAC_PI_2, 0.0);
                cr.arc(rx + rw - r, ry + rh - r, r, 0.0, std::f64::consts::FRAC_PI_2);
                cr.arc(rx + r, ry + rh - r, r, std::f64::consts::FRAC_PI_2, std::f64::consts::PI);
                cr.arc(rx + r, ry + r, r, std::f64::consts::PI, 1.5 * std::f64::consts::PI);
                cr.close_path();

                if !o.enabled {
                    cr.set_source_rgba(0.36, 0.36, 0.36, 0.35);
                } else if is_sel {
                    cr.set_source_rgba(0.13, 0.50, 0.92, 0.34);
                } else {
                    cr.set_source_rgba(0.30, 0.30, 0.30, 0.45);
                }
                let _ = cr.fill_preserve();

                if is_sel {
                    cr.set_source_rgba(0.20, 0.60, 1.0, 0.95);
                    cr.set_line_width(2.4);
                } else {
                    cr.set_source_rgba(0.62, 0.62, 0.62, 0.55);
                    cr.set_line_width(1.3);
                }
                let _ = cr.stroke();

                // Monitor name & mode text
                cr.select_font_face("Inter", gtk4::cairo::FontSlant::Normal, gtk4::cairo::FontWeight::Bold);
                cr.set_font_size(12.5);
                if is_sel {
                    cr.set_source_rgba(1.0, 1.0, 1.0, 0.96);
                } else {
                    cr.set_source_rgba(0.88, 0.91, 0.96, 0.88);
                }
                if let Ok(ext) = cr.text_extents(&o.name) {
                    cr.move_to(rx + (rw - ext.width()) / 2.0, ry + rh / 2.0 - 2.0);
                    let _ = cr.show_text(&o.name);
                }

                let sub_txt = if o.enabled {
                    format!("{}×{} {:.0}Hz", o.width, o.height, o.refresh_hz)
                } else {
                    "Desativado".to_string()
                };
                cr.select_font_face("Inter", gtk4::cairo::FontSlant::Normal, gtk4::cairo::FontWeight::Normal);
                cr.set_font_size(10.0);
                cr.set_source_rgba(0.82, 0.86, 0.92, 0.78);
                if let Ok(ext) = cr.text_extents(&sub_txt) {
                    cr.move_to(rx + (rw - ext.width()) / 2.0, ry + rh / 2.0 + 13.0);
                    let _ = cr.show_text(&sub_txt);
                }
            }
        });
    }

    // Drag-to-arrange & click-to-select on canvas
    {
        let drag = gtk4::GestureDrag::new();
        let drag_idx: Rc<RefCell<Option<usize>>> = Rc::new(RefCell::new(None));
        let drag_orig: Rc<RefCell<(i32, i32)>> = Rc::new(RefCell::new((0, 0)));
        let drag_scale: Rc<RefCell<f64>> = Rc::new(RefCell::new(0.1));

        {
            let outputs_rc = outputs_rc.clone();
            let selected_idx = selected_idx.clone();
            let canvas_c = canvas.clone();
            let drag_idx = drag_idx.clone();
            let drag_orig = drag_orig.clone();
            let drag_scale = drag_scale.clone();
            let rebuild_selector = rebuild_selector.clone();
            let sync_controls = sync_controls.clone();
            drag.connect_drag_begin(move |_, sx, sy| {
                let cw = canvas_c.width() as f64;
                let ch = canvas_c.height() as f64;
                let outs = outputs_rc.borrow();
                let (min_x, min_y, sc, ox, oy) = canvas_transform(&outs, cw, ch);
                *drag_scale.borrow_mut() = sc;
                let mut hit = None;
                for (idx, o) in outs.iter().enumerate() {
                    let (lw, lh) = o.logical_size();
                    let rx = ox + (o.x as f64 - min_x) * sc;
                    let ry = oy + (o.y as f64 - min_y) * sc;
                    let rw = (lw as f64 * sc).max(56.0);
                    let rh = (lh as f64 * sc).max(38.0);
                    if sx >= rx && sx <= rx + rw && sy >= ry && sy <= ry + rh {
                        hit = Some((idx, o.x, o.y));
                        break;
                    }
                }
                drop(outs);
                if let Some((idx, orig_x, orig_y)) = hit {
                    *drag_idx.borrow_mut() = Some(idx);
                    *drag_orig.borrow_mut() = (orig_x, orig_y);
                    *selected_idx.borrow_mut() = idx;
                    rebuild_selector();
                    sync_controls();
                } else {
                    *drag_idx.borrow_mut() = None;
                }
            });
        }

        {
            let outputs_rc = outputs_rc.clone();
            let drag_idx = drag_idx.clone();
            let drag_orig = drag_orig.clone();
            let drag_scale = drag_scale.clone();
            let sp_x = sp_x.clone();
            let sp_y = sp_y.clone();
            let updating_ui = updating_ui.clone();
            let canvas_c = canvas.clone();
            drag.connect_drag_update(move |_, dx, dy| {
                let Some(idx) = *drag_idx.borrow() else { return };
                let sc = (*drag_scale.borrow()).max(0.01);
                let (ox, oy) = *drag_orig.borrow();
                let mut nx = ox + (dx / sc).round() as i32;
                let mut ny = oy + (dy / sc).round() as i32;

                // Snap to edges of other monitors within 80 logical px
                let mut outs = outputs_rc.borrow_mut();
                if idx >= outs.len() {
                    return;
                }
                let (my_w, my_h) = outs[idx].logical_size();
                let snap = 80;
                for (j, other) in outs.iter().enumerate() {
                    if j == idx || !other.enabled {
                        continue;
                    }
                    let (ow, oh) = other.logical_size();
                    // Horizontal edge snaps
                    if (nx - (other.x + ow)).abs() < snap { nx = other.x + ow; }
                    else if ((nx + my_w) - other.x).abs() < snap { nx = other.x - my_w; }
                    else if (nx - other.x).abs() < snap { nx = other.x; }
                    // Vertical edge snaps
                    if (ny - (other.y + oh)).abs() < snap { ny = other.y + oh; }
                    else if ((ny + my_h) - other.y).abs() < snap { ny = other.y - my_h; }
                    else if (ny - other.y).abs() < snap { ny = other.y; }
                }

                outs[idx].x = nx;
                outs[idx].y = ny;
                drop(outs);
                *updating_ui.borrow_mut() = true;
                sp_x.set_value(nx as f64);
                sp_y.set_value(ny as f64);
                *updating_ui.borrow_mut() = false;
                canvas_c.queue_draw();
            });
        }

        {
            let outputs_rc = outputs_rc.clone();
            let sync_controls = sync_controls.clone();
            let drag_idx = drag_idx.clone();
            drag.connect_drag_end(move |_, _, _| {
                if drag_idx.borrow().is_some() {
                    normalize_positions(&mut outputs_rc.borrow_mut());
                    sync_controls();
                }
                *drag_idx.borrow_mut() = None;
            });
        }

        canvas.add_controller(drag);
    }

    // Quick relative positioning buttons (left / right / above / below)
    let wire_quick_pos = |btn: &gtk4::Button, dir: &'static str| {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let sync_controls = sync_controls.clone();
        btn.connect_clicked(move |_| {
            let mut outs = outputs_rc.borrow_mut();
            let idx = *selected_idx.borrow();
            if outs.len() < 2 || idx >= outs.len() {
                return;
            }
            let other_idx = if idx == 0 { 1 } else { 0 };
            let (my_w, my_h) = outs[idx].logical_size();
            let (ow, oh) = outs[other_idx].logical_size();
            let (ox, oy) = (outs[other_idx].x, outs[other_idx].y);
            match dir {
                "left" => {
                    outs[idx].x = ox - my_w;
                    outs[idx].y = oy;
                }
                "right" => {
                    outs[idx].x = ox + ow;
                    outs[idx].y = oy;
                }
                "above" => {
                    outs[idx].x = ox;
                    outs[idx].y = oy - my_h;
                }
                "below" => {
                    outs[idx].x = ox;
                    outs[idx].y = oy + oh;
                }
                _ => {}
            }
            normalize_positions(&mut outs);
            drop(outs);
            sync_controls();
        });
    };
    wire_quick_pos(&btn_left, "left");
    wire_quick_pos(&btn_right, "right");
    wire_quick_pos(&btn_above, "above");
    wire_quick_pos(&btn_below, "below");

    // Control change handlers
    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let canvas = canvas.clone();
        sw_enabled.connect_state_set(move |_, active| {
            if !*updating_ui.borrow() {
                let mut outs = outputs_rc.borrow_mut();
                let idx = *selected_idx.borrow();
                let other_enabled = outs.iter().enumerate().any(|(i, m)| i != idx && m.enabled);
                if let Some(o) = outs.get_mut(idx) {
                    // Prevent disabling the last active monitor
                    if active || other_enabled {
                        o.enabled = active;
                    }
                }
                drop(outs);
                canvas.queue_draw();
            }
            glib::Propagation::Proceed
        });
    }

    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let cur_res_list = cur_res_list.clone();
        let cur_hz_list = cur_hz_list.clone();
        let populate_hz_for = populate_hz_for.clone();
        let canvas = canvas.clone();
        dd_res.connect_selected_notify(move |dd| {
            if *updating_ui.borrow() {
                return;
            }
            let pos = dd.selected() as usize;
            let res = cur_res_list.borrow().get(pos).copied();
            if let Some((w, h)) = res {
                let mut outs = outputs_rc.borrow_mut();
                let idx = *selected_idx.borrow();
                if let Some(o) = outs.get_mut(idx) {
                    o.width = w;
                    o.height = h;
                    *updating_ui.borrow_mut() = true;
                    populate_hz_for(o, w, h);
                    if let Some(&first_hz) = cur_hz_list.borrow().first() {
                        o.refresh_hz = first_hz;
                    }
                    *updating_ui.borrow_mut() = false;
                }
                drop(outs);
                canvas.queue_draw();
            }
        });
    }

    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let cur_hz_list = cur_hz_list.clone();
        let canvas = canvas.clone();
        dd_hz.connect_selected_notify(move |dd| {
            if *updating_ui.borrow() {
                return;
            }
            let pos = dd.selected() as usize;
            if let Some(&hz) = cur_hz_list.borrow().get(pos) {
                let mut outs = outputs_rc.borrow_mut();
                let idx = *selected_idx.borrow();
                if let Some(o) = outs.get_mut(idx) {
                    o.refresh_hz = hz;
                }
                drop(outs);
                canvas.queue_draw();
            }
        });
    }

    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let canvas = canvas.clone();
        dd_scale.connect_selected_notify(move |dd| {
            if *updating_ui.borrow() {
                return;
            }
            let pos = dd.selected() as usize;
            if let Some(&sc) = scale_values.get(pos) {
                let mut outs = outputs_rc.borrow_mut();
                let idx = *selected_idx.borrow();
                if let Some(o) = outs.get_mut(idx) {
                    o.scale = sc;
                }
                drop(outs);
                canvas.queue_draw();
            }
        });
    }

    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let canvas = canvas.clone();
        dd_transform.connect_selected_notify(move |dd| {
            if *updating_ui.borrow() {
                return;
            }
            let pos = dd.selected() as usize;
            if let Some(&tr) = transform_keys.get(pos) {
                let mut outs = outputs_rc.borrow_mut();
                let idx = *selected_idx.borrow();
                if let Some(o) = outs.get_mut(idx) {
                    o.transform = tr.to_string();
                }
                drop(outs);
                canvas.queue_draw();
            }
        });
    }

    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let canvas = canvas.clone();
        sp_x.connect_value_changed(move |sp| {
            if *updating_ui.borrow() {
                return;
            }
            let mut outs = outputs_rc.borrow_mut();
            let idx = *selected_idx.borrow();
            if let Some(o) = outs.get_mut(idx) {
                o.x = sp.value().round() as i32;
            }
            drop(outs);
            canvas.queue_draw();
        });
    }

    {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let updating_ui = updating_ui.clone();
        let canvas = canvas.clone();
        sp_y.connect_value_changed(move |sp| {
            if *updating_ui.borrow() {
                return;
            }
            let mut outs = outputs_rc.borrow_mut();
            let idx = *selected_idx.borrow();
            if let Some(o) = outs.get_mut(idx) {
                o.y = sp.value().round() as i32;
            }
            drop(outs);
            canvas.queue_draw();
        });
    }

    // Apply & Save
    {
        let outputs_rc = outputs_rc.clone();
        let status_lbl = status_lbl.clone();
        let sync_controls = sync_controls.clone();
        let rebuild_selector = rebuild_selector.clone();
        let ok_msg = tr_s(loc, "disp.saved", "✓ Telas aplicadas e salvas em ~/.config/wayfire.ini!");
        btn_apply.connect_clicked(move |_| {
            normalize_positions(&mut outputs_rc.borrow_mut());
            let snapshot = outputs_rc.borrow().clone();
            match save_outputs_to_wayfire_ini(&snapshot) {
                Ok(()) => {
                    apply_outputs_live_wlr_randr(&snapshot);
                    rebuild_selector();
                    sync_controls();
                    status_lbl.set_text(&ok_msg);
                }
                Err(e) => {
                    status_lbl.set_text(&e);
                }
            }
        });
    }

    // Refresh action
    let do_refresh: Rc<dyn Fn()> = {
        let outputs_rc = outputs_rc.clone();
        let selected_idx = selected_idx.clone();
        let rebuild_selector = rebuild_selector.clone();
        let sync_controls = sync_controls.clone();
        let status_lbl = status_lbl.clone();
        Rc::new(move || {
            *outputs_rc.borrow_mut() = detect_outputs();
            *selected_idx.borrow_mut() = 0;
            status_lbl.set_text("");
            rebuild_selector();
            sync_controls();
        })
    };

    {
        let rf = do_refresh.clone();
        btn_refresh.connect_clicked(move |_| rf());
    }

    rebuild_selector();
    sync_controls();

    (pane, do_refresh)
}
