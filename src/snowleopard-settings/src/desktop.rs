use gtk4::prelude::*;
use std::cell::RefCell;
use std::collections::HashMap;
use std::os::unix::net::UnixDatagram;
use std::path::PathBuf;
use std::rc::Rc;

fn tr_s<'a>(loc: &'a HashMap<String, String>, key: &'a str, fallback: &'a str) -> String {
    loc.get(key).cloned().unwrap_or_else(|| fallback.to_string())
}

pub fn send_desktop_cmd(cmd: &str) {
    let rt = std::env::var("XDG_RUNTIME_DIR")
        .unwrap_or_else(|_| format!("/run/user/{}", unsafe { libc_geteuid() }));
    let sock_path = PathBuf::from(rt).join("snowleopard-desktop.sock");
    if sock_path.exists() {
        if let Ok(sock) = UnixDatagram::unbound() {
            let _ = sock.send_to(cmd.as_bytes(), sock_path);
        }
    }
}

extern "C" {
    #[link_name = "geteuid"]
    fn libc_geteuid() -> u32;
}

pub fn build_desktop_page<S, F>(
    loc: &HashMap<String, String>,
    init_anchor: String,
    init_snap: bool,
    init_trash: bool,
    init_drives: bool,
    init_sort: String,
    on_change: F,
    _state_token: S,
) -> gtk4::Box
where
    F: Fn(&str, bool, bool, bool, &str) + 'static,
    S: 'static,
{
    let pane = gtk4::Box::new(gtk4::Orientation::Vertical, 12);
    pane.add_css_class("content-pane");

    let title = gtk4::Label::new(Some(&tr_s(loc, "desk.title", "Área de Trabalho")));
    title.add_css_class("page-title");
    title.set_halign(gtk4::Align::Start);
    let sub = gtk4::Label::new(Some(&tr_s(
        loc,
        "desk.subtitle",
        "Personalize onde novos ícones aparecem, alinhamento em grade, Lixeira e drives montados.",
    )));
    sub.add_css_class("page-subtitle");
    sub.set_halign(gtk4::Align::Start);
    sub.set_wrap(true);
    pane.append(&title);
    pane.append(&sub);

    let anchor_rc = Rc::new(RefCell::new(init_anchor));
    let snap_rc = Rc::new(RefCell::new(init_snap));
    let trash_rc = Rc::new(RefCell::new(init_trash));
    let drives_rc = Rc::new(RefCell::new(init_drives));
    let sort_rc = Rc::new(RefCell::new(init_sort));
    let on_change_rc: Rc<dyn Fn(&str, bool, bool, bool, &str)> = Rc::new(on_change);

    let emit = {
        let anchor_rc = anchor_rc.clone();
        let snap_rc = snap_rc.clone();
        let trash_rc = trash_rc.clone();
        let drives_rc = drives_rc.clone();
        let sort_rc = sort_rc.clone();
        let cb = on_change_rc.clone();
        Rc::new(move || {
            cb(
                &anchor_rc.borrow(),
                *snap_rc.borrow(),
                *trash_rc.borrow(),
                *drives_rc.borrow(),
                &sort_rc.borrow(),
            );
            send_desktop_cmd("reload");
        })
    };

    // 1. Anchor Corner Card (2x2 visual screen corner picker)
    let corner_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    corner_card.add_css_class("pref-card");
    let ct = gtk4::Label::new(Some(&tr_s(loc, "desk.anchor_title", "Posição de Novos Ícones")));
    ct.add_css_class("card-label");
    ct.set_halign(gtk4::Align::Start);
    let cd = gtk4::Label::new(Some(&tr_s(
        loc,
        "desk.anchor_desc",
        "Escolha em qual canto da tela os novos arquivos e pastas serão organizados automaticamente.",
    )));
    cd.add_css_class("card-desc");
    cd.set_halign(gtk4::Align::Start);
    cd.set_wrap(true);
    corner_card.append(&ct);
    corner_card.append(&cd);

    let corner_grid = gtk4::Grid::new();
    corner_grid.set_row_spacing(8);
    corner_grid.set_column_spacing(8);
    corner_grid.set_column_homogeneous(true);

    let corners: [(&str, String, i32, i32); 4] = [
        ("top-left", tr_s(loc, "desk.corner_tl", "↖ Superior Esquerdo"), 0, 0),
        ("top-right", tr_s(loc, "desk.corner_tr", "↗ Superior Direito"), 1, 0),
        ("bottom-left", tr_s(loc, "desk.corner_bl", "↙ Inferior Esquerdo"), 0, 1),
        ("bottom-right", tr_s(loc, "desk.corner_br", "↘ Inferior Direito"), 1, 1),
    ];
    let corner_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    let cur_anchor = anchor_rc.borrow().clone();

    for (cid, clbl, col, row) in corners {
        let b = gtk4::Button::new();
        b.add_css_class("choice-card");
        if cur_anchor == cid {
            b.add_css_class("selected");
        }
        let inner = gtk4::Box::new(gtk4::Orientation::Horizontal, 10);
        inner.set_halign(gtk4::Align::Center);

        let mini = gtk4::DrawingArea::new();
        mini.set_content_width(40);
        mini.set_content_height(26);
        let corner_key = cid.to_string();
        mini.set_draw_func(move |_, cr, w, h| {
            let cw = w as f64;
            let ch = h as f64;
            cr.set_source_rgba(0.45, 0.50, 0.60, 0.25);
            let _ = cr.rectangle(1.0, 1.0, cw - 2.0, ch - 2.0);
            let _ = cr.fill_preserve();
            cr.set_source_rgba(0.65, 0.72, 0.84, 0.65);
            cr.set_line_width(1.2);
            let _ = cr.stroke();

            // Draw 2 tiny dots representing icons in the selected corner
            let right = corner_key.ends_with("right");
            let bottom = corner_key.starts_with("bottom");
            let dx = if right { cw - 9.0 } else { 5.0 };
            let dy1 = if bottom { ch - 9.0 } else { 5.0 };
            let dy2 = if bottom { ch - 16.0 } else { 12.0 };
            cr.set_source_rgba(0.18, 0.56, 0.98, 0.96);
            let _ = cr.rectangle(dx, dy1, 4.5, 4.5);
            let _ = cr.fill();
            cr.set_source_rgba(0.32, 0.68, 1.0, 0.82);
            let _ = cr.rectangle(dx, dy2, 4.5, 4.5);
            let _ = cr.fill();
        });

        let lbl = gtk4::Label::new(Some(&clbl));
        inner.append(&mini);
        inner.append(&lbl);
        b.set_child(Some(&inner));

        let anc_c = anchor_rc.clone();
        let btns_c = corner_btns.clone();
        let emit_c = emit.clone();
        let cid_s = cid.to_string();
        b.connect_clicked(move |_| {
            *anc_c.borrow_mut() = cid_s.clone();
            for (k, btn2) in btns_c.borrow().iter() {
                if k == &cid_s {
                    btn2.add_css_class("selected");
                } else {
                    btn2.remove_css_class("selected");
                }
            }
            emit_c();
        });
        corner_grid.attach(&b, col, row, 1, 1);
        corner_btns.borrow_mut().push((cid.to_string(), b));
    }
    corner_card.append(&corner_grid);
    pane.append(&corner_card);

    // 2. Grid & Default Sort Card
    let grid_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    grid_card.add_css_class("pref-card");

    let snap_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let snap_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
    snap_txt.set_hexpand(true);
    let st_lbl = gtk4::Label::new(Some(&tr_s(loc, "desk.snap_title", "Manter ícones alinhados à grade")));
    st_lbl.add_css_class("card-label");
    st_lbl.set_halign(gtk4::Align::Start);
    let sd_lbl = gtk4::Label::new(Some(&tr_s(
        loc,
        "desk.snap_desc",
        "Quando desativado, os ícones ficam soltos exatamente onde você soltar. Você ainda pode usar “Alinhar à Grade” no botão direito.",
    )));
    sd_lbl.add_css_class("card-desc");
    sd_lbl.set_halign(gtk4::Align::Start);
    sd_lbl.set_wrap(true);
    snap_txt.append(&st_lbl);
    snap_txt.append(&sd_lbl);
    snap_row.append(&snap_txt);

    let sw_snap = gtk4::Switch::new();
    sw_snap.set_active(*snap_rc.borrow());
    sw_snap.set_valign(gtk4::Align::Center);
    let r_snap = {
        let sw_r = sw_snap.clone();
        crate::make_reset_btn(*snap_rc.borrow(), move || sw_r.set_active(true))
    };
    snap_row.append(&r_snap);
    snap_row.append(&sw_snap);
    grid_card.append(&snap_row);
    {
        let snap_c = snap_rc.clone();
        let emit_c = emit.clone();
        let rb = r_snap.clone();
        sw_snap.connect_state_set(move |_, active| {
            *snap_c.borrow_mut() = active;
            rb.set_visible(!active);
            emit_c();
            if active {
                send_desktop_cmd("cleanup");
            }
            gtk4::glib::Propagation::Proceed
        });
    }

    let sort_lbl = gtk4::Label::new(Some(&tr_s(loc, "desk.sort_title", "Ordenação Padrão")));
    sort_lbl.add_css_class("card-label");
    sort_lbl.set_halign(gtk4::Align::Start);
    grid_card.append(&sort_lbl);

    let sort_row = gtk4::FlowBox::new();
    sort_row.set_selection_mode(gtk4::SelectionMode::None);
    sort_row.set_homogeneous(true);
    sort_row.set_min_children_per_line(4);
    sort_row.set_max_children_per_line(4);
    sort_row.set_column_spacing(8);

    let sort_specs = [
        ("name", tr_s(loc, "desk.sort_name", "Nome")),
        ("type", tr_s(loc, "desk.sort_type", "Tipo")),
        ("date", tr_s(loc, "desk.sort_date", "Data")),
        ("size", tr_s(loc, "desk.sort_size", "Tamanho")),
    ];
    let sort_btns: Rc<RefCell<Vec<(String, gtk4::Button)>>> = Rc::new(RefCell::new(Vec::new()));
    let cur_sort = sort_rc.borrow().clone();
    for (sid, slbl) in sort_specs {
        let b = gtk4::Button::with_label(&slbl);
        b.add_css_class("choice-card");
        if cur_sort == sid {
            b.add_css_class("selected");
        }
        let sort_c = sort_rc.clone();
        let btns_c = sort_btns.clone();
        let emit_c = emit.clone();
        let sid_s = sid.to_string();
        b.connect_clicked(move |_| {
            *sort_c.borrow_mut() = sid_s.clone();
            for (k, b2) in btns_c.borrow().iter() {
                if k == &sid_s {
                    b2.add_css_class("selected");
                } else {
                    b2.remove_css_class("selected");
                }
            }
            emit_c();
            send_desktop_cmd(&format!("sort:{sid_s}"));
        });
        sort_row.insert(&b, -1);
        sort_btns.borrow_mut().push((sid.to_string(), b));
    }
    grid_card.append(&sort_row);

    let act_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 8);
    let btn_cleanup = gtk4::Button::with_label(&tr_s(loc, "desk.cleanup_btn", "Alinhar à Grade Agora"));
    btn_cleanup.add_css_class("sec-btn");
    btn_cleanup.connect_clicked(|_| send_desktop_cmd("cleanup"));

    let btn_rearrange = gtk4::Button::with_label(&tr_s(loc, "desk.rearrange_btn", "Reorganizar do Canto"));
    btn_rearrange.add_css_class("aqua-btn");
    {
        let sort_c = sort_rc.clone();
        btn_rearrange.connect_clicked(move |_| {
            send_desktop_cmd(&format!("sort:{}", *sort_c.borrow()));
        });
    }
    act_row.append(&btn_cleanup);
    act_row.append(&btn_rearrange);
    grid_card.append(&act_row);

    pane.append(&grid_card);

    // 3. Special Icons Card (Trash + Mounted Drives)
    let sp_card = gtk4::Box::new(gtk4::Orientation::Vertical, 10);
    sp_card.add_css_class("pref-card");
    let sph = gtk4::Label::new(Some(&tr_s(loc, "desk.items_title", "Itens do Sistema na Área de Trabalho")));
    sph.add_css_class("card-label");
    sph.set_halign(gtk4::Align::Start);
    sp_card.append(&sph);

    // Trash toggle
    let tr_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let tr_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
    tr_txt.set_hexpand(true);
    let tr_t = gtk4::Label::new(Some(&tr_s(loc, "desk.show_trash", "Mostrar Lixeira")));
    tr_t.add_css_class("card-label");
    tr_t.set_halign(gtk4::Align::Start);
    let tr_d = gtk4::Label::new(Some(&tr_s(
        loc,
        "desk.show_trash_desc",
        "Exibe o ícone da Lixeira com indicador dinâmico (vazia/cheia) e opção de esvaziar no botão direito.",
    )));
    tr_d.add_css_class("card-desc");
    tr_d.set_halign(gtk4::Align::Start);
    tr_d.set_wrap(true);
    tr_txt.append(&tr_t);
    tr_txt.append(&tr_d);
    tr_row.append(&tr_txt);

    let sw_trash = gtk4::Switch::new();
    sw_trash.set_active(*trash_rc.borrow());
    sw_trash.set_valign(gtk4::Align::Center);
    let r_trash = {
        let sw_r = sw_trash.clone();
        crate::make_reset_btn(*trash_rc.borrow(), move || sw_r.set_active(true))
    };
    tr_row.append(&r_trash);
    tr_row.append(&sw_trash);
    sp_card.append(&tr_row);
    {
        let trash_c = trash_rc.clone();
        let emit_c = emit.clone();
        let rb = r_trash.clone();
        sw_trash.connect_state_set(move |_, active| {
            *trash_c.borrow_mut() = active;
            rb.set_visible(!active);
            emit_c();
            gtk4::glib::Propagation::Proceed
        });
    }

    // Drives toggle
    let dr_row = gtk4::Box::new(gtk4::Orientation::Horizontal, 12);
    let dr_txt = gtk4::Box::new(gtk4::Orientation::Vertical, 3);
    dr_txt.set_hexpand(true);
    let dr_t = gtk4::Label::new(Some(&tr_s(loc, "desk.show_drives", "Mostrar Drives e Pendrives Montados")));
    dr_t.add_css_class("card-label");
    dr_t.set_halign(gtk4::Align::Start);
    let dr_d = gtk4::Label::new(Some(&tr_s(
        loc,
        "desk.show_drives_desc",
        "Exibe automaticamente discos externos, pendrives e partições montadas com opção de ejetar.",
    )));
    dr_d.add_css_class("card-desc");
    dr_d.set_halign(gtk4::Align::Start);
    dr_d.set_wrap(true);
    dr_txt.append(&dr_t);
    dr_txt.append(&dr_d);
    dr_row.append(&dr_txt);

    let sw_drives = gtk4::Switch::new();
    sw_drives.set_active(*drives_rc.borrow());
    sw_drives.set_valign(gtk4::Align::Center);
    let r_drives = {
        let sw_r = sw_drives.clone();
        crate::make_reset_btn(*drives_rc.borrow(), move || sw_r.set_active(true))
    };
    dr_row.append(&r_drives);
    dr_row.append(&sw_drives);
    sp_card.append(&dr_row);
    {
        let drives_c = drives_rc.clone();
        let emit_c = emit.clone();
        let rb = r_drives.clone();
        sw_drives.connect_state_set(move |_, active| {
            *drives_c.borrow_mut() = active;
            rb.set_visible(!active);
            emit_c();
            gtk4::glib::Propagation::Proceed
        });
    }

    pane.append(&sp_card);
    pane
}
