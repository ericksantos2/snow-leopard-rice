use gtk4::gdk;
use gtk4::prelude::*;
use std::collections::HashMap;
use std::fs;
use std::path::PathBuf;
use std::process::{Command, Stdio};

const REPO_URL: &str = "https://github.com/ericksantos2/snow-leopard-rice";
const RELEASES_URL: &str = "https://github.com/ericksantos2/snow-leopard-rice/releases";
const ISSUES_URL: &str = "https://github.com/ericksantos2/snow-leopard-rice/issues";
const LATEST_API_URL: &str = "https://api.github.com/repos/ericksantos2/snow-leopard-rice/releases/latest";
const INSTALL_SH_URL: &str = "https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh";

fn parse_ver_parts(v: &str) -> Vec<u64> {
    let s = v.trim().trim_start_matches(['v', 'V']);
    s.split(['.', '-', '+'])
        .map(|p| p.parse::<u64>().unwrap_or(0))
        .collect()
}

fn is_newer_version(latest: &str, current: &str) -> bool {
    if latest.is_empty() || current.is_empty() || current.starts_with("local") || current.starts_with("dev") {
        return !latest.is_empty();
    }
    let a = parse_ver_parts(latest);
    let b = parse_ver_parts(current);
    let max_len = a.len().max(b.len());
    for i in 0..max_len {
        let av = *a.get(i).unwrap_or(&0);
        let bv = *b.get(i).unwrap_or(&0);
        if av != bv {
            return av > bv;
        }
    }
    false
}

fn run_update_installer() {
    let cmd = format!(
        "curl -fsSL '{INSTALL_SH_URL}' | bash; echo ''; read -r -p 'Pressione Enter para fechar...'"
    );
    let _ = Command::new("kitty")
        .args(["-e", "bash", "-c", &cmd])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn();
}

fn fetch_latest_release_tag() -> Result<String, String> {
    let out = Command::new("curl")
        .args([
            "-fsSL",
            "--max-time",
            "8",
            "-H",
            "Accept: application/vnd.github+json",
            "-H",
            "User-Agent: snowleopard-settings",
            LATEST_API_URL,
        ])
        .stderr(Stdio::null())
        .output()
        .map_err(|e| format!("Falha ao executar curl: {e}"))?;
    if !out.status.success() {
        return Err("Não foi possível consultar o GitHub Releases.".to_string());
    }
    let val: serde_json::Value = serde_json::from_slice(&out.stdout)
        .map_err(|_| "Resposta inválida da API do GitHub.".to_string())?;
    let tag = val
        .get("tag_name")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .trim()
        .to_string();
    if tag.is_empty() {
        return Err("Nenhum release publicado encontrado.".to_string());
    }
    Ok(tag)
}

fn home_dir() -> PathBuf {
    PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/tmp".into()))
}

fn tr_s<'a>(loc: &'a HashMap<String, String>, key: &'a str, fallback: &'a str) -> String {
    loc.get(key).cloned().unwrap_or_else(|| fallback.to_string())
}

fn read_installed_meta() -> HashMap<String, String> {
    let mut map = HashMap::new();
    let p = home_dir().join(".config/snowleopard/installed-version");
    if let Ok(raw) = fs::read_to_string(p) {
        for line in raw.lines() {
            if let Some((k, v)) = line.split_once('=') {
                map.insert(k.trim().to_string(), v.trim().to_string());
            }
        }
    }
    map
}

fn detect_os_name() -> String {
    if let Ok(raw) = fs::read_to_string("/etc/os-release") {
        for line in raw.lines() {
            if let Some(val) = line.strip_prefix("PRETTY_NAME=") {
                return val.trim_matches('"').to_string();
            }
        }
    }
    "Linux".to_string()
}

fn detect_kernel() -> String {
    Command::new("uname")
        .arg("-r")
        .stderr(Stdio::null())
        .output()
        .ok()
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| "Desconhecido".to_string())
}

fn detect_wayfire_version() -> String {
    Command::new("wayfire")
        .arg("--version")
        .stderr(Stdio::null())
        .output()
        .ok()
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| "Wayfire (Wayland)".to_string())
}

fn detect_cpu() -> String {
    if let Ok(raw) = fs::read_to_string("/proc/cpuinfo") {
        let mut model = String::new();
        let mut cores = 0usize;
        for line in raw.lines() {
            if line.starts_with("model name") {
                if model.is_empty() {
                    if let Some((_, v)) = line.split_once(':') {
                        model = v.trim().to_string();
                    }
                }
                cores += 1;
            }
        }
        if !model.is_empty() {
            return format!("{model} ({cores} threads)");
        }
    }
    "Desconhecido".to_string()
}

fn detect_ram() -> String {
    if let Ok(raw) = fs::read_to_string("/proc/meminfo") {
        for line in raw.lines() {
            if let Some(rest) = line.strip_prefix("MemTotal:") {
                let kb: f64 = rest
                    .split_whitespace()
                    .next()
                    .and_then(|s| s.parse().ok())
                    .unwrap_or(0.0);
                if kb > 0.0 {
                    let gib = kb / (1024.0 * 1024.0);
                    return format!("{gib:.1} GiB");
                }
            }
        }
    }
    "Desconhecido".to_string()
}

fn detect_gpu() -> String {
    if let Ok(out) = Command::new("lspci").stderr(Stdio::null()).output() {
        let txt = String::from_utf8_lossy(&out.stdout);
        for line in txt.lines() {
            if line.contains("VGA compatible controller")
                || line.contains("3D controller")
                || line.contains("Display controller")
            {
                if let Some((_, rhs)) = line.split_once(": ") {
                    return rhs.trim().to_string();
                }
            }
        }
    }
    "Wayland / DRM".to_string()
}

fn detect_monitors_summary() -> String {
    let mut parts = Vec::new();
    if let Some(display) = gdk::Display::default() {
        let mons = display.monitors();
        for i in 0..mons.n_items() {
            if let Some(obj) = mons.item(i) {
                if let Ok(m) = obj.downcast::<gdk::Monitor>() {
                    let conn = m
                        .connector()
                        .map(|s| s.to_string())
                        .unwrap_or_else(|| format!("Monitor {}", i + 1));
                    let g = m.geometry();
                    let sc = m.scale_factor().max(1);
                    let w = g.width() * sc;
                    let h = g.height() * sc;
                    let hz = if m.refresh_rate() > 0 {
                        (m.refresh_rate() + 500) / 1000
                    } else {
                        60
                    };
                    parts.push(format!("{conn} ({w}×{h} @ {hz} Hz)"));
                }
            }
        }
    }
    if parts.is_empty() {
        "Não detectado".to_string()
    } else {
        parts.join(", ")
    }
}

fn open_url(url: &str) {
    let _ = Command::new("xdg-open")
        .arg(url)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn();
}

pub fn build_about_page(loc: &HashMap<String, String>) -> gtk4::Box {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
    pane.add_css_class("content-pane");

    let meta = read_installed_meta();
    let version = meta
        .get("INSTALLED_VERSION")
        .filter(|s| !s.is_empty())
        .cloned()
        .unwrap_or_else(|| "dev (local)".to_string());
    let commit = meta.get("INSTALLED_COMMIT").cloned().unwrap_or_default();
    let assets_ver = meta
        .get("INSTALLED_ASSETS_VERSION")
        .filter(|s| !s.is_empty())
        .cloned()
        .unwrap_or_else(|| "assets-v1".to_string());
    let installed_at = meta.get("INSTALLED_AT").cloned().unwrap_or_default();

    let shell_mode = if home_dir().join(".local/bin/snowleopard-shell").is_file() {
        "snowleopard-shell (C++17 Unificado — 1 contexto GPU GTK4)"
    } else {
        "Daemons individuais (legado)"
    };

    // --- 1. Hero Card ---
    let hero = gtk4::Box::new(gtk4::Orientation::Vertical, 6);
    hero.add_css_class("pref-card");
    hero.set_halign(gtk4::Align::Fill);

    let custom_ico = home_dir().join(".local/share/icons/snowleopard-settings.svg");
    let logo = if custom_ico.is_file() {
        gtk4::Image::from_file(&custom_ico)
    } else {
        gtk4::Image::from_icon_name("snowleopard-settings")
    };
    logo.set_pixel_size(64);
    logo.set_halign(gtk4::Align::Center);
    logo.set_margin_top(4);
    hero.append(&logo);

    let app_name = gtk4::Label::new(Some("Snow Leopard Modernized"));
    app_name.add_css_class("page-title");
    app_name.set_halign(gtk4::Align::Center);
    hero.append(&app_name);

    let tagline = gtk4::Label::new(Some(&tr_s(
        loc,
        "about.tagline",
        "Interface desktop inspirada no macOS Snow Leopard para Wayfire (Wayland)",
    )));
    tagline.add_css_class("page-subtitle");
    tagline.set_halign(gtk4::Align::Center);
    tagline.set_wrap(true);
    tagline.set_justify(gtk4::Justification::Center);
    hero.append(&tagline);

    let ver_str = if !commit.is_empty() {
        format!(
            "{}: {}  •  commit {}  •  assets {}",
            tr_s(loc, "about.version", "Versão"),
            version,
            commit,
            assets_ver
        )
    } else {
        format!(
            "{}: {}  •  assets {}",
            tr_s(loc, "about.version", "Versão"),
            version,
            assets_ver
        )
    };
    let ver_lbl = gtk4::Label::new(Some(&ver_str));
    ver_lbl.add_css_class("card-label");
    ver_lbl.set_halign(gtk4::Align::Center);
    ver_lbl.set_selectable(true);
    hero.append(&ver_lbl);

    if !installed_at.is_empty() {
        let inst_lbl = gtk4::Label::new(Some(&format!(
            "{}: {}",
            tr_s(loc, "about.installed_at", "Atualizado em"),
            installed_at
        )));
        inst_lbl.add_css_class("card-desc");
        inst_lbl.set_halign(gtk4::Align::Center);
        hero.append(&inst_lbl);
    }

    pane.append(&hero);

    // --- 2. System Specs Card ---
    let specs_card = gtk4::Box::new(gtk4::Orientation::Vertical, 8);
    specs_card.add_css_class("pref-card");
    let specs_hdr = gtk4::Label::new(Some(&tr_s(loc, "about.system_info", "Informações do Sistema")));
    specs_hdr.add_css_class("card-label");
    specs_hdr.set_halign(gtk4::Align::Start);
    specs_card.append(&specs_hdr);

    let os_name = detect_os_name();
    let kernel = detect_kernel();
    let wf_ver = detect_wayfire_version();
    let cpu = detect_cpu();
    let ram = detect_ram();
    let gpu = detect_gpu();
    let monitors = detect_monitors_summary();

    let rows: Vec<(String, String)> = vec![
        (tr_s(loc, "about.os", "Sistema"), os_name.clone()),
        (tr_s(loc, "about.kernel", "Kernel"), kernel.clone()),
        (tr_s(loc, "about.compositor", "Compositor"), wf_ver.clone()),
        (tr_s(loc, "about.shell", "Shell"), shell_mode.to_string()),
        (tr_s(loc, "about.cpu", "Processador"), cpu.clone()),
        (tr_s(loc, "about.ram", "Memória"), ram.clone()),
        (tr_s(loc, "about.gpu", "Gráficos"), gpu.clone()),
        (tr_s(loc, "about.monitors", "Monitores"), monitors.clone()),
    ];

    let grid = gtk4::Grid::new();
    grid.set_row_spacing(6);
    grid.set_column_spacing(18);
    for (i, (k, v)) in rows.iter().enumerate() {
        let kl = gtk4::Label::new(Some(k));
        kl.add_css_class("card-desc");
        kl.set_halign(gtk4::Align::Start);
        kl.set_valign(gtk4::Align::Start);
        kl.set_size_request(120, -1);

        let vl = gtk4::Label::new(Some(v));
        vl.add_css_class("card-label");
        vl.set_halign(gtk4::Align::Start);
        vl.set_hexpand(true);
        vl.set_wrap(true);
        vl.set_selectable(true);

        grid.attach(&kl, 0, i as i32, 1, 1);
        grid.attach(&vl, 1, i as i32, 1, 1);
    }
    specs_card.append(&grid);
    pane.append(&specs_card);

    // --- 3. Links & Actions Card ---
    let links_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    links_card.add_css_class("pref-card");
    let links_hdr = gtk4::Label::new(Some(&tr_s(loc, "about.project", "Projeto & Links")));
    links_hdr.add_css_class("card-label");
    links_hdr.set_halign(gtk4::Align::Start);
    links_card.append(&links_hdr);

    let repo_lbl = gtk4::Label::new(Some(REPO_URL));
    repo_lbl.add_css_class("card-desc");
    repo_lbl.set_halign(gtk4::Align::Start);
    repo_lbl.set_selectable(true);
    links_card.append(&repo_lbl);

    let btn_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let btn_repo = gtk4::Button::with_label(&tr_s(loc, "about.open_repo", "Abrir Repositório GitHub"));
    btn_repo.add_css_class("aqua-btn");
    btn_repo.connect_clicked(|_| open_url(REPO_URL));

    let btn_rel = gtk4::Button::with_label(&tr_s(loc, "about.releases", "Releases"));
    btn_rel.add_css_class("sec-btn");
    btn_rel.connect_clicked(|_| open_url(RELEASES_URL));

    let btn_iss = gtk4::Button::with_label(&tr_s(loc, "about.issues", "Reportar Bug"));
    btn_iss.add_css_class("sec-btn");
    btn_iss.connect_clicked(|_| open_url(ISSUES_URL));

    let btn_copy = gtk4::Button::with_label(&tr_s(loc, "about.copy_info", "Copiar Info"));
    btn_copy.add_css_class("sec-btn");

    let btn_check = gtk4::Button::with_label(&tr_s(loc, "about.check_updates", "Procurar Atualizações"));
    btn_check.add_css_class("sec-btn");

    let btn_update = gtk4::Button::with_label(&tr_s(loc, "about.update_now", "Atualizar Agora"));
    btn_update.add_css_class("aqua-btn");
    btn_update.set_visible(false);

    let btn_force_update = gtk4::Button::with_label(&tr_s(loc, "about.force_update", "Forçar Atualização"));
    btn_force_update.add_css_class("sec-btn");
    btn_force_update.set_tooltip_text(Some(&tr_s(
        loc,
        "about.force_update_tip",
        "Executa o comando de atualização diretamente sem consultar o GitHub Releases.",
    )));

    btn_row.append(&btn_repo);
    btn_row.append(&btn_rel);
    btn_row.append(&btn_iss);
    btn_row.append(&btn_copy);
    links_card.append(&btn_row);

    let upd_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    upd_row.set_margin_top(2);
    upd_row.append(&btn_check);
    upd_row.append(&btn_force_update);
    upd_row.append(&btn_update);
    links_card.append(&upd_row);

    let copy_status = gtk4::Label::new(None);
    copy_status.add_css_class("card-desc");
    copy_status.set_halign(gtk4::Align::Start);
    copy_status.set_wrap(true);
    links_card.append(&copy_status);

    {
        let st_lbl = copy_status.clone();
        let cur_ver = version.clone();
        let b_check = btn_check.clone();
        let b_upd = btn_update.clone();
        let checking_msg = tr_s(loc, "about.checking_updates", "Verificando releases no GitHub...");
        btn_check.connect_clicked(move |_| {
            b_check.set_sensitive(false);
            b_upd.set_visible(false);
            st_lbl.set_text(&checking_msg);
            let (tx, rx) = std::sync::mpsc::channel::<Result<String, String>>();
            std::thread::spawn(move || {
                let _ = tx.send(fetch_latest_release_tag());
            });
            let st_lbl2 = st_lbl.clone();
            let cur_ver2 = cur_ver.clone();
            let b_check2 = b_check.clone();
            let b_upd2 = b_upd.clone();
            gtk4::glib::timeout_add_local(std::time::Duration::from_millis(80), move || {
                match rx.try_recv() {
                    Ok(Ok(tag)) => {
                        b_check2.set_sensitive(true);
                        if is_newer_version(&tag, &cur_ver2) {
                            st_lbl2.set_text(&format!("✨ Nova versão disponível: {tag} (instalada: {cur_ver2})"));
                            b_upd2.set_visible(true);
                        } else {
                            st_lbl2.set_text(&format!("✓ Você já está na versão mais recente ({tag})."));
                        }
                        gtk4::glib::ControlFlow::Break
                    }
                    Ok(Err(err)) => {
                        b_check2.set_sensitive(true);
                        st_lbl2.set_text(&format!("⚠ {err}"));
                        gtk4::glib::ControlFlow::Break
                    }
                    Err(std::sync::mpsc::TryRecvError::Empty) => gtk4::glib::ControlFlow::Continue,
                    Err(std::sync::mpsc::TryRecvError::Disconnected) => {
                        b_check2.set_sensitive(true);
                        gtk4::glib::ControlFlow::Break
                    }
                }
            });
        });

        btn_update.connect_clicked(|_| run_update_installer());
        btn_force_update.connect_clicked(|_| run_update_installer());
    }

    {
        let summary_txt = format!(
            "Snow Leopard Modernized {version} (commit: {commit})\nOS: {os_name}\nKernel: {kernel}\nCompositor: {wf_ver}\nShell: {shell_mode}\nCPU: {cpu}\nRAM: {ram}\nGPU: {gpu}\nMonitores: {monitors}\nRepo: {REPO_URL}"
        );
        let copied_msg = tr_s(loc, "about.copied", "✓ Informações copiadas para a área de transferência!");
        let st_lbl = copy_status.clone();
        btn_copy.connect_clicked(move |_| {
            if let Some(disp) = gdk::Display::default() {
                disp.clipboard().set_text(&summary_txt);
            }
            st_lbl.set_text(&copied_msg);
        });
    }

    let credits = gtk4::Label::new(Some(&tr_s(
        loc,
        "about.credits",
        "Licença MIT • Plugins customizados derivados do Wayfire v0.11.0 (MIT) • Ícones WhiteSur e cursores macOS (GPL-3.0).",
    )));
    credits.add_css_class("card-desc");
    credits.set_halign(gtk4::Align::Start);
    credits.set_wrap(true);
    links_card.append(&credits);

    pane.append(&links_card);
    pane
}
