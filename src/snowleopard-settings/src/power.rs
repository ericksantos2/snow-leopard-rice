use gtk4::gdk;
use gtk4::glib;
use gtk4::prelude::*;
use serde_json::Value;
use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::fs;
use std::os::unix::net::UnixDatagram;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::rc::Rc;
use std::sync::mpsc;
use std::time::Duration;

fn tr_s<'a>(loc: &'a HashMap<String, String>, key: &'a str, fallback: &'a str) -> String {
    loc.get(key).cloned().unwrap_or_else(|| fallback.to_string())
}

fn home_dir() -> PathBuf {
    PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/tmp".into()))
}

fn settings_path() -> PathBuf {
    home_dir().join(".config/snowleopard/settings.json")
}

extern "C" {
    #[link_name = "geteuid"]
    fn libc_geteuid() -> u32;
}

fn send_battery_cmd(cmd: &str) {
    let rt = std::env::var("XDG_RUNTIME_DIR")
        .unwrap_or_else(|_| format!("/run/user/{}", unsafe { libc_geteuid() }));
    let sock_path = PathBuf::from(rt).join("snowleopard-battery.sock");
    if sock_path.exists() {
        if let Ok(sock) = UnixDatagram::unbound() {
            let _ = sock.send_to(cmd.as_bytes(), sock_path);
        }
    }
}

fn signal_waybar_battery() {
    let _ = Command::new("pkill")
        .args(["-RTMIN+11", "-x", "waybar"])
        .spawn();
}

fn run_apply_theme(args: &[&str]) {
    let bin = home_dir().join(".local/bin/snowleopard-apply-theme");
    let _ = Command::new(bin).args(args).spawn();
}

fn ensure_polkit_agent() {
    let running = Command::new("pgrep")
        .args([
            "-f",
            "polkit.*authentication-agent|lxpolkit|mate-polkit|xfce-polkit|hyprpolkitagent",
        ])
        .status()
        .map(|s| s.success())
        .unwrap_or(false);
    if running {
        return;
    }
    for cand in [
        "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1",
        "/usr/libexec/polkit-gnome-authentication-agent-1",
        "/usr/lib/polkit-kde-authentication-agent-1",
        "/usr/libexec/polkit-kde-authentication-agent-1",
    ] {
        if Path::new(cand).is_file() {
            if Command::new(cand).spawn().is_ok() {
                std::thread::sleep(Duration::from_millis(350));
            }
            break;
        }
    }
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
    if max_hz > 0 { max_hz } else { 60 }
}

fn read_trimmed(p: impl AsRef<Path>) -> String {
    fs::read_to_string(p)
        .unwrap_or_default()
        .trim()
        .to_string()
}

fn has_command(name: &str) -> bool {
    if let Ok(path_var) = std::env::var("PATH") {
        for dir in path_var.split(':') {
            if dir.is_empty() {
                continue;
            }
            let full = Path::new(dir).join(name);
            if full.is_file() {
                return true;
            }
        }
    }
    false
}

fn run_capture(prog: &str, args: &[&str]) -> String {
    match Command::new(prog).args(args).output() {
        Ok(o) if o.status.success() => String::from_utf8_lossy(&o.stdout).trim().to_string(),
        _ => String::new(),
    }
}

fn has_token(list_str: &str, tok: &str) -> bool {
    list_str.split_whitespace().any(|t| t == tok)
}

fn is_safe_sysfs_token(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 48
        && s.chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-')
}

#[derive(Debug, Clone, Default)]
pub struct BatterySnapshot {
    pub present: bool,
    pub percent: i32,
    pub status: String,
    pub ac_online: bool,
}

#[derive(Debug, Clone)]
pub struct PowerBackendInfo {
    pub kind: String, // "ppd" | "acpi" | "tuned" | "cpufreq" | "none"
    pub current: String, // "power-saver" | "balanced" | "performance"
    pub driver: String,
    pub governor: String,
    pub epp: String,
}

pub fn read_battery_snapshot() -> BatterySnapshot {
    let mut info = BatterySnapshot::default();
    let Ok(entries) = fs::read_dir("/sys/class/power_supply") else {
        return info;
    };

    let mut bat_count = 0;
    let mut cap_sum = 0;
    let mut any_charging = false;
    let mut any_discharging = false;
    let mut any_full = false;

    for ent in entries.flatten() {
        let p = ent.path();
        let name = ent.file_name().to_string_lossy().to_string();
        let kind = read_trimmed(p.join("type"));

        if kind == "Mains" || name.starts_with("AC") || name.starts_with("ADP") {
            if read_trimmed(p.join("online")) == "1" {
                info.ac_online = true;
            }
            continue;
        }
        if kind != "Battery" && !name.starts_with("BAT") {
            continue;
        }
        if read_trimmed(p.join("scope")) == "Device" {
            continue;
        }
        if name.starts_with("hid") {
            continue;
        }
        if read_trimmed(p.join("present")) == "0" {
            continue;
        }

        bat_count += 1;
        let st = read_trimmed(p.join("status"));
        if st == "Charging" {
            any_charging = true;
        } else if st == "Discharging" {
            any_discharging = true;
        } else if st == "Full" {
            any_full = true;
        }

        if let Ok(cap) = read_trimmed(p.join("capacity")).parse::<i32>() {
            cap_sum += cap;
        }
    }

    if bat_count == 0 {
        return info;
    }

    info.present = true;
    info.percent = (cap_sum / bat_count).clamp(0, 100);
    info.status = if any_charging {
        "Charging".to_string()
    } else if any_discharging {
        "Discharging".to_string()
    } else if any_full || info.percent >= 99 {
        "Full".to_string()
    } else if info.ac_online {
        "Not charging".to_string()
    } else {
        "Unknown".to_string()
    };
    info
}

fn read_json_map() -> serde_json::Map<String, Value> {
    if let Ok(raw) = fs::read_to_string(settings_path()) {
        if let Ok(Value::Object(map)) = serde_json::from_str::<Value>(&raw) {
            return map;
        }
    }
    serde_json::Map::new()
}

fn write_json_map(map: &serde_json::Map<String, Value>) {
    let p = settings_path();
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    if let Ok(txt) = serde_json::to_string_pretty(&Value::Object(map.clone())) {
        let _ = fs::write(&p, format!("{txt}\n"));
    }
}

pub fn read_power_backend() -> PowerBackendInfo {
    if has_command("powerprofilesctl") {
        let cur = run_capture("powerprofilesctl", &["get"]);
        if matches!(cur.as_str(), "power-saver" | "balanced" | "performance") {
            return PowerBackendInfo {
                kind: "ppd".into(),
                current: cur,
                driver: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver"),
                governor: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"),
                epp: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"),
            };
        }
    }

    let acpi_prof = Path::new("/sys/firmware/acpi/platform_profile");
    if acpi_prof.exists() {
        let cur = read_trimmed(acpi_prof);
        let mapped = if cur == "low-power" || cur == "quiet" {
            "power-saver"
        } else if cur == "performance" {
            "performance"
        } else {
            "balanced"
        };
        return PowerBackendInfo {
            kind: "acpi".into(),
            current: mapped.into(),
            driver: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver"),
            governor: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"),
            epp: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"),
        };
    }

    if has_command("tuned-adm") {
        let cur = run_capture("tuned-adm", &["active"]);
        if !cur.is_empty() {
            let mapped = if cur.contains("powersave") {
                "power-saver"
            } else if cur.contains("throughput") || cur.contains("latency") {
                "performance"
            } else {
                "balanced"
            };
            return PowerBackendInfo {
                kind: "tuned".into(),
                current: mapped.into(),
                driver: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver"),
                governor: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"),
                epp: read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"),
            };
        }
    }

    let cpu0_gov = Path::new("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
    if cpu0_gov.exists() {
        let gov = read_trimmed(cpu0_gov);
        let driver = read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver");
        let epp = read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference");
        let current = if gov == "performance" || epp == "performance" {
            "performance"
        } else if !epp.is_empty() {
            if epp == "power" || epp == "balance_power" {
                "power-saver"
            } else {
                "balanced"
            }
        } else if gov == "powersave" || gov == "conservative" {
            "power-saver"
        } else {
            "balanced"
        };
        return PowerBackendInfo {
            kind: "cpufreq".into(),
            current: current.into(),
            driver,
            governor: gov,
            epp,
        };
    }

    let cfg = read_json_map();
    let pref = cfg
        .get("power_profile_preference")
        .and_then(|v| v.as_str())
        .unwrap_or("balanced")
        .to_string();
    PowerBackendInfo {
        kind: "none".into(),
        current: pref,
        driver: String::new(),
        governor: String::new(),
        epp: String::new(),
    }
}

fn apply_cpufreq_profile(profile: &str) -> Result<(), String> {
    let avail_govs = read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors");
    let avail_epps = read_trimmed("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_available_preferences");
    let has_epp = !avail_epps.is_empty();

    let (target_gov, target_epp) = if has_epp {
        match profile {
            "power-saver" => (
                if has_token(&avail_govs, "powersave") { "powersave" } else { "" },
                if has_token(&avail_epps, "power") {
                    "power"
                } else if has_token(&avail_epps, "balance_power") {
                    "balance_power"
                } else {
                    ""
                },
            ),
            "performance" => (
                if has_token(&avail_govs, "performance") {
                    "performance"
                } else if has_token(&avail_govs, "powersave") {
                    "powersave"
                } else {
                    ""
                },
                if has_token(&avail_epps, "performance") { "performance" } else { "" },
            ),
            _ => (
                if has_token(&avail_govs, "powersave") { "powersave" } else { "" },
                if has_token(&avail_epps, "balance_performance") {
                    "balance_performance"
                } else if has_token(&avail_epps, "default") {
                    "default"
                } else {
                    ""
                },
            ),
        }
    } else {
        let g = match profile {
            "power-saver" => {
                if has_token(&avail_govs, "powersave") {
                    "powersave"
                } else if has_token(&avail_govs, "conservative") {
                    "conservative"
                } else {
                    ""
                }
            }
            "performance" => {
                if has_token(&avail_govs, "performance") { "performance" } else { "" }
            }
            _ => {
                if has_token(&avail_govs, "schedutil") {
                    "schedutil"
                } else if has_token(&avail_govs, "ondemand") {
                    "ondemand"
                } else if has_token(&avail_govs, "powersave") {
                    "powersave"
                } else {
                    ""
                }
            }
        };
        (g, "")
    };

    let target_gov = if is_safe_sysfs_token(target_gov) { target_gov } else { "" };
    let target_epp = if is_safe_sysfs_token(target_epp) { target_epp } else { "" };
    if target_gov.is_empty() && target_epp.is_empty() {
        return Err("Nenhum governor compatível encontrado.".into());
    }

    // Tenta escrita direta primeiro (caso o usuário tenha regra udev)
    let direct_ok = if !target_gov.is_empty() {
        fs::OpenOptions::new()
            .write(true)
            .open("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor")
            .is_ok()
    } else {
        fs::OpenOptions::new()
            .write(true)
            .open("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference")
            .is_ok()
    };

    if direct_ok {
        if let Ok(entries) = fs::read_dir("/sys/devices/system/cpu") {
            for ent in entries.flatten() {
                let nm = ent.file_name().to_string_lossy().to_string();
                if !nm.starts_with("cpu")
                    || nm.len() <= 3
                    || !nm.as_bytes()[3].is_ascii_digit()
                {
                    continue;
                }
                if !target_gov.is_empty() {
                    let _ = fs::write(ent.path().join("cpufreq/scaling_governor"), format!("{target_gov}\n"));
                }
                if !target_epp.is_empty() {
                    let _ = fs::write(
                        ent.path().join("cpufreq/energy_performance_preference"),
                        format!("{target_epp}\n"),
                    );
                }
            }
        }
        return Ok(());
    }

    if !has_command("pkexec") {
        return Err("pkexec não encontrado para alterar o CPU governor.".into());
    }

    ensure_polkit_agent();

    let mut cmd = String::new();
    if !target_gov.is_empty() {
        cmd.push_str(&format!(
            "for f in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do [ -w \"$f\" ] && echo {target_gov} > \"$f\" 2>/dev/null || true; done"
        ));
    }
    if !target_epp.is_empty() {
        if !cmd.is_empty() {
            cmd.push_str("; ");
        }
        cmd.push_str(&format!(
            "for f in /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference; do [ -w \"$f\" ] && echo {target_epp} > \"$f\" 2>/dev/null || true; done"
        ));
    }

    let out = Command::new("pkexec")
        .args(["sh", "-c", &cmd])
        .output()
        .map_err(|e| e.to_string())?;
    if out.status.success() {
        Ok(())
    } else {
        let stderr = String::from_utf8_lossy(&out.stderr).trim().to_string();
        if stderr.contains("No authentication agent") {
            Err("Agente Polkit não encontrado. Instale 'polkit-gnome' e reinicie a sessão.".into())
        } else if stderr.contains("dismissed") || out.status.code() == Some(126) {
            Err("Autenticação cancelada.".into())
        } else if !stderr.is_empty() {
            Err(stderr)
        } else {
            Err("Autenticação cancelada ou falha ao aplicar governor.".into())
        }
    }
}

fn apply_backend_profile(kind: &str, profile: &str) -> Result<(), String> {
    match kind {
        "ppd" => {
            let st = Command::new("powerprofilesctl")
                .args(["set", profile])
                .status()
                .map_err(|e| e.to_string())?;
            if st.success() {
                Ok(())
            } else {
                Err("Falha ao aplicar perfil via powerprofilesctl.".into())
            }
        }
        "tuned" => {
            let tp = match profile {
                "power-saver" => "powersave",
                "performance" => "throughput-performance",
                _ => "balanced",
            };
            let st = Command::new("tuned-adm")
                .args(["profile", tp])
                .status()
                .map_err(|e| e.to_string())?;
            if st.success() {
                Ok(())
            } else {
                Err("Falha ao aplicar perfil via tuned-adm.".into())
            }
        }
        "acpi" => {
            let val = match profile {
                "power-saver" => "low-power",
                "performance" => "performance",
                _ => "balanced",
            };
            if fs::write("/sys/firmware/acpi/platform_profile", format!("{val}\n")).is_ok() {
                Ok(())
            } else if has_command("pkexec") {
                ensure_polkit_agent();
                let out = Command::new("pkexec")
                    .args([
                        "sh",
                        "-c",
                        &format!("echo {val} > /sys/firmware/acpi/platform_profile"),
                    ])
                    .output()
                    .map_err(|e| e.to_string())?;
                if out.status.success() {
                    Ok(())
                } else {
                    let stderr = String::from_utf8_lossy(&out.stderr).trim().to_string();
                    if stderr.contains("No authentication agent") {
                        Err("Agente Polkit não encontrado. Instale 'polkit-gnome' e reinicie a sessão.".into())
                    } else {
                        Err("Autenticação cancelada.".into())
                    }
                }
            } else {
                Err("Sem permissão para alterar platform_profile.".into())
            }
        }
        "cpufreq" => apply_cpufreq_profile(profile),
        _ => Ok(()),
    }
}

/// Sincroniza `blur_mode` e `anim_fps_limit` conforme as regras de Economia de Energia.
fn sync_eco_overrides_for_profile(profile: &str) {
    let mut cfg = read_json_map();
    let blur_mode = cfg
        .get("blur_mode")
        .and_then(|v| v.as_str())
        .unwrap_or("static")
        .to_string();
    let blur_action = match cfg
        .get("power_saver_blur_action")
        .and_then(|v| v.as_str())
        .unwrap_or("static")
    {
        "keep" => "keep",
        "off" => "off",
        _ => "static",
    };
    let prev_blur = cfg
        .get("power_saver_prev_blur")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .to_string();

    let anim_fps = cfg
        .get("anim_fps_limit")
        .and_then(|v| v.as_i64())
        .unwrap_or(0) as i32;
    let saver_fps = cfg
        .get("power_saver_fps_limit")
        .and_then(|v| v.as_i64())
        .unwrap_or(-1) as i32;
    let prev_fps = cfg
        .get("power_saver_prev_fps")
        .and_then(|v| v.as_i64())
        .map(|v| v as i32);

    cfg.insert(
        "power_profile_preference".into(),
        Value::String(profile.to_string()),
    );

    let mut changed_blur = false;
    let mut changed_fps = false;

    if profile == "power-saver" {
        match blur_action {
            "off" => {
                if blur_mode != "off" {
                    if prev_blur.is_empty() {
                        cfg.insert("power_saver_prev_blur".into(), Value::String(blur_mode.clone()));
                    }
                    cfg.insert("blur_mode".into(), Value::String("off".into()));
                    changed_blur = true;
                }
            }
            "static" => {
                if blur_mode == "dynamic" {
                    cfg.insert("power_saver_prev_blur".into(), Value::String("dynamic".into()));
                    cfg.insert("blur_mode".into(), Value::String("static".into()));
                    changed_blur = true;
                } else if blur_mode == "off" && !prev_blur.is_empty() {
                    cfg.insert("blur_mode".into(), Value::String("static".into()));
                    if prev_blur == "static" {
                        cfg.remove("power_saver_prev_blur");
                    }
                    changed_blur = true;
                }
            }
            _ => {
                if (prev_blur == "dynamic" || prev_blur == "static") && blur_mode != prev_blur {
                    cfg.insert("blur_mode".into(), Value::String(prev_blur.clone()));
                    changed_blur = true;
                }
                cfg.remove("power_saver_prev_blur");
            }
        }

        if saver_fps > 0 {
            if anim_fps != saver_fps {
                if prev_fps.is_none() {
                    cfg.insert("power_saver_prev_fps".into(), Value::Number(anim_fps.into()));
                }
                cfg.insert("anim_fps_limit".into(), Value::Number(saver_fps.into()));
                changed_fps = true;
            }
        } else if let Some(pf) = prev_fps {
            if anim_fps != pf {
                cfg.insert("anim_fps_limit".into(), Value::Number(pf.into()));
                changed_fps = true;
            }
            cfg.remove("power_saver_prev_fps");
        }
    } else {
        if (prev_blur == "dynamic" || prev_blur == "static") && blur_mode != prev_blur {
            cfg.insert("blur_mode".into(), Value::String(prev_blur.clone()));
            changed_blur = true;
        }
        cfg.remove("power_saver_prev_blur");

        if let Some(pf) = prev_fps {
            if anim_fps != pf {
                cfg.insert("anim_fps_limit".into(), Value::Number(pf.into()));
                changed_fps = true;
            }
            cfg.remove("power_saver_prev_fps");
        }
    }

    write_json_map(&cfg);
    if changed_blur {
        run_apply_theme(&["--apply-blur"]);
    } else if changed_fps {
        run_apply_theme(&[]);
    }
}

fn format_backend_summary(pb: &PowerBackendInfo, loc: &HashMap<String, String>) -> String {
    let backend_name = match pb.kind.as_str() {
        "ppd" => "power-profiles-daemon".to_string(),
        "acpi" => "ACPI platform_profile".to_string(),
        "tuned" => "TuneD".to_string(),
        "cpufreq" => {
            if pb.driver.is_empty() {
                tr_s(loc, "power.backend_cpufreq", "CPU Governor (cpufreq)")
            } else {
                format!("CPU Governor ({})", pb.driver)
            }
        }
        _ => tr_s(loc, "power.backend_none", "Apenas perfil de interface (sem controle de CPU)"),
    };

    let mut extra = Vec::new();
    if !pb.governor.is_empty() {
        extra.push(format!("governor: {}", pb.governor));
    }
    if !pb.epp.is_empty() {
        extra.push(format!("EPP: {}", pb.epp));
    }
    if extra.is_empty() {
        backend_name
    } else {
        format!("{backend_name} • {}", extra.join(" • "))
    }
}

pub fn build_power_page<F>(
    loc: &HashMap<String, String>,
    on_settings_sync: F,
) -> (gtk4::Box, Rc<dyn Fn()>)
where
    F: Fn(&serde_json::Map<String, Value>) + 'static,
{
    let sync_cb: Rc<dyn Fn(&serde_json::Map<String, Value>)> = Rc::new(on_settings_sync);
    let loc_rc = Rc::new(loc.clone());

    let bat_init = read_battery_snapshot();
    let is_laptop = bat_init.present;

    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
    pane.add_css_class("content-pane");

    let title_txt = if is_laptop {
        tr_s(loc, "power.title_laptop", "Bateria e Energia")
    } else {
        tr_s(loc, "power.title_pc", "Energia")
    };
    let sub_txt = if is_laptop {
        tr_s(
            loc,
            "power.subtitle_laptop",
            "Edite o comportamento dos planos de energia, defina o padrão na tomada ou na bateria e controle a suspensão automática.",
        )
    } else {
        tr_s(
            loc,
            "power.subtitle_pc",
            "Escolha entre Economia de Energia, Padrão ou Alto Desempenho (CPU Governor) e personalize o comportamento do blur.",
        )
    };

    let title = gtk4::Label::new(Some(&title_txt));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);
    let sub = gtk4::Label::new(Some(&sub_txt));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&title);
    pane.append(&sub);

    let busy = Rc::new(Cell::new(false));

    // =========================================================================
    // CARD 1: Plano de Energia Ativo (PC e Notebook)
    // =========================================================================
    let prof_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
    prof_card.add_css_class("pref-card");

    let pf_t = gtk4::Label::new(Some(&tr_s(
        loc,
        "power.active_profile",
        "Plano de Energia Ativo",
    )));
    pf_t.add_css_class("card-label");
    pf_t.set_halign(gtk4::Align::Start);
    prof_card.append(&pf_t);

    let pf_backend_lbl = gtk4::Label::new(None);
    pf_backend_lbl.add_css_class("card-desc");
    pf_backend_lbl.set_halign(gtk4::Align::Start);
    pf_backend_lbl.set_wrap(true);
    prof_card.append(&pf_backend_lbl);

    let prof_flow = gtk4::FlowBox::new();
    prof_flow.set_selection_mode(gtk4::SelectionMode::None);
    prof_flow.set_homogeneous(true);
    prof_flow.set_min_children_per_line(3);
    prof_flow.set_max_children_per_line(3);
    prof_flow.set_column_spacing(8);
    prof_flow.set_row_spacing(8);

    let prof_specs: [(&str, String, String); 3] = [
        (
            "power-saver",
            tr_s(loc, "bat.prof.saver", "Economia de Energia"),
            tr_s(loc, "power.prof.saver_short", "Menor consumo e menos calor"),
        ),
        (
            "balanced",
            if is_laptop {
                tr_s(loc, "bat.prof.balanced", "Equilibrado")
            } else {
                tr_s(loc, "power.prof.standard", "Padrão (Equilibrado)")
            },
            tr_s(loc, "power.prof.balanced_short", "Equilíbrio entre fluidez e energia"),
        ),
        (
            "performance",
            tr_s(loc, "bat.prof.perf", "Alto Desempenho"),
            tr_s(loc, "power.prof.perf_short", "Potência máxima da CPU"),
        ),
    ];

    let prof_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    let status_lbl = gtk4::Label::new(None);
    status_lbl.add_css_class("status-ok");
    status_lbl.set_halign(gtk4::Align::Start);
    status_lbl.set_wrap(true);
    status_lbl.set_visible(false);

    for (pid, plbl, pdesc) in prof_specs {
        let b = gtk4::Button::new();
        b.add_css_class("choice-card");
        let vb = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
        let l1 = gtk4::Label::new(Some(&plbl));
        l1.add_css_class("card-label");
        l1.set_wrap(true);
        l1.set_justify(gtk4::Justification::Center);
        let l2 = gtk4::Label::new(Some(&pdesc));
        l2.add_css_class("card-desc");
        l2.set_wrap(true);
        l2.set_justify(gtk4::Justification::Center);
        vb.append(&l1);
        vb.append(&l2);
        b.set_child(Some(&vb));

        let pid_s = pid.to_string();
        let btns_c = prof_btns.clone();
        let busy_c = busy.clone();
        let status_c = status_lbl.clone();
        let backend_c = pf_backend_lbl.clone();
        let sync_c = sync_cb.clone();
        let loc_c = loc_rc.clone();

        b.connect_clicked(move |_| {
            if busy_c.get() {
                return;
            }
            busy_c.set(true);
            status_c.set_text(&tr_s(&loc_c, "power.applying", "Aplicando plano de energia..."));
            status_c.set_visible(true);

            let target = pid_s.clone();
            let pb_now = read_power_backend();
            let kind = pb_now.kind.clone();
            let (tx, rx) = mpsc::channel::<Result<PowerBackendInfo, String>>();

            std::thread::spawn(move || {
                let res = apply_backend_profile(&kind, &target).map(|()| read_power_backend());
                let _ = tx.send(res);
            });

            let btns_poll = btns_c.clone();
            let busy_poll = busy_c.clone();
            let status_poll = status_c.clone();
            let backend_poll = backend_c.clone();
            let sync_poll = sync_c.clone();
            let loc_poll = loc_c.clone();
            let target_poll = pid_s.clone();

            glib::timeout_add_local(Duration::from_millis(60), move || match rx.try_recv() {
                Ok(res) => {
                    busy_poll.set(false);
                    match res {
                        Ok(pb_after) => {
                            sync_eco_overrides_for_profile(&target_poll);
                            let fresh_cfg = read_json_map();
                            sync_poll(&fresh_cfg);
                            send_battery_cmd("reload");
                            signal_waybar_battery();

                            for (id2, b2) in btns_poll.borrow().iter() {
                                if id2 == &pb_after.current {
                                    b2.add_css_class("selected");
                                } else {
                                    b2.remove_css_class("selected");
                                }
                            }
                            backend_poll.set_text(&format_backend_summary(&pb_after, &loc_poll));
                            status_poll.set_text(&tr_s(
                                &loc_poll,
                                "power.applied_ok",
                                "✓ Plano de energia aplicado.",
                            ));
                        }
                        Err(err) => {
                            status_poll.set_text(&format!("⚠ {err}"));
                        }
                    }
                    glib::ControlFlow::Break
                }
                Err(mpsc::TryRecvError::Empty) => glib::ControlFlow::Continue,
                Err(mpsc::TryRecvError::Disconnected) => {
                    busy_poll.set(false);
                    glib::ControlFlow::Break
                }
            });
        });

        prof_flow.insert(&b, -1);
        prof_btns.borrow_mut().push((pid.to_string(), b));
    }
    prof_card.append(&prof_flow);
    prof_card.append(&status_lbl);
    pane.append(&prof_card);

    // =========================================================================
    // CARD 2: Editar Comportamento dos Planos (Blur em Economia de Energia)
    // =========================================================================
    let edit_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
    edit_card.add_css_class("pref-card");

    let ed_t = gtk4::Label::new(Some(&tr_s(
        loc,
        "power.blur_action_title",
        "Blur no Modo Economia de Energia",
    )));
    ed_t.add_css_class("card-label");
    ed_t.set_halign(gtk4::Align::Start);
    let ed_d = gtk4::Label::new(Some(&tr_s(
        loc,
        "power.blur_action_desc",
        "Define o que acontece com o blur do sistema ao ativar o plano Economia de Energia. Ao sair do modo economia, o modo anterior é restaurado automaticamente.",
    )));
    ed_d.add_css_class("card-desc");
    ed_d.set_halign(gtk4::Align::Start);
    ed_d.set_wrap(true);
    edit_card.append(&ed_t);
    edit_card.append(&ed_d);

    let blur_flow = gtk4::FlowBox::new();
    blur_flow.set_selection_mode(gtk4::SelectionMode::None);
    blur_flow.set_homogeneous(true);
    blur_flow.set_min_children_per_line(3);
    blur_flow.set_max_children_per_line(3);
    blur_flow.set_column_spacing(8);
    blur_flow.set_row_spacing(8);

    let blur_specs: [(&str, String, String); 3] = [
        (
            "keep",
            tr_s(loc, "power.blur_keep", "Não alterar"),
            tr_s(loc, "power.blur_keep_desc", "Mantém o modo de blur atual"),
        ),
        (
            "static",
            tr_s(loc, "power.blur_static", "Reduzir para Estático"),
            tr_s(loc, "power.blur_static_desc", "Pausa apenas o blur dinâmico"),
        ),
        (
            "off",
            tr_s(loc, "power.blur_off", "Desligar Blur"),
            tr_s(loc, "power.blur_off_desc", "Desativa o blur completamente"),
        ),
    ];

    let blur_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    for (bid, blbl, bdesc) in blur_specs {
        let b = gtk4::Button::new();
        b.add_css_class("choice-card");
        let vb = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
        let l1 = gtk4::Label::new(Some(&blbl));
        l1.add_css_class("card-label");
        l1.set_wrap(true);
        l1.set_justify(gtk4::Justification::Center);
        let l2 = gtk4::Label::new(Some(&bdesc));
        l2.add_css_class("card-desc");
        l2.set_wrap(true);
        l2.set_justify(gtk4::Justification::Center);
        vb.append(&l1);
        vb.append(&l2);
        b.set_child(Some(&vb));

        let bid_s = bid.to_string();
        let b_btns_c = blur_btns.clone();
        let sync_c = sync_cb.clone();
        b.connect_clicked(move |_| {
            let mut cfg = read_json_map();
            cfg.insert(
                "power_saver_blur_action".into(),
                Value::String(bid_s.clone()),
            );
            write_json_map(&cfg);

            // Se já estiver em power-saver, aplica a nova regra de blur na hora
            let pb_now = read_power_backend();
            if pb_now.current == "power-saver" {
                sync_eco_overrides_for_profile("power-saver");
            }
            let fresh_cfg = read_json_map();
            sync_c(&fresh_cfg);
            send_battery_cmd("reload");

            for (id2, b2) in b_btns_c.borrow().iter() {
                if id2 == &bid_s {
                    b2.add_css_class("selected");
                } else {
                    b2.remove_css_class("selected");
                }
            }
        });

        blur_flow.insert(&b, -1);
        blur_btns.borrow_mut().push((bid.to_string(), b));
    }
    edit_card.append(&blur_flow);

    // Sub-seção: FPS das Animações em Economia de Energia
    let fps_sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
    fps_sep.set_margin_top(6);
    fps_sep.set_margin_bottom(2);
    edit_card.append(&fps_sep);

    let fps_t = gtk4::Label::new(Some(&tr_s(
        loc,
        "power.fps_action_title",
        "FPS das Animações em Economia de Energia",
    )));
    fps_t.add_css_class("card-label");
    fps_t.set_halign(gtk4::Align::Start);
    let fps_d = gtk4::Label::new(Some(&tr_s(
        loc,
        "power.fps_action_desc",
        "Limita o FPS das animações da interface (Dock, Launchpad e wallpaper) ao ativar Economia de Energia e restaura automaticamente ao sair.",
    )));
    fps_d.add_css_class("card-desc");
    fps_d.set_halign(gtk4::Align::Start);
    fps_d.set_wrap(true);
    edit_card.append(&fps_t);
    edit_card.append(&fps_d);

    let max_hz = detect_monitor_max_hz();
    let mut fps_specs: Vec<(i32, String)> = vec![
        (-1, tr_s(loc, "power.fps_keep", "Não alterar")),
    ];
    if max_hz > 120 {
        fps_specs.push((120, "120 FPS".into()));
    }
    if max_hz > 60 {
        fps_specs.push((60, "60 FPS".into()));
    }
    fps_specs.push((30, "30 FPS".into()));

    let fps_cols = (fps_specs.len() as u32).clamp(2, 4);
    let fps_flow = gtk4::FlowBox::new();
    fps_flow.set_selection_mode(gtk4::SelectionMode::None);
    fps_flow.set_homogeneous(true);
    fps_flow.set_min_children_per_line(fps_cols);
    fps_flow.set_max_children_per_line(fps_cols);
    fps_flow.set_column_spacing(8);
    fps_flow.set_row_spacing(8);

    let fps_btns: Rc<RefCell<Vec<(i32, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    for (fval, flbl) in fps_specs {
        let b = gtk4::Button::with_label(&flbl);
        b.add_css_class("choice-card");
        let f_btns_c = fps_btns.clone();
        let sync_c = sync_cb.clone();
        b.connect_clicked(move |_| {
            let mut cfg = read_json_map();
            cfg.insert("power_saver_fps_limit".into(), Value::Number(fval.into()));
            write_json_map(&cfg);

            let pb_now = read_power_backend();
            if pb_now.current == "power-saver" {
                sync_eco_overrides_for_profile("power-saver");
            }
            let fresh_cfg = read_json_map();
            sync_c(&fresh_cfg);
            send_battery_cmd("reload");

            for (v2, b2) in f_btns_c.borrow().iter() {
                if *v2 == fval {
                    b2.add_css_class("selected");
                } else {
                    b2.remove_css_class("selected");
                }
            }
        });
        fps_flow.insert(&b, -1);
        fps_btns.borrow_mut().push((fval, b));
    }
    edit_card.append(&fps_flow);
    pane.append(&edit_card);

    // =========================================================================
    // CARD 3 & 4: Opções Exclusivas de Notebook (Tomada/Bateria + Suspensão)
    // =========================================================================
    let ac_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    let bat_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    let susp_btns: Rc<RefCell<Vec<(i32, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    let show_bar_sw_opt: Rc<RefCell<Option<gtk4::Switch>>> = Rc::new(RefCell::new(None));
    let show_pct_sw_opt: Rc<RefCell<Option<gtk4::Switch>>> = Rc::new(RefCell::new(None));
    let bat_status_lbl_opt: Rc<RefCell<Option<gtk4::Label>>> = Rc::new(RefCell::new(None));

    if is_laptop {
        // Card 3: Padrão na Tomada / Na Bateria
        let auto_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        auto_card.add_css_class("pref-card");

        let at = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.auto_source_title",
            "Plano Padrão por Fonte de Energia",
        )));
        at.add_css_class("card-label");
        at.set_halign(gtk4::Align::Start);
        let ad = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.auto_source_desc",
            "Troca automaticamente o plano de energia ao conectar ou desconectar o carregador.",
        )));
        ad.add_css_class("card-desc");
        ad.set_halign(gtk4::Align::Start);
        ad.set_wrap(true);
        auto_card.append(&at);
        auto_card.append(&ad);

        let bat_st_lbl = gtk4::Label::new(None);
        bat_st_lbl.add_css_class("card-desc");
        bat_st_lbl.set_halign(gtk4::Align::Start);
        auto_card.append(&bat_st_lbl);
        *bat_status_lbl_opt.borrow_mut() = Some(bat_st_lbl);

        let source_opts: [(&str, String); 4] = [
            ("none", tr_s(loc, "power.source_keep", "Manter atual")),
            ("power-saver", tr_s(loc, "power.source_saver", "Economia")),
            ("balanced", tr_s(loc, "bat.prof.balanced", "Equilibrado")),
            ("performance", tr_s(loc, "bat.prof.perf", "Alto Desempenho")),
        ];

        // Sub-seção: Na Tomada (AC)
        let ac_lbl = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.on_ac",
            "Quando conectado na tomada (AC)",
        )));
        ac_lbl.add_css_class("card-label");
        ac_lbl.set_halign(gtk4::Align::Start);
        ac_lbl.set_margin_top(4);
        auto_card.append(&ac_lbl);

        let ac_flow = gtk4::FlowBox::new();
        ac_flow.set_selection_mode(gtk4::SelectionMode::None);
        ac_flow.set_homogeneous(true);
        ac_flow.set_min_children_per_line(4);
        ac_flow.set_max_children_per_line(4);
        ac_flow.set_column_spacing(6);
        ac_flow.set_row_spacing(6);

        for (oid, olbl) in &source_opts {
            let b = gtk4::Button::with_label(olbl);
            b.add_css_class("choice-card");
            let oid_s = (*oid).to_string();
            let ac_c = ac_btns.clone();
            let sync_c = sync_cb.clone();
            b.connect_clicked(move |_| {
                let mut cfg = read_json_map();
                cfg.insert("power_profile_on_ac".into(), Value::String(oid_s.clone()));
                write_json_map(&cfg);
                sync_c(&cfg);
                for (id2, b2) in ac_c.borrow().iter() {
                    if id2 == &oid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
            });
            ac_flow.insert(&b, -1);
            ac_btns.borrow_mut().push(((*oid).to_string(), b));
        }
        auto_card.append(&ac_flow);

        // Sub-seção: Na Bateria
        let bat_lbl = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.on_battery",
            "Quando usando a bateria",
        )));
        bat_lbl.add_css_class("card-label");
        bat_lbl.set_halign(gtk4::Align::Start);
        bat_lbl.set_margin_top(6);
        auto_card.append(&bat_lbl);

        let bat_flow = gtk4::FlowBox::new();
        bat_flow.set_selection_mode(gtk4::SelectionMode::None);
        bat_flow.set_homogeneous(true);
        bat_flow.set_min_children_per_line(4);
        bat_flow.set_max_children_per_line(4);
        bat_flow.set_column_spacing(6);
        bat_flow.set_row_spacing(6);

        for (oid, olbl) in &source_opts {
            let b = gtk4::Button::with_label(olbl);
            b.add_css_class("choice-card");
            let oid_s = (*oid).to_string();
            let bat_c = bat_btns.clone();
            let sync_c = sync_cb.clone();
            b.connect_clicked(move |_| {
                let mut cfg = read_json_map();
                cfg.insert(
                    "power_profile_on_battery".into(),
                    Value::String(oid_s.clone()),
                );
                write_json_map(&cfg);
                sync_c(&cfg);
                for (id2, b2) in bat_c.borrow().iter() {
                    if id2 == &oid_s {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
            });
            bat_flow.insert(&b, -1);
            bat_btns.borrow_mut().push(((*oid).to_string(), b));
        }
        auto_card.append(&bat_flow);
        pane.append(&auto_card);

        // Card 4: Suspensão Automática e Barra Superior
        let bat_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
        bat_card.add_css_class("pref-card");

        let st_lbl = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.suspend_title",
            "Suspensão Automática e Barra Superior",
        )));
        st_lbl.add_css_class("card-label");
        st_lbl.set_halign(gtk4::Align::Start);
        let st_desc = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.suspend_desc",
            "Tempo de inatividade para suspender o notebook automaticamente.",
        )));
        st_desc.add_css_class("card-desc");
        st_desc.set_halign(gtk4::Align::Start);
        st_desc.set_wrap(true);
        bat_card.append(&st_lbl);
        bat_card.append(&st_desc);

        let susp_flow = gtk4::FlowBox::new();
        susp_flow.set_selection_mode(gtk4::SelectionMode::None);
        susp_flow.set_homogeneous(true);
        susp_flow.set_min_children_per_line(5);
        susp_flow.set_max_children_per_line(5);
        susp_flow.set_column_spacing(6);
        susp_flow.set_row_spacing(6);

        let susp_opts: [(i32, String); 5] = [
            (0, tr_s(loc, "bat.suspend.never", "Nunca")),
            (5, "5m".into()),
            (10, "10m".into()),
            (15, "15m".into()),
            (30, "30m".into()),
        ];
        for (mins, mlbl) in susp_opts {
            let b = gtk4::Button::with_label(&mlbl);
            b.add_css_class("choice-card");
            let s_btns_c = susp_btns.clone();
            let sync_c = sync_cb.clone();
            b.connect_clicked(move |_| {
                let mut cfg = read_json_map();
                cfg.insert("auto_suspend_minutes".into(), Value::Number(mins.into()));
                write_json_map(&cfg);
                sync_c(&cfg);
                send_battery_cmd("sync-suspend");
                for (m2, b2) in s_btns_c.borrow().iter() {
                    if *m2 == mins {
                        b2.add_css_class("selected");
                    } else {
                        b2.remove_css_class("selected");
                    }
                }
            });
            susp_flow.insert(&b, -1);
            susp_btns.borrow_mut().push((mins, b));
        }
        bat_card.append(&susp_flow);

        // Switch: Mostrar bateria na barra superior
        let row_bar = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
        row_bar.set_margin_top(6);
        let l_bar = gtk4::Label::new(Some(&tr_s(
            loc,
            "power.show_bar",
            "Mostrar ícone da bateria na barra superior",
        )));
        l_bar.add_css_class("card-label");
        l_bar.set_hexpand(true);
        l_bar.set_halign(gtk4::Align::Start);
        let sw_bar = gtk4::Switch::new();
        sw_bar.set_valign(gtk4::Align::Center);
        {
            let sync_c = sync_cb.clone();
            sw_bar.connect_state_set(move |_, active| {
                let mut cfg = read_json_map();
                cfg.insert("show_battery_menubar".into(), Value::Bool(active));
                write_json_map(&cfg);
                sync_c(&cfg);
                signal_waybar_battery();
                glib::Propagation::Proceed
            });
        }
        row_bar.append(&l_bar);
        row_bar.append(&sw_bar);
        bat_card.append(&row_bar);
        *show_bar_sw_opt.borrow_mut() = Some(sw_bar);

        // Switch: Mostrar porcentagem
        let row_pct = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
        let l_pct = gtk4::Label::new(Some(&tr_s(
            loc,
            "bat.show_pct",
            "Mostrar porcentagem na barra",
        )));
        l_pct.add_css_class("card-label");
        l_pct.set_hexpand(true);
        l_pct.set_halign(gtk4::Align::Start);
        let sw_pct = gtk4::Switch::new();
        sw_pct.set_valign(gtk4::Align::Center);
        {
            let sync_c = sync_cb.clone();
            sw_pct.connect_state_set(move |_, active| {
                let mut cfg = read_json_map();
                cfg.insert("show_battery_percentage".into(), Value::Bool(active));
                write_json_map(&cfg);
                sync_c(&cfg);
                signal_waybar_battery();
                glib::Propagation::Proceed
            });
        }
        row_pct.append(&l_pct);
        row_pct.append(&sw_pct);
        bat_card.append(&row_pct);
        *show_pct_sw_opt.borrow_mut() = Some(sw_pct);

        pane.append(&bat_card);
    }

    // =========================================================================
    // Refresh function (chamado ao entrar na aba Energia)
    // =========================================================================
    let refresh: Rc<dyn Fn()> = {
        let pf_backend_lbl = pf_backend_lbl.clone();
        let prof_btns = prof_btns.clone();
        let blur_btns = blur_btns.clone();
        let fps_btns = fps_btns.clone();
        let ac_btns = ac_btns.clone();
        let bat_btns = bat_btns.clone();
        let susp_btns = susp_btns.clone();
        let show_bar_sw_opt = show_bar_sw_opt.clone();
        let show_pct_sw_opt = show_pct_sw_opt.clone();
        let bat_status_lbl_opt = bat_status_lbl_opt.clone();
        let loc_c = loc_rc.clone();

        Rc::new(move || {
            let pb = read_power_backend();
            let cfg = read_json_map();

            pf_backend_lbl.set_text(&format_backend_summary(&pb, &loc_c));
            for (id, b) in prof_btns.borrow().iter() {
                if id == &pb.current {
                    b.add_css_class("selected");
                } else {
                    b.remove_css_class("selected");
                }
            }

            let blur_act = cfg
                .get("power_saver_blur_action")
                .and_then(|v| v.as_str())
                .unwrap_or("static");
            for (id, b) in blur_btns.borrow().iter() {
                if id == blur_act {
                    b.add_css_class("selected");
                } else {
                    b.remove_css_class("selected");
                }
            }

            let saver_fps = cfg
                .get("power_saver_fps_limit")
                .and_then(|v| v.as_i64())
                .unwrap_or(-1) as i32;
            for (v, b) in fps_btns.borrow().iter() {
                if *v == saver_fps {
                    b.add_css_class("selected");
                } else {
                    b.remove_css_class("selected");
                }
            }

            let on_ac = cfg
                .get("power_profile_on_ac")
                .and_then(|v| v.as_str())
                .unwrap_or("none");
            for (id, b) in ac_btns.borrow().iter() {
                if id == on_ac {
                    b.add_css_class("selected");
                } else {
                    b.remove_css_class("selected");
                }
            }

            let on_bat = cfg
                .get("power_profile_on_battery")
                .and_then(|v| v.as_str())
                .unwrap_or("none");
            for (id, b) in bat_btns.borrow().iter() {
                if id == on_bat {
                    b.add_css_class("selected");
                } else {
                    b.remove_css_class("selected");
                }
            }

            let susp_mins = cfg
                .get("auto_suspend_minutes")
                .and_then(|v| v.as_i64())
                .unwrap_or(0) as i32;
            for (m, b) in susp_btns.borrow().iter() {
                if *m == susp_mins {
                    b.add_css_class("selected");
                } else {
                    b.remove_css_class("selected");
                }
            }

            if let Some(sw) = show_bar_sw_opt.borrow().as_ref() {
                let v = cfg
                    .get("show_battery_menubar")
                    .and_then(|v| v.as_bool())
                    .unwrap_or(true);
                sw.set_active(v);
            }
            if let Some(sw) = show_pct_sw_opt.borrow().as_ref() {
                let v = cfg
                    .get("show_battery_percentage")
                    .and_then(|v| v.as_bool())
                    .unwrap_or(true);
                sw.set_active(v);
            }
            if let Some(lbl) = bat_status_lbl_opt.borrow().as_ref() {
                let bat = read_battery_snapshot();
                let src = if bat.ac_online {
                    tr_s(&loc_c, "power.currently_ac", "Fonte atual: Na tomada (AC)")
                } else {
                    tr_s(&loc_c, "power.currently_bat", "Fonte atual: Na bateria")
                };
                lbl.set_text(&format!("{src} • {}%", bat.percent));
            }
        })
    };

    refresh();
    (pane, refresh)
}
