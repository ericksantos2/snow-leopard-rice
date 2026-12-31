use gtk4::prelude::*;
use serde_json::{json, Value};
use std::cell::RefCell;
use std::collections::HashMap;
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

fn widgets_dir() -> PathBuf {
    home_dir().join(".config/snowleopard/widgets")
}

fn tr_s(loc: &HashMap<String, String>, key: &str, fallback: &str) -> String {
    loc.get(key)
        .cloned()
        .unwrap_or_else(|| fallback.to_string())
}

#[derive(Clone, Debug)]
struct WidgetItem {
    id: String,
    name: String,
    subtitle: String,
    visible: bool,
}

fn read_settings_json() -> Value {
    let p = settings_path();
    fs::read_to_string(&p)
        .ok()
        .and_then(|s| serde_json::from_str::<Value>(&s).ok())
        .filter(|v| v.is_object())
        .unwrap_or_else(|| json!({}))
}

fn write_widget_prefs(items: &[WidgetItem]) -> std::io::Result<()> {
    let mut cfg = read_settings_json();
    let order: Vec<Value> = items.iter().map(|w| Value::String(w.id.clone())).collect();
    let hidden: Vec<Value> = items
        .iter()
        .filter(|w| !w.visible)
        .map(|w| Value::String(w.id.clone()))
        .collect();
    if let Some(obj) = cfg.as_object_mut() {
        obj.insert("nc_widgets_order".to_string(), Value::Array(order));
        obj.insert("nc_widgets_hidden".to_string(), Value::Array(hidden));
    }
    let p = settings_path();
    if let Some(parent) = p.parent() {
        fs::create_dir_all(parent)?;
    }
    let out = serde_json::to_string_pretty(&cfg).unwrap_or_else(|_| "{}".to_string());
    fs::write(&p, out + "\n")
}

fn load_widgets_list() -> Vec<WidgetItem> {
    let cfg = read_settings_json();
    let order: Vec<String> = cfg
        .get("nc_widgets_order")
        .and_then(|v| v.as_array())
        .map(|arr| {
            arr.iter()
                .filter_map(|v| v.as_str().map(|s| s.to_string()))
                .collect()
        })
        .unwrap_or_default();
    let hidden: Vec<String> = cfg
        .get("nc_widgets_hidden")
        .and_then(|v| v.as_array())
        .map(|arr| {
            arr.iter()
                .filter_map(|v| v.as_str().map(|s| s.to_string()))
                .collect()
        })
        .unwrap_or_default();

    let mut available: Vec<(String, String, String)> = vec![
        (
            "quick_controls".to_string(),
            "Controles Rápidos".to_string(),
            "Widget integrado".to_string(),
        ),
        (
            "system_monitor".to_string(),
            "Monitor do Sistema".to_string(),
            "Widget integrado".to_string(),
        ),
        (
            "calendar".to_string(),
            "Calendário".to_string(),
            "Widget integrado".to_string(),
        ),
    ];

    let wdir = widgets_dir();
    if let Ok(rd) = fs::read_dir(&wdir) {
        let mut ext_dirs: Vec<PathBuf> = rd
            .flatten()
            .map(|e| e.path())
            .filter(|p| p.is_dir() && p.join("manifest.json").is_file())
            .collect();
        ext_dirs.sort();
        for dir in ext_dirs {
            let Some(folder) = dir.file_name().and_then(|s| s.to_str()) else {
                continue;
            };
            let id = format!("ext:{}", folder);
            let name = fs::read_to_string(dir.join("manifest.json"))
                .ok()
                .and_then(|s| serde_json::from_str::<Value>(&s).ok())
                .and_then(|v| v.get("name").and_then(|n| n.as_str()).map(|s| s.to_string()))
                .unwrap_or_else(|| folder.to_string());
            available.push((
                id,
                name,
                format!("Externo (~/.config/snowleopard/widgets/{})", folder),
            ));
        }
    }

    let mut result: Vec<WidgetItem> = Vec::new();
    for oid in &order {
        if let Some(pos) = available.iter().position(|(id, _, _)| id == oid) {
            let (id, name, subtitle) = available.remove(pos);
            let visible = !hidden.iter().any(|h| h == &id);
            result.push(WidgetItem {
                id,
                name,
                subtitle,
                visible,
            });
        }
    }
    for (id, name, subtitle) in available {
        let visible = !hidden.iter().any(|h| h == &id);
        result.push(WidgetItem {
            id,
            name,
            subtitle,
            visible,
        });
    }
    result
}

fn rebuild_rows(
    list_box: &gtk4::Box,
    items: &Rc<RefCell<Vec<WidgetItem>>>,
    status_lbl: &gtk4::Label,
) {
    while let Some(child) = list_box.first_child() {
        list_box.remove(&child);
    }

    let snapshot = items.borrow().clone();
    let total = snapshot.len();
    for (idx, item) in snapshot.iter().enumerate() {
        if idx > 0 {
            let sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
            sep.add_css_class("card-sep");
            list_box.append(&sep);
        }

        let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        row.add_css_class("card-row");

        let tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        tcol.set_hexpand(true);
        let name_lbl = gtk4::Label::new(Some(&item.name));
        name_lbl.add_css_class("card-label");
        name_lbl.set_halign(gtk4::Align::Start);
        let sub_lbl = gtk4::Label::new(Some(&item.subtitle));
        sub_lbl.add_css_class("card-desc");
        sub_lbl.set_halign(gtk4::Align::Start);
        sub_lbl.set_ellipsize(gtk4::pango::EllipsizeMode::End);
        tcol.append(&name_lbl);
        tcol.append(&sub_lbl);
        row.append(&tcol);

        let up_btn = gtk4::Button::with_label("↑");
        up_btn.add_css_class("btn-secondary");
        up_btn.set_valign(gtk4::Align::Center);
        up_btn.set_sensitive(idx > 0);
        {
            let lb_c = list_box.clone();
            let it_c = items.clone();
            let st_c = status_lbl.clone();
            up_btn.connect_clicked(move |_| {
                {
                    let mut v = it_c.borrow_mut();
                    if idx > 0 && idx < v.len() {
                        v.swap(idx, idx - 1);
                    }
                    let _ = write_widget_prefs(&v);
                }
                st_c.set_text("✓ Ordem dos widgets atualizada.");
                rebuild_rows(&lb_c, &it_c, &st_c);
            });
        }
        row.append(&up_btn);

        let down_btn = gtk4::Button::with_label("↓");
        down_btn.add_css_class("btn-secondary");
        down_btn.set_valign(gtk4::Align::Center);
        down_btn.set_sensitive(idx + 1 < total);
        {
            let lb_c = list_box.clone();
            let it_c = items.clone();
            let st_c = status_lbl.clone();
            down_btn.connect_clicked(move |_| {
                {
                    let mut v = it_c.borrow_mut();
                    if idx + 1 < v.len() {
                        v.swap(idx, idx + 1);
                    }
                    let _ = write_widget_prefs(&v);
                }
                st_c.set_text("✓ Ordem dos widgets atualizada.");
                rebuild_rows(&lb_c, &it_c, &st_c);
            });
        }
        row.append(&down_btn);

        let sw = gtk4::Switch::new();
        sw.set_active(item.visible);
        sw.set_valign(gtk4::Align::Center);
        {
            let it_c = items.clone();
            let st_c = status_lbl.clone();
            let wid = item.id.clone();
            let wname = item.name.clone();
            sw.connect_state_set(move |_, active| {
                {
                    let mut v = it_c.borrow_mut();
                    if let Some(w) = v.iter_mut().find(|w| w.id == wid) {
                        w.visible = active;
                    }
                    let _ = write_widget_prefs(&v);
                }
                st_c.set_text(&format!(
                    "✓ {} {}",
                    wname,
                    if active { "exibido" } else { "ocultado" }
                ));
                gtk4::glib::Propagation::Proceed
            });
        }
        row.append(&sw);

        list_box.append(&row);
    }
}

fn read_tray_ignore_list() -> Vec<String> {
    let cfg = read_settings_json();
    cfg.get("tray_ignore_list")
        .and_then(|v| v.as_array())
        .map(|arr| {
            arr.iter()
                .filter_map(|v| v.as_str().map(|s| s.trim().to_string()))
                .filter(|s| !s.is_empty())
                .collect()
        })
        .unwrap_or_default()
}

fn write_tray_ignore_list(ignore: &[String]) -> std::io::Result<()> {
    let mut cfg = read_settings_json();
    if let Some(obj) = cfg.as_object_mut() {
        obj.insert(
            "tray_ignore_list".to_string(),
            Value::Array(ignore.iter().map(|s| Value::String(s.clone())).collect()),
        );
    }
    let p = settings_path();
    if let Some(parent) = p.parent() {
        fs::create_dir_all(parent)?;
    }
    let out = serde_json::to_string_pretty(&cfg).unwrap_or_else(|_| "{}".to_string());
    fs::write(&p, out + "\n")?;

    // Atualiza também ~/.config/waybar/config.jsonc e reinicia a Waybar
    let wb = home_dir().join(".config/waybar/config.jsonc");
    if let Ok(raw) = fs::read_to_string(&wb) {
        if let Ok(mut wjson) = serde_json::from_str::<Value>(&raw) {
            if let Some(tray_obj) = wjson.get_mut("tray").and_then(|v| v.as_object_mut()) {
                if ignore.is_empty() {
                    tray_obj.remove("ignore-list");
                } else {
                    tray_obj.insert(
                        "ignore-list".to_string(),
                        Value::Array(ignore.iter().map(|s| Value::String(s.clone())).collect()),
                    );
                }
                if let Ok(new_wb) = serde_json::to_string_pretty(&wjson) {
                    let _ = fs::write(&wb, new_wb + "\n");
                }
            }
        }
    }
    let restart = home_dir().join(".local/bin/snowleopard-restart-waybar");
    if restart.is_file() {
        let _ = Command::new(restart).spawn();
    }
    Ok(())
}

fn discover_active_tray_ids() -> Vec<String> {
    let mut ids: Vec<String> = Vec::new();
    let Ok(out) = Command::new("busctl").args(["--user", "list"]).output() else {
        return ids;
    };
    let text = String::from_utf8_lossy(&out.stdout);
    for line in text.lines() {
        let Some(service) = line.split_whitespace().next() else {
            continue;
        };
        if !service.starts_with("org.kde.StatusNotifierItem-") {
            continue;
        }
        let Ok(prop) = Command::new("busctl")
            .args([
                "--user",
                "get-property",
                service,
                "/StatusNotifierItem",
                "org.kde.StatusNotifierItem",
                "Id",
            ])
            .output()
        else {
            continue;
        };
        let raw = String::from_utf8_lossy(&prop.stdout);
        // Formato: s "Galaxy Buds"
        if let Some(start) = raw.find('"') {
            if let Some(end) = raw.rfind('"') {
                if end > start {
                    let id = raw[start + 1..end].trim().to_string();
                    if !id.is_empty() && !ids.contains(&id) {
                        ids.push(id);
                    }
                }
            }
        }
    }
    ids.sort_by(|a, b| a.to_lowercase().cmp(&b.to_lowercase()));
    ids
}

fn rebuild_tray_rows(
    list_box: &gtk4::Box,
    ignored: &Rc<RefCell<Vec<String>>>,
    status_lbl: &gtk4::Label,
) {
    while let Some(child) = list_box.first_child() {
        list_box.remove(&child);
    }

    let mut all_ids = discover_active_tray_ids();
    for ig in ignored.borrow().iter() {
        if !all_ids.iter().any(|x| x.eq_ignore_ascii_case(ig)) {
            all_ids.push(ig.clone());
        }
    }
    all_ids.sort_by(|a, b| a.to_lowercase().cmp(&b.to_lowercase()));

    if all_ids.is_empty() {
        let empty = gtk4::Label::new(Some("Nenhum ícone de bandeja detectado no momento."));
        empty.add_css_class("card-desc");
        empty.set_halign(gtk4::Align::Start);
        empty.set_margin_start(14);
        empty.set_margin_end(14);
        empty.set_margin_top(12);
        empty.set_margin_bottom(12);
        list_box.append(&empty);
        return;
    }

    for (idx, id) in all_ids.iter().enumerate() {
        if idx > 0 {
            let sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
            sep.add_css_class("card-sep");
            list_box.append(&sep);
        }
        let is_hidden = ignored
            .borrow()
            .iter()
            .any(|x| x.eq_ignore_ascii_case(id));

        let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        row.add_css_class("card-row");

        let tcol = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
        tcol.set_hexpand(true);
        let name_lbl = gtk4::Label::new(Some(id));
        name_lbl.add_css_class("card-label");
        name_lbl.set_halign(gtk4::Align::Start);
        let sub_lbl = gtk4::Label::new(Some(if is_hidden { "Oculto na Waybar" } else { "Visível na Waybar" }));
        sub_lbl.add_css_class("card-desc");
        sub_lbl.set_halign(gtk4::Align::Start);
        tcol.append(&name_lbl);
        tcol.append(&sub_lbl);
        row.append(&tcol);

        let sw = gtk4::Switch::new();
        sw.set_active(!is_hidden);
        sw.set_valign(gtk4::Align::Center);
        {
            let ig_c = ignored.clone();
            let id_c = id.clone();
            let st_c = status_lbl.clone();
            let sub_c = sub_lbl.clone();
            sw.connect_state_set(move |_, visible| {
                {
                    let mut v = ig_c.borrow_mut();
                    v.retain(|x| !x.eq_ignore_ascii_case(&id_c));
                    if !visible {
                        v.push(id_c.clone());
                    }
                    let _ = write_tray_ignore_list(&v);
                }
                sub_c.set_text(if visible { "Visível na Waybar" } else { "Oculto na Waybar" });
                st_c.set_text(&format!(
                    "✓ Ícone \"{}\" {} na Waybar.",
                    id_c,
                    if visible { "exibido" } else { "ocultado" }
                ));
                gtk4::glib::Propagation::Proceed
            });
        }
        row.append(&sw);
        list_box.append(&row);
    }
}

pub fn build_widgets_page(loc: &HashMap<String, String>) -> gtk4::Box {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 14);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(
        loc,
        "widgets.title",
        "Widgets & Bandeja",
    )));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);

    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "widgets.subtitle",
        "Escolha quais cards aparecem na aba Hoje, ajuste a ordem e oculte ícones da bandeja da Waybar.",
    )));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&title);
    pane.append(&sub);

    let status_lbl = gtk4::Label::new(Some(""));
    status_lbl.add_css_class("card-desc");
    status_lbl.set_halign(gtk4::Align::Start);

    let card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    card.add_css_class("card");

    let items = Rc::new(RefCell::new(load_widgets_list()));
    rebuild_rows(&card, &items, &status_lbl);

    pane.append(&card);

    let note = gtk4::Label::new(Some(
        "As alterações nos cards são aplicadas na próxima vez que você abrir a Central de Notificações.",
    ));
    note.add_css_class("card-desc");
    note.set_halign(gtk4::Align::Start);
    note.set_wrap(true);
    pane.append(&note);

    // Seção: Ícones da Bandeja (Tray)
    let tray_title = gtk4::Label::new(Some("Ícones da Bandeja (Waybar)"));
    tray_title.add_css_class("section-title");
    tray_title.set_halign(gtk4::Align::Start);
    tray_title.set_margin_top(6);
    pane.append(&tray_title);

    let ignored = Rc::new(RefCell::new(read_tray_ignore_list()));
    let tray_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    tray_card.add_css_class("card");
    rebuild_tray_rows(&tray_card, &ignored, &status_lbl);
    pane.append(&tray_card);

    let add_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
    add_card.add_css_class("card");
    let add_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    add_row.add_css_class("card-row");
    let id_entry = gtk4::Entry::new();
    id_entry.set_placeholder_text(Some("Nome/ID do ícone (ex.: Galaxy Buds)"));
    id_entry.set_hexpand(true);
    let hide_btn = gtk4::Button::with_label("Ocultar");
    hide_btn.add_css_class("btn-primary");
    hide_btn.set_valign(gtk4::Align::Center);
    {
        let ig_c = ignored.clone();
        let tc_c = tray_card.clone();
        let st_c = status_lbl.clone();
        let en_c = id_entry.clone();
        hide_btn.connect_clicked(move |_| {
            let val = en_c.text().trim().to_string();
            if val.is_empty() {
                return;
            }
            {
                let mut v = ig_c.borrow_mut();
                if !v.iter().any(|x| x.eq_ignore_ascii_case(&val)) {
                    v.push(val.clone());
                }
                let _ = write_tray_ignore_list(&v);
            }
            en_c.set_text("");
            st_c.set_text(&format!("✓ Ícone \"{}\" ocultado na Waybar.", val));
            rebuild_tray_rows(&tc_c, &ig_c, &st_c);
        });
    }
    add_row.append(&id_entry);
    add_row.append(&hide_btn);
    add_card.append(&add_row);
    pane.append(&add_card);

    // Seção: Configuração do Clima (se o widget weather estiver instalado)
    let weather_dir = widgets_dir().join("weather");
    if weather_dir.is_dir() {
        let w_title = gtk4::Label::new(Some("Clima"));
        w_title.add_css_class("section-title");
        w_title.set_halign(gtk4::Align::Start);
        w_title.set_margin_top(6);
        pane.append(&w_title);

        let w_cfg_path = weather_dir.join("config.json");
        let cur_city = fs::read_to_string(&w_cfg_path)
            .ok()
            .and_then(|s| serde_json::from_str::<Value>(&s).ok())
            .and_then(|v| v.get("city").and_then(|c| c.as_str()).map(|s| s.to_string()))
            .unwrap_or_default();

        let w_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        w_card.add_css_class("card");
        let w_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        w_row.add_css_class("card-row");
        let city_entry = gtk4::Entry::new();
        city_entry.set_placeholder_text(Some("Cidade fixa (vazio = automático por IP)"));
        city_entry.set_text(&cur_city);
        city_entry.set_hexpand(true);
        let save_city_btn = gtk4::Button::with_label("Salvar");
        save_city_btn.add_css_class("btn-primary");
        save_city_btn.set_valign(gtk4::Align::Center);
        {
            let ce = city_entry.clone();
            let st_c = status_lbl.clone();
            let w_ctl = weather_dir.join("weather-ctl.py");
            save_city_btn.connect_clicked(move |_| {
                let city = ce.text().trim().to_string();
                let res = if city.is_empty() {
                    if w_cfg_path.exists() {
                        fs::remove_file(&w_cfg_path)
                    } else {
                        Ok(())
                    }
                } else {
                    fs::write(
                        &w_cfg_path,
                        serde_json::to_string_pretty(&json!({ "city": city }))
                            .unwrap_or_default()
                            + "\n",
                    )
                };
                if res.is_ok() {
                    if w_ctl.is_file() {
                        let _ = Command::new("python3").arg(&w_ctl).arg("refresh").spawn();
                    }
                    st_c.set_text(&if city.is_empty() {
                        "✓ Clima definido para localização automática.".to_string()
                    } else {
                        format!("✓ Cidade do clima salva: {}", city)
                    });
                } else {
                    st_c.set_text("Erro ao salvar configuração do clima.");
                }
            });
        }
        w_row.append(&city_entry);
        w_row.append(&save_city_btn);
        w_card.append(&w_row);
        pane.append(&w_card);
    }

    // Seção: Playlists do Spotify (se o widget spotify-playlists estiver instalado)
    let sp_dir = widgets_dir().join("spotify-playlists");
    if sp_dir.is_dir() {
        let sp_title = gtk4::Label::new(Some("Playlists do Spotify"));
        sp_title.add_css_class("section-title");
        sp_title.set_halign(gtk4::Align::Start);
        sp_title.set_margin_top(6);
        pane.append(&sp_title);

        let sp_file = sp_dir.join("playlists.json");
        let sp_list = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        sp_list.add_css_class("card");

        fn load_sp_playlists(path: &PathBuf) -> Vec<(String, String)> {
            fs::read_to_string(path)
                .ok()
                .and_then(|s| serde_json::from_str::<Value>(&s).ok())
                .and_then(|v| v.as_array().cloned())
                .map(|arr| {
                    arr.into_iter()
                        .filter_map(|e| {
                            let name = e.get("name")?.as_str()?.trim().to_string();
                            let url = e
                                .get("url")
                                .or_else(|| e.get("uri"))?
                                .as_str()?
                                .trim()
                                .to_string();
                            if name.is_empty() || url.is_empty() {
                                None
                            } else {
                                Some((name, url))
                            }
                        })
                        .collect()
                })
                .unwrap_or_default()
        }

        fn save_sp_playlists(path: &PathBuf, list: &[(String, String)]) -> std::io::Result<()> {
            let arr: Vec<Value> = list
                .iter()
                .map(|(n, u)| json!({ "name": n, "url": u }))
                .collect();
            fs::write(
                path,
                serde_json::to_string_pretty(&Value::Array(arr)).unwrap_or_default() + "\n",
            )
        }

        fn rebuild_sp_rows(
            lb: &gtk4::Box,
            data: &Rc<RefCell<Vec<(String, String)>>>,
            file: &PathBuf,
            st: &gtk4::Label,
        ) {
            while let Some(c) = lb.first_child() {
                lb.remove(&c);
            }
            let snap = data.borrow().clone();
            if snap.is_empty() {
                let em = gtk4::Label::new(Some("Nenhuma playlist adicionada ainda."));
                em.add_css_class("card-desc");
                em.set_halign(gtk4::Align::Start);
                em.set_margin_start(14);
                em.set_margin_end(14);
                em.set_margin_top(12);
                em.set_margin_bottom(12);
                lb.append(&em);
                return;
            }
            for (idx, (name, url)) in snap.iter().enumerate() {
                if idx > 0 {
                    let sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
                    sep.add_css_class("card-sep");
                    lb.append(&sep);
                }
                let row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
                row.add_css_class("card-row");
                let col = gtk4::Box::new(gtk4::Orientation::Vertical, 2);
                col.set_hexpand(true);
                let nl = gtk4::Label::new(Some(name));
                nl.add_css_class("card-label");
                nl.set_halign(gtk4::Align::Start);
                let ul = gtk4::Label::new(Some(url));
                ul.add_css_class("card-desc");
                ul.set_halign(gtk4::Align::Start);
                ul.set_ellipsize(gtk4::pango::EllipsizeMode::End);
                col.append(&nl);
                col.append(&ul);
                row.append(&col);

                let rm = gtk4::Button::with_label("Remover");
                rm.add_css_class("btn-secondary");
                rm.set_valign(gtk4::Align::Center);
                let lb_c = lb.clone();
                let d_c = data.clone();
                let f_c = file.clone();
                let st_c = st.clone();
                let nm_c = name.clone();
                rm.connect_clicked(move |_| {
                    {
                        let mut v = d_c.borrow_mut();
                        if idx < v.len() {
                            v.remove(idx);
                        }
                        let _ = save_sp_playlists(&f_c, &v);
                    }
                    st_c.set_text(&format!("✓ Playlist removida: {}", nm_c));
                    rebuild_sp_rows(&lb_c, &d_c, &f_c, &st_c);
                });
                row.append(&rm);
                lb.append(&row);
            }
        }

        let sp_data = Rc::new(RefCell::new(load_sp_playlists(&sp_file)));
        rebuild_sp_rows(&sp_list, &sp_data, &sp_file, &status_lbl);
        pane.append(&sp_list);

        let sp_add_card = gtk4::Box::new(gtk4::Orientation::Vertical, 0);
        sp_add_card.add_css_class("card");
        let sp_name_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        sp_name_row.add_css_class("card-row");
        let sp_name_entry = gtk4::Entry::new();
        sp_name_entry.set_placeholder_text(Some("Nome da playlist (ex.: Treino)"));
        sp_name_entry.set_hexpand(true);
        sp_name_row.append(&sp_name_entry);
        sp_add_card.append(&sp_name_row);

        let sp_sep = gtk4::Separator::new(gtk4::Orientation::Horizontal);
        sp_sep.add_css_class("card-sep");
        sp_add_card.append(&sp_sep);

        let sp_url_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
        sp_url_row.add_css_class("card-row");
        let sp_url_entry = gtk4::Entry::new();
        sp_url_entry.set_placeholder_text(Some("Link ou URI (https://open.spotify.com/playlist/...)"));
        sp_url_entry.set_hexpand(true);
        let sp_add_btn = gtk4::Button::with_label("Adicionar");
        sp_add_btn.add_css_class("btn-primary");
        sp_add_btn.set_valign(gtk4::Align::Center);
        {
            let lb_c = sp_list.clone();
            let d_c = sp_data.clone();
            let f_c = sp_file.clone();
            let st_c = status_lbl.clone();
            let ne = sp_name_entry.clone();
            let ue = sp_url_entry.clone();
            sp_add_btn.connect_clicked(move |_| {
                let name = ne.text().trim().to_string();
                let url = ue.text().trim().to_string();
                if name.is_empty() || url.is_empty() {
                    st_c.set_text("Informe o nome e o link/URI da playlist.");
                    return;
                }
                {
                    let mut v = d_c.borrow_mut();
                    v.push((name.clone(), url));
                    let _ = save_sp_playlists(&f_c, &v);
                }
                ne.set_text("");
                ue.set_text("");
                st_c.set_text(&format!("✓ Playlist adicionada: {}", name));
                rebuild_sp_rows(&lb_c, &d_c, &f_c, &st_c);
            });
        }
        sp_url_row.append(&sp_url_entry);
        sp_url_row.append(&sp_add_btn);
        sp_add_card.append(&sp_url_row);
        pane.append(&sp_add_card);
    }

    pane.append(&status_lbl);

    pane
}
