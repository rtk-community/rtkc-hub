//! gnss_engine::frames::rtcm : conventions, zone, 1021 (et son application), projections
//! françaises et Lambert conique conforme, grilles de géoïde (construction, MGRD, texte,
//! fichier), 1023 (résidus, interpolation).

use crate::tok::{Corpus, Rng, W};
use gnss_codec::crs::transfo::{decode_1023, encode_1021, encode_1023, GridResidual, Lcc2sp1026, Residuals1023};
use gnss_engine::frames::rtcm::*;
use gnss_engine::frames::RefFrame;
use std::io::Write;

fn h1021_out(o: &mut W, m: &gnss_codec::crs::transfo::Helmert1021) {
    o.x(m.source_name.as_bytes()).x(m.target_name.as_bytes()).t(m.system_id).t(m.utilized_msgs).t(m.plate_number);
    o.t(m.computation).t(m.height_indicator);
    for v in [
        m.validity_lat_deg, m.validity_lon_deg, m.validity_dlat_deg, m.validity_dlon_deg, m.dx_m, m.dy_m, m.dz_m, m.r1_arcsec,
        m.r2_arcsec, m.r3_arcsec, m.ds_ppm,
    ] {
        o.fc(v);
    }
    for v in [m.source_a_m, m.source_b_m, m.target_a_m, m.target_b_m] {
        o.of(v);
    }
    o.t(m.hor_quality).t(m.ver_quality);
    match encode_1021(m) {
        Ok(b) => o.x(&b),
        Err(e) => o.t("E").x(e.to_string().as_bytes()),
    };
}

fn res1023_out(o: &mut W, m: &Residuals1023) {
    o.t(m.system_id).b(m.horizontal_shift).b(m.vertical_shift);
    for v in [m.origin_lat_deg, m.origin_lon_deg, m.spacing_lat_deg, m.spacing_lon_deg, m.mean_dlat_arcsec, m.mean_dlon_arcsec, m.mean_dh_m] {
        o.fc(v);
    }
    for p in &m.points {
        o.fc(p.dlat_arcsec).fc(p.dlon_arcsec).fc(p.dh_m);
    }
    o.t(m.hor_interp).t(m.ver_interp).t(m.hor_quality).t(m.ver_quality).t(m.mjd);
}

fn coord(g: &mut Rng) -> f64 {
    match g.below(10) {
        0 => g.f64_any(),
        1 => *g.pick(&[90.0, -90.0, 180.0, -180.0, 0.0, 89.9999999]),
        _ => g.f64_in(60.0),
    }
}

/// Grille plausible (géoïde lisse) : nœud nord-ouest, pas, dimensions, valeurs.
fn rand_grid(g: &mut Rng) -> (f64, f64, f64, f64, usize, usize, Vec<f64>) {
    let lat_n = 42.0 + g.f64_in(8.0);
    let lon_o = -4.0 + g.f64_in(6.0);
    let dlat = *g.pick(&[0.05, 0.1, 0.0166666666667, 0.25, 1.0 / 60.0]);
    let dlon = *g.pick(&[0.05, 0.1, 0.0166666666667, 0.25, 1.5 / 60.0]);
    let cols = g.range_i(2, 14) as usize;
    let rows = g.range_i(2, 14) as usize;
    let (a, b, c) = (45.0 + g.f64_in(5.0), g.f64_in(3.0), g.f64_in(3.0));
    let rough = *g.pick(&[0.0, 0.01, 0.2]);
    let vals = (0..rows * cols)
        .map(|k| a + b * (k / cols) as f64 * dlat + c * (k % cols) as f64 * dlon + rough * g.f64_in(1.0))
        .collect();
    (lat_n, lon_o, dlat, dlon, cols, rows, vals)
}

fn grid_in(i: &mut W, gr: &(f64, f64, f64, f64, usize, usize, Vec<f64>)) {
    i.f(gr.0).f(gr.1).f(gr.2).f(gr.3).t(gr.4).t(gr.5).t(gr.6.len());
    for v in &gr.6 {
        i.f(*v);
    }
}

/// Requêtes d'ondulation : nœuds, bords, intérieur, dehors.
fn queries(g: &mut Rng, i: &mut W, o: &mut W, gr: &GrilleReguliere, box_: (f64, f64, f64, f64)) {
    let (lat_n, lon_o, h, w) = box_;
    let n = g.range_i(0, 12);
    i.t(n);
    for _ in 0..n {
        let (lat, lon) = match g.below(6) {
            0 => (lat_n, lon_o),
            1 => (lat_n - h, lon_o + w),
            2 => (lat_n + 1e-10, lon_o - 1e-10),
            3 => (lat_n - h - 0.5, lon_o),
            4 => (g.f64_any(), g.f64_any()),
            _ => (lat_n - h * g.f64_in(1.0).abs(), lon_o + w * g.f64_in(1.0).abs()),
        };
        i.f(lat).f(lon);
        o.of(gr.ondulation(lat, lon));
    }
}

fn grille_res(g: &mut Rng, i: &mut W, o: &mut W, r: Result<GrilleReguliere, String>, box_: (f64, f64, f64, f64)) -> Option<GrilleReguliere> {
    match r {
        Ok(gr) => {
            o.t(0);
            queries(g, i, o, &gr, box_);
            Some(gr)
        }
        Err(e) => {
            o.t("E").x(e.as_bytes());
            i.t(0);
            None
        }
    }
}

fn mgrd(gr: &(f64, f64, f64, f64, usize, usize, Vec<f64>)) -> Vec<u8> {
    let mut b = b"MGRD\x01\x00\x00\x00".to_vec();
    b.extend_from_slice(&gr.1.to_le_bytes());
    b.extend_from_slice(&gr.0.to_le_bytes());
    b.extend_from_slice(&gr.3.to_le_bytes());
    b.extend_from_slice(&gr.2.to_le_bytes());
    b.extend_from_slice(&(gr.4 as u32).to_le_bytes());
    b.extend_from_slice(&(gr.5 as u32).to_le_bytes());
    for v in &gr.6 {
        b.extend_from_slice(&(*v as f32).to_le_bytes());
    }
    b
}

fn texte(g: &mut Rng, gr: &(f64, f64, f64, f64, usize, usize, Vec<f64>)) -> String {
    let mut lines: Vec<String> = Vec::new();
    for r in 0..gr.5 {
        for c in 0..gr.4 {
            let lat = gr.0 - r as f64 * gr.2;
            let lon = gr.1 + c as f64 * gr.3;
            let Some(&v) = gr.6.get(r * gr.4 + c) else { continue };
            lines.push(match g.below(4) {
                0 => format!("{lat},{lon},{v}"),
                1 => format!("  {lat:.9}\t{lon:.9}   {v:.4}  "),
                2 => format!("{lat} , {lon}\u{3000}{v}"),
                _ => format!("{lat} {lon} {v}"),
            });
        }
    }
    // Ordre quelconque, commentaires, lignes vides.
    for k in 0..lines.len() {
        let j = g.below(lines.len() as u64) as usize;
        lines.swap(k, j);
    }
    if g.below(2) == 0 {
        lines.insert(0, "# grille d'essai é".into());
        lines.insert(g.below(lines.len() as u64) as usize, String::new());
    }
    lines.join(if g.below(4) == 0 { "\r\n" } else { "\n" })
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xF_4A3E_5);
    // Conventions et projections.
    let words = [
        "position_vector", "coordinate_frame", "Position_vector", "", "lambert93", "L93", "2154", "CC42", "cc-50", "CC 46", "cc51",
        "cc41", "3942", "3950", "39500", "cc0042", "cc+42", "Lambert-93", "é l93", "cc4é2", "39", "cc", "cc256", "cc300",
        "c c 4 7", "3946é",
    ];
    for _ in 0..400 {
        let s: String = if g.below(3) == 0 {
            (0..g.below(8)).map(|_| *g.pick(&["c", "C", "3", "9", "4", "2", "-", "é", "l", "0", "5"])).collect()
        } else {
            g.pick(&words).to_string()
        };
        let sid = g.below(256) as u8;
        let mut i = W::new();
        i.x(s.as_bytes()).t(sid);
        let mut o = W::new();
        match ConventionRotation::parse(&s) {
            Some(cv) => o.b(cv == ConventionRotation::RotationRepere),
            None => o.none(),
        };
        match ProjectionFrance::parse(&s) {
            Some(p) => {
                o.t(p.epsg());
                let l = p.lcc_1026(sid);
                o.t(l.system_id).t(l.projection_type);
                for v in [l.lat_false_origin_deg, l.lon_false_origin_deg, l.lat_sp1_deg, l.lat_sp2_deg, l.easting_false_origin_m, l.northing_false_origin_m] {
                    o.f(v);
                }
            }
            None => {
                o.none();
            }
        }
        c.case("fr_parse", &i, &o);
    }
    // Lambert conique conforme : aller, retour.
    for k in 0..1500 {
        let p = if k % 3 == 0 {
            let z = g.range_i(0, 255) as u8;
            let pr = if g.below(5) == 0 { ProjectionFrance::Lambert93 } else { ProjectionFrance::Cc(z) };
            pr.lcc_1026(1)
        } else {
            let lat0 = 30.0 + g.f64_in(30.0);
            Lcc2sp1026 {
                system_id: 0,
                projection_type: 4,
                lat_false_origin_deg: if g.below(30) == 0 { g.f64_any() } else { lat0 },
                lon_false_origin_deg: g.f64_in(20.0),
                lat_sp1_deg: lat0 + g.f64_in(3.0),
                lat_sp2_deg: if g.below(20) == 0 { lat0 } else { lat0 - g.f64_in(3.0) },
                easting_false_origin_m: g.f64_in(2e6),
                northing_false_origin_m: g.f64_in(7e6),
            }
        };
        let mut i = W::new();
        for v in [p.lat_false_origin_deg, p.lon_false_origin_deg, p.lat_sp1_deg, p.lat_sp2_deg, p.easting_false_origin_m, p.northing_false_origin_m] {
            i.f(v);
        }
        let l = Lcc::from_1026(&p);
        let mut o = W::new();
        let n = g.range_i(1, 6);
        i.t(n);
        for _ in 0..n {
            let (lat, lon) = (coord(&mut g), coord(&mut g) / 6.0);
            i.f(lat).f(lon);
            let (e, nn) = l.forward(lat, lon);
            o.fc(e).fc(nn);
            let (a, b) = l.inverse(e, nn);
            o.fc(a).fc(b);
            let (e2, n2) = (e + g.f64_in(1e5), nn + g.f64_in(1e5));
            i.f(e2).f(n2);
            let (a, b) = l.inverse(e2, n2);
            o.fc(a).fc(b);
        }
        c.case("fr_lcc", &i, &o);
    }
    // 1021 et son application ; zone.
    for _ in 0..1500 {
        let repere = if g.below(2) == 0 { RepereBase::Itrf2020 } else { RepereBase::from(RefFrame::Etrf2000) };
        let annee = match g.below(8) {
            0 => g.f64_any(),
            _ => 2000.0 + g.f64_in(40.0).abs(),
        };
        let conv = if g.below(2) == 0 { ConventionRotation::VecteurPosition } else { ConventionRotation::default() };
        let sid = g.below(256) as u8;
        let (lat, lon, d) = (coord(&mut g), coord(&mut g) * 3.0, if g.below(5) == 0 { g.f64_any() } else { MARGE_ZONE_DEG * g.f64_in(1.5).abs() });
        let zone = Zone::robuste(lat, lon, d);
        let avec = g.below(2) == 0;
        let mut i = W::new();
        i.b(repere == RepereBase::Itrf2020).f(annee).b(conv == ConventionRotation::RotationRepere).t(sid).f(lat).f(lon).f(d).b(avec);
        let mut o = W::new();
        o.fc(zone.lat_origine).fc(zone.lon_origine).fc(zone.dlat).fc(zone.dlon);
        let m = helmert_1021(repere, annee, conv, sid, zone, avec);
        h1021_out(&mut o, &m);
        let p = [4_200_000.0 + g.f64_in(3e5), 170_000.0 + g.f64_in(3e5), 4_780_000.0 + g.f64_in(3e5)];
        i.f(p[0]).f(p[1]).f(p[2]);
        for cv in [ConventionRotation::VecteurPosition, ConventionRotation::RotationRepere] {
            let q = appliquer_1021(&m, cv, &p);
            o.fc(q[0]).fc(q[1]).fc(q[2]);
        }
        c.case("fr_1021", &i, &o);
    }
    // Grilles : construction directe, MGRD, texte ; requêtes ; 1023.
    for _ in 0..2000 {
        let mut gr = rand_grid(&mut g);
        let mut i = W::new();
        let mut o = W::new();
        let how = g.below(4);
        i.t(how);
        // Altérations de la construction.
        match g.below(14) {
            0 => gr.2 = *g.pick(&[0.0, -0.1, f64::NAN, f64::INFINITY]),
            1 => gr.4 = g.below(2) as usize,
            2 => {
                gr.6.pop();
            }
            3 => {
                let k = g.below(gr.6.len() as u64) as usize;
                gr.6[k] = *g.pick(&[f64::NAN, f64::INFINITY, 1e39]);
            }
            4 => gr.0 = f64::NAN,
            _ => {}
        }
        let box_ = (gr.0, gr.1, gr.2 * (gr.5 as f64 - 1.0), gr.3 * (gr.4 as f64 - 1.0));
        let r = match how {
            0 => {
                grid_in(&mut i, &gr);
                GrilleReguliere::new(gr.0, gr.1, gr.2, gr.3, gr.4, gr.5, gr.6.clone())
            }
            1 => {
                let mut b = mgrd(&gr);
                match g.below(8) {
                    0 => b.truncate(g.below(b.len() as u64) as usize),
                    1 => b[4] = 2,
                    2 => b.push(0),
                    3 => b[44..48].copy_from_slice(&u32::MAX.to_le_bytes()),
                    _ => {}
                }
                i.x(&b);
                GrilleReguliere::parse_mgrd(&b)
            }
            2 => {
                let mut s = texte(&mut g, &gr);
                match g.below(10) {
                    0 => s.push_str("\n1 2"),
                    1 => s.push_str("\n1 2 x"),
                    2 => s = s.replacen('\n', "\n0 0 0\n", 1),
                    3 => {
                        let first = s.lines().find(|l| !l.trim().is_empty() && !l.starts_with('#')).unwrap_or("").to_string();
                        s.push('\n');
                        s.push_str(&first);
                    }
                    4 => s = s.replacen(',', " ,, ", 1),
                    _ => {}
                }
                i.x(s.as_bytes());
                GrilleReguliere::parse_texte(&s)
            }
            _ => {
                // Fichier : MGRD, texte, UTF-8 invalide, chemin absent, dossier.
                let k = g.below(5);
                let path = match k {
                    3 => "build/inexistant/grille.bin".to_string(),
                    4 => "build".to_string(),
                    _ => "build/oracle-grille.tmp".to_string(),
                };
                let content: Vec<u8> = match k {
                    0 => mgrd(&gr),
                    1 => texte(&mut g, &gr).into_bytes(),
                    2 => {
                        let mut b = texte(&mut g, &gr).into_bytes();
                        b.push(0xFF);
                        b
                    }
                    _ => Vec::new(),
                };
                i.t(k).x(&content);
                if k < 3 {
                    std::fs::write(&path, &content).expect("fichier d'essai");
                }
                GrilleReguliere::charger(std::path::Path::new(&path))
            }
        };
        let gr2 = grille_res(&mut g, &mut i, &mut o, r, box_);
        // 1023 autour d'un point de la grille.
        if let Some(gr2) = gr2 {
            let cen = (gr.0 - box_.2 * g.f64_in(1.0).abs(), gr.1 + box_.3 * g.f64_in(1.0).abs());
            let et = if g.below(3) == 0 {
                (g.f64_in(0.5), g.f64_in(0.5))
            } else {
                (ETENDUE_GRILLE_DEFAUT_DEG, ETENDUE_GRILLE_DEFAUT_DEG)
            };
            let (sid, mjd) = (g.below(300) as u8, g.below(70000) as u16);
            i.f(cen.0).f(cen.1).f(et.0).f(et.1).t(sid).t(mjd);
            match residus_1023(&gr2, cen, et, sid, mjd) {
                Ok(h) => {
                    o.t(0).fc(h.ecart_crete_m);
                    res1023_out(&mut o, &h.message);
                    let b = encode_1023(&h.message).expect("vérifié");
                    o.x(&b);
                    let back = decode_1023(&b).expect("relu");
                    let n = g.range_i(0, 6);
                    i.t(n);
                    for _ in 0..n {
                        let (la, lo) = (cen.0 + g.f64_in(et.0.abs() * 0.7), cen.1 + g.f64_in(et.1.abs() * 0.7));
                        i.f(la).f(lo);
                        o.of(dh_interpole(&back, la, lo)).of(dh_interpole(&h.message, la, lo));
                    }
                }
                Err(e) => {
                    o.t("E").x(e.to_string().as_bytes());
                    i.t(0);
                }
            }
        }
        c.case("fr_grille", &i, &o);
    }
    // Interpolation dans un 1023 quelconque ; nœuds.
    for _ in 0..500 {
        let mut m = Residuals1023 {
            system_id: 0,
            horizontal_shift: false,
            vertical_shift: true,
            origin_lat_deg: coord(&mut g),
            origin_lon_deg: coord(&mut g),
            spacing_lat_deg: if g.below(10) == 0 { g.f64_any() } else { g.f64_in(0.1) },
            spacing_lon_deg: if g.below(10) == 0 { g.f64_any() } else { g.f64_in(0.1) },
            mean_dlat_arcsec: 0.0,
            mean_dlon_arcsec: 0.0,
            mean_dh_m: g.f64_in(50.0),
            points: [GridResidual::default(); 16],
            hor_interp: 0,
            ver_interp: 0,
            hor_quality: 0,
            ver_quality: 0,
            mjd: 0,
        };
        for p in m.points.iter_mut() {
            p.dh_m = g.f64_in(0.3);
        }
        let mut i = W::new();
        i.f(m.origin_lat_deg).f(m.origin_lon_deg).f(m.spacing_lat_deg).f(m.spacing_lon_deg).f(m.mean_dh_m);
        for p in &m.points {
            i.f(p.dh_m);
        }
        let mut o = W::new();
        for k in 0..16 {
            let (a, b) = noeud_grille((m.origin_lat_deg, m.origin_lon_deg), (m.spacing_lat_deg, m.spacing_lon_deg), k);
            o.fc(a).fc(b);
        }
        let n = g.range_i(1, 8);
        i.t(n);
        for _ in 0..n {
            let (la, lo) = match g.below(4) {
                0 => {
                    let k = g.below(16) as usize;
                    noeud_grille((m.origin_lat_deg, m.origin_lon_deg), (m.spacing_lat_deg, m.spacing_lon_deg), k)
                }
                1 => (g.f64_any(), g.f64_any()),
                _ => (m.origin_lat_deg + 2.0 * g.f64_in(m.spacing_lat_deg), m.origin_lon_deg + 2.0 * g.f64_in(m.spacing_lon_deg)),
            };
            i.f(la).f(lo);
            o.of(dh_interpole(&m, la, lo));
        }
        c.case("fr_dh", &i, &o);
    }
    let _ = std::fs::remove_file("build/oracle-grille.tmp");
}
