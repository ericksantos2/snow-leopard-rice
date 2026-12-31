use gtk4::prelude::*;
use serde_json::{json, Value};
use std::cell::RefCell;
use std::collections::HashMap;
use std::fs;
use std::path::PathBuf;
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

pub fn build_widgets_page(loc: &HashMap<String, String>) -> gtk4::Box {
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 14);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(
        loc,
        "widgets.title",
        "Widgets da Central",
    )));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);

    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "widgets.subtitle",
        "Escolha quais cards aparecem na aba Hoje da Central de Notificações e ajuste a ordem.",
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
        "As alterações são aplicadas automaticamente na próxima vez que você abrir a Central de Notificações.",
    ));
    note.add_css_class("card-desc");
    note.set_halign(gtk4::Align::Start);
    note.set_wrap(true);
    pane.append(&note);
    pane.append(&status_lbl);

    pane
}
