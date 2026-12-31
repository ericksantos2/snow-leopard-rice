use gtk4::prelude::*;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::rc::Rc;

fn home_dir() -> PathBuf {
    std::env::var_os("HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("/tmp"))
}

fn autostart_dir() -> PathBuf {
    home_dir().join(".config/autostart")
}

fn tr_s(loc: &HashMap<String, String>, key: &str, fallback: &str) -> String {
    loc.get(key)
        .cloned()
        .unwrap_or_else(|| fallback.to_string())
}

#[derive(Clone, Debug)]
struct InstalledApp {
    name: String,
    exec: String,
    desktop_id: String,
}

#[derive(Clone, Debug)]
struct AutostartEntry {
    path: PathBuf,
    name: String,
    exec: String,
    enabled: bool,
}

fn strip_field_codes(raw: &str) -> String {
    raw.split_whitespace()
        .filter(|tok| {
            !matches!(
                *tok,
                "%f" | "%F" | "%u" | "%U" | "%d" | "%D" | "%n" | "%N" | "%i" | "%c" | "%k" | "%v" | "%m"
            )
        })
        .collect::<Vec<_>>()
        .join(" ")
}

fn slugify(name: &str) -> String {
    let mut out = String::new();
    for ch in name.chars() {
        if ch.is_ascii_alphanumeric() {
            out.push(ch.to_ascii_lowercase());
        } else if (ch == ' ' || ch == '-' || ch == '_') && !out.ends_with('-') && !out.is_empty() {
            out.push('-');
        }
    }
    let trimmed = out.trim_matches('-').to_string();
    if trimmed.is_empty() {
        "app".to_string()
    } else {
        trimmed
    }
}

fn parse_desktop_file(path: &Path) -> Option<(String, String, bool, bool, bool)> {
    let txt = fs::read_to_string(path).ok()?;
    let mut in_entry = false;
    let mut app_type = String::new();
    let mut no_display = false;
    let mut hidden = false;
    let mut autostart_enabled = true;
    let mut name = String::new();
    let mut name_pt_br = String::new();
    let mut name_pt = String::new();
    let mut exec = String::new();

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
        } else if let Some(v) = t.strip_prefix("X-GNOME-Autostart-enabled=") {
            autostart_enabled = !v.trim().eq_ignore_ascii_case("false");
        } else if name.is_empty() && t.starts_with("Name=") {
            name = t[5..].trim().to_string();
        } else if name_pt_br.is_empty() && t.starts_with("Name[pt_BR]=") {
            name_pt_br = t[12..].trim().to_string();
        } else if name_pt.is_empty() && t.starts_with("Name[pt]=") {
            name_pt = t[9..].trim().to_string();
        } else if exec.is_empty() && t.starts_with("Exec=") {
            exec = t[5..].trim().to_string();
        }
    }

    if !app_type.is_empty() && app_type != "Application" {
        return None;
    }
    let display_name = if !name_pt_br.is_empty() {
        name_pt_br
    } else if !name_pt.is_empty() {
        name_pt
    } else if !name.is_empty() {
        name
    } else {
        path.file_stem()?.to_string_lossy().to_string()
    };

    if exec.is_empty() {
        return None;
    }
    Some((display_name, strip_field_codes(&exec), no_display, hidden, autostart_enabled))
}

fn scan_installed_apps() -> Vec<InstalledApp> {
    let home = home_dir();
    let dirs = vec![
        home.join(".local/share/applications"),
        PathBuf::from("/usr/local/share/applications"),
        PathBuf::from("/usr/share/applications"),
        home.join(".local/share/flatpak/exports/share/applications"),
        PathBuf::from("/var/lib/flatpak/exports/share/applications"),
    ];
    let mut seen = HashSet::new();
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
            if seen.contains(fname) {
                continue;
            }
            if let Some((name, exec, no_display, hidden, _)) = parse_desktop_file(&p) {
                if no_display || hidden {
                    continue;
                }
                seen.insert(fname.to_string());
                apps.push(InstalledApp {
                    name,
                    exec,
                    desktop_id: fname.to_string(),
                });
            }
        }
    }
    apps.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    apps
}

fn scan_autostart_entries() -> Vec<AutostartEntry> {
    let dir = autostart_dir();
    let Ok(rd) = fs::read_dir(&dir) else {
        return Vec::new();
    };
    let mut entries = Vec::new();
    for ent in rd.flatten() {
        let p = ent.path();
        if p.extension().and_then(|s| s.to_str()) != Some("desktop") {
            continue;
        }
        if let Some((name, exec, _, hidden, auto_on)) = parse_desktop_file(&p) {
            entries.push(AutostartEntry {
                path: p,
                name,
                exec,
                enabled: !hidden && auto_on,
            });
        }
    }
    entries.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    entries
}

fn set_entry_enabled(path: &Path, enabled: bool) -> std::io::Result<()> {
    let txt = fs::read_to_string(path)?;
    let mut out = Vec::new();
    let mut saw_hidden = false;
    let mut saw_auto = false;
    for line in txt.lines() {
        let t = line.trim();
        if t.starts_with("Hidden=") {
            out.push(format!("Hidden={}", if enabled { "false" } else { "true" }));
            saw_hidden = true;
        } else if t.starts_with("X-GNOME-Autostart-enabled=") {
            out.push(format!(
                "X-GNOME-Autostart-enabled={}",
                if enabled { "true" } else { "false" }
            ));
            saw_auto = true;
        } else {
            out.push(line.to_string());
        }
    }
    if !saw_hidden {
        out.push(format!("Hidden={}", if enabled { "false" } else { "true" }));
    }
    if !saw_auto {
        out.push(format!(
            "X-GNOME-Autostart-enabled={}",
            if enabled { "true" } else { "false" }
        ));
    }
    fs::write(path, out.join("\n") + "\n")
}

fn create_autostart_entry(name: &str, exec: &str, preferred_id: Option<&str>) -> std::io::Result<PathBuf> {
    let dir = autostart_dir();
    fs::create_dir_all(&dir)?;
    let fname = preferred_id
        .filter(|s| s.ends_with(".desktop") && !s.contains('/'))
        .map(|s| s.to_string())
        .unwrap_or_else(|| format!("{}.desktop", slugify(name)));
    let path = dir.join(fname);
    let content = format!(
        "[Desktop Entry]\nType=Application\nName={}\nExec={}\nTerminal=false\nHidden=false\nX-GNOME-Autostart-enabled=true\n",
        name.trim(),
        exec.trim()
    );
    fs::write(&path, content)?;
    Ok(path)
}

fn rebuild_list(list_box: &gtk4::Box, status_lbl: &gtk4::Label) {
    while let Some(child) = list_box.first_child() {
        list_box.remove(&child);
    }

    let entries = scan_autostart_entries();
    if entries.is_empty() {
        let empty = gtk4::Label::new(Some(
            "Nenhum aplicativo configurado para iniciar com a sessão.",
        ));
        empty.add_css_class("card-desc");
        empty.set_halign(gtk4::Align::Start);
        empty.set_margin_start(14);
        empty.set_margin_end(14);
        empty.set_margin_top(12);
        empty.set_margin_bottom(12);
        list_box.append(&empty);
        return;
    }

    for (idx, ent) in entries.iter().enumerate() {
        if idx > 0 {
            let sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
            sep.add_css_class("card-sep");
            list_box.append(&sep);
        }
        let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
        row.add_css_class("card-row");

        let tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        tcol.set_hexpand(true);
        let name_lbl = gtk4::Label::new(Some(&ent.name));
        name_lbl.add_css_class("card-label");
        name_lbl.set_halign(gtk4::Align::Start);
        let exec_lbl = gtk4::Label::new(Some(&ent.exec));
        exec_lbl.add_css_class("card-desc");
        exec_lbl.set_halign(gtk4::Align::Start);
        exec_lbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
        tcol.append(&name_lbl);
        tcol.append(&exec_lbl);
        row.append(&tcol);

        let sw = gtk4::Switch::new();
        sw.set_active(ent.enabled);
        sw.set_valign(gtk4::Align::Center);
        let p_sw = ent.path.clone();
        let n_sw = ent.name.clone();
        let st_sw = status_lbl.clone();
        sw.connect_state_set(move |_, active| {
            if set_entry_enabled(&p_sw, active).is_ok() {
                st_sw.set_text(&format!(
                    "✓ {} {}",
                    n_sw,
                    if active { "ativado" } else { "desativado" }
                ));
            } else {
                st_sw.set_text("Erro ao atualizar item de início.");
            }
            gtk4::glib::Propagation::Proceed
        });
        row.append(&sw);

        let rm_btn = gtk4::Button::with_label("Remover");
        rm_btn.add_css_class("btn-secondary");
        rm_btn.set_valign(gtk4::Align::Center);
        let p_rm = ent.path.clone();
        let n_rm = ent.name.clone();
        let lb_c = list_box.clone();
        let st_rm = status_lbl.clone();
        rm_btn.connect_clicked(move |_| {
            if fs::remove_file(&p_rm).is_ok() {
                st_rm.set_text(&format!("✓ Removido: {}", n_rm));
                rebuild_list(&lb_c, &st_rm);
            } else {
                st_rm.set_text("Erro ao remover arquivo .desktop.");
            }
        });
        row.append(&rm_btn);

        list_box.append(&row);
    }
}

pub fn build_autostart_page(loc: &HashMap<String, String>) -> gtk4::Box {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 14);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(
        loc,
        "autostart.title",
        "Itens de Início de Sessão",
    )));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);

    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "autostart.subtitle",
        "Gerencie os aplicativos que abrem automaticamente ao iniciar a sessão (~/.config/autostart/).",
    )));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&title);
    pane.append(&sub);

    let status_lbl = gtk4::Label::new(Some(""));
    status_lbl.add_css_class("card-desc");
    status_lbl.set_halign(gtk4::Align::Start);

    // Card 1: Aplicativos já configurados
    let list_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    list_card.add_css_class("card");
    rebuild_list(&list_card, &status_lbl);
    pane.append(&list_card);

    // Card 2: Adicionar aplicativo
    let add_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    add_card.add_css_class("card");

    let apps = Rc::new(scan_installed_apps());
    let mut dd_items: Vec<String> = vec!["Personalizado...".to_string()];
    dd_items.extend(apps.iter().map(|a| a.name.clone()));
    let dd_refs: Vec<&str> = dd_items.iter().map(|s| s.as_str()).collect();

    let app_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    app_row.add_css_class("card-row");
    let app_lbl = gtk4::Label::new(Some("Aplicativo"));
    app_lbl.add_css_class("card-label");
    app_lbl.set_hexpand(true);
    app_lbl.set_halign(gtk4::Align::Start);
    let dd = gtk4::DropDown::from_strings(&dd_refs);
    dd.set_size_request(250, -1);
    app_row.append(&app_lbl);
    app_row.append(&dd);
    add_card.append(&app_row);

    let sep1 = gtk4::Separator::new(gtk4::Orientation::Horizontal);
    sep1.add_css_class("card-sep");
    add_card.append(&sep1);

    let name_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    name_row.add_css_class("card-row");
    let name_lbl = gtk4::Label::new(Some("Nome"));
    name_lbl.add_css_class("card-label");
    name_lbl.set_hexpand(true);
    name_lbl.set_halign(gtk4::Align::Start);
    let name_entry = gtk4::Entry::new();
    name_entry.set_placeholder_text(Some("Ex.: GalaxyBudsClient"));
    name_entry.set_size_request(250, -1);
    name_row.append(&name_lbl);
    name_row.append(&name_entry);
    add_card.append(&name_row);

    let sep2 = gtk4::Separator::new(gtk4::Orientation::Horizontal);
    sep2.add_css_class("card-sep");
    add_card.append(&sep2);

    let cmd_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    cmd_row.add_css_class("card-row");
    let cmd_lbl = gtk4::Label::new(Some("Comando / argumentos"));
    cmd_lbl.add_css_class("card-label");
    cmd_lbl.set_hexpand(true);
    cmd_lbl.set_halign(gtk4::Align::Start);
    let cmd_entry = gtk4::Entry::new();
    cmd_entry.set_placeholder_text(Some("Ex.: /usr/bin/galaxybudsclient /StartMinimized"));
    cmd_entry.set_size_request(250, -1);
    cmd_row.append(&cmd_lbl);
    cmd_row.append(&cmd_entry);
    add_card.append(&cmd_row);

    let sep3 = gtk4::Separator::new(gtk4::Orientation::Horizontal);
    sep3.add_css_class("card-sep");
    add_card.append(&sep3);

    let btn_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    btn_row.add_css_class("card-row");
    let hint = gtk4::Label::new(Some("Dica: você pode adicionar flags como /StartMinimized no comando."));
    hint.add_css_class("card-desc");
    hint.set_hexpand(true);
    hint.set_halign(gtk4::Align::Start);
    hint.set_wrap(true);
    let add_btn = gtk4::Button::with_label("Adicionar");
    add_btn.add_css_class("btn-primary");
    add_btn.set_valign(gtk4::Align::Center);
    btn_row.append(&hint);
    btn_row.append(&add_btn);
    add_card.append(&btn_row);

    {
        let apps_c = apps.clone();
        let ne = name_entry.clone();
        let ce = cmd_entry.clone();
        dd.connect_selected_notify(move |dropdown| {
            let idx = dropdown.selected() as usize;
            if idx == 0 {
                return;
            }
            if let Some(app) = apps_c.get(idx - 1) {
                ne.set_text(&app.name);
                ce.set_text(&app.exec);
            }
        });
    }

    {
        let apps_c = apps.clone();
        let dd_c = dd.clone();
        let ne = name_entry.clone();
        let ce = cmd_entry.clone();
        let lb_c = list_card.clone();
        let st_c = status_lbl.clone();
        add_btn.connect_clicked(move |_| {
            let name = ne.text().trim().to_string();
            let exec = ce.text().trim().to_string();
            if name.is_empty() || exec.is_empty() {
                st_c.set_text("Informe o nome e o comando do aplicativo.");
                return;
            }
            let idx = dd_c.selected() as usize;
            let pref_id = if idx > 0 {
                apps_c.get(idx - 1).map(|a| a.desktop_id.as_str())
            } else {
                None
            };
            match create_autostart_entry(&name, &exec, pref_id) {
                Ok(_) => {
                    st_c.set_text(&format!("✓ Adicionado: {}", name));
                    rebuild_list(&lb_c, &st_c);
                }
                Err(err) => {
                    st_c.set_text(&format!("Erro ao salvar: {}", err));
                }
            }
        });
    }

    pane.append(&add_card);
    pane.append(&status_lbl);
    pane
}
