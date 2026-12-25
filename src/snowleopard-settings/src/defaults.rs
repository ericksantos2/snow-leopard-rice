use gtk4::prelude::*;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::PathBuf;
use std::process::Command;

fn home_dir() -> PathBuf {
    std::env::var_os("HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("/tmp"))
}

fn tr_s(loc: &HashMap<String, String>, key: &str, fallback: &str) -> String {
    loc.get(key)
        .cloned()
        .unwrap_or_else(|| fallback.to_string())
}

#[derive(Clone, Debug)]
struct AppEntry {
    desktop_id: String,
    name: String,
    exec_bin: String,
    mimes: HashSet<String>,
    categories: HashSet<String>,
}

fn strip_field_codes(exec_raw: &str) -> String {
    let mut parts = Vec::new();
    for tok in exec_raw.split_whitespace() {
        if tok.starts_with('%') {
            continue;
        }
        parts.push(tok.trim_matches('"').trim_matches('\''));
    }
    parts.into_iter().next().unwrap_or("").to_string()
}

fn scan_desktop_apps() -> Vec<AppEntry> {
    let home = home_dir();
    let dirs = vec![
        home.join(".local/share/applications"),
        PathBuf::from("/usr/local/share/applications"),
        PathBuf::from("/usr/share/applications"),
        home.join(".local/share/flatpak/exports/share/applications"),
        PathBuf::from("/var/lib/flatpak/exports/share/applications"),
    ];

    let mut seen_ids = HashSet::new();
    let mut apps = Vec::new();

    for dir in dirs {
        let Ok(rd) = fs::read_dir(&dir) else {
            continue;
        };
        for ent in rd.flatten() {
            let p = ent.path();
            if p.extension().and_then(|s| s.to_str()) != Some("desktop") {
                continue;
            }
            let Some(fname) = p.file_name().and_then(|s| s.to_str()) else {
                continue;
            };
            let desktop_id = fname.to_string();
            if seen_ids.contains(&desktop_id) {
                continue;
            }
            let Ok(txt) = fs::read_to_string(&p) else {
                continue;
            };

            let mut in_entry = false;
            let mut app_type = String::new();
            let mut no_display = false;
            let mut hidden = false;
            let mut name = String::new();
            let mut name_pt_br = String::new();
            let mut name_pt = String::new();
            let mut exec_raw = String::new();
            let mut mimes = HashSet::new();
            let mut cats = HashSet::new();

            for line in txt.lines() {
                let t = line.trim();
                if t == "[Desktop Entry]" {
                    in_entry = true;
                    continue;
                }
                if t.starts_with('[') {
                    if in_entry {
                        break;
                    }
                    continue;
                }
                if !in_entry {
                    continue;
                }
                if let Some(v) = t.strip_prefix("Type=") {
                    app_type = v.trim().to_string();
                } else if let Some(v) = t.strip_prefix("NoDisplay=") {
                    no_display = v.trim().eq_ignore_ascii_case("true");
                } else if let Some(v) = t.strip_prefix("Hidden=") {
                    hidden = v.trim().eq_ignore_ascii_case("true");
                } else if name.is_empty() && t.starts_with("Name=") {
                    name = t[5..].trim().to_string();
                } else if name_pt_br.is_empty() && t.starts_with("Name[pt_BR]=") {
                    name_pt_br = t[12..].trim().to_string();
                } else if name_pt.is_empty() && t.starts_with("Name[pt]=") {
                    name_pt = t[9..].trim().to_string();
                } else if exec_raw.is_empty() && t.starts_with("Exec=") {
                    exec_raw = t[5..].trim().to_string();
                } else if let Some(v) = t.strip_prefix("MimeType=") {
                    for m in v.split(';') {
                        let mt = m.trim().to_ascii_lowercase();
                        if !mt.is_empty() {
                            mimes.insert(mt);
                        }
                    }
                } else if let Some(v) = t.strip_prefix("Categories=") {
                    for c in v.split(';') {
                        let ct = c.trim().to_ascii_lowercase();
                        if !ct.is_empty() {
                            cats.insert(ct);
                        }
                    }
                }
            }

            if app_type != "Application" || hidden {
                continue;
            }
            // Allow hidden/NoDisplay only if it explicitly handles a useful MIME/terminal
            let is_term = cats.contains("terminalemulator");
            if no_display && mimes.is_empty() && !is_term {
                continue;
            }
            let id_low = desktop_id.to_ascii_lowercase();
            let final_name = match id_low.as_str() {
                "nemo.desktop" => "Nemo".to_string(),
                "thunar.desktop" => "Thunar".to_string(),
                "org.gnome.nautilus.desktop" => "Nautilus (Arquivos)".to_string(),
                "org.kde.dolphin.desktop" => "Dolphin".to_string(),
                _ if !name_pt_br.is_empty() => name_pt_br,
                _ if !name.is_empty() => name,
                _ if !name_pt.is_empty() => name_pt,
                _ => continue,
            };
            let exec_bin = strip_field_codes(&exec_raw);
            if exec_bin.is_empty() {
                continue;
            }
            seen_ids.insert(desktop_id.clone());
            apps.push(AppEntry {
                desktop_id,
                name: final_name,
                exec_bin,
                mimes,
                categories: cats,
            });
        }
    }

    apps.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    apps
}

fn query_xdg_default(mime: &str) -> String {
    Command::new("xdg-mime")
        .args(["query", "default", mime])
        .output()
        .ok()
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .map(|s| s.trim().to_string())
        .unwrap_or_default()
}

fn set_xdg_default(desktop_id: &str, mimes: &[&str]) -> bool {
    let mut args = vec!["default", desktop_id];
    args.extend_from_slice(mimes);
    Command::new("xdg-mime")
        .args(&args)
        .status()
        .map(|s| s.success())
        .unwrap_or(false)
}

fn read_default_terminal() -> String {
    let cfg_path = home_dir().join(".config/snowleopard/settings.json");
    if let Ok(txt) = fs::read_to_string(&cfg_path) {
        if let Ok(v) = serde_json::from_str::<serde_json::Value>(&txt) {
            if let Some(s) = v.get("default_terminal_desktop").and_then(|x| x.as_str()) {
                if !s.is_empty() {
                    return s.to_string();
                }
            }
        }
    }
    let xdg_term = home_dir().join(".config/xdg-terminals.list");
    if let Ok(txt) = fs::read_to_string(&xdg_term) {
        for line in txt.lines() {
            let t = line.trim();
            if !t.is_empty() && !t.starts_with('#') {
                return t.to_string();
            }
        }
    }
    "kitty.desktop".to_string()
}

fn update_wayfire_command(keys: &[&str], value: &str) {
    let wf_path = home_dir().join(".config/wayfire.ini");
    let Ok(txt) = fs::read_to_string(&wf_path) else {
        return;
    };
    let mut out = Vec::new();
    let mut in_cmd = false;
    for line in txt.lines() {
        let t = line.trim();
        if t.starts_with('[') && t.ends_with(']') {
            in_cmd = t == "[command]";
            out.push(line.to_string());
            continue;
        }
        let mut replaced = false;
        if in_cmd {
            for k in keys {
                if let Some((lhs, _)) = line.split_once('=') {
                    if lhs.trim() == *k {
                        out.push(format!("{k} = {value}"));
                        replaced = true;
                        break;
                    }
                }
            }
        }
        if !replaced {
            out.push(line.to_string());
        }
    }
    let _ = fs::write(&wf_path, format!("{}\n", out.join("\n")));
}

fn save_default_terminal(desktop_id: &str, exec_bin: &str) {
    let home = home_dir();
    let xdg_term = home.join(".config/xdg-terminals.list");
    if let Some(p) = xdg_term.parent() {
        let _ = fs::create_dir_all(p);
    }
    let _ = fs::write(&xdg_term, format!("{desktop_id}\n"));

    let cfg_path = home.join(".config/snowleopard/settings.json");
    let mut val: serde_json::Value = fs::read_to_string(&cfg_path)
        .ok()
        .and_then(|s| serde_json::from_str(&s).ok())
        .unwrap_or_else(|| serde_json::json!({}));
    if let Some(obj) = val.as_object_mut() {
        obj.insert("default_terminal".to_string(), serde_json::json!(exec_bin));
        obj.insert(
            "default_terminal_desktop".to_string(),
            serde_json::json!(desktop_id),
        );
    }
    if let Ok(txt) = serde_json::to_string_pretty(&val) {
        let _ = fs::write(&cfg_path, format!("{txt}\n"));
    }

    update_wayfire_command(&["command_terminal_t", "command_terminal_ret"], exec_bin);
    let _ = Command::new("gsettings")
        .args([
            "set",
            "org.cinnamon.desktop.default-applications.terminal",
            "exec",
            exec_bin,
        ])
        .spawn();
}

struct CategorySpec {
    loc_key: &'static str,
    title: &'static str,
    desc: &'static str,
    primary_mime: &'static str,
    all_mimes: &'static [&'static str],
    is_terminal: bool,
    is_file_manager: bool,
}

const CATEGORIES: &[CategorySpec] = &[
    CategorySpec {
        loc_key: "defaults.browser",
        title: "Navegador Web",
        desc: "Links HTTP/HTTPS e arquivos HTML.",
        primary_mime: "x-scheme-handler/http",
        all_mimes: &[
            "x-scheme-handler/http",
            "x-scheme-handler/https",
            "text/html",
            "application/xhtml+xml",
        ],
        is_terminal: false,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.files",
        title: "Explorador de Arquivos",
        desc: "Pastas locais e atalho Super + E.",
        primary_mime: "inode/directory",
        all_mimes: &["inode/directory"],
        is_terminal: false,
        is_file_manager: true,
    },
    CategorySpec {
        loc_key: "defaults.terminal",
        title: "Terminal Padrão",
        desc: "Atalhos Super + T / Super + Enter e menus do sistema.",
        primary_mime: "",
        all_mimes: &[],
        is_terminal: true,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.mail",
        title: "Cliente de E-mail",
        desc: "Links mailto:.",
        primary_mime: "x-scheme-handler/mailto",
        all_mimes: &["x-scheme-handler/mailto"],
        is_terminal: false,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.editor",
        title: "Editor de Texto",
        desc: "Arquivos de texto simples (.txt, .md, logs).",
        primary_mime: "text/plain",
        all_mimes: &["text/plain"],
        is_terminal: false,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.image",
        title: "Visualizador de Imagens",
        desc: "PNG, JPEG e WebP.",
        primary_mime: "image/png",
        all_mimes: &["image/png", "image/jpeg", "image/webp"],
        is_terminal: false,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.video",
        title: "Reprodutor de Vídeo",
        desc: "MP4, MKV e WebM.",
        primary_mime: "video/mp4",
        all_mimes: &["video/mp4", "video/x-matroska", "video/webm"],
        is_terminal: false,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.audio",
        title: "Reprodutor de Música",
        desc: "MP3, FLAC e OGG.",
        primary_mime: "audio/mpeg",
        all_mimes: &["audio/mpeg", "audio/flac", "audio/ogg"],
        is_terminal: false,
        is_file_manager: false,
    },
    CategorySpec {
        loc_key: "defaults.pdf",
        title: "Leitor de PDF",
        desc: "Documentos PDF.",
        primary_mime: "application/pdf",
        all_mimes: &["application/pdf"],
        is_terminal: false,
        is_file_manager: false,
    },
];

pub fn build_defaults_page(loc: &HashMap<String, String>) -> gtk4::Box {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(loc, "defaults.title", "Aplicativos Padrão")));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);
    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "defaults.subtitle",
        "Escolha quais aplicativos o sistema abre por padrão em cada categoria.",
    )));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&title);
    pane.append(&sub);

    let apps = scan_desktop_apps();
    let status_lbl = gtk4::Label::new(None);
    status_lbl.add_css_class("status-ok");
    status_lbl.set_halign(gtk4::Align::Start);

    let card = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
    card.add_css_class("pref-card");

    for spec in CATEGORIES {
        let mut cands: Vec<AppEntry> = apps
            .iter()
            .filter(|a| {
                if spec.is_terminal {
                    a.categories.contains("terminalemulator")
                } else {
                    a.mimes.contains(&spec.primary_mime.to_ascii_lowercase())
                }
            })
            .cloned()
            .collect();

        // Keep unique by desktop_id (already unique) and handle empty lists gracefully
        let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
        let tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        tcol.set_hexpand(true);
        let lbl = gtk4::Label::new(Some(&tr_s(loc, spec.loc_key, spec.title)));
        lbl.add_css_class("card-label");
        lbl.set_halign(gtk4::Align::Start);
        let desc = gtk4::Label::new(Some(spec.desc));
        desc.add_css_class("card-desc");
        desc.set_halign(gtk4::Align::Start);
        desc.set_wrap(true);
        tcol.append(&lbl);
        tcol.append(&desc);
        row.append(&tcol);

        if cands.is_empty() {
            let none_lbl = gtk4::Label::new(Some(&tr_s(
                loc,
                "defaults.none_found",
                "Nenhum app encontrado",
            )));
            none_lbl.add_css_class("card-desc");
            none_lbl.set_valign(gtk4::Align::Center);
            row.append(&none_lbl);
            card.append(&row);
            continue;
        }

        let current_id = if spec.is_terminal {
            read_default_terminal()
        } else {
            query_xdg_default(spec.primary_mime)
        };

        // Ensure current default stays visible even if it didn't advertise the MIME explicitly
        if !current_id.is_empty() && !cands.iter().any(|a| a.desktop_id == current_id) {
            if let Some(found) = apps.iter().find(|a| a.desktop_id == current_id) {
                cands.insert(0, found.clone());
            }
        }

        let names: Vec<String> = cands.iter().map(|a| a.name.clone()).collect();
        let name_refs: Vec<&str> = names.iter().map(|s| s.as_str()).collect();
        let dd = gtk4::DropDown::from_strings(&name_refs);
        dd.set_valign(gtk4::Align::Center);
        dd.set_size_request(230, -1);

        if let Some(pos) = cands.iter().position(|a| a.desktop_id == current_id) {
            dd.set_selected(pos as u32);
        }

        let is_term = spec.is_terminal;
        let is_fm = spec.is_file_manager;
        let mimes_owned: Vec<&'static str> = spec.all_mimes.to_vec();
        let status_c = status_lbl.clone();
        let cat_title = tr_s(loc, spec.loc_key, spec.title);
        dd.connect_selected_notify(move |dropdown| {
            let idx = dropdown.selected() as usize;
            let Some(app) = cands.get(idx) else {
                return;
            };
            if is_term {
                save_default_terminal(&app.desktop_id, &app.exec_bin);
                status_c.set_text(&format!("✓ {cat_title}: {}", app.name));
            } else {
                let ok = set_xdg_default(&app.desktop_id, &mimes_owned);
                if is_fm {
                    update_wayfire_command(&["command_files"], &app.exec_bin);
                }
                if ok {
                    status_c.set_text(&format!("✓ {cat_title}: {}", app.name));
                }
            }
        });

        row.append(&dd);
        card.append(&row);
    }

    pane.append(&card);
    pane.append(&status_lbl);
    pane
}
