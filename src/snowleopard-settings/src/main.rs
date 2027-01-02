use gtk4::gdk;
use gtk4::gdk_pixbuf::Pixbuf;
use gtk4::gio;
use gtk4::glib;
mod about;
mod autostart;
mod bluetooth;
mod defaults;
mod desktop;
mod displays;
mod input;
mod power;
mod sound;
mod widgets;
mod wifi;

use gtk4::prelude::*;
use serde::{Deserialize, Serialize};
use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::rc::Rc;
use std::sync::mpsc::{self, TryRecvError};
use std::time::Duration;

#[derive(Debug, Clone, Serialize, Deserialize)]
struct Settings {
    #[serde(default)]
    dark_mode: bool,
    #[serde(default = "default_true")]
    sync_app_theme: bool,
    #[serde(default)]
    app_dark_mode: bool,
    #[serde(default = "default_true")]
    macos_icons: bool,
    #[serde(default = "default_dock_style")]
    dock_style: String,
    #[serde(default)]
    dock_autohide: bool,
    #[serde(default = "default_delay")]
    dock_autohide_delay_ms: i32,
    #[serde(default = "default_true")]
    dock_hover_effect: bool,
    #[serde(default = "default_gap")]
    dock_gap_modern: i32,
    #[serde(default = "default_gap")]
    dock_gap_classic: i32,
    #[serde(default = "default_minimize_anim")]
    minimize_animation: String,
    #[serde(default = "default_topbar")]
    topbar_style: String,
    #[serde(default = "default_accent")]
    accent_color: String,
    #[serde(default = "default_lang")]
    language: String,
    #[serde(default = "default_wallpaper")]
    wallpaper: String,
    #[serde(default = "default_wallpaper_folders")]
    wallpaper_folders: Vec<String>,
    #[serde(default = "default_wallpaper_engine")]
    wallpaper_engine: String,
    #[serde(default)]
    wallpaper_slideshow_enabled: bool,
    #[serde(default)]
    wallpaper_slideshow_mode: String,
    #[serde(default)]
    wallpaper_slideshow_folder: String,
    #[serde(default)]
    wallpaper_slideshow_random: bool,
    #[serde(default = "default_wallpaper_slideshow_interval")]
    wallpaper_slideshow_interval: i32,
    #[serde(default)]
    wallpaper_slideshow_list: Vec<String>,
    #[serde(default = "default_icon_theme")]
    icon_theme: String,
    #[serde(default = "default_true")]
    show_volume_mixer: bool,
    #[serde(default = "default_true")]
    show_bluetooth_menubar: bool,
    #[serde(default)]
    bluetooth_menubar_only_when_available: bool,
    #[serde(default = "default_blur_mode")]
    blur_mode: String,
    #[serde(default = "default_blur_quality")]
    blur_quality: String,
    #[serde(default = "default_dock_render_mode")]
    dock_render_mode: String,
    #[serde(default)]
    anim_fps_limit: i32,
    #[serde(default = "default_true")]
    dynamic_repaint_delay: bool,
    #[serde(default = "default_desktop_anchor")]
    desktop_anchor: String,
    #[serde(default = "default_true")]
    desktop_snap_to_grid: bool,
    #[serde(default = "default_true")]
    desktop_show_trash: bool,
    #[serde(default = "default_true")]
    desktop_show_drives: bool,
    #[serde(default = "default_desktop_sort")]
    desktop_sort_by: String,
    #[serde(default)]
    dock_search_pill: bool,
    #[serde(default)]
    dock_cycle_windows: bool,
    #[serde(default = "default_dock_monitor")]
    dock_monitor: String,
    #[serde(default)]
    primary_output: String,
    #[serde(default = "default_ontop_border")]
    always_on_top_border_size: i32,
    #[serde(flatten)]
    extra: HashMap<String, serde_json::Value>,
}

fn default_true() -> bool {
    true
}
fn default_desktop_anchor() -> String {
    "top-right".to_string()
}
fn default_desktop_sort() -> String {
    "name".to_string()
}
fn default_dock_monitor() -> String {
    "primary".to_string()
}
fn default_ontop_border() -> i32 {
    2
}
fn default_blur_mode() -> String {
    "static".to_string()
}
fn default_blur_quality() -> String {
    "light".to_string()
}
fn default_dock_render_mode() -> String {
    "mipmap".to_string()
}
fn default_dock_style() -> String {
    "classic".to_string()
}
fn default_delay() -> i32 {
    220
}
fn default_gap() -> i32 {
    4
}
fn default_minimize_anim() -> String {
    "genie".to_string()
}
fn default_topbar() -> String {
    "classic".to_string()
}
fn default_accent() -> String {
    "#2080eb".to_string()
}
fn default_lang() -> String {
    "auto".to_string()
}
fn default_wallpaper() -> String {
    home_dir()
        .join(".local/share/snowleopard-sddm/wallpaper.jpg")
        .to_string_lossy()
        .to_string()
}
fn default_wallpaper_folders() -> Vec<String> {
    Vec::new()
}
fn default_wallpaper_engine() -> String {
    "retina".to_string()
}
fn default_wallpaper_slideshow_interval() -> i32 {
    60
}

fn detect_monitor_max_hz() -> i32 {
    let mut max_hz = 0;
    if let Some(display) = gdk::Display::default() {
        let monitors = display.monitors();
        for i in 0..monitors.n_items() {
            if let Some(obj) = monitors.item(i) {
                if let Ok(mon) = obj.downcast::<gdk::Monitor>() {
                    let mhz = mon.refresh_rate();
                    if mhz > 0 {
                        let hz = (mhz + 500) / 1000;
                        if hz > max_hz {
                            max_hz = hz;
                        }
                    }
                }
            }
        }
    }
    if max_hz > 0 {
        max_hz
    } else {
        60
    }
}
fn default_icon_theme() -> String {
    "WhiteSur".to_string()
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            dark_mode: false,
            sync_app_theme: true,
            app_dark_mode: false,
            macos_icons: true,
            dock_style: default_dock_style(),
            dock_autohide: false,
            dock_autohide_delay_ms: default_delay(),
            dock_hover_effect: true,
            dock_gap_modern: default_gap(),
            dock_gap_classic: default_gap(),
            minimize_animation: default_minimize_anim(),
            topbar_style: default_topbar(),
            accent_color: default_accent(),
            language: default_lang(),
            wallpaper: default_wallpaper(),
            wallpaper_folders: default_wallpaper_folders(),
            wallpaper_engine: default_wallpaper_engine(),
            wallpaper_slideshow_enabled: false,
            wallpaper_slideshow_mode: "off".to_string(),
            wallpaper_slideshow_folder: String::new(),
            wallpaper_slideshow_random: false,
            wallpaper_slideshow_interval: default_wallpaper_slideshow_interval(),
            wallpaper_slideshow_list: Vec::new(),
            icon_theme: default_icon_theme(),
            show_volume_mixer: true,
            show_bluetooth_menubar: true,
            bluetooth_menubar_only_when_available: false,
            blur_mode: default_blur_mode(),
            blur_quality: default_blur_quality(),
            dock_render_mode: default_dock_render_mode(),
            anim_fps_limit: 0,
            dynamic_repaint_delay: true,
            desktop_anchor: default_desktop_anchor(),
            desktop_snap_to_grid: true,
            desktop_show_trash: true,
            desktop_show_drives: true,
            desktop_sort_by: default_desktop_sort(),
            dock_search_pill: false,
            dock_cycle_windows: false,
            dock_monitor: default_dock_monitor(),
            primary_output: String::new(),
            always_on_top_border_size: default_ontop_border(),
            extra: HashMap::new(),
        }
    }
}

fn home_dir() -> PathBuf {
    PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/tmp".into()))
}

fn load_locale_map(lang_pref: &str) -> HashMap<String, String> {
    let code = if lang_pref != "auto" {
        lang_pref.to_string()
    } else {
        let env_l = std::env::var("LC_ALL")
            .or_else(|_| std::env::var("LANG"))
            .unwrap_or_default()
            .to_lowercase();
        if env_l.starts_with("pt")
            || (home_dir().join("Imagens").is_dir() && !home_dir().join("Pictures").is_dir())
        {
            "pt_BR".to_string()
        } else {
            "en_US".to_string()
        }
    };
    let p = home_dir().join(format!(".config/snowleopard/locales/{code}.json"));
    if let Ok(raw) = fs::read_to_string(p) {
        if let Ok(map) = serde_json::from_str::<HashMap<String, String>>(&raw) {
            return map;
        }
    }
    HashMap::new()
}

fn tr_s<'a>(loc: &'a HashMap<String, String>, key: &'a str, fallback: &'a str) -> String {
    loc.get(key).cloned().unwrap_or_else(|| fallback.to_string())
}

fn settings_path() -> PathBuf {
    home_dir().join(".config/snowleopard/settings.json")
}

fn wayfire_ini_path() -> PathBuf {
    home_dir().join(".config/wayfire.ini")
}

fn load_settings() -> Settings {
    let p = settings_path();
    if let Ok(raw) = fs::read_to_string(&p) {
        if let Ok(cfg) = serde_json::from_str::<Settings>(&raw) {
            return cfg;
        }
    }
    Settings::default()
}

fn save_settings(cfg: &Settings) {
    let p = settings_path();
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    if let Ok(text) = serde_json::to_string_pretty(cfg) {
        let _ = fs::write(&p, format!("{text}\n"));
    }
}

fn run_apply_theme(args: &[&str]) {
    let bin = home_dir().join(".local/bin/snowleopard-apply-theme");
    let _ = Command::new(bin).args(args).spawn();
}

const CSS_LIGHT: &str = r#"
window {
    background: #eef1f6;
    color: #161b24;
    font-family: "Adwaita Sans", "Noto Sans", sans-serif;
    font-size: 13px;
}
label {
    padding-top: 2px;
    padding-bottom: 1px;
}
headerbar {
    background: linear-gradient(to bottom, #e8ecf4 0%, #d5dce8 100%);
    border-bottom: 1px solid rgba(30, 42, 62, 0.18);
    color: #181e28;
    min-height: 36px;
}
.sidebar {
    background: linear-gradient(to bottom, #e5e9f2 0%, #d8dfeb 100%);
    border-right: 1px solid rgba(30, 42, 62, 0.16);
    padding: 14px 10px;
}
.sidebar-title {
    font-size: 14px;
    font-weight: 700;
    color: #1a202c;
    margin: 2px 6px 8px 4px;
}
button.nav-cat-btn {
    background: transparent;
    border: none;
    box-shadow: none;
    border-radius: 6px;
    padding: 5px 6px;
    margin: 6px 0 2px 0;
    color: #556072;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.3px;
}
button.nav-cat-btn:hover {
    background: rgba(30, 42, 62, 0.08);
    color: #1f2735;
}
button.nav-btn {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 8px;
    padding: 7px 10px 7px 16px;
    margin: 1px 0;
    color: #242b38;
    font-weight: 500;
}
button.nav-btn.active {
    color: #ffffff;
    font-weight: 600;
    text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.25);
}
.content-pane {
    padding: 20px 24px;
}
.pane-title, .page-title {
    font-size: 19px;
    font-weight: 700;
    color: #141923;
    margin-top: 4px;
    margin-bottom: 6px;
    padding-top: 2px;
}
.pane-subtitle, .page-subtitle {
    font-size: 12.5px;
    color: #556072;
    margin-bottom: 14px;
}
.pref-card {
    background: rgba(255, 255, 255, 0.85);
    border: 1px solid rgba(30, 42, 62, 0.14);
    border-radius: 12px;
    padding: 14px 16px;
    margin-bottom: 10px;
    box-shadow: 0 2px 6px rgba(0, 0, 0, 0.05);
}
.card-label {
    font-size: 13.5px;
    font-weight: 600;
    color: #181e28;
    padding-top: 2px;
}
.card-desc {
    font-size: 11.5px;
    color: #5b6678;
}
button.choice-card {
    background: #f6f8fc;
    border: 2px solid rgba(30, 42, 62, 0.14);
    border-radius: 12px;
    padding: 10px 12px;
    color: #1c222d;
}
.preview-light {
    background: linear-gradient(to bottom, #e6eaf2 0%, #c8d0de 100%);
    border: 1px solid rgba(30, 42, 62, 0.25);
    border-radius: 8px;
    min-height: 54px;
}
.preview-dark {
    background: linear-gradient(to bottom, #2c2c2c 0%, #171717 100%);
    border: 1px solid rgba(255, 255, 255, 0.15);
    border-radius: 8px;
    min-height: 54px;
}
button.aqua-btn {
    border-radius: 8px;
    padding: 6px 14px;
    color: #ffffff;
    font-weight: 600;
    text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.25);
}
button.sec-btn {
    background: linear-gradient(to bottom, #ffffff 0%, #e4e9f2 100%);
    border: 1px solid rgba(30, 42, 62, 0.24);
    border-radius: 8px;
    padding: 5px 12px;
    color: #1a212d;
    font-weight: 600;
}
button.wp-tile {
    background: transparent;
    border: 2px solid transparent;
    border-radius: 10px;
    padding: 4px;
}
.wp-pic {
    border-radius: 7px;
}
.wp-name {
    font-size: 11px;
    color: #364152;
    font-weight: 500;
    margin-top: 3px;
}
.wp-order-badge {
    background: #2080eb;
    color: #ffffff;
    border: 1.5px solid #ffffff;
    border-radius: 999px;
    min-width: 22px;
    min-height: 22px;
    padding: 0 5px;
    margin: 5px;
    font-size: 11px;
    font-weight: 700;
    box-shadow: 0 1px 4px rgba(0, 0, 0, 0.35);
}
.wp-type-badge {
    background: rgba(18, 18, 18, 0.78);
    color: #f4f4f4;
    border-radius: 5px;
    padding: 1px 5px;
    margin: 5px;
    font-size: 9px;
    font-weight: 700;
}
.mpv-warn {
    font-size: 11px;
    font-weight: 600;
    color: #c62828;
}
.wp-folder-chip {
    background: rgba(30, 42, 62, 0.06);
    border: 1px solid rgba(30, 42, 62, 0.14);
    border-radius: 8px;
    padding: 3px 6px 3px 9px;
}
.wp-folder-lbl {
    font-size: 12px;
    font-weight: 500;
    color: #1f2735;
}
button.wp-folder-del {
    background: transparent;
    border: none;
    box-shadow: none;
    border-radius: 6px;
    min-width: 20px;
    min-height: 20px;
    padding: 0 5px;
    font-size: 13px;
    font-weight: 700;
    color: #6b778c;
}
button.wp-folder-del:hover {
    background: rgba(220, 48, 48, 0.14);
    color: #c62828;
}
entry.bind-entry {
    background: #ffffff;
    border: 1px solid rgba(30, 42, 62, 0.22);
    border-radius: 7px;
    padding: 4px 10px;
    font-family: "JetBrainsMono Nerd Font", monospace;
    font-size: 12px;
    color: #141820;
}
.status-ok {
    color: #188a32;
    font-size: 12px;
    font-weight: 600;
}
scrolledwindow overshoot, scrolledwindow undershoot {
    background: none;
    background-image: none;
    box-shadow: none;
}
scrollbar, scrollbar trough {
    background: transparent;
    border: none;
    box-shadow: none;
}
scrollbar slider {
    background: rgba(40, 48, 61, 0.26);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}
scrollbar slider:hover {
    background: rgba(40, 48, 61, 0.46);
    min-width: 7px;
}
"#;

const CSS_DARK: &str = r#"
window {
    background: #1c1c1c;
    color: #f0f0f0;
    font-family: "Adwaita Sans", "Noto Sans", sans-serif;
    font-size: 13px;
}
label {
    padding-top: 2px;
    padding-bottom: 1px;
}
headerbar {
    background: linear-gradient(to bottom, #2c2c2c 0%, #222222 100%);
    border-bottom: 1px solid rgba(255, 255, 255, 0.10);
    color: #f0f0f0;
    min-height: 36px;
}
.sidebar {
    background: linear-gradient(to bottom, #242424 0%, #1d1d1d 100%);
    border-right: 1px solid rgba(255, 255, 255, 0.10);
    padding: 14px 10px;
}
.sidebar-title {
    font-size: 14px;
    font-weight: 700;
    color: #f4f4f4;
    margin: 2px 6px 8px 4px;
}
button.nav-cat-btn {
    background: transparent;
    border: none;
    box-shadow: none;
    border-radius: 6px;
    padding: 5px 6px;
    margin: 6px 0 2px 0;
    color: #9e9e9e;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.3px;
}
button.nav-cat-btn:hover {
    background: rgba(255, 255, 255, 0.07);
    color: #f0f0f0;
}
button.nav-btn {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 8px;
    padding: 7px 10px 7px 16px;
    margin: 1px 0;
    color: #dcdcdc;
    font-weight: 500;
}
button.nav-btn.active {
    color: #ffffff;
    font-weight: 600;
}
.content-pane {
    padding: 20px 24px;
}
.pane-title, .page-title {
    font-size: 19px;
    font-weight: 700;
    color: #f5f5f5;
    margin-top: 4px;
    margin-bottom: 6px;
    padding-top: 2px;
}
.pane-subtitle, .page-subtitle {
    font-size: 12.5px;
    color: #a0a0a0;
    margin-bottom: 14px;
}
.pref-card {
    background: rgba(40, 40, 40, 0.88);
    border: 1px solid rgba(255, 255, 255, 0.10);
    border-radius: 12px;
    padding: 14px 16px;
    margin-bottom: 12px;
}
.card-label {
    font-size: 13.5px;
    font-weight: 600;
    color: #f2f2f2;
    padding-top: 2px;
}
.card-desc {
    font-size: 11.5px;
    color: #a2a2a2;
}
button.choice-card {
    background: #262626;
    border: 2px solid rgba(255, 255, 255, 0.12);
    border-radius: 12px;
    padding: 10px 12px;
    color: #f0f0f0;
}
.preview-light {
    background: linear-gradient(to bottom, #e6eaf2 0%, #c8d0de 100%);
    border: 1px solid rgba(255, 255, 255, 0.25);
    border-radius: 8px;
    min-height: 54px;
}
.preview-dark {
    background: linear-gradient(to bottom, #303030 0%, #191919 100%);
    border: 1px solid rgba(255, 255, 255, 0.22);
    border-radius: 8px;
    min-height: 54px;
}
button.aqua-btn {
    border-radius: 8px;
    padding: 6px 14px;
    color: #ffffff;
    font-weight: 600;
}
button.sec-btn {
    background: linear-gradient(to bottom, #3c3c3c 0%, #2d2d2d 100%);
    border: 1px solid rgba(255, 255, 255, 0.16);
    border-radius: 8px;
    padding: 5px 12px;
    color: #f0f0f0;
    font-weight: 600;
}
button.wp-tile {
    background: transparent;
    border: 2px solid transparent;
    border-radius: 10px;
    padding: 4px;
}
.wp-pic {
    border-radius: 7px;
}
.wp-name {
    font-size: 11px;
    color: #d4d4d4;
    font-weight: 500;
    margin-top: 3px;
}
.wp-order-badge {
    background: #2080eb;
    color: #ffffff;
    border: 1.5px solid rgba(255, 255, 255, 0.90);
    border-radius: 999px;
    min-width: 22px;
    min-height: 22px;
    padding: 0 5px;
    margin: 5px;
    font-size: 11px;
    font-weight: 700;
    box-shadow: 0 1px 4px rgba(0, 0, 0, 0.50);
}
.wp-type-badge {
    background: rgba(0, 0, 0, 0.72);
    color: #f4f7fb;
    border-radius: 5px;
    padding: 1px 5px;
    margin: 5px;
    font-size: 9px;
    font-weight: 700;
}
.mpv-warn {
    font-size: 11px;
    font-weight: 600;
    color: #ff5c5c;
}
.wp-folder-chip {
    background: rgba(255, 255, 255, 0.07);
    border: 1px solid rgba(255, 255, 255, 0.14);
    border-radius: 8px;
    padding: 3px 6px 3px 9px;
}
.wp-folder-lbl {
    font-size: 12px;
    font-weight: 500;
    color: #e6ebf2;
}
button.wp-folder-del {
    background: transparent;
    border: none;
    box-shadow: none;
    border-radius: 6px;
    min-width: 20px;
    min-height: 20px;
    padding: 0 5px;
    font-size: 13px;
    font-weight: 700;
    color: #9ba6b8;
}
button.wp-folder-del:hover {
    background: rgba(255, 86, 86, 0.22);
    color: #ff7b7b;
}
entry.bind-entry {
    background: #181818;
    border: 1px solid rgba(255, 255, 255, 0.16);
    border-radius: 7px;
    padding: 4px 10px;
    font-family: "JetBrainsMono Nerd Font", monospace;
    font-size: 12px;
    color: #f2f2f2;
}
.status-ok {
    color: #4ad865;
    font-size: 12px;
    font-weight: 600;
}
scrolledwindow overshoot, scrolledwindow undershoot {
    background: none;
    background-image: none;
    box-shadow: none;
}
scrollbar, scrollbar trough {
    background: transparent;
    border: none;
    box-shadow: none;
}
scrollbar slider {
    background: rgba(40, 48, 61, 0.26);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}
scrollbar slider:hover {
    background: rgba(40, 48, 61, 0.46);
    min-width: 7px;
}
"#;

#[derive(Clone)]
struct BindSpec {
    loc_key: &'static str,
    fallback: &'static str,
    section: &'static str,
    key: &'static str,
    default_val: &'static str,
}

const BIND_SPECS: &[BindSpec] = &[
    BindSpec { loc_key: "kb.terminal_t", fallback: "Abrir Terminal (Kitty)", section: "command", key: "binding_terminal_t", default_val: "<super> KEY_T" },
    BindSpec { loc_key: "kb.terminal_ret", fallback: "Abrir Terminal (Atalho 2)", section: "command", key: "binding_terminal_ret", default_val: "<super> KEY_ENTER" },
    BindSpec { loc_key: "kb.files", fallback: "Abrir Arquivos (Nemo)", section: "command", key: "binding_files", default_val: "<super> KEY_E" },
    BindSpec { loc_key: "kb.spotlight", fallback: "Busca Spotlight", section: "command", key: "binding_spotlight", default_val: "<super> KEY_SPACE" },
    BindSpec { loc_key: "kb.launchpad", fallback: "Launchpad (Aplicativos)", section: "command", key: "binding_launchpad", default_val: "<super> KEY_A" },
    BindSpec { loc_key: "kb.notifications", fallback: "Central de Notificações", section: "command", key: "binding_notifications", default_val: "<super> KEY_N" },
    BindSpec { loc_key: "kb.clipboard", fallback: "Área de Transferência", section: "command", key: "binding_clipboard", default_val: "<super> KEY_V" },
    BindSpec { loc_key: "kb.screenshot", fallback: "Capturar Tela (Menu)", section: "command", key: "binding_screenshot", default_val: "KEY_SYSRQ | KEY_PRINT" },
    BindSpec { loc_key: "kb.screenshot_area", fallback: "Capturar Área", section: "command", key: "binding_screenshot_area", default_val: "<shift> KEY_SYSRQ | <shift> KEY_PRINT" },
    BindSpec { loc_key: "kb.restart_waybar", fallback: "Reiniciar Painel Superior (Waybar)", section: "command", key: "binding_restart_waybar", default_val: "<super> <shift> KEY_B" },
    BindSpec { loc_key: "kb.logout", fallback: "Deslogar do Wayfire", section: "command", key: "binding_logout", default_val: "<super> KEY_M" },
    BindSpec { loc_key: "kb.close", fallback: "Fechar Janela Ativa", section: "core", key: "close_top_view", default_val: "<super> KEY_Q | <alt> KEY_F4" },
    BindSpec { loc_key: "kb.minimize", fallback: "Minimizar Janela", section: "wm-actions", key: "minimize", default_val: "<super> KEY_H" },
    BindSpec { loc_key: "kb.minimize_all", fallback: "Minimizar Todas as Janelas", section: "command", key: "binding_minimize_all", default_val: "<super> <shift> KEY_H" },
    BindSpec { loc_key: "kb.maximize", fallback: "Maximizar Janela", section: "wm-actions", key: "toggle_maximize", default_val: "<super> KEY_F11" },
    BindSpec { loc_key: "kb.fullscreen", fallback: "Tela Cheia", section: "wm-actions", key: "toggle_fullscreen", default_val: "<super> <shift> KEY_F" },
    BindSpec { loc_key: "kb.tiling", fallback: "Alternar Tiling / Flutuante", section: "simple-tile", key: "key_toggle", default_val: "<super> KEY_W" },
    BindSpec { loc_key: "kb.mission_control", fallback: "Mission Control (Workspaces)", section: "command", key: "binding_mission_control", default_val: "<super> <shift> KEY_TAB" },
    BindSpec { loc_key: "kb.expo", fallback: "Todos os Workspaces (Expo)", section: "expo", key: "toggle", default_val: "<super> KEY_GRAVE" },
    BindSpec { loc_key: "kb.ws1", fallback: "Ir para Workspace 1", section: "vswitch", key: "binding_1", default_val: "<super> KEY_1" },
    BindSpec { loc_key: "kb.ws2", fallback: "Ir para Workspace 2", section: "vswitch", key: "binding_2", default_val: "<super> KEY_2" },
    BindSpec { loc_key: "kb.ws3", fallback: "Ir para Workspace 3", section: "vswitch", key: "binding_3", default_val: "<super> KEY_3" },
    BindSpec { loc_key: "kb.ws4", fallback: "Ir para Workspace 4", section: "vswitch", key: "binding_4", default_val: "<super> KEY_4" },
];

fn read_wayfire_bindings() -> HashMap<(String, String), String> {
    let mut map = HashMap::new();
    let Ok(text) = fs::read_to_string(wayfire_ini_path()) else {
        return map;
    };
    let mut cur_sec = String::new();
    for line in text.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            cur_sec = t[1..t.len() - 1].trim().to_string();
        } else if !cur_sec.is_empty() && !t.starts_with('#') {
            if let Some((k, v)) = t.split_once('=') {
                map.insert((cur_sec.clone(), k.trim().to_string()), v.trim().to_string());
            }
        }
    }
    map
}

fn write_wayfire_bindings(updates: &HashMap<(String, String), String>) {
    let path = wayfire_ini_path();
    let Ok(text) = fs::read_to_string(&path) else {
        return;
    };
    let mut out_lines: Vec<String> = Vec::new();
    let mut cur_sec = String::new();
    let mut written: HashMap<(String, String), bool> = HashMap::new();

    for line in text.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            if !cur_sec.is_empty() {
                for ((s, k), v) in updates {
                    if s == &cur_sec && !written.contains_key(&(s.clone(), k.clone())) {
                        out_lines.push(format!("{k} = {v}"));
                        written.insert((s.clone(), k.clone()), true);
                    }
                }
            }
            cur_sec = t[1..t.len() - 1].trim().to_string();
            out_lines.push(line.to_string());
        } else if !cur_sec.is_empty() && !t.starts_with('#') {
            if let Some((k, _)) = t.split_once('=') {
                let kk = k.trim().to_string();
                if let Some(new_v) = updates.get(&(cur_sec.clone(), kk.clone())) {
                    out_lines.push(format!("{kk} = {new_v}"));
                    written.insert((cur_sec.clone(), kk), true);
                    continue;
                }
            }
            out_lines.push(line.to_string());
        } else {
            out_lines.push(line.to_string());
        }
    }
    if !cur_sec.is_empty() {
        for ((s, k), v) in updates {
            if s == &cur_sec && !written.contains_key(&(s.clone(), k.clone())) {
                out_lines.push(format!("{k} = {v}"));
                written.insert((s.clone(), k.clone()), true);
            }
        }
    }
    let _ = fs::write(&path, out_lines.join("\n") + "\n");
}

fn keyval_to_wayfire_binding(keyval: gdk::Key, state: gdk::ModifierType) -> Option<String> {
    let name = keyval.name()?.to_string();
    if matches!(
        name.as_str(),
        "Super_L" | "Super_R" | "Control_L" | "Control_R" | "Alt_L" | "Alt_R" | "Shift_L" | "Shift_R" | "Meta_L" | "Meta_R"
    ) {
        return None;
    }

    let mut parts: Vec<String> = Vec::new();
    if state.contains(gdk::ModifierType::SUPER_MASK) || state.contains(gdk::ModifierType::META_MASK) {
        parts.push("<super>".into());
    }
    if state.contains(gdk::ModifierType::CONTROL_MASK) {
        parts.push("<ctrl>".into());
    }
    if state.contains(gdk::ModifierType::ALT_MASK) {
        parts.push("<alt>".into());
    }
    if state.contains(gdk::ModifierType::SHIFT_MASK) {
        parts.push("<shift>".into());
    }

    let wf_key = match name.as_str() {
        "Return" | "KP_Enter" => "KEY_ENTER".to_string(),
        "space" => "KEY_SPACE".to_string(),
        "Escape" => "KEY_ESC".to_string(),
        "Tab" | "ISO_Left_Tab" => "KEY_TAB".to_string(),
        "Print" | "Sys_Req" => "KEY_SYSRQ".to_string(),
        "grave" | "dead_grave" | "asciitilde" => "KEY_GRAVE".to_string(),
        "BackSpace" => "KEY_BACKSPACE".to_string(),
        "Left" => "KEY_LEFT".to_string(),
        "Right" => "KEY_RIGHT".to_string(),
        "Up" => "KEY_UP".to_string(),
        "Down" => "KEY_DOWN".to_string(),
        s if s.len() == 1 => format!("KEY_{}", s.to_uppercase()),
        s if s.starts_with('F') && s[1..].chars().all(|c| c.is_ascii_digit()) => {
            format!("KEY_{}", s.to_uppercase())
        }
        other => format!("KEY_{}", other.to_uppercase()),
    };
    parts.push(wf_key);
    Some(parts.join(" "))
}

fn wp_is_video(path: &Path) -> bool {
    path.extension()
        .and_then(|e| e.to_str())
        .map(|e| matches!(e.to_lowercase().as_str(), "mp4" | "mkv" | "mov" | "webm" | "m4v"))
        .unwrap_or(false)
}

fn wp_is_gif(path: &Path) -> bool {
    path.extension()
        .and_then(|e| e.to_str())
        .map(|e| matches!(e.to_lowercase().as_str(), "gif" | "apng"))
        .unwrap_or(false)
}

fn list_wallpapers(folders: &[String]) -> Vec<PathBuf> {
    let mut files = Vec::new();
    let mut seen = std::collections::HashSet::new();
    for dir_str in folders {
        let dir = PathBuf::from(dir_str);
        if let Ok(rd) = fs::read_dir(&dir) {
            for entry in rd.flatten() {
                let p = entry.path();
                if p.is_file() {
                    if let Some(ext) = p.extension().and_then(|e| e.to_str()) {
                        let ext_l = ext.to_lowercase();
                        if matches!(
                            ext_l.as_str(),
                            "jpg" | "jpeg" | "png" | "webp" | "gif" | "apng" | "mp4" | "mkv" | "mov" | "webm" | "m4v"
                        ) {
                            if seen.insert(p.clone()) {
                                files.push(p);
                            }
                        }
                    }
                }
            }
        }
    }
    files.sort();
    files
}

fn thumb_path_for(path: &Path) -> Option<PathBuf> {
    use std::collections::hash_map::DefaultHasher;
    use std::hash::{Hash, Hasher};
    let cache_dir = home_dir().join(".cache/snowleopard-wp-thumbs");
    let _ = fs::create_dir_all(&cache_dir);
    let mut h = DefaultHasher::new();
    path.to_string_lossy().hash(&mut h);
    let tag = format!("{:08x}", h.finish() & 0xffff_ffff);
    let fname = path.file_name()?.to_string_lossy().replace(['/', ' '], "_");
    Some(cache_dir.join(format!("{tag}_{fname}.jpg")))
}

fn apply_app_css(provider: &gtk4::CssProvider, dark: bool, accent: &str) {
    let base = if dark { CSS_DARK } else { CSS_LIGHT };
    let sb_css = if dark {
        "\nscrollbar, scrollbar trough { background: transparent; border: none; box-shadow: none; }\n\
         scrollbar slider { background: rgba(255, 255, 255, 0.22); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }\n\
         scrollbar slider:hover { background: rgba(255, 255, 255, 0.38); min-width: 7px; }\n"
    } else {
        ""
    };
    let h = accent.trim().trim_start_matches('#');
    let (r, g, b) = if h.len() == 6 {
        (
            u8::from_str_radix(&h[0..2], 16).unwrap_or(0x20),
            u8::from_str_radix(&h[2..4], 16).unwrap_or(0x80),
            u8::from_str_radix(&h[4..6], 16).unwrap_or(0xeb),
        )
    } else {
        (0x20, 0x80, 0xeb)
    };
    let mix = |c: u8, t: f64, f: f64| -> u8 {
        ((c as f64) + (t - (c as f64)) * f).clamp(0.0, 255.0).round() as u8
    };
    let light = format!("#{:02x}{:02x}{:02x}", mix(r, 255.0, 0.30), mix(g, 255.0, 0.30), mix(b, 255.0, 0.30));
    let mid = format!("#{:02x}{:02x}{:02x}", mix(r, 255.0, 0.14), mix(g, 255.0, 0.14), mix(b, 255.0, 0.14));
    let acc = format!("#{r:02x}{g:02x}{b:02x}");
    let dark_a = format!("#{:02x}{:02x}{:02x}", mix(r, 0.0, 0.18), mix(g, 0.0, 0.18), mix(b, 0.0, 0.18));

    let override_css = format!(
        "{sb_css}
         button.nav-btn:hover {{ background: rgba({r},{g},{b},0.14); border-color: rgba({r},{g},{b},0.28); }}
         button.nav-btn.active, button.aqua-btn {{
             background: linear-gradient(to bottom, {light} 0%, {mid} 48%, {acc} 52%, {dark_a} 100%);
             border: 1px solid rgba({r},{g},{b},0.65);
         }}
         button.aqua-btn:hover {{
             background: linear-gradient(to bottom, {light} 0%, {light} 48%, {mid} 52%, {acc} 100%);
             border-color: {light};
         }}
         button.sec-btn:hover {{
             border-color: rgba({r},{g},{b},0.60);
             background: rgba({r},{g},{b},0.14);
         }}
         button.choice-card:hover {{
             border-color: rgba({r},{g},{b},0.65);
             background: rgba({r},{g},{b},0.08);
         }}
         button.choice-card.selected {{
             border-color: {acc};
             background: rgba({r},{g},{b},0.16);
         }}
         button.wp-tile:hover {{
             border-color: rgba({r},{g},{b},0.68);
             background: rgba({r},{g},{b},0.08);
         }}
         button.wp-tile.selected {{
             border-color: {acc};
             background: rgba({r},{g},{b},0.18);
         }}
         button.swatch-btn {{ min-width: 24px; min-height: 24px; border-radius: 99px; border: 2px solid rgba(255,255,255,0.45); padding: 0; }}
         button.swatch-btn:hover {{ border-color: #ffffff; }}
         button.swatch-btn.selected {{ border: 2.5px solid #ffffff; box-shadow: 0 0 0 2px {acc}; }}
         button.reset-btn {{
             min-width: 24px;
             min-height: 24px;
             padding: 2px;
             border-radius: 6px;
             background: transparent;
             border: 1px solid transparent;
             opacity: 0.72;
         }}
         button.reset-btn:hover {{
             opacity: 1.0;
             background: rgba({r},{g},{b},0.16);
             border-color: rgba({r},{g},{b},0.35);
         }}
         switch:checked {{ background: {acc}; }}
         scale highlight {{ background: {acc}; }}
         scale slider:hover {{ border-color: {acc}; }}
         entry.bind-entry:focus {{ border-color: {acc}; box-shadow: 0 0 0 2px rgba({r},{g},{b},0.30); }}"
    );
    provider.load_from_string(&format!("{base}\n{override_css}"));
    if let Some(gtk_settings) = gtk4::Settings::default() {
        gtk_settings.set_gtk_application_prefer_dark_theme(dark);
        gtk_settings.set_gtk_hint_font_metrics(true);
    }
}

pub(crate) fn disable_scale_scroll(scale: &gtk4::Scale) {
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

pub(crate) fn make_reset_btn(is_default: bool, on_reset: impl Fn() + 'static) -> gtk4::Button {
    let btn = gtk4::Button::from_icon_name("edit-undo-symbolic");
    btn.add_css_class("reset-btn");
    btn.set_has_frame(false);
    btn.set_valign(gtk4::Align::Center);
    btn.set_tooltip_text(Some("Redefinir para o padrão"));
    btn.set_visible(!is_default);
    btn.connect_clicked(move |b| {
        on_reset();
        b.set_visible(false);
    });
    btn
}

fn wrap_scroll(child: &impl IsA<gtk4::Widget>) -> gtk4::ScrolledWindow {
    let sc = gtk4::ScrolledWindow::new();
    sc.set_policy(gtk4::PolicyType::Automatic, gtk4::PolicyType::Automatic);
    sc.set_kinetic_scrolling(false);
    sc.set_vexpand(true);
    sc.set_hexpand(true);
    sc.set_child(Some(child));
    sc
}

fn main() {
    // O renderer Vulkan do GTK 4.24 pode recortar o topo de glifos no app de Ajustes;
    // usar Cairo por padrão (mantendo override manual via GSK_RENDERER se definido).
    if std::env::var_os("GSK_RENDERER").is_none() {
        std::env::set_var("GSK_RENDERER", "cairo");
    }

    let app = gtk4::Application::builder()
        .application_id("com.snowleopard.settings")
        .flags(gtk4::gio::ApplicationFlags::HANDLES_COMMAND_LINE)
        .build();

    let desired_tab: Rc<RefCell<Option<String>>> = Rc::new(RefCell::new(None));
    let switch_tab_fn: Rc<RefCell<Option<Rc<dyn Fn(&str)>>>> = Rc::new(RefCell::new(None));

    {
        let desired_c = desired_tab.clone();
        app.connect_command_line(move |app, cmdline| {
            let args = cmdline.arguments();
            let mut i = 1;
            while i < args.len() {
                if let Some(s) = args[i].to_str() {
                    if s == "--tab" && i + 1 < args.len() {
                        if let Some(t) = args[i + 1].to_str() {
                            *desired_c.borrow_mut() = Some(t.to_string());
                        }
                        i += 1;
                    }
                }
                i += 1;
            }
            app.activate();
            0.into()
        });
    }

    let desired_act = desired_tab.clone();
    let switch_act = switch_tab_fn.clone();
    app.connect_activate(move |app| {
        if let Some(existing) = app.active_window() {
            if let Some(tab) = desired_act.borrow_mut().take() {
                if let Some(sw) = switch_act.borrow().as_ref() {
                    sw(&tab);
                }
            }
            existing.present();
            return;
        }

        let settings = Rc::new(RefCell::new(load_settings()));
        let loc = load_locale_map(&settings.borrow().language);

        let display = gdk::Display::default().expect("Wayland display");
        let css_provider = gtk4::CssProvider::new();
        let init_app_dark = {
            let s = settings.borrow();
            if s.sync_app_theme { s.dark_mode } else { s.app_dark_mode }
        };
        apply_app_css(
            &css_provider,
            init_app_dark,
            &settings.borrow().accent_color,
        );
        gtk4::style_context_add_provider_for_display(
            &display,
            &css_provider,
            gtk4::STYLE_PROVIDER_PRIORITY_USER,
        );

        let app_title = tr_s(&loc, "settings.title", "Ajustes do Sistema");
        let window = gtk4::ApplicationWindow::builder()
            .application(app)
            .title(&app_title)
            .default_width(860)
            .default_height(640)
            .build();
        window.set_size_request(360, 320);

        let root = gtk4::Box::new(gtk4::Orientation::Horizontal, 0);
        window.set_child(Some(&root));

        // --- Sidebar ---
        let sidebar = gtk4::Box::new(gtk4::Orientation::Vertical, 4);
        sidebar.add_css_class("sidebar");
        sidebar.set_size_request(184, -1);
        root.append(&sidebar);

        let sb_hdr = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        sb_hdr.set_margin_bottom(8);
        let custom_ico_path = home_dir().join(".local/share/icons/snowleopard-settings.svg");
        let sb_ico = if custom_ico_path.is_file() {
            gtk4::Image::from_file(&custom_ico_path)
        } else {
            gtk4::Image::from_icon_name("snowleopard-settings")
        };
        sb_ico.set_pixel_size(26);
        let sb_title = gtk4::Label::new(Some(&app_title));
        sb_title.add_css_class("sidebar-title");
        sb_hdr.append(&sb_ico);
        sb_hdr.append(&sb_title);
        sidebar.append(&sb_hdr);

        let stack = gtk4::Stack::new();
        stack.set_transition_type(gtk4::StackTransitionType::Crossfade);
        stack.set_transition_duration(140);
        stack.set_hexpand(true);
        stack.set_vexpand(true);
        root.append(&stack);

        let sidebar_scroll = gtk4::ScrolledWindow::new();
        sidebar_scroll.set_policy(gtk4::PolicyType::Never, gtk4::PolicyType::Automatic);
        sidebar_scroll.set_vexpand(true);
        let nav_list = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        sidebar_scroll.set_child(Some(&nav_list));
        sidebar.append(&sidebar_scroll);

        // Notion-style collapsible categories
        let nav_groups: Vec<(String, bool, Vec<(&str, String, &str)>)> = vec![
            (
                tr_s(&loc, "nav.cat.apps", "Aplicativos"),
                false,
                vec![
                    ("defaults", tr_s(&loc, "nav.defaults", "Aplicativos Padrão"), "applications-system"),
                    ("autostart", tr_s(&loc, "nav.autostart", "Início de Sessão"), "system-run"),
                ],
            ),
            (
                tr_s(&loc, "nav.cat.personalization", "Personalização"),
                true,
                vec![
                    ("appearance", tr_s(&loc, "nav.appearance", "Aparência"), "preferences-desktop-theme"),
                    ("dock", tr_s(&loc, "nav.dock", "Dock & Ícones"), "user-desktop"),
                    ("desktop", tr_s(&loc, "nav.desktop", "Área de Trabalho"), "folder"),
                    ("wallpaper", tr_s(&loc, "nav.wallpaper", "Plano de Fundo"), "preferences-desktop-wallpaper"),
                    ("widgets", tr_s(&loc, "nav.widgets", "Widgets"), "preferences-desktop-apps"),
                ],
            ),
            (
                tr_s(&loc, "nav.cat.hardware", "Hardware"),
                false,
                vec![
                    ("displays", tr_s(&loc, "nav.displays", "Telas"), "preferences-desktop-display"),
                    ("input", tr_s(&loc, "nav.input", "Teclado & Mouse"), "input-mouse"),
                    ("power", tr_s(&loc, "nav.power", "Energia"), "preferences-system-power"),
                    ("sound", tr_s(&loc, "nav.sound", "Som"), "audio-volume-high"),
                    ("wifi", tr_s(&loc, "nav.wifi", "Wi-Fi"), "network-wireless-signal-excellent"),
                    ("bluetooth", tr_s(&loc, "nav.bluetooth", "Bluetooth"), "bluetooth-active"),
                ],
            ),
            (
                tr_s(&loc, "nav.cat.system", "Sistema"),
                false,
                vec![
                    ("keybinds", tr_s(&loc, "nav.keybinds", "Atalhos do Sistema"), "preferences-desktop-keyboard"),
                    ("advanced", tr_s(&loc, "nav.advanced", "Avançado"), "preferences-system"),
                    ("about", tr_s(&loc, "nav.about", "Sobre"), "help-about"),
                ],
            ),
        ];

        let nav_buttons: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let tab_revealers: Rc<RefCell<Vec<(String, gtk4::Revealer, gtk4::Label)>>> =
            Rc::new(RefCell::new(Vec::new()));
        let sound_refresh_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));
        let bluetooth_refresh_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));
        let displays_refresh_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));
        let input_refresh_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));
        let power_refresh_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));

        let switch_tab: Rc<dyn Fn(&str)> = {
            let stack_c = stack.clone();
            let nav_c = nav_buttons.clone();
            let rev_c = tab_revealers.clone();
            let sref_c = sound_refresh_slot.clone();
            let bref_c = bluetooth_refresh_slot.clone();
            let dref_c = displays_refresh_slot.clone();
            let iref_c = input_refresh_slot.clone();
            let pref_c = power_refresh_slot.clone();
            Rc::new(move |tab_id: &str| {
                stack_c.set_visible_child_name(tab_id);
                for (bid, b) in nav_c.borrow().iter() {
                    if bid == tab_id {
                        b.add_css_class("active");
                    } else {
                        b.remove_css_class("active");
                    }
                }
                for (tid, rev, arrow) in rev_c.borrow().iter() {
                    if tid == tab_id && !rev.reveals_child() {
                        rev.set_reveal_child(true);
                        arrow.set_text("▾");
                    }
                }
                if tab_id == "sound" {
                    if let Some(rf) = sref_c.borrow().as_ref() {
                        rf();
                    }
                } else if tab_id == "bluetooth" {
                    if let Some(rf) = bref_c.borrow().as_ref() {
                        rf();
                    }
                } else if tab_id == "displays" {
                    if let Some(rf) = dref_c.borrow().as_ref() {
                        rf();
                    }
                } else if tab_id == "input" {
                    if let Some(rf) = iref_c.borrow().as_ref() {
                        rf();
                    }
                } else if tab_id == "power" {
                    if let Some(rf) = pref_c.borrow().as_ref() {
                        rf();
                    }
                }
            })
        };
        *switch_act.borrow_mut() = Some(switch_tab.clone());

        for (cat_idx, (cat_name, start_open, items)) in nav_groups.iter().enumerate() {
            let hdr_btn = gtk4::Button::new();
            hdr_btn.add_css_class("nav-cat-btn");
            let hdr_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 6);
            let arrow = gtk4::Label::new(Some(if *start_open { "▾" } else { "▸" }));
            arrow.set_width_chars(1);
            let cat_lbl = gtk4::Label::new(Some(cat_name));
            cat_lbl.set_halign(gtk4::Align::Start);
            cat_lbl.set_hexpand(true);
            hdr_row.append(&arrow);
            hdr_row.append(&cat_lbl);
            hdr_btn.set_child(Some(&hdr_row));
            nav_list.append(&hdr_btn);

            let rev = gtk4::Revealer::new();
            rev.set_transition_type(gtk4::RevealerTransitionType::SlideDown);
            rev.set_transition_duration(150);
            rev.set_reveal_child(*start_open);

            let child_box = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
            for (item_idx, (id, label, icon_name)) in items.iter().enumerate() {
                let btn = gtk4::Button::new();
                btn.add_css_class("nav-btn");
                if cat_idx == 0 && item_idx == 0 {
                    btn.add_css_class("active");
                }
                let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 9);
                let ico = gtk4::Image::from_icon_name(icon_name);
                ico.set_pixel_size(18);
                let lbl = gtk4::Label::new(Some(label));
                lbl.set_halign(gtk4::Align::Start);
                row.append(&ico);
                row.append(&lbl);
                btn.set_child(Some(&row));

                let id_s = id.to_string();
                let sw_c = switch_tab.clone();
                btn.connect_clicked(move |_| {
                    sw_c(&id_s);
                });
                child_box.append(&btn);
                nav_buttons.borrow_mut().push((id.to_string(), btn));
                tab_revealers
                    .borrow_mut()
                    .push((id.to_string(), rev.clone(), arrow.clone()));
            }
            rev.set_child(Some(&child_box));
            nav_list.append(&rev);

            let rev_t = rev.clone();
            let arr_t = arrow.clone();
            hdr_btn.connect_clicked(move |_| {
                let next = !rev_t.reveals_child();
                rev_t.set_reveal_child(next);
                arr_t.set_text(if next { "▾" } else { "▸" });
            });
        }

        // ============================================================
        // PANE 1: APARÊNCIA
        // ============================================================
        let app_pane = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        app_pane.add_css_class("content-pane");

        let t1 = gtk4::Label::new(Some(&tr_s(&loc, "appearance.title", "Aparência")));
        t1.add_css_class("pane-title");
        t1.set_halign(gtk4::Align::Start);
        app_pane.append(&t1);

        let s1 = gtk4::Label::new(Some(&tr_s(
            &loc,
            "appearance.subtitle",
            "Personalize tema, cor de destaque, painel superior e idioma em todo o sistema.",
        )));
        s1.add_css_class("pane-subtitle");
        s1.set_halign(gtk4::Align::Start);
        s1.set_wrap(true);
        s1.set_max_width_chars(46);
        app_pane.append(&s1);

        let mode_card = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
        mode_card.add_css_class("pref-card");
        let mc_lbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.color_mode", "Estilo de Cor do Sistema")));
        mc_lbl.add_css_class("card-label");
        mc_lbl.set_halign(gtk4::Align::Start);
        mode_card.append(&mc_lbl);

        let mode_row = gtk4::FlowBox::new();
        mode_row.set_selection_mode(gtk4::SelectionMode::None);
        mode_row.set_homogeneous(true);
        mode_row.set_min_children_per_line(1);
        mode_row.set_max_children_per_line(2);
        mode_row.set_column_spacing(10);
        mode_row.set_row_spacing(10);

        let btn_light = gtk4::Button::new();
        btn_light.add_css_class("choice-card");
        let lbox = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        let lprev = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        lprev.add_css_class("preview-light");
        let llbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.light", "Claro (Snow Leopard)")));
        llbl.add_css_class("card-label");
        llbl.set_wrap(true);
        llbl.set_justify(gtk4::Justification::Center);
        lbox.append(&lprev);
        lbox.append(&llbl);
        btn_light.set_child(Some(&lbox));

        let btn_dark = gtk4::Button::new();
        btn_dark.add_css_class("choice-card");
        let dbox = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        let dprev = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        dprev.add_css_class("preview-dark");
        let dlbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.dark", "Escuro (macOS Dark)")));
        dlbl.add_css_class("card-label");
        dlbl.set_wrap(true);
        dlbl.set_justify(gtk4::Justification::Center);
        dbox.append(&dprev);
        dbox.append(&dlbl);
        btn_dark.set_child(Some(&dbox));

        if settings.borrow().dark_mode {
            btn_dark.add_css_class("selected");
        } else {
            btn_light.add_css_class("selected");
        }

        mode_row.insert(&btn_light, -1);
        mode_row.insert(&btn_dark, -1);
        mode_card.append(&mode_row);
        app_pane.append(&mode_card);

        // Sync UI Theme with Apps Toggle
        let sync_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        sync_card.add_css_class("pref-card");
        let sync_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
        sync_tcol.set_hexpand(true);
        let sync_lbl = gtk4::Label::new(Some(&tr_s(
            &loc,
            "appearance.sync_apps",
            "Sincronizar tema da interface com os aplicativos",
        )));
        sync_lbl.add_css_class("card-label");
        sync_lbl.set_halign(gtk4::Align::Start);
        let sync_desc = gtk4::Label::new(Some(&tr_s(
            &loc,
            "appearance.sync_apps_desc",
            "Desative para combinar barra superior e Dock claros com aplicativos em modo escuro (ou vice-versa).",
        )));
        sync_desc.add_css_class("card-desc");
        sync_desc.set_halign(gtk4::Align::Start);
        sync_desc.set_wrap(true);
        sync_tcol.append(&sync_lbl);
        sync_tcol.append(&sync_desc);
        sync_card.append(&sync_tcol);

        let sw_sync = gtk4::Switch::new();
        sw_sync.set_active(settings.borrow().sync_app_theme);
        sw_sync.set_valign(gtk4::Align::Center);
        sync_card.append(&sw_sync);
        app_pane.append(&sync_card);

        // Separate Apps Theme Card (shown only when sync_app_theme == false)
        let app_mode_card = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
        app_mode_card.add_css_class("pref-card");
        app_mode_card.set_visible(!settings.borrow().sync_app_theme);
        let amc_lbl = gtk4::Label::new(Some(&tr_s(
            &loc,
            "appearance.app_color_mode",
            "Estilo de Cor dos Aplicativos",
        )));
        amc_lbl.add_css_class("card-label");
        amc_lbl.set_halign(gtk4::Align::Start);
        app_mode_card.append(&amc_lbl);

        let app_mode_row = gtk4::FlowBox::new();
        app_mode_row.set_selection_mode(gtk4::SelectionMode::None);
        app_mode_row.set_homogeneous(true);
        app_mode_row.set_min_children_per_line(1);
        app_mode_row.set_max_children_per_line(2);
        app_mode_row.set_column_spacing(10);
        app_mode_row.set_row_spacing(10);

        let btn_app_light = gtk4::Button::new();
        btn_app_light.add_css_class("choice-card");
        let albox = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        let alprev = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        alprev.add_css_class("preview-light");
        let allbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.apps_light", "Aplicativos Claros")));
        allbl.add_css_class("card-label");
        allbl.set_wrap(true);
        allbl.set_justify(gtk4::Justification::Center);
        albox.append(&alprev);
        albox.append(&allbl);
        btn_app_light.set_child(Some(&albox));

        let btn_app_dark = gtk4::Button::new();
        btn_app_dark.add_css_class("choice-card");
        let adbox = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        let adprev = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        adprev.add_css_class("preview-dark");
        let adlbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.apps_dark", "Aplicativos Escuros")));
        adlbl.add_css_class("card-label");
        adlbl.set_wrap(true);
        adlbl.set_justify(gtk4::Justification::Center);
        adbox.append(&adprev);
        adbox.append(&adlbl);
        btn_app_dark.set_child(Some(&adbox));

        if settings.borrow().app_dark_mode {
            btn_app_dark.add_css_class("selected");
        } else {
            btn_app_light.add_css_class("selected");
        }
        app_mode_row.insert(&btn_app_light, -1);
        app_mode_row.insert(&btn_app_dark, -1);
        app_mode_card.append(&app_mode_row);
        app_pane.append(&app_mode_card);

        {
            let st = settings.clone();
            let prov = css_provider.clone();
            let bl = btn_light.clone();
            let bd = btn_dark.clone();
            btn_light.connect_clicked(move |_| {
                st.borrow_mut().dark_mode = false;
                save_settings(&st.borrow());
                bl.add_css_class("selected");
                bd.remove_css_class("selected");
                let eff_dark = if st.borrow().sync_app_theme { false } else { st.borrow().app_dark_mode };
                apply_app_css(&prov, eff_dark, &st.borrow().accent_color);
                run_apply_theme(&[]);
            });
        }
        {
            let st = settings.clone();
            let prov = css_provider.clone();
            let bl = btn_light.clone();
            let bd = btn_dark.clone();
            btn_dark.connect_clicked(move |_| {
                st.borrow_mut().dark_mode = true;
                save_settings(&st.borrow());
                bd.add_css_class("selected");
                bl.remove_css_class("selected");
                let eff_dark = if st.borrow().sync_app_theme { true } else { st.borrow().app_dark_mode };
                apply_app_css(&prov, eff_dark, &st.borrow().accent_color);
                run_apply_theme(&[]);
            });
        }
        {
            let st = settings.clone();
            let prov = css_provider.clone();
            let amc = app_mode_card.clone();
            sw_sync.connect_state_set(move |_, active| {
                st.borrow_mut().sync_app_theme = active;
                save_settings(&st.borrow());
                amc.set_visible(!active);
                let eff_dark = if active { st.borrow().dark_mode } else { st.borrow().app_dark_mode };
                apply_app_css(&prov, eff_dark, &st.borrow().accent_color);
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }
        {
            let st = settings.clone();
            let prov = css_provider.clone();
            let bl = btn_app_light.clone();
            let bd = btn_app_dark.clone();
            btn_app_light.connect_clicked(move |_| {
                st.borrow_mut().app_dark_mode = false;
                save_settings(&st.borrow());
                bl.add_css_class("selected");
                bd.remove_css_class("selected");
                apply_app_css(&prov, false, &st.borrow().accent_color);
                run_apply_theme(&[]);
            });
        }
        {
            let st = settings.clone();
            let prov = css_provider.clone();
            let bl = btn_app_light.clone();
            let bd = btn_app_dark.clone();
            btn_app_dark.connect_clicked(move |_| {
                st.borrow_mut().app_dark_mode = true;
                save_settings(&st.borrow());
                bd.add_css_class("selected");
                bl.remove_css_class("selected");
                apply_app_css(&prov, true, &st.borrow().accent_color);
                run_apply_theme(&[]);
            });
        }

        // Accent Color Picker
        let acc_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        acc_card.add_css_class("pref-card");
        let ac_lbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.accent", "Cor de Destaque (Accent)")));
        ac_lbl.add_css_class("card-label");
        ac_lbl.set_halign(gtk4::Align::Start);
        acc_card.append(&ac_lbl);

        let acc_row = gtk4::FlowBox::new();
        acc_row.set_selection_mode(gtk4::SelectionMode::None);
        acc_row.set_min_children_per_line(4);
        acc_row.set_max_children_per_line(10);
        acc_row.set_column_spacing(8);
        acc_row.set_row_spacing(8);
        let rainbow = [
            ("#2080eb", "Blue"),
            ("#8b5cf6", "Purple"),
            ("#ec4899", "Pink"),
            ("#ef4444", "Red"),
            ("#f97316", "Orange"),
            ("#eab308", "Yellow"),
            ("#22c55e", "Green"),
            ("#64748b", "Graphite"),
        ];
        let swatch_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let cur_acc = settings.borrow().accent_color.to_lowercase();
        for (hex, tip) in rainbow {
            let sw = gtk4::Button::new();
            sw.add_css_class("swatch-btn");
            sw.set_tooltip_text(Some(tip));
            if cur_acc == hex {
                sw.add_css_class("selected");
            }
            let sw_prov = gtk4::CssProvider::new();
            sw_prov.load_from_string(&format!("button {{ background: {hex}; }}"));
            #[allow(deprecated)]
            sw.style_context().add_provider(&sw_prov, gtk4::STYLE_PROVIDER_PRIORITY_USER + 1);
            let st_c = settings.clone();
            let prov_c = css_provider.clone();
            let sws_c = swatch_btns.clone();
            let hex_s = hex.to_string();
            sw.connect_clicked(move |_| {
                st_c.borrow_mut().accent_color = hex_s.clone();
                save_settings(&st_c.borrow());
                for (h, b) in sws_c.borrow().iter() {
                    if h == &hex_s {
                        b.add_css_class("selected");
                    } else {
                        b.remove_css_class("selected");
                    }
                }
                let eff_dark = {
                    let s = st_c.borrow();
                    if s.sync_app_theme { s.dark_mode } else { s.app_dark_mode }
                };
                apply_app_css(&prov_c, eff_dark, &hex_s);
                run_apply_theme(&[]);
            });
            acc_row.insert(&sw, -1);
            swatch_btns.borrow_mut().push((hex.to_string(), sw));
        }

        let cdlg = gtk4::ColorDialog::new();
        let cbtn = gtk4::ColorDialogButton::new(Some(cdlg));
        if let Ok(rgba) = gdk::RGBA::parse(&settings.borrow().accent_color) {
            cbtn.set_rgba(&rgba);
        }
        {
            let st_c = settings.clone();
            let prov_c = css_provider.clone();
            let sws_c = swatch_btns.clone();
            cbtn.connect_rgba_notify(move |btn| {
                let c = btn.rgba();
                let hex_s = format!(
                    "#{:02x}{:02x}{:02x}",
                    (c.red() * 255.0).round() as u8,
                    (c.green() * 255.0).round() as u8,
                    (c.blue() * 255.0).round() as u8
                );
                if st_c.borrow().accent_color.to_lowercase() != hex_s {
                    st_c.borrow_mut().accent_color = hex_s.clone();
                    save_settings(&st_c.borrow());
                    for (_, b) in sws_c.borrow().iter() {
                        b.remove_css_class("selected");
                    }
                    let eff_dark = {
                        let s = st_c.borrow();
                        if s.sync_app_theme { s.dark_mode } else { s.app_dark_mode }
                    };
                    apply_app_css(&prov_c, eff_dark, &hex_s);
                    run_apply_theme(&[]);
                }
            });
        }
        acc_row.insert(&cbtn, -1);
        acc_card.append(&acc_row);
        app_pane.append(&acc_card);

        // Topbar Style removed — always Snow Leopard classic metallic topbar
        settings.borrow_mut().topbar_style = "classic".into();

        // Locale Selector — immediately reloads UI in the new language!
        let lang_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        lang_card.add_css_class("pref-card");
        let lg_lbl = gtk4::Label::new(Some(&tr_s(&loc, "appearance.language", "Idioma da Interface (Locale)")));
        lg_lbl.add_css_class("card-label");
        lg_lbl.set_halign(gtk4::Align::Start);
        lang_card.append(&lg_lbl);

        let lang_row = gtk4::FlowBox::new();
        lang_row.set_selection_mode(gtk4::SelectionMode::None);
        lang_row.set_homogeneous(true);
        lang_row.set_min_children_per_line(1);
        lang_row.set_max_children_per_line(3);
        lang_row.set_column_spacing(8);
        lang_row.set_row_spacing(8);

        let lang_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let cur_lg = settings.borrow().language.clone();
        let auto_lbl = tr_s(&loc, "appearance.lang_auto", "Automático");
        for (lid, llabel) in [
            ("auto", auto_lbl.as_str()),
            ("pt_BR", "Português"),
            ("en_US", "English"),
        ] {
            let lb = gtk4::Button::with_label(llabel);
            lb.add_css_class("choice-card");
            if cur_lg == lid {
                lb.add_css_class("selected");
            }
            let st_c = settings.clone();
            let lbs_c = lang_btns.clone();
            let win_c = window.clone();
            let lid_s = lid.to_string();
            lb.connect_clicked(move |_| {
                if st_c.borrow().language == lid_s {
                    return;
                }
                st_c.borrow_mut().language = lid_s.clone();
                save_settings(&st_c.borrow());
                for (id2, b2) in lbs_c.borrow().iter() {
                    if id2 == &lid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
                run_apply_theme(&["--restart-waybar"]);
                if let Ok(exe) = std::env::current_exe() {
                    let _ = Command::new("sh")
                        .arg("-c")
                        .arg(format!("sleep 0.15 && '{}'", exe.display()))
                        .spawn();
                }
                win_c.close();
            });
            lang_row.insert(&lb, -1);
            lang_btns.borrow_mut().push((lid.to_string(), lb));
        }
        lang_card.append(&lang_row);
        app_pane.append(&lang_card);

        // User Avatar Card (SDDM & hyprlock ~/.face)
        let avatar_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        avatar_card.add_css_class("pref-card");

        let face_path = home_dir().join(".face");
        let face_icon_path = home_dir().join(".face.icon");

        let avatar_preview = gtk4::Picture::new();
        avatar_preview.set_size_request(56, 56);
        avatar_preview.set_content_fit(gtk4::ContentFit::Cover);
        avatar_preview.set_valign(gtk4::Align::Center);
        avatar_preview.add_css_class("wp-pic");
        if face_path.is_file() {
            avatar_preview.set_filename(Some(&face_path));
        }

        let av_col = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        av_col.set_hexpand(true);
        av_col.set_valign(gtk4::Align::Center);
        let av_lbl = gtk4::Label::new(Some("Foto do Usuário (SDDM & Bloqueio)"));
        av_lbl.add_css_class("card-label");
        av_lbl.set_halign(gtk4::Align::Start);
        let av_desc = gtk4::Label::new(Some(
            "Salva em ~/.face (512×512) para a tela de login SDDM e bloqueio de tela.",
        ));
        av_desc.add_css_class("card-desc");
        av_desc.set_halign(gtk4::Align::Start);
        av_desc.set_wrap(true);
        av_col.append(&av_lbl);
        av_col.append(&av_desc);

        let av_btns = gtk4::Box::new(gtk4::Orientation::Horizontal, 6);
        av_btns.set_valign(gtk4::Align::Center);
        let btn_pick_av = gtk4::Button::with_label("Escolher Foto...");
        btn_pick_av.add_css_class("aqua-btn");
        let btn_clear_av = gtk4::Button::with_label("Remover");
        btn_clear_av.add_css_class("sec-btn");
        btn_clear_av.set_sensitive(face_path.is_file());
        av_btns.append(&btn_pick_av);
        av_btns.append(&btn_clear_av);

        avatar_card.append(&avatar_preview);
        avatar_card.append(&av_col);
        avatar_card.append(&av_btns);
        app_pane.append(&avatar_card);

        {
            let win_c = window.clone();
            let prev_c = avatar_preview.clone();
            let clr_c = btn_clear_av.clone();
            let desc_c = av_desc.clone();
            let fp = face_path.clone();
            let fip = face_icon_path.clone();
            btn_pick_av.connect_clicked(move |_| {
                let dlg = gtk4::FileDialog::builder()
                    .title("Escolher Foto do Usuário")
                    .build();
                let filter = gtk4::FileFilter::new();
                filter.set_name(Some("Imagens"));
                filter.add_mime_type("image/*");
                let filters = gio::ListStore::new::<gtk4::FileFilter>();
                filters.append(&filter);
                dlg.set_filters(Some(&filters));

                let prev2 = prev_c.clone();
                let clr2 = clr_c.clone();
                let desc2 = desc_c.clone();
                let fp2 = fp.clone();
                let fip2 = fip.clone();
                dlg.open(Some(&win_c), gio::Cancellable::NONE, move |res| {
                    if let Ok(file) = res {
                        if let Some(src) = file.path() {
                            let ok = Command::new("ffmpeg")
                                .args([
                                    "-y",
                                    "-loglevel",
                                    "error",
                                    "-i",
                                    &src.to_string_lossy(),
                                    "-vf",
                                    "scale=256:256:force_original_aspect_ratio=increase:flags=lanczos+accurate_rnd+full_chroma_int,crop=256:256,unsharp=3:3:0.45:3:3:0.0,format=rgba",
                                    "-frames:v",
                                    "1",
                                    "-f",
                                    "image2",
                                    "-c:v",
                                    "png",
                                    &fp2.to_string_lossy(),
                                ])
                                .status()
                                .map(|s| s.success())
                                .unwrap_or(false);
                            let saved = if ok && fp2.is_file() {
                                true
                            } else {
                                fs::copy(&src, &fp2).is_ok()
                            };
                            if saved {
                                let _ = fs::copy(&fp2, &fip2);
                                prev2.set_filename(Some(&fp2));
                                clr2.set_sensitive(true);
                                desc2.set_text("✓ Foto atualizada em ~/.face e ~/.face.icon!");
                                run_apply_theme(&["--wallpaper-only"]);
                            } else {
                                desc2.set_text("⚠ Não foi possível salvar a foto em ~/.face.");
                            }
                        }
                    }
                });
            });
        }
        {
            let prev_c = avatar_preview.clone();
            let clr_c = btn_clear_av.clone();
            let desc_c = av_desc.clone();
            let fp = face_path.clone();
            let fip = face_icon_path.clone();
            btn_clear_av.connect_clicked(move |_| {
                let _ = fs::remove_file(&fp);
                let _ = fs::remove_file(&fip);
                prev_c.set_filename(Option::<&Path>::None);
                clr_c.set_sensitive(false);
                desc_c.set_text("Foto removida. O avatar voltará para a inicial do usuário.");
                run_apply_theme(&["--wallpaper-only"]);
            });
        }

        stack.add_named(&wrap_scroll(&app_pane), Some("appearance"));

        // ============================================================
        // PANE 2: DOCK & ÍCONES
        // ============================================================
        let dock_pane = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        dock_pane.add_css_class("content-pane");

        let t2 = gtk4::Label::new(Some(&tr_s(&loc, "dock.title", "Dock & Ícones")));
        t2.add_css_class("pane-title");
        t2.set_halign(gtk4::Align::Start);
        dock_pane.append(&t2);

        let s2 = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.subtitle",
            "Personalize o visual, ocultação automática, espaçamento, animações e ícones.",
        )));
        s2.add_css_class("pane-subtitle");
        s2.set_halign(gtk4::Align::Start);
        s2.set_wrap(true);
        dock_pane.append(&s2);

        // macOS Standardized Icons Toggle
        let icon_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        icon_card.add_css_class("pref-card");
        let ic_text = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
        ic_text.set_hexpand(true);
        let ic_t = gtk4::Label::new(Some(&tr_s(&loc, "dock.macos_icons", "Padronizar ícones no estilo macOS")));
        ic_t.add_css_class("card-label");
        ic_t.set_halign(gtk4::Align::Start);
        let ic_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.macos_icons_desc",
            "Coloca ícones fora do padrão em quadrados arredondados e expande badges circulares.",
        )));
        ic_d.add_css_class("card-desc");
        ic_d.set_halign(gtk4::Align::Start);
        ic_d.set_wrap(true);
        ic_text.append(&ic_t);
        ic_text.append(&ic_d);
        icon_card.append(&ic_text);

        let sw_icons = gtk4::Switch::new();
        sw_icons.set_active(settings.borrow().macos_icons);
        sw_icons.set_valign(gtk4::Align::Center);
        let r_icons = {
            let sw_r = sw_icons.clone();
            make_reset_btn(settings.borrow().macos_icons == true, move || sw_r.set_active(true))
        };
        icon_card.append(&r_icons);
        icon_card.append(&sw_icons);
        dock_pane.append(&icon_card);

        {
            let st = settings.clone();
            let rb = r_icons.clone();
            sw_icons.connect_state_set(move |_, active| {
                st.borrow_mut().macos_icons = active;
                rb.set_visible(!active);
                save_settings(&st.borrow());
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }

        // Dock Hover Effect Toggle
        let hov_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        hov_card.add_css_class("pref-card");
        let hv_text = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
        hv_text.set_hexpand(true);
        let hv_t = gtk4::Label::new(Some(&tr_s(&loc, "dock.hover_effect", "Efeito de ampliação (hover) na Dock")));
        hv_t.add_css_class("card-label");
        hv_t.set_halign(gtk4::Align::Start);
        let hv_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.hover_effect_desc",
            "Eleva e destaca suavemente os ícones da Dock ao passar o mouse por cima.",
        )));
        hv_d.add_css_class("card-desc");
        hv_d.set_halign(gtk4::Align::Start);
        hv_d.set_wrap(true);
        hv_text.append(&hv_t);
        hv_text.append(&hv_d);
        hov_card.append(&hv_text);

        let sw_hover = gtk4::Switch::new();
        sw_hover.set_active(settings.borrow().dock_hover_effect);
        sw_hover.set_valign(gtk4::Align::Center);
        let r_hover = {
            let sw_r = sw_hover.clone();
            make_reset_btn(settings.borrow().dock_hover_effect == true, move || sw_r.set_active(true))
        };
        hov_card.append(&r_hover);
        hov_card.append(&sw_hover);
        dock_pane.append(&hov_card);

        {
            let st = settings.clone();
            let rb = r_hover.clone();
            sw_hover.connect_state_set(move |_, active| {
                st.borrow_mut().dock_hover_effect = active;
                rb.set_visible(!active);
                save_settings(&st.borrow());
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }

        // Window Minimize Animation Selector (Genie | Scale | Squeezimize | Fade)
        let anim_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        anim_card.add_css_class("pref-card");
        let an_lbl = gtk4::Label::new(Some(&tr_s(&loc, "dock.minimize_anim", "Animação ao Minimizar Janelas")));
        an_lbl.add_css_class("card-label");
        an_lbl.set_halign(gtk4::Align::Start);
        anim_card.append(&an_lbl);

        let anim_row = gtk4::FlowBox::new();
        anim_row.set_selection_mode(gtk4::SelectionMode::None);
        anim_row.set_homogeneous(true);
        anim_row.set_min_children_per_line(2);
        anim_row.set_max_children_per_line(4);
        anim_row.set_column_spacing(8);
        anim_row.set_row_spacing(8);
        let anim_specs = [
            ("genie", tr_s(&loc, "dock.anim_genie", "Gênio (macOS)")),
            ("zoom", tr_s(&loc, "dock.anim_zoom", "Escala (Zoom)")),
            ("squeezimize", tr_s(&loc, "dock.anim_squeezimize", "Puxar (Squeezimize)")),
            ("fade", tr_s(&loc, "dock.anim_fade", "Desvanecer (Fade)")),
        ];
        let anim_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let cur_anim = settings.borrow().minimize_animation.clone();
        for (aid, albl) in anim_specs {
            let ab = gtk4::Button::new();
            let albl_w = gtk4::Label::new(Some(&albl));
            albl_w.set_wrap(true);
            albl_w.set_justify(gtk4::Justification::Center);
            ab.set_child(Some(&albl_w));
            ab.add_css_class("choice-card");
            if cur_anim == aid {
                ab.add_css_class("selected");
            }
            let st_c = settings.clone();
            let abs_c = anim_btns.clone();
            let aid_s = aid.to_string();
            ab.connect_clicked(move |_| {
                st_c.borrow_mut().minimize_animation = aid_s.clone();
                save_settings(&st_c.borrow());
                for (id2, b2) in abs_c.borrow().iter() {
                    if id2 == &aid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
                run_apply_theme(&[]);
            });
            anim_row.insert(&ab, -1);
            anim_btns.borrow_mut().push((aid.to_string(), ab));
        }
        anim_card.append(&anim_row);
        dock_pane.append(&anim_card);

        // Dock Background Style & Icon Theme fixed to Snow Leopard (Classic 3D) + WhiteSur
        settings.borrow_mut().dock_style = "classic".into();
        settings.borrow_mut().icon_theme = "WhiteSur".into();

        // Auto-Hide Dock + Hover Delay + Integer-Snapping On-Release Gap Sliders
        let ah_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        ah_card.add_css_class("pref-card");

        let ah_top = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let ah_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        ah_tcol.set_hexpand(true);
        let ah_t = gtk4::Label::new(Some(&tr_s(&loc, "dock.autohide", "Ocultar Dock automaticamente")));
        ah_t.add_css_class("card-label");
        ah_t.set_halign(gtk4::Align::Start);
        let ah_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.autohide_desc",
            "Esconde a Dock e revela ao manter o mouse na borda inferior da tela.",
        )));
        ah_d.add_css_class("card-desc");
        ah_d.set_halign(gtk4::Align::Start);
        ah_d.set_wrap(true);
        ah_tcol.append(&ah_t);
        ah_tcol.append(&ah_d);
        ah_top.append(&ah_tcol);

        let sw_autohide = gtk4::Switch::new();
        sw_autohide.set_active(settings.borrow().dock_autohide);
        sw_autohide.set_valign(gtk4::Align::Center);
        let r_autohide = {
            let sw_r = sw_autohide.clone();
            make_reset_btn(settings.borrow().dock_autohide == false, move || sw_r.set_active(false))
        };
        {
            let st = settings.clone();
            let rb = r_autohide.clone();
            sw_autohide.connect_state_set(move |_, active| {
                st.borrow_mut().dock_autohide = active;
                rb.set_visible(active);
                save_settings(&st.borrow());
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }
        ah_top.append(&r_autohide);
        ah_top.append(&sw_autohide);
        ah_card.append(&ah_top);

        // Discrete-stepped slider that snaps cleanly to step increments and ONLY applies on release!
        let add_slider_row = |parent: &gtk4::Box,
                              label: &str,
                              min: f64,
                              max: f64,
                              step: f64,
                              init: f64,
                              default_val: f64,
                              on_commit: Rc<dyn Fn(i32)>| {
            let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
            let lbl = gtk4::Label::new(Some(label));
            lbl.add_css_class("card-desc");
            lbl.set_halign(gtk4::Align::Start);
            lbl.set_wrap(true);
            lbl.set_width_chars(18);
            lbl.set_max_width_chars(24);

            let val_lbl = gtk4::Label::new(Some(&format!("{}", init as i32)));
            val_lbl.add_css_class("card-label");
            val_lbl.set_width_chars(4);

            let adj = gtk4::Adjustment::new(init, min, max, step, step, 0.0);
            let sc = gtk4::Scale::new(gtk4::Orientation::Horizontal, Some(&adj));
            sc.set_hexpand(true);
            sc.set_draw_value(false);
            sc.set_digits(0);
            sc.set_round_digits(0);
            disable_scale_scroll(&sc);

            let dirty = Rc::new(Cell::new(false));
            let snapping = Rc::new(Cell::new(false));
            let debounce_id: Rc<RefCell<Option<glib::SourceId>>> = Rc::new(RefCell::new(None));

            let reset_btn = {
                let sc_r = sc.clone();
                make_reset_btn((init - default_val).abs() < 0.001, move || {
                    sc_r.set_value(default_val);
                })
            };

            {
                let v_c = val_lbl.clone();
                let sn_c = snapping.clone();
                let db_c = debounce_id.clone();
                let cb_c = on_commit.clone();
                let rb_c = reset_btn.clone();
                sc.connect_value_changed(move |s| {
                    if sn_c.get() {
                        return;
                    }
                    let raw = s.value();
                    let snapped = ((raw / step).round() * step).clamp(min, max);
                    if (raw - snapped).abs() > 0.001 {
                        sn_c.set(true);
                        s.set_value(snapped);
                        sn_c.set(false);
                    }
                    let v_int = snapped as i32;
                    v_c.set_text(&format!("{v_int}"));
                    rb_c.set_visible((snapped - default_val).abs() >= 0.001);
                    if let Some(old) = db_c.borrow_mut().take() {
                        old.remove();
                    }
                    let cb_inner = cb_c.clone();
                    let db_inner = db_c.clone();
                    let sid = glib::timeout_add_local_once(Duration::from_millis(120), move || {
                        *db_inner.borrow_mut() = None;
                        cb_inner(v_int);
                    });
                    *db_c.borrow_mut() = Some(sid);
                });
            }

            row.append(&lbl);
            row.append(&sc);
            row.append(&val_lbl);
            row.append(&reset_btn);
            parent.append(&row);
        };

        {
            let st = settings.clone();
            add_slider_row(
                &ah_card,
                &tr_s(&loc, "dock.autohide_delay", "Atraso para revelar (ms)"),
                80.0,
                800.0,
                20.0,
                settings.borrow().dock_autohide_delay_ms as f64,
                default_delay() as f64,
                Rc::new(move |v| {
                    st.borrow_mut().dock_autohide_delay_ms = v;
                    save_settings(&st.borrow());
                    run_apply_theme(&[]);
                }),
            );
        }
        {
            let st = settings.clone();
            add_slider_row(
                &ah_card,
                &tr_s(&loc, "dock.gap_classic", "Gap da Dock (px)"),
                0.0,
                24.0,
                1.0,
                settings.borrow().dock_gap_classic as f64,
                default_gap() as f64,
                Rc::new(move |v| {
                    st.borrow_mut().dock_gap_classic = v;
                    save_settings(&st.borrow());
                    run_apply_theme(&[]);
                }),
            );
        }
        dock_pane.append(&ah_card);

        // Optional Frutiger Aero "Pesquisar" pill + Dock Monitor + Always-on-Top border
        let extra_dock_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        extra_dock_card.add_css_class("pref-card");

        // 1. Search pill toggle (Igor)
        let sp_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let sp_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        sp_tcol.set_hexpand(true);
        let sp_t = gtk4::Label::new(Some(&tr_s(&loc, "dock.search_pill", "Botão Pesquisar na Dock")));
        sp_t.add_css_class("card-label");
        sp_t.set_halign(gtk4::Align::Start);
        let sp_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.search_pill_desc",
            "Adiciona uma pílula Frutiger Aero na Dock que abre o Spotlight.",
        )));
        sp_d.add_css_class("card-desc");
        sp_d.set_halign(gtk4::Align::Start);
        sp_d.set_wrap(true);
        sp_tcol.append(&sp_t);
        sp_tcol.append(&sp_d);
        sp_row.append(&sp_tcol);
        let sw_sp = gtk4::Switch::new();
        sw_sp.set_active(settings.borrow().dock_search_pill);
        sw_sp.set_valign(gtk4::Align::Center);
        let r_sp = {
            let sw_r = sw_sp.clone();
            make_reset_btn(!settings.borrow().dock_search_pill, move || sw_r.set_active(false))
        };
        {
            let st = settings.clone();
            let rb = r_sp.clone();
            sw_sp.connect_state_set(move |_, active| {
                st.borrow_mut().dock_search_pill = active;
                rb.set_visible(active);
                save_settings(&st.borrow());
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }
        sp_row.append(&r_sp);
        sp_row.append(&sw_sp);
        extra_dock_card.append(&sp_row);

        // 1b. Cycle windows on Dock click
        let cw_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let cw_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        cw_tcol.set_hexpand(true);
        let cw_t = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.cycle_windows",
            "Percorrer janelas ao clicar na Dock",
        )));
        cw_t.add_css_class("card-label");
        cw_t.set_halign(gtk4::Align::Start);
        let cw_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.cycle_windows_desc",
            "Quando um app tiver mais de uma janela aberta, cada clique alterna para a próxima em vez de trazer todas para frente.",
        )));
        cw_d.add_css_class("card-desc");
        cw_d.set_halign(gtk4::Align::Start);
        cw_d.set_wrap(true);
        cw_tcol.append(&cw_t);
        cw_tcol.append(&cw_d);
        cw_row.append(&cw_tcol);
        let sw_cw = gtk4::Switch::new();
        sw_cw.set_active(settings.borrow().dock_cycle_windows);
        sw_cw.set_valign(gtk4::Align::Center);
        let r_cw = {
            let sw_r = sw_cw.clone();
            make_reset_btn(!settings.borrow().dock_cycle_windows, move || {
                sw_r.set_active(false)
            })
        };
        {
            let st = settings.clone();
            let rb = r_cw.clone();
            sw_cw.connect_state_set(move |_, active| {
                st.borrow_mut().dock_cycle_windows = active;
                rb.set_visible(active);
                save_settings(&st.borrow());
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }
        cw_row.append(&r_cw);
        cw_row.append(&sw_cw);
        extra_dock_card.append(&cw_row);

        // 2. Dock monitor selector
        let dm_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let dm_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        dm_tcol.set_hexpand(true);
        let dm_t = gtk4::Label::new(Some(&tr_s(&loc, "dock.monitor", "Monitor da Dock")));
        dm_t.add_css_class("card-label");
        dm_t.set_halign(gtk4::Align::Start);
        let dm_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "dock.monitor_desc",
            "Escolha em qual tela exibir a Dock.",
        )));
        dm_d.add_css_class("card-desc");
        dm_d.set_halign(gtk4::Align::Start);
        dm_tcol.append(&dm_t);
        dm_tcol.append(&dm_d);
        dm_row.append(&dm_tcol);

        let mut dm_keys: Vec<String> = vec!["primary".to_string(), "cursor".to_string()];
        let mut dm_labels: Vec<String> = vec![
            tr_s(&loc, "dock.mon_primary", "Monitor Principal"),
            tr_s(&loc, "dock.mon_cursor", "Monitor do Cursor"),
        ];
        if let Some(dpy) = gdk::Display::default() {
            let mons = dpy.monitors();
            for i in 0..mons.n_items() {
                if let Some(obj) = mons.item(i) {
                    if let Ok(m) = obj.downcast::<gdk::Monitor>() {
                        if let Some(conn) = m.connector() {
                            let c = conn.to_string();
                            if !dm_keys.contains(&c) {
                                dm_keys.push(c.clone());
                                dm_labels.push(c);
                            }
                        }
                    }
                }
            }
        }
        let dm_refs: Vec<&str> = dm_labels.iter().map(|s| s.as_str()).collect();
        let dd_dm = gtk4::DropDown::from_strings(&dm_refs);
        let cur_dm = settings.borrow().dock_monitor.clone();
        if let Some(pos) = dm_keys.iter().position(|k| k == &cur_dm) {
            dd_dm.set_selected(pos as u32);
        }
        dd_dm.set_valign(gtk4::Align::Center);
        let r_dm = {
            let dd_r = dd_dm.clone();
            make_reset_btn(cur_dm == default_dock_monitor(), move || dd_r.set_selected(0))
        };
        {
            let st = settings.clone();
            let keys = dm_keys.clone();
            let rb = r_dm.clone();
            dd_dm.connect_selected_notify(move |dd| {
                let idx = dd.selected() as usize;
                if let Some(k) = keys.get(idx) {
                    st.borrow_mut().dock_monitor = k.clone();
                    rb.set_visible(k != &default_dock_monitor());
                    save_settings(&st.borrow());
                    run_apply_theme(&[]);
                }
            });
        }
        dm_row.append(&r_dm);
        dm_row.append(&dd_dm);
        extra_dock_card.append(&dm_row);

        // 3. Always-on-top border thickness (Super+Shift+T)
        {
            let st = settings.clone();
            add_slider_row(
                &extra_dock_card,
                &tr_s(&loc, "win.ontop_border", "Borda janela fixada (Super+Shift+T, px)"),
                0.0,
                8.0,
                1.0,
                settings.borrow().always_on_top_border_size as f64,
                default_ontop_border() as f64,
                Rc::new(move |v| {
                    st.borrow_mut().always_on_top_border_size = v;
                    save_settings(&st.borrow());
                    // Notify shell & update Wayfire decoration border option dynamically
                    let _ = Command::new(home_dir().join(".local/bin/snowleopard-shell"))
                        .arg("--reload")
                        .spawn();
                }),
            );
        }

        dock_pane.append(&extra_dock_card);

        stack.add_named(&wrap_scroll(&dock_pane), Some("dock"));

        // ============================================================
        // PANE 3: PLANO DE FUNDO
        // ============================================================
        let wp_pane = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        wp_pane.add_css_class("content-pane");

        let wp_top = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        let wp_title_col = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        wp_title_col.set_hexpand(true);
        let t3 = gtk4::Label::new(Some(&tr_s(&loc, "wp.title", "Plano de Fundo")));
        t3.add_css_class("pane-title");
        t3.set_halign(gtk4::Align::Start);
        let cur_wp_name = Path::new(&settings.borrow().wallpaper)
            .file_name()
            .map(|s| s.to_string_lossy().to_string())
            .unwrap_or_else(|| "Snow Leopard.jpg".into());
        let wp_cur_tpl = tr_s(&loc, "wp.current", "Atual: {name}");
        let wp_cur_lbl = gtk4::Label::new(Some(&wp_cur_tpl.replace("{name}", &cur_wp_name)));
        wp_cur_lbl.add_css_class("pane-subtitle");
        wp_cur_lbl.set_halign(gtk4::Align::Start);
        wp_title_col.append(&t3);
        wp_title_col.append(&wp_cur_lbl);
        wp_top.append(&wp_title_col);

        let btn_add_folder = gtk4::Button::with_label(&tr_s(&loc, "wp.add_folder", "+ Adicionar Pasta"));
        btn_add_folder.add_css_class("sec-btn");
        btn_add_folder.set_valign(gtk4::Align::Center);
        wp_top.append(&btn_add_folder);

        let btn_pick_wp = gtk4::Button::with_label(&tr_s(&loc, "wp.choose", "Escolher Mídia..."));
        btn_pick_wp.add_css_class("aqua-btn");
        btn_pick_wp.set_valign(gtk4::Align::Center);
        wp_top.append(&btn_pick_wp);
        wp_pane.append(&wp_top);

        // Engine & Slideshow Card
        let eng_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        eng_card.add_css_class("pref-card");

        let eng_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let eng_col = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        eng_col.set_hexpand(true);
        let eng_lbl = gtk4::Label::new(Some("Motor de Wallpaper"));
        eng_lbl.add_css_class("card-label");
        eng_lbl.set_halign(gtk4::Align::Start);
        let eng_desc = gtk4::Label::new(Some(
            "Retina usa filtro Lanczos + Unsharp; GIF e Vídeo rodam sem filtros para economizar GPU.",
        ));
        eng_desc.add_css_class("card-desc");
        eng_desc.set_halign(gtk4::Align::Start);
        eng_desc.set_wrap(true);
        eng_col.append(&eng_lbl);
        eng_col.append(&eng_desc);

        let eng_items = [
            "Retina / Aprimorado (Lanczos + Unsharp)",
            "GIF Animado (sem filtro)",
            "Vídeo (mpvpaper, sem filtro)",
        ];
        let eng_dd = gtk4::DropDown::from_strings(&eng_items);
        eng_dd.set_valign(gtk4::Align::Center);
        let cur_eng = settings.borrow().wallpaper_engine.clone();
        let cur_eng_idx = match cur_eng.as_str() {
            "gif" => 1,
            "video" => 2,
            _ => 0,
        };
        eng_dd.set_selected(cur_eng_idx);
        let r_eng = {
            let dd_r = eng_dd.clone();
            make_reset_btn(cur_eng_idx == 0, move || dd_r.set_selected(0))
        };
        eng_row.append(&eng_col);
        eng_row.append(&r_eng);
        eng_row.append(&eng_dd);
        eng_card.append(&eng_row);

        let has_mpvpaper = Command::new("sh")
            .args(["-c", "command -v mpvpaper >/dev/null 2>&1"])
            .status()
            .map(|s| s.success())
            .unwrap_or(false);
        let mpv_warn = gtk4::Label::new(Some(
            "⚠ mpvpaper não encontrado. Para vídeos/GIFs em loop: yay -S mpvpaper",
        ));
        mpv_warn.add_css_class("mpv-warn");
        mpv_warn.set_halign(gtk4::Align::Start);
        mpv_warn.set_visible(!has_mpvpaper && cur_eng_idx > 0);
        eng_card.append(&mpv_warn);

        let wp_refresh_badges_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));
        {
            let st_e = settings.clone();
            let mw = mpv_warn.clone();
            let rb = r_eng.clone();
            let rfb_slot = wp_refresh_badges_slot.clone();
            eng_dd.connect_selected_notify(move |dd| {
                let idx = dd.selected();
                let key = match idx {
                    1 => "gif",
                    2 => "video",
                    _ => "retina",
                };
                st_e.borrow_mut().wallpaper_engine = key.to_string();
                rb.set_visible(idx != 0);
                save_settings(&st_e.borrow());
                mw.set_visible(!has_mpvpaper && idx > 0);
                if let Some(rfb) = rfb_slot.borrow().as_ref() {
                    rfb();
                }
                run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
            });
        }

        // Slideshow section (apenas quando o motor está em Retina)
        let slide_box = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        slide_box.set_visible(cur_eng_idx == 0);

        let effective_slide_mode = |cfg: &Settings| -> String {
            match cfg.wallpaper_slideshow_mode.as_str() {
                "off" => "off".to_string(),
                "images" => "images".to_string(),
                "folder" => "folder".to_string(),
                _ => {
                    if cfg.wallpaper_slideshow_enabled {
                        "images".to_string()
                    } else {
                        "off".to_string()
                    }
                }
            }
        };

        let init_slide_mode = effective_slide_mode(&settings.borrow());

        let slide_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let slide_col = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        slide_col.set_hexpand(true);
        let slide_lbl = gtk4::Label::new(Some(&tr_s(
            &loc,
            "wp.slide_title",
            "Slide de Wallpapers (Fade Suave)",
        )));
        slide_lbl.add_css_class("card-label");
        slide_lbl.set_halign(gtk4::Align::Start);
        let slide_desc = gtk4::Label::new(None);
        slide_desc.add_css_class("card-desc");
        slide_desc.set_halign(gtk4::Align::Start);
        slide_desc.set_wrap(true);
        slide_col.append(&slide_lbl);
        slide_col.append(&slide_desc);

        let slide_opts_str: [String; 3] = [
            tr_s(&loc, "wp.slide_mode_off", "Desligado"),
            tr_s(&loc, "wp.slide_mode_images", "Selecionar imagens"),
            tr_s(&loc, "wp.slide_mode_folder", "Selecionar pasta"),
        ];
        let slide_opts_refs: Vec<&str> = slide_opts_str.iter().map(|s| s.as_str()).collect();
        let slide_dd = gtk4::DropDown::from_strings(&slide_opts_refs);
        slide_dd.set_valign(gtk4::Align::Center);
        slide_dd.set_selected(match init_slide_mode.as_str() {
            "images" => 1,
            "folder" => 2,
            _ => 0,
        });

        let int_lbl = gtk4::Label::new(Some(&tr_s(&loc, "wp.slide_interval", "Intervalo (s):")));
        int_lbl.add_css_class("card-desc");
        int_lbl.set_valign(gtk4::Align::Center);
        int_lbl.set_visible(init_slide_mode != "off");

        let int_adj = gtk4::Adjustment::new(
            settings.borrow().wallpaper_slideshow_interval.max(30) as f64,
            30.0,
            86400.0,
            10.0,
            60.0,
            0.0,
        );
        let int_spin = gtk4::SpinButton::new(Some(&int_adj), 1.0, 0);
        int_spin.set_valign(gtk4::Align::Center);
        int_spin.set_visible(init_slide_mode != "off");

        slide_row.append(&slide_col);
        slide_row.append(&int_lbl);
        slide_row.append(&int_spin);
        slide_row.append(&slide_dd);
        slide_box.append(&slide_row);

        // Toggle de Ordem Aleatória (visível quando o slide está ativo)
        let rand_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
        let rand_lbl = gtk4::Label::new(Some(&tr_s(
            &loc,
            "wp.slide_random",
            "Ordem aleatória",
        )));
        rand_lbl.add_css_class("card-desc");
        rand_lbl.set_hexpand(true);
        rand_lbl.set_halign(gtk4::Align::Start);
        let rand_sw = gtk4::Switch::new();
        rand_sw.set_active(settings.borrow().wallpaper_slideshow_random);
        rand_sw.set_valign(gtk4::Align::Center);
        rand_row.append(&rand_lbl);
        rand_row.append(&rand_sw);
        rand_row.set_visible(init_slide_mode != "off");
        slide_box.append(&rand_row);

        // Barra para modo "Selecionar imagens"
        let sel_bar = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        let sel_status_lbl = gtk4::Label::new(None);
        sel_status_lbl.add_css_class("card-desc");
        sel_status_lbl.set_hexpand(true);
        sel_status_lbl.set_halign(gtk4::Align::Start);

        let btn_sel_all = gtk4::Button::with_label(&tr_s(&loc, "wp.slide_sel_all", "Selecionar Todos"));
        btn_sel_all.add_css_class("sec-btn");
        let btn_sel_clear = gtk4::Button::with_label(&tr_s(&loc, "wp.slide_sel_clear", "Limpar Seleção"));
        btn_sel_clear.add_css_class("sec-btn");

        sel_bar.append(&sel_status_lbl);
        sel_bar.append(&btn_sel_all);
        sel_bar.append(&btn_sel_clear);
        slide_box.append(&sel_bar);

        // Barra para modo "Selecionar pasta" (independente das Pastas de Wallpapers)
        let slide_folder_bar = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        let slide_folder_lbl = gtk4::Label::new(None);
        slide_folder_lbl.add_css_class("card-desc");
        slide_folder_lbl.set_hexpand(true);
        slide_folder_lbl.set_halign(gtk4::Align::Start);
        slide_folder_lbl.set_ellipsize(gtk4::pango::EllipsizeMode::Middle);

        let btn_pick_slide_folder = gtk4::Button::with_label(&tr_s(
            &loc,
            "wp.slide_pick_folder",
            "Escolher Pasta...",
        ));
        btn_pick_slide_folder.add_css_class("sec-btn");
        slide_folder_bar.append(&slide_folder_lbl);
        slide_folder_bar.append(&btn_pick_slide_folder);
        slide_box.append(&slide_folder_bar);

        eng_card.append(&slide_box);
        wp_pane.append(&eng_card);

        // Wallpaper Folders Card (add/remove folders)
        let folders_card = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        folders_card.add_css_class("pref-card");
        let f_hdr = gtk4::Label::new(Some(&tr_s(&loc, "wp.folders_title", "Pastas de Wallpapers")));
        f_hdr.add_css_class("card-label");
        f_hdr.set_halign(gtk4::Align::Start);
        folders_card.append(&f_hdr);

        let folders_flow = gtk4::FlowBox::new();
        folders_flow.set_selection_mode(gtk4::SelectionMode::None);
        folders_flow.set_homogeneous(false);
        folders_flow.set_min_children_per_line(1);
        folders_flow.set_max_children_per_line(8);
        folders_flow.set_row_spacing(6);
        folders_flow.set_column_spacing(6);
        folders_card.append(&folders_flow);
        wp_pane.append(&folders_card);

        let wp_scroll = gtk4::ScrolledWindow::new();
        wp_scroll.set_vexpand(true);
        wp_scroll.set_kinetic_scrolling(false);
        wp_scroll.set_policy(gtk4::PolicyType::Never, gtk4::PolicyType::Automatic);

        let wp_flow = gtk4::FlowBox::new();
        wp_flow.set_selection_mode(gtk4::SelectionMode::None);
        wp_flow.set_homogeneous(true);
        wp_flow.set_min_children_per_line(3);
        wp_flow.set_max_children_per_line(4);
        wp_flow.set_row_spacing(10);
        wp_flow.set_column_spacing(10);
        wp_scroll.set_child(Some(&wp_flow));
        wp_pane.append(&wp_scroll);

        let wp_tiles: Rc<RefCell<Vec<(String, gtk4::Button, gtk4::Label)>>> = Rc::new(RefCell::new(Vec::new()));
        let wp_last_idx: Rc<Cell<Option<usize>>> = Rc::new(Cell::new(None));
        let wp_all_paths: Rc<RefCell<Vec<String>>> = Rc::new(RefCell::new(Vec::new()));
        let wp_gen: Rc<Cell<u64>> = Rc::new(Cell::new(0));
        let folders_empty_txt = tr_s(
            &loc,
            "wp.folders_empty",
            "Nenhuma pasta adicionada. Clique em \"+ Adicionar Pasta\" para incluir wallpapers.",
        );

        let slide_desc_off = tr_s(
            &loc,
            "wp.slide_desc_off",
            "Exibe um único wallpaper fixo. Escolha \"Selecionar imagens\" ou \"Selecionar pasta\" para ativar o slide.",
        );
        let slide_desc_images = tr_s(
            &loc,
            "wp.slide_desc_images",
            "Clique nos wallpapers abaixo na ordem desejada. Segure Shift+Clique para selecionar um intervalo.",
        );
        let slide_desc_folder = tr_s(
            &loc,
            "wp.slide_desc_folder",
            "Sorteia automaticamente imagens diretamente da pasta escolhida (sem carregar miniaturas — ideal para milhares de imagens).",
        );
        let slide_folder_empty_txt = tr_s(
            &loc,
            "wp.slide_folder_empty",
            "Nenhuma pasta selecionada para o slide.",
        );

        let refresh_wp_badges: Rc<dyn Fn()> = {
            let st_b = settings.clone();
            let tiles_b = wp_tiles.clone();
            let status_b = sel_status_lbl.clone();
            let desc_b = slide_desc.clone();
            let slide_box_b = slide_box.clone();
            let int_lbl_b = int_lbl.clone();
            let int_spin_b = int_spin.clone();
            let rand_row_b = rand_row.clone();
            let sel_bar_b = sel_bar.clone();
            let folder_bar_b = slide_folder_bar.clone();
            let folder_lbl_b = slide_folder_lbl.clone();
            let d_off = slide_desc_off.clone();
            let d_img = slide_desc_images.clone();
            let d_fld = slide_desc_folder.clone();
            let fld_empty = slide_folder_empty_txt.clone();
            Rc::new(move || {
                let cfg = st_b.borrow();
                let active_wp = &cfg.wallpaper;
                let is_retina = cfg.wallpaper_engine == "retina";
                slide_box_b.set_visible(is_retina);

                let mode = match cfg.wallpaper_slideshow_mode.as_str() {
                    "off" => "off",
                    "images" => "images",
                    "folder" => "folder",
                    _ => if cfg.wallpaper_slideshow_enabled { "images" } else { "off" },
                };
                let list = &cfg.wallpaper_slideshow_list;

                match mode {
                    "images" => {
                        desc_b.set_text(&d_img);
                        int_lbl_b.set_visible(true);
                        int_spin_b.set_visible(true);
                        rand_row_b.set_visible(true);
                        sel_bar_b.set_visible(true);
                        folder_bar_b.set_visible(false);
                        status_b.set_text(&format!(
                            "{} wallpaper(s) no slide (ordem numérica nos cards)",
                            list.len()
                        ));
                    }
                    "folder" => {
                        desc_b.set_text(&d_fld);
                        int_lbl_b.set_visible(true);
                        int_spin_b.set_visible(true);
                        rand_row_b.set_visible(true);
                        sel_bar_b.set_visible(false);
                        folder_bar_b.set_visible(true);
                        if cfg.wallpaper_slideshow_folder.is_empty() {
                            folder_lbl_b.set_text(&fld_empty);
                        } else {
                            folder_lbl_b.set_text(&format!("📁 {}", cfg.wallpaper_slideshow_folder));
                        }
                    }
                    _ => {
                        desc_b.set_text(&d_off);
                        int_lbl_b.set_visible(false);
                        int_spin_b.set_visible(false);
                        rand_row_b.set_visible(false);
                        sel_bar_b.set_visible(false);
                        folder_bar_b.set_visible(false);
                    }
                }

                let slide_images = is_retina && mode == "images";
                for (p, btn, badge) in tiles_b.borrow().iter() {
                    if slide_images {
                        if let Some(pos) = list.iter().position(|x| x == p) {
                            badge.set_text(&format!("{}", pos + 1));
                            badge.set_visible(true);
                            btn.add_css_class("selected");
                        } else {
                            badge.set_visible(false);
                            btn.remove_css_class("selected");
                        }
                    } else {
                        badge.set_visible(false);
                        if (!is_retina || mode == "off") && p == active_wp {
                            btn.add_css_class("selected");
                        } else {
                            btn.remove_css_class("selected");
                        }
                    }
                }
            })
        };
        *wp_refresh_badges_slot.borrow_mut() = Some(refresh_wp_badges.clone());

        {
            let st_r = settings.clone();
            rand_sw.connect_state_set(move |_, active| {
                st_r.borrow_mut().wallpaper_slideshow_random = active;
                save_settings(&st_r.borrow());
                run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
                glib::Propagation::Proceed
            });
        }

        {
            let st_s = settings.clone();
            let rfb = refresh_wp_badges.clone();
            slide_dd.connect_selected_notify(move |dd| {
                let mode = match dd.selected() {
                    1 => "images",
                    2 => "folder",
                    _ => "off",
                };
                {
                    let mut cfg = st_s.borrow_mut();
                    cfg.wallpaper_slideshow_mode = mode.to_string();
                    cfg.wallpaper_slideshow_enabled = mode != "off";
                    save_settings(&cfg);
                }
                rfb();
                run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
            });
        }
        {
            let win_c = window.clone();
            let st_f = settings.clone();
            let rfb = refresh_wp_badges.clone();
            let dlg_title = tr_s(&loc, "wp.slide_folder_dlg", "Selecionar Pasta para o Slide");
            btn_pick_slide_folder.connect_clicked(move |_| {
                let dlg = gtk4::FileDialog::builder().title(&dlg_title).build();
                let st2 = st_f.clone();
                let rfb2 = rfb.clone();
                dlg.select_folder(Some(&win_c), gio::Cancellable::NONE, move |res| {
                    if let Ok(file) = res {
                        if let Some(path) = file.path() {
                            let s = path.to_string_lossy().to_string();
                            {
                                let mut cfg = st2.borrow_mut();
                                cfg.wallpaper_slideshow_folder = s;
                                cfg.wallpaper_slideshow_mode = "folder".to_string();
                                cfg.wallpaper_slideshow_enabled = true;
                                save_settings(&cfg);
                            }
                            rfb2();
                            run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
                        }
                    }
                });
            });
        }
        {
            let st_i = settings.clone();
            int_spin.connect_value_changed(move |sp| {
                let val = (sp.value() as i32).max(30);
                st_i.borrow_mut().wallpaper_slideshow_interval = val;
                save_settings(&st_i.borrow());
                run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
            });
        }
        {
            let st_a = settings.clone();
            let all_p = wp_all_paths.clone();
            let rfb = refresh_wp_badges.clone();
            btn_sel_all.connect_clicked(move |_| {
                {
                    let mut cfg = st_a.borrow_mut();
                    for p in all_p.borrow().iter() {
                        if !cfg.wallpaper_slideshow_list.contains(p) {
                            cfg.wallpaper_slideshow_list.push(p.clone());
                        }
                    }
                    save_settings(&cfg);
                }
                rfb();
                run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
            });
        }
        {
            let st_c = settings.clone();
            let last_c = wp_last_idx.clone();
            let rfb = refresh_wp_badges.clone();
            btn_sel_clear.connect_clicked(move |_| {
                {
                    let mut cfg = st_c.borrow_mut();
                    cfg.wallpaper_slideshow_list.clear();
                    save_settings(&cfg);
                }
                last_c.set(None);
                rfb();
                run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
            });
        }

        let rebuild_wp_slot: Rc<RefCell<Option<Rc<dyn Fn()>>>> = Rc::new(RefCell::new(None));
        let rebuild_wp: Rc<dyn Fn()> = {
            let st_r = settings.clone();
            let flow_r = wp_flow.clone();
            let fflow_r = folders_flow.clone();
            let tiles_r = wp_tiles.clone();
            let all_p_r = wp_all_paths.clone();
            let last_r = wp_last_idx.clone();
            let rfb_r = refresh_wp_badges.clone();
            let cur_lbl_r = wp_cur_lbl.clone();
            let tpl_r = wp_cur_tpl.clone();
            let gen_r = wp_gen.clone();
            let empty_r = folders_empty_txt.clone();
            let slot_r = rebuild_wp_slot.clone();
            Rc::new(move || {
                let my_gen = gen_r.get().wrapping_add(1);
                gen_r.set(my_gen);

                // Clear folder chips
                while let Some(ch) = fflow_r.first_child() {
                    fflow_r.remove(&ch);
                }
                let folders = st_r.borrow().wallpaper_folders.clone();
                if folders.is_empty() {
                    let elbl = gtk4::Label::new(Some(&empty_r));
                    elbl.add_css_class("card-desc");
                    elbl.set_halign(gtk4::Align::Start);
                    fflow_r.append(&elbl);
                } else {
                    for fpath in &folders {
                        let chip = gtk4::Box::new(gtk4::Orientation::Horizontal, 6);
                        chip.add_css_class("wp-folder-chip");
                        chip.set_tooltip_text(Some(fpath));

                        let ico = gtk4::Image::from_icon_name("folder");
                        ico.set_pixel_size(14);
                        chip.append(&ico);

                        let short_dir = Path::new(fpath)
                            .file_name()
                            .map(|s| s.to_string_lossy().to_string())
                            .filter(|s| !s.is_empty())
                            .unwrap_or_else(|| fpath.clone());
                        let flbl = gtk4::Label::new(Some(&short_dir));
                        flbl.add_css_class("wp-folder-lbl");
                        flbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
                        flbl.set_max_width_chars(24);
                        chip.append(&flbl);

                        let del_btn = gtk4::Button::with_label("×");
                        del_btn.add_css_class("wp-folder-del");
                        let st_d = st_r.clone();
                        let fp_d = fpath.clone();
                        let slot_d = slot_r.clone();
                        del_btn.connect_clicked(move |_| {
                            st_d.borrow_mut().wallpaper_folders.retain(|x| x != &fp_d);
                            save_settings(&st_d.borrow());
                            if let Some(cb) = slot_d.borrow().as_ref() {
                                cb();
                            }
                        });
                        chip.append(&del_btn);
                        fflow_r.append(&chip);
                    }
                }

                // Clear wallpaper grid
                while let Some(ch) = flow_r.first_child() {
                    flow_r.remove(&ch);
                }
                tiles_r.borrow_mut().clear();
                all_p_r.borrow_mut().clear();
                last_r.set(None);

                let wallpapers = list_wallpapers(&folders);
                let mut pics_for_bg: Vec<gtk4::Picture> = Vec::new();
                let mut missing_thumbs: Vec<(usize, PathBuf, PathBuf)> = Vec::new();

                for (idx, wp_path) in wallpapers.into_iter().enumerate() {
                    let full_str = wp_path.to_string_lossy().to_string();
                    all_p_r.borrow_mut().push(full_str.clone());
                    let short_name = wp_path
                        .file_stem()
                        .map(|s| s.to_string_lossy().to_string())
                        .unwrap_or_default();

                    let tile_btn = gtk4::Button::new();
                    tile_btn.add_css_class("wp-tile");
                    let col = gtk4::Box::new(gtk4::Orientation::Vertical, 4);

                    let ov = gtk4::Overlay::new();
                    let pic = gtk4::Picture::new();
                    pic.add_css_class("wp-pic");
                    pic.set_size_request(158, 92);
                    pic.set_content_fit(gtk4::ContentFit::Cover);
                    ov.set_child(Some(&pic));

                    let order_badge = gtk4::Label::new(None);
                    order_badge.add_css_class("wp-order-badge");
                    order_badge.set_halign(gtk4::Align::End);
                    order_badge.set_valign(gtk4::Align::Start);
                    order_badge.set_visible(false);
                    ov.add_overlay(&order_badge);

                    if wp_is_video(&wp_path) || wp_is_gif(&wp_path) {
                        let tbadge = gtk4::Label::new(Some(if wp_is_video(&wp_path) { "VÍDEO" } else { "GIF" }));
                        tbadge.add_css_class("wp-type-badge");
                        tbadge.set_halign(gtk4::Align::Start);
                        tbadge.set_valign(gtk4::Align::End);
                        ov.add_overlay(&tbadge);
                    }

                    if let Some(thumb) = thumb_path_for(&wp_path) {
                        if thumb.exists() {
                            pic.set_filename(Some(&thumb));
                        } else {
                            missing_thumbs.push((idx, wp_path.clone(), thumb));
                        }
                    }
                    pics_for_bg.push(pic.clone());

                    let nlbl = gtk4::Label::new(Some(&short_name));
                    nlbl.add_css_class("wp-name");
                    nlbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
                    nlbl.set_max_width_chars(20);
                    col.append(&ov);
                    col.append(&nlbl);
                    tile_btn.set_child(Some(&col));

                    let gest = gtk4::GestureClick::new();
                    gest.set_button(1);
                    let st = st_r.clone();
                    let all_p_c = all_p_r.clone();
                    let last_c = last_r.clone();
                    let rfb_c = rfb_r.clone();
                    let cur_lbl_c = cur_lbl_r.clone();
                    let tpl_c = tpl_r.clone();
                    let fs_c = full_str.clone();
                    let sn_c = wp_path
                        .file_name()
                        .map(|s| s.to_string_lossy().to_string())
                        .unwrap_or_default();
                    gest.connect_pressed(move |g, _, _, _| {
                        let shift = g.current_event_state().contains(gdk::ModifierType::SHIFT_MASK);
                        let slide_images = {
                            let c = st.borrow();
                            c.wallpaper_engine == "retina"
                                && (c.wallpaper_slideshow_mode == "images"
                                    || (c.wallpaper_slideshow_mode.is_empty()
                                        && c.wallpaper_slideshow_enabled))
                        };
                        if shift && slide_images {
                            let all_vec = all_p_c.borrow();
                            let start = last_c.get().unwrap_or(idx);
                            let mut cfg = st.borrow_mut();
                            if start <= idx {
                                for k in start..=idx {
                                    if let Some(p) = all_vec.get(k) {
                                        if !cfg.wallpaper_slideshow_list.contains(p) {
                                            cfg.wallpaper_slideshow_list.push(p.clone());
                                        }
                                    }
                                }
                            } else {
                                for k in (idx..=start).rev() {
                                    if let Some(p) = all_vec.get(k) {
                                        if !cfg.wallpaper_slideshow_list.contains(p) {
                                            cfg.wallpaper_slideshow_list.push(p.clone());
                                        }
                                    }
                                }
                            }
                            save_settings(&cfg);
                            drop(cfg);
                            last_c.set(Some(idx));
                            rfb_c();
                            run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
                            return;
                        }
                        last_c.set(Some(idx));
                        if slide_images {
                            {
                                let mut cfg = st.borrow_mut();
                                if let Some(pos) = cfg.wallpaper_slideshow_list.iter().position(|x| x == &fs_c) {
                                    cfg.wallpaper_slideshow_list.remove(pos);
                                } else {
                                    cfg.wallpaper_slideshow_list.push(fs_c.clone());
                                    if cfg.wallpaper_slideshow_list.len() == 1 {
                                        cfg.wallpaper = fs_c.clone();
                                    }
                                }
                                save_settings(&cfg);
                            }
                            rfb_c();
                            run_apply_theme(&["--wallpaper-only", "--wallpaper-reload"]);
                        } else {
                            st.borrow_mut().wallpaper = fs_c.clone();
                            save_settings(&st.borrow());
                            cur_lbl_c.set_text(&tpl_c.replace("{name}", &sn_c));
                            rfb_c();
                            run_apply_theme(&["--wallpaper-only"]);
                        }
                    });
                    tile_btn.add_controller(gest);

                    flow_r.append(&tile_btn);
                    tiles_r.borrow_mut().push((full_str, tile_btn, order_badge));
                }

                rfb_r();

                if !missing_thumbs.is_empty() {
                    let (tx, rx) = mpsc::channel::<(usize, PathBuf)>();
                    std::thread::spawn(move || {
                        for (idx, src, dst) in missing_thumbs {
                            if wp_is_video(&src) || wp_is_gif(&src) {
                                let ok = Command::new("ffmpeg")
                                    .args([
                                        "-y",
                                        "-loglevel",
                                        "error",
                                        "-i",
                                        &src.to_string_lossy(),
                                        "-vf",
                                        "scale=172:104:force_original_aspect_ratio=increase,crop=172:104",
                                        "-frames:v",
                                        "1",
                                        &dst.to_string_lossy(),
                                    ])
                                    .status()
                                    .map(|s| s.success())
                                    .unwrap_or(false);
                                if ok && dst.exists() {
                                    let _ = tx.send((idx, dst));
                                }
                            } else if let Ok(pb) = Pixbuf::from_file_at_scale(&src, 172, 104, false) {
                                if pb.savev(&dst, "jpeg", &[("quality", "82")]).is_ok() {
                                    let _ = tx.send((idx, dst));
                                }
                            }
                        }
                    });
                    let gen_t = gen_r.clone();
                    glib::timeout_add_local(Duration::from_millis(40), move || {
                        if gen_t.get() != my_gen {
                            return glib::ControlFlow::Break;
                        }
                        loop {
                            match rx.try_recv() {
                                Ok((idx, thumb)) => {
                                    if let Some(pic) = pics_for_bg.get(idx) {
                                        pic.set_filename(Some(&thumb));
                                    }
                                }
                                Err(TryRecvError::Empty) => return glib::ControlFlow::Continue,
                                Err(TryRecvError::Disconnected) => return glib::ControlFlow::Break,
                            }
                        }
                    });
                }
            })
        };
        *rebuild_wp_slot.borrow_mut() = Some(rebuild_wp.clone());
        rebuild_wp();

        {
            let win_c = window.clone();
            let st = settings.clone();
            let rbw = rebuild_wp.clone();
            let dlg_title = tr_s(&loc, "wp.add_folder_dlg", "Selecionar Pasta de Wallpapers");
            btn_add_folder.connect_clicked(move |_| {
                let dlg = gtk4::FileDialog::builder().title(&dlg_title).build();
                let st2 = st.clone();
                let rbw2 = rbw.clone();
                dlg.select_folder(Some(&win_c), gio::Cancellable::NONE, move |res| {
                    if let Ok(file) = res {
                        if let Some(path) = file.path() {
                            let s = path.to_string_lossy().to_string();
                            {
                                let mut cfg = st2.borrow_mut();
                                if !cfg.wallpaper_folders.contains(&s) {
                                    cfg.wallpaper_folders.push(s);
                                    save_settings(&cfg);
                                }
                            }
                            rbw2();
                        }
                    }
                });
            });
        }

        {
            let win_c = window.clone();
            let st = settings.clone();
            let cur_lbl_c = wp_cur_lbl.clone();
            let tpl_c = wp_cur_tpl.clone();
            let dlg_title = tr_s(&loc, "wp.choose", "Escolher Imagem...");
            btn_pick_wp.connect_clicked(move |_| {
                let dlg = gtk4::FileDialog::builder().title(&dlg_title).build();
                let filter = gtk4::FileFilter::new();
                filter.set_name(Some("Imagens, GIFs e Vídeos"));
                filter.add_mime_type("image/*");
                filter.add_mime_type("video/*");
                let filters = gio::ListStore::new::<gtk4::FileFilter>();
                filters.append(&filter);
                dlg.set_filters(Some(&filters));

                let st2 = st.clone();
                let lbl2 = cur_lbl_c.clone();
                let tpl2 = tpl_c.clone();
                dlg.open(Some(&win_c), gio::Cancellable::NONE, move |res| {
                    if let Ok(file) = res {
                        if let Some(path) = file.path() {
                            let s = path.to_string_lossy().to_string();
                            let nm = path
                                .file_name()
                                .map(|n| n.to_string_lossy().to_string())
                                .unwrap_or_default();
                            st2.borrow_mut().wallpaper = s;
                            save_settings(&st2.borrow());
                            lbl2.set_text(&tpl2.replace("{name}", &nm));
                            run_apply_theme(&["--wallpaper-only"]);
                        }
                    }
                });
            });
        }

        stack.add_named(&wp_pane, Some("wallpaper"));

        // ============================================================
        // PANE 4: ATALHOS DO SISTEMA
        // ============================================================
        let kb_pane = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        kb_pane.add_css_class("content-pane");

        let kb_hdr = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        let kb_tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        kb_tcol.set_hexpand(true);
        let t4 = gtk4::Label::new(Some(&tr_s(&loc, "kb.title", "Atalhos do Sistema")));
        t4.add_css_class("pane-title");
        t4.set_halign(gtk4::Align::Start);
        let s4 = gtk4::Label::new(Some(&tr_s(
            &loc,
            "kb.subtitle",
            "Edite ou clique em “Capturar” e pressione a nova combinação de teclas.",
        )));
        s4.add_css_class("pane-subtitle");
        s4.set_halign(gtk4::Align::Start);
        s4.set_wrap(true);
        kb_tcol.append(&t4);
        kb_tcol.append(&s4);
        kb_hdr.append(&kb_tcol);

        let btn_save_kb = gtk4::Button::with_label(&tr_s(&loc, "kb.save", "Salvar Atalhos"));
        btn_save_kb.add_css_class("aqua-btn");
        btn_save_kb.set_valign(gtk4::Align::Center);
        kb_hdr.append(&btn_save_kb);
        kb_pane.append(&kb_hdr);

        let kb_status = gtk4::Label::new(Some(""));
        kb_status.add_css_class("status-ok");
        kb_status.set_halign(gtk4::Align::Start);
        kb_pane.append(&kb_status);

        let kb_scroll = gtk4::ScrolledWindow::new();
        kb_scroll.set_vexpand(true);
        kb_scroll.set_kinetic_scrolling(false);
        kb_scroll.set_policy(gtk4::PolicyType::Never, gtk4::PolicyType::Automatic);

        let kb_list = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        kb_scroll.set_child(Some(&kb_list));
        kb_pane.append(&kb_scroll);

        let current_binds = read_wayfire_bindings();
        let bind_entries: Rc<RefCell<Vec<(BindSpec, gtk4::Entry)>>> = Rc::new(RefCell::new(Vec::new()));
        let capturing_entry: Rc<RefCell<Option<(gtk4::Entry, gtk4::Button)>>> = Rc::new(RefCell::new(None));
        let cap_lbl_txt = tr_s(&loc, "kb.capture", "Capturar");
        let press_lbl_txt = tr_s(&loc, "kb.press", "Pressione...");
        let saved_lbl_txt = tr_s(&loc, "kb.saved", "✓ Atalhos salvos e aplicados ao Wayfire!");

        let win_key_ctrl = gtk4::EventControllerKey::new();
        win_key_ctrl.set_propagation_phase(gtk4::PropagationPhase::Capture);
        {
            let cap_c = capturing_entry.clone();
            let cap_txt = cap_lbl_txt.clone();
            win_key_ctrl.connect_key_pressed(move |_, keyval, _, state| {
                let active_cap = cap_c.borrow().clone();
                if let Some((entry, btn)) = active_cap {
                    if keyval == gdk::Key::Escape {
                        btn.set_label(&cap_txt);
                        *cap_c.borrow_mut() = None;
                        return glib::Propagation::Stop;
                    }
                    if let Some(wf_str) = keyval_to_wayfire_binding(keyval, state) {
                        entry.set_text(&wf_str);
                        btn.set_label(&cap_txt);
                        *cap_c.borrow_mut() = None;
                        return glib::Propagation::Stop;
                    }
                }
                glib::Propagation::Proceed
            });
        }
        window.add_controller(win_key_ctrl);

        for spec in BIND_SPECS {
            let row_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
            row_card.add_css_class("pref-card");
            row_card.set_margin_bottom(2);

            let lbl = gtk4::Label::new(Some(&tr_s(&loc, spec.loc_key, spec.fallback)));
            lbl.add_css_class("card-label");
            lbl.set_halign(gtk4::Align::Start);
            lbl.set_wrap(true);
            lbl.set_hexpand(true);
            row_card.append(&lbl);

            let cur_val = current_binds
                .get(&(spec.section.to_string(), spec.key.to_string()))
                .cloned()
                .unwrap_or_else(|| spec.default_val.to_string());

            let entry = gtk4::Entry::new();
            entry.add_css_class("bind-entry");
            entry.set_text(&cur_val);
            entry.set_width_chars(14);
            entry.set_max_width_chars(20);

            let def_s = spec.default_val;
            let r_kb = {
                let ent_r = entry.clone();
                make_reset_btn(cur_val.trim() == def_s, move || {
                    ent_r.set_text(def_s);
                })
            };
            {
                let rb = r_kb.clone();
                entry.connect_changed(move |e| {
                    rb.set_visible(e.text().trim() != def_s);
                });
            }

            row_card.append(&r_kb);
            row_card.append(&entry);

            let cap_btn = gtk4::Button::with_label(&cap_lbl_txt);
            cap_btn.add_css_class("sec-btn");
            {
                let cap_c = capturing_entry.clone();
                let ent_c = entry.clone();
                let btn_c = cap_btn.clone();
                let cap_t = cap_lbl_txt.clone();
                let prs_t = press_lbl_txt.clone();
                cap_btn.connect_clicked(move |_| {
                    let prev_cap = cap_c.borrow().clone();
                    if let Some((_, old_btn)) = prev_cap {
                        old_btn.set_label(&cap_t);
                    }
                    btn_c.set_label(&prs_t);
                    *cap_c.borrow_mut() = Some((ent_c.clone(), btn_c.clone()));
                });
            }
            row_card.append(&cap_btn);

            kb_list.append(&row_card);
            bind_entries.borrow_mut().push((spec.clone(), entry));
        }

        {
            let entries_c = bind_entries.clone();
            let status_c = kb_status.clone();
            let saved_c = saved_lbl_txt.clone();
            btn_save_kb.connect_clicked(move |_| {
                let mut updates = HashMap::new();
                for (spec, entry) in entries_c.borrow().iter() {
                    let val = entry.text().trim().to_string();
                    if !val.is_empty() {
                        updates.insert((spec.section.to_string(), spec.key.to_string()), val);
                    }
                }
                write_wayfire_bindings(&updates);
                status_c.set_text(&saved_c);
            });
        }

        let init_show_mixer = settings.borrow().show_volume_mixer;
        let st_mixer = settings.clone();
        let (sound_pane, sound_refresh) = sound::build_sound_pane(
            init_show_mixer,
            Rc::new(move |enabled: bool| {
                st_mixer.borrow_mut().show_volume_mixer = enabled;
                save_settings(&st_mixer.borrow());
            }),
        );
        *sound_refresh_slot.borrow_mut() = Some(sound_refresh);
        stack.add_named(&wrap_scroll(&sound_pane), Some("sound"));

        let init_show_bt = settings.borrow().show_bluetooth_menubar;
        let init_bt_only_avail = settings.borrow().bluetooth_menubar_only_when_available;
        let st_bt = settings.clone();
        let st_bt_avail = settings.clone();
        let (bt_pane, bt_refresh) = bluetooth::build_bluetooth_pane(
            init_show_bt,
            init_bt_only_avail,
            Rc::new(move |enabled: bool| {
                st_bt.borrow_mut().show_bluetooth_menubar = enabled;
                save_settings(&st_bt.borrow());
            }),
            Rc::new(move |enabled: bool| {
                st_bt_avail.borrow_mut().bluetooth_menubar_only_when_available = enabled;
                save_settings(&st_bt_avail.borrow());
            }),
        );
        *bluetooth_refresh_slot.borrow_mut() = Some(bt_refresh);
        stack.add_named(&wrap_scroll(&bt_pane), Some("bluetooth"));

        stack.add_named(&kb_pane, Some("keybinds"));

        // ============================================================
        // PANE 6: AVANÇADO & DESEMPENHO
        // ============================================================
        let adv_pane = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        adv_pane.add_css_class("content-pane");

        let t_adv = gtk4::Label::new(Some(&tr_s(&loc, "adv.title", "Avançado & Desempenho")));
        t_adv.add_css_class("pane-title");
        t_adv.set_halign(gtk4::Align::Start);
        adv_pane.append(&t_adv);

        let s_adv = gtk4::Label::new(Some(&tr_s(
            &loc,
            "adv.subtitle",
            "Ajuste blur, taxa de quadros das animações e otimizações para jogos e vídeos.",
        )));
        s_adv.add_css_class("pane-subtitle");
        s_adv.set_halign(gtk4::Align::Start);
        s_adv.set_wrap(true);
        adv_pane.append(&s_adv);

        // 1. System Blur Mode
        let blur_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        blur_card.add_css_class("pref-card");
        let bl_t = gtk4::Label::new(Some(&tr_s(&loc, "adv.blur_mode", "Modo de Blur do Sistema")));
        bl_t.add_css_class("card-label");
        bl_t.set_halign(gtk4::Align::Start);
        let bl_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "adv.blur_mode_desc",
            "Estático usa um recorte borrado do wallpaper na Dock (0% de GPU no Wayfire em jogos/vídeos) e mantém blur só nos overlays sob demanda.",
        )));
        bl_d.add_css_class("card-desc");
        bl_d.set_halign(gtk4::Align::Start);
        bl_d.set_wrap(true);
        blur_card.append(&bl_t);
        blur_card.append(&bl_d);

        let blur_row = gtk4::FlowBox::new();
        blur_row.set_selection_mode(gtk4::SelectionMode::None);
        blur_row.set_homogeneous(true);
        blur_row.set_min_children_per_line(3);
        blur_row.set_max_children_per_line(3);
        blur_row.set_column_spacing(8);
        blur_row.set_row_spacing(8);
        let blur_specs = [
            ("static", tr_s(&loc, "adv.blur_static", "Estático (Jogos / Leve)")),
            ("dynamic", tr_s(&loc, "adv.blur_dynamic", "Dinâmico (Completo)")),
            ("off", tr_s(&loc, "adv.blur_off", "Desligado (Máximo FPS)")),
        ];
        let blur_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let cur_blur_mode = settings.borrow().blur_mode.clone();
        for (bid, blbl) in blur_specs {
            let b = gtk4::Button::new();
            let lw = gtk4::Label::new(Some(&blbl));
            lw.set_wrap(true);
            lw.set_justify(gtk4::Justification::Center);
            b.set_child(Some(&lw));
            b.add_css_class("choice-card");
            if cur_blur_mode == bid {
                b.add_css_class("selected");
            }
            let st_c = settings.clone();
            let btns_c = blur_btns.clone();
            let bid_s = bid.to_string();
            b.connect_clicked(move |_| {
                st_c.borrow_mut().blur_mode = bid_s.clone();
                save_settings(&st_c.borrow());
                for (id2, b2) in btns_c.borrow().iter() {
                    if id2 == &bid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
                run_apply_theme(&["--apply-blur"]);
            });
            blur_row.insert(&b, -1);
            blur_btns.borrow_mut().push((bid.to_string(), b));
        }
        blur_card.append(&blur_row);
        adv_pane.append(&blur_card);

        // 2. Blur Quality (Kawase)
        let bq_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        bq_card.add_css_class("pref-card");
        let bq_t = gtk4::Label::new(Some(&tr_s(&loc, "adv.blur_quality", "Qualidade do Blur (Kawase)")));
        bq_t.add_css_class("card-label");
        bq_t.set_halign(gtk4::Align::Start);
        let bq_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "adv.blur_quality_desc",
            "Define quantos passes de desfoque o Wayfire executa nas superfícies com blur ativo.",
        )));
        bq_d.add_css_class("card-desc");
        bq_d.set_halign(gtk4::Align::Start);
        bq_d.set_wrap(true);
        bq_card.append(&bq_t);
        bq_card.append(&bq_d);

        let bq_row = gtk4::FlowBox::new();
        bq_row.set_selection_mode(gtk4::SelectionMode::None);
        bq_row.set_homogeneous(true);
        bq_row.set_min_children_per_line(3);
        bq_row.set_max_children_per_line(3);
        bq_row.set_column_spacing(8);
        bq_row.set_row_spacing(8);
        let bq_specs = [
            ("light", tr_s(&loc, "adv.q_light", "Leve (2 passos)")),
            ("medium", tr_s(&loc, "adv.q_medium", "Médio (3 passos)")),
            ("high", tr_s(&loc, "adv.q_high", "Alto (4 passos)")),
        ];
        let bq_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let cur_bq = settings.borrow().blur_quality.clone();
        for (qid, qlbl) in bq_specs {
            let b = gtk4::Button::new();
            let lw = gtk4::Label::new(Some(&qlbl));
            lw.set_wrap(true);
            lw.set_justify(gtk4::Justification::Center);
            b.set_child(Some(&lw));
            b.add_css_class("choice-card");
            if cur_bq == qid {
                b.add_css_class("selected");
            }
            let st_c = settings.clone();
            let btns_c = bq_btns.clone();
            let qid_s = qid.to_string();
            b.connect_clicked(move |_| {
                st_c.borrow_mut().blur_quality = qid_s.clone();
                save_settings(&st_c.borrow());
                for (id2, b2) in btns_c.borrow().iter() {
                    if id2 == &qid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
                run_apply_theme(&[]);
            });
            bq_row.insert(&b, -1);
            bq_btns.borrow_mut().push((qid.to_string(), b));
        }
        bq_card.append(&bq_row);
        adv_pane.append(&bq_card);

        // 3. Animation Framerate Limit (FPS)
        let fps_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        fps_card.add_css_class("pref-card");
        let fps_t = gtk4::Label::new(Some(&tr_s(&loc, "adv.fps_title", "Taxa de Quadros das Animações (FPS)")));
        fps_t.add_css_class("card-label");
        fps_t.set_halign(gtk4::Align::Start);
        let fps_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "adv.fps_desc",
            "Limita os quadros por segundo do zoom da Dock e animações do Launchpad. Útil para poupar CPU/GPU em jogos pesados.",
        )));
        fps_d.add_css_class("card-desc");
        fps_d.set_halign(gtk4::Align::Start);
        fps_d.set_wrap(true);
        fps_card.append(&fps_t);
        fps_card.append(&fps_d);

        let max_hz = detect_monitor_max_hz();
        let native_base = tr_s(&loc, "adv.fps_native", "Nativo")
            .replace(" (Monitor)", "")
            .trim()
            .to_string();
        let mut fps_specs: Vec<(i32, String)> = vec![(0, format!("{} ({} Hz)", native_base, max_hz))];
        for &cap in &[240, 144, 120, 60, 30] {
            if cap < max_hz {
                fps_specs.push((cap, format!("{} FPS", cap)));
            }
        }
        let cols = (fps_specs.len() as u32).clamp(2, 5);
        let fps_row = gtk4::FlowBox::new();
        fps_row.set_selection_mode(gtk4::SelectionMode::None);
        fps_row.set_homogeneous(true);
        fps_row.set_min_children_per_line(cols);
        fps_row.set_max_children_per_line(cols);
        fps_row.set_column_spacing(8);
        fps_row.set_row_spacing(8);
        let fps_btns: Rc<RefCell<Vec<(i32, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let saved_fps = settings.borrow().anim_fps_limit;
        let cur_fps = if fps_specs.iter().any(|(v, _)| *v == saved_fps) {
            saved_fps
        } else {
            0
        };
        for (fval, flbl) in fps_specs {
            let b = gtk4::Button::new();
            let lw = gtk4::Label::new(Some(&flbl));
            lw.set_wrap(true);
            lw.set_justify(gtk4::Justification::Center);
            b.set_child(Some(&lw));
            b.add_css_class("choice-card");
            if cur_fps == fval {
                b.add_css_class("selected");
            }
            let st_c = settings.clone();
            let btns_c = fps_btns.clone();
            b.connect_clicked(move |_| {
                st_c.borrow_mut().anim_fps_limit = fval;
                save_settings(&st_c.borrow());
                for (v2, b2) in btns_c.borrow().iter() {
                    if *v2 == fval {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
                run_apply_theme(&[]);
            });
            fps_row.insert(&b, -1);
            fps_btns.borrow_mut().push((fval, b));
        }
        fps_card.append(&fps_row);
        adv_pane.append(&fps_card);

        // 4. Dock Zoom Render Filter
        let df_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
        df_card.add_css_class("pref-card");
        let df_t = gtk4::Label::new(Some(&tr_s(&loc, "adv.dock_filter", "Renderização do Zoom da Dock")));
        df_t.add_css_class("card-label");
        df_t.set_halign(gtk4::Align::Start);
        let df_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "adv.dock_filter_desc",
            "Estático (Mipmap) aplica Lanczos uma única vez ao carregar o ícone (46px e 72px) e usa Bilinear leve no zoom — nitidez quase idêntica ao Lanczos com 10× menos CPU.",
        )));
        df_d.add_css_class("card-desc");
        df_d.set_halign(gtk4::Align::Start);
        df_d.set_wrap(true);
        df_card.append(&df_t);
        df_card.append(&df_d);

        let df_row = gtk4::FlowBox::new();
        df_row.set_selection_mode(gtk4::SelectionMode::None);
        df_row.set_homogeneous(true);
        df_row.set_min_children_per_line(3);
        df_row.set_max_children_per_line(3);
        df_row.set_column_spacing(8);
        df_row.set_row_spacing(8);
        let df_specs = [
            ("mipmap", tr_s(&loc, "adv.filter_mipmap", "Estático / Híbrido (Recomendado)")),
            ("fast", tr_s(&loc, "adv.filter_fast", "Rápido (Bilinear)")),
            ("sharp", tr_s(&loc, "adv.filter_sharp", "Lanczos Dinâmico")),
        ];
        let df_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
        let cur_df = settings.borrow().dock_render_mode.clone();
        for (fid, flbl) in df_specs {
            let b = gtk4::Button::new();
            let lw = gtk4::Label::new(Some(&flbl));
            lw.set_wrap(true);
            lw.set_justify(gtk4::Justification::Center);
            b.set_child(Some(&lw));
            b.add_css_class("choice-card");
            if cur_df == fid {
                b.add_css_class("selected");
            }
            let st_c = settings.clone();
            let btns_c = df_btns.clone();
            let fid_s = fid.to_string();
            b.connect_clicked(move |_| {
                st_c.borrow_mut().dock_render_mode = fid_s.clone();
                save_settings(&st_c.borrow());
                for (id2, b2) in btns_c.borrow().iter() {
                    if id2 == &fid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
                run_apply_theme(&[]);
            });
            df_row.insert(&b, -1);
            df_btns.borrow_mut().push((fid.to_string(), b));
        }
        df_card.append(&df_row);
        adv_pane.append(&df_card);

        // 5. Dynamic Repaint Delay Toggle
        let dr_card = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        dr_card.add_css_class("pref-card");
        let dr_text = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
        dr_text.set_hexpand(true);
        let dr_t = gtk4::Label::new(Some(&tr_s(&loc, "adv.dyn_repaint", "Compensação Dinâmica de Frame")));
        dr_t.add_css_class("card-label");
        dr_t.set_halign(gtk4::Align::Start);
        let dr_d = gtk4::Label::new(Some(&tr_s(
            &loc,
            "adv.dyn_repaint_desc",
            "Ativa dynamic_repaint_delay no Wayfire para evitar perda de VBlank sob carga pesada.",
        )));
        dr_d.add_css_class("card-desc");
        dr_d.set_halign(gtk4::Align::Start);
        dr_d.set_wrap(true);
        dr_text.append(&dr_t);
        dr_text.append(&dr_d);
        dr_card.append(&dr_text);

        let sw_dr = gtk4::Switch::new();
        sw_dr.set_active(settings.borrow().dynamic_repaint_delay);
        sw_dr.set_valign(gtk4::Align::Center);
        let r_dr = {
            let sw_r = sw_dr.clone();
            make_reset_btn(settings.borrow().dynamic_repaint_delay, move || sw_r.set_active(true))
        };
        dr_card.append(&r_dr);
        dr_card.append(&sw_dr);
        adv_pane.append(&dr_card);
        {
            let st_c = settings.clone();
            let rb = r_dr.clone();
            sw_dr.connect_state_set(move |_, active| {
                st_c.borrow_mut().dynamic_repaint_delay = active;
                rb.set_visible(!active);
                save_settings(&st_c.borrow());
                run_apply_theme(&[]);
                glib::Propagation::Proceed
            });
        }

        // 6. Compositor Priority Status Card
        let prio_card = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
        prio_card.add_css_class("pref-card");
        let pr_t = gtk4::Label::new(Some(&tr_s(&loc, "adv.prio_title", "Prioridade do Compositor (Wayfire)")));
        pr_t.add_css_class("card-label");
        pr_t.set_halign(gtk4::Align::Start);
        let has_cap = Command::new("getcap")
            .arg("/usr/bin/wayfire")
            .output()
            .map(|o| String::from_utf8_lossy(&o.stdout).contains("cap_sys_nice"))
            .unwrap_or(false);
        let wf_nice = Command::new("ps")
            .args(["-C", "wayfire", "-o", "ni="])
            .output()
            .ok()
            .and_then(|o| {
                String::from_utf8_lossy(&o.stdout)
                    .lines()
                    .filter_map(|l| l.trim().parse::<i32>().ok())
                    .min()
            });
        let cap_txt = if has_cap {
            "GPU alta prioridade (cap_sys_nice): Ativo ✓"
        } else {
            "GPU alta prioridade (cap_sys_nice): Inativo — rode: sudo setcap 'cap_sys_nice=eip' /usr/bin/wayfire"
        };
        let nice_txt = match wf_nice {
            Some(n) if n < 0 => format!("Prioridade de CPU do Wayfire: nice {n} (Alta ✓)"),
            Some(n) => format!("Prioridade de CPU do Wayfire: nice {n} (Normal — opcional: renice -n -10)"),
            None => "Prioridade de CPU do Wayfire: sessão não detectada".to_string(),
        };
        let pr_d = gtk4::Label::new(Some(&format!("{cap_txt}\n{nice_txt}")));
        pr_d.add_css_class("card-desc");
        pr_d.set_halign(gtk4::Align::Start);
        pr_d.set_wrap(true);
        pr_d.set_selectable(true);
        prio_card.append(&pr_t);
        prio_card.append(&pr_d);
        adv_pane.append(&prio_card);

        stack.add_named(&wrap_scroll(&adv_pane), Some("advanced"));

        // =====================================================================
        // PAGE: DESKTOP (Área de Trabalho)
        // =====================================================================
        {
            let st_snapshot = settings.borrow().clone();
            let st_c = settings.clone();
            let desktop_pane = desktop::build_desktop_page(
                &loc,
                st_snapshot.desktop_anchor,
                st_snapshot.desktop_snap_to_grid,
                st_snapshot.desktop_show_trash,
                st_snapshot.desktop_show_drives,
                st_snapshot.desktop_sort_by,
                move |anchor, snap, trash, drives, sort| {
                    let mut s = st_c.borrow_mut();
                    s.desktop_anchor = anchor.to_string();
                    s.desktop_snap_to_grid = snap;
                    s.desktop_show_trash = trash;
                    s.desktop_show_drives = drives;
                    s.desktop_sort_by = sort.to_string();
                    save_settings(&s);
                },
                (),
            );
            stack.add_named(&wrap_scroll(&desktop_pane), Some("desktop"));
        }

        // =====================================================================
        // PAGE: DISPLAYS (Telas & Monitores)
        // =====================================================================
        let (displays_pane, displays_refresh) = displays::build_displays_page(&loc);
        *displays_refresh_slot.borrow_mut() = Some(displays_refresh);
        stack.add_named(&wrap_scroll(&displays_pane), Some("displays"));

        // =====================================================================
        // PAGE: INPUT (Teclado & Mouse)
        // =====================================================================
        let (input_pane, input_refresh) = input::build_input_page(&loc);
        *input_refresh_slot.borrow_mut() = Some(input_refresh);
        stack.add_named(&wrap_scroll(&input_pane), Some("input"));

        // =====================================================================
        // PAGE: POWER (Energia e Planos de Energia)
        // =====================================================================
        {
            let st_pow = settings.clone();
            let (power_pane, power_refresh) = power::build_power_page(&loc, move |fresh_map| {
                let mut s = st_pow.borrow_mut();
                if let Some(bm) = fresh_map.get("blur_mode").and_then(|v| v.as_str()) {
                    s.blur_mode = bm.to_string();
                }
                if let Some(fps) = fresh_map.get("anim_fps_limit").and_then(|v| v.as_i64()) {
                    s.anim_fps_limit = fps as i32;
                }
                for key in [
                    "power_profile_preference",
                    "power_saver_blur_action",
                    "power_saver_prev_blur",
                    "power_saver_fps_limit",
                    "power_saver_prev_fps",
                    "power_profile_on_ac",
                    "power_profile_on_battery",
                    "auto_suspend_minutes",
                    "show_battery_menubar",
                    "show_battery_percentage",
                ] {
                    if let Some(v) = fresh_map.get(key) {
                        s.extra.insert(key.to_string(), v.clone());
                    } else {
                        s.extra.remove(key);
                    }
                }
            });
            *power_refresh_slot.borrow_mut() = Some(power_refresh);
            stack.add_named(&wrap_scroll(&power_pane), Some("power"));
        }

        // =====================================================================
        // PAGE: DEFAULT APPS (Aplicativos Padrão)
        // =====================================================================
        let defaults_pane = defaults::build_defaults_page(&loc);
        stack.add_named(&wrap_scroll(&defaults_pane), Some("defaults"));

        // =====================================================================
        // PAGE: AUTOSTART (Itens de Início de Sessão)
        // =====================================================================
        let autostart_pane = autostart::build_autostart_page(&loc);
        stack.add_named(&wrap_scroll(&autostart_pane), Some("autostart"));

        // =====================================================================
        // PAGE: WIDGETS (Widgets da Central de Notificações)
        // =====================================================================
        let widgets_pane = widgets::build_widgets_page(&loc);
        stack.add_named(&wrap_scroll(&widgets_pane), Some("widgets"));

        // =====================================================================
        // PAGE: WI-FI (Redes sem Fio)
        // =====================================================================
        let wifi_pane = wifi::build_wifi_page(&loc);
        stack.add_named(&wrap_scroll(&wifi_pane), Some("wifi"));

        // =====================================================================
        // PAGE: ABOUT (Sobre)
        // =====================================================================
        let about_pane = about::build_about_page(&loc);
        stack.add_named(&wrap_scroll(&about_pane), Some("about"));

        let start_tab = desired_act
            .borrow_mut()
            .take()
            .unwrap_or_else(|| "appearance".to_string());
        switch_tab(&start_tab);

        window.present();
    });

    app.run();
}
