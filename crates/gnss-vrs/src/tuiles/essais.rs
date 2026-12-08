//! Essais du mode tuiles sur le triangle simulé du crate (trois bases à ~52 km, déjà fixé).

use std::sync::Arc;

use gnss_codec::bits::BitReader;
use gnss_codec::station::{decode_1005, decode_1033};
use gnss_codec::Framer;
use gnss_engine::bases::{ReglagesBases, SurveillanceBases, Variation};
use gnss_engine::models::{norm, sub, Geodetic, V3};
use gnss_engine::netrtk::{ClosureFailure, Stage};
use gnss_engine::obs::EpochObs;
use gnss_engine::sat::{Sat, Sys};
use gnss_engine::time::Epoch;

use super::*;
use crate::service::{reseau_triangle, Exemple};
use crate::temoin::{self, Constat, ReglagesTemoin};
use crate::{juger, Decision, Demande, Methode};

/// Réglages sans contrôle de pente : le flux de la tuile à toute distance.
fn sans_pente() -> Reglages {
    Reglages {
        ecart_max_m: None,
        ..Reglages::default()
    }
}

fn exemple() -> Exemple {
    reseau_triangle().expect("triangle servable")
}

/// Pavage centré sur le barycentre des trois bases.
fn pavage(ex: &Exemple, rayon_km: f64) -> Pavage {
    let m: Vec<V3> = ex.memoire.core.stations.iter().map(|s| s.marker).collect();
    let c = [
        (m[0][0] + m[1][0] + m[2][0]) / 3.0,
        (m[0][1] + m[1][1] + m[2][1]) / 3.0,
        (m[0][2] + m[1][2] + m[2][2]) / 3.0,
    ];
    Pavage::nouveau(Geodetic::from_ecef(&c), rayon_km * 1e3).expect("pavage")
}

fn reseau(ex: &Exemple) -> (Vec<Option<&EpochObs>>, Epoch) {
    let bases: Vec<Option<&EpochObs>> = ex.memoire.bases.iter().map(|b| b.as_ref()).collect();
    let t = bases.iter().flatten().next().expect("une base").t;
    (bases, t)
}

/// Un point du plan du pavage, à la hauteur des bases.
fn point(p: &Pavage, est: f64, nord: f64) -> V3 {
    // Le centre ECEF d'une tuile fictive : on passe par le centre de la tuile (0, 0) décalé.
    let c = p.centre(Tuile::new(0, 0), 150.0);
    let g = Geodetic::from_ecef(&c);
    let brut = gnss_engine::models::add(&c, &g.from_enu(&[est, nord, 0.0]));
    let mut gb = Geodetic::from_ecef(&brut);
    gb.h = 150.0;
    gb.to_ecef()
}

/// Une tuile voisine de (0, 0) dont le centre est dans le triangle, et une dont le centre est
/// dehors (le triangle a un rayon inscrit de 15 km, les centres voisins sont à 17,3 km).
fn voisines_dedans_dehors(ex: &Exemple, p: &Pavage) -> (Tuile, Tuile) {
    let mut s = ServiceTuiles::nouveau(*p, Reglages::default(), &ex.memoire.core).expect("svc");
    let mut dedans = None;
    let mut dehors = None;
    for (k, v) in Tuile::new(0, 0).voisines().into_iter().enumerate() {
        let c = p.centre(v, 150.0);
        s.position(100 + k as u64, c);
        let dans = s.abonne(100 + k as u64).and_then(|a| a.triangle).is_some();
        if dans && dedans.is_none() {
            dedans = Some(v);
        }
        if !dans && dehors.is_none() {
            dehors = Some(v);
        }
    }
    (
        dedans.expect("une voisine dedans"),
        dehors.expect("une voisine dehors"),
    )
}

fn trames(octets: &[u8]) -> Vec<Vec<u8>> {
    let mut f = Framer::new();
    f.push(octets);
    let mut out = Vec::new();
    while let Some(t) = f.next_frame() {
        out.push(t.payload().to_vec());
    }
    out
}

fn type_de(charge: &[u8]) -> u16 {
    ((u16::from(charge[0]) << 4) | (u16::from(charge[1]) >> 4)) & 0x0FFF
}

/// Nom d'antenne et identifiant d'un 1008.
fn lire_1008(charge: &[u8]) -> Option<(u16, String, u8, String)> {
    let mut r = BitReader::new(charge);
    if r.u(12)? != 1008 {
        return None;
    }
    let id = r.u(12)? as u16;
    let n = r.u(8)? as usize;
    let nom = String::from_utf8(r.bytes(n)?).ok()?;
    let montage = r.u(8)? as u8;
    let m = r.u(8)? as usize;
    let serie = String::from_utf8(r.bytes(m)?).ok()?;
    Some((id, nom, montage, serie))
}

#[test]
fn un_flux_par_tuile_partage_par_tous_ses_rovers() {
    let ex = exemple();
    let p = pavage(&ex, 10.0);
    let (dedans, _) = voisines_dedans_dehors(&ex, &p);
    let mut s = ServiceTuiles::nouveau(p, sans_pente(), &ex.memoire.core).expect("svc");
    // Trois rovers dans la tuile (0, 0), deux dans une voisine dans le triangle.
    for (id, (e, n)) in [
        (1, (0.0, 0.0)),
        (2, (2_000.0, 1_000.0)),
        (3, (-3_000.0, -4_000.0)),
    ] {
        s.position(id, point(&p, e, n));
    }
    let (ve, vn) = p.centre_plan(dedans);
    // Un peu vers le centre du triangle : dans la tuile, et dans le maillage.
    s.position(4, point(&p, 0.97 * ve, 0.97 * vn));
    s.position(5, point(&p, 0.94 * ve, 0.94 * vn));
    assert_eq!(s.tuiles().count(), 2);
    assert_eq!(s.flux(Tuile::new(0, 0)).map(Flux::abonnes), Some(3));

    let (bases, t) = reseau(&ex);
    let r = Reseau {
        core: &ex.memoire.core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    let envois = s.epoque(&r, &Gardes::default());
    // Deux synthèses pour cinq rovers.
    assert_eq!(s.syntheses, 2);
    let octets = |id: u64| match &envois[&id] {
        Envoi::Tuile { octets, .. } => Arc::clone(octets),
        autre => panic!("rover {id} : {autre:?}"),
    };
    assert!(Arc::ptr_eq(&octets(1), &octets(2)));
    assert!(Arc::ptr_eq(&octets(1), &octets(3)));
    assert!(Arc::ptr_eq(&octets(4), &octets(5)));
    assert!(!Arc::ptr_eq(&octets(1), &octets(4)));
    for id in 1..=5 {
        let Envoi::Tuile {
            tuile,
            station_id,
            entete,
            ..
        } = &envois[&id]
        else {
            panic!("rover {id}");
        };
        assert_eq!(*station_id, tuile.identifiant());
        // Tous viennent d'arriver : ils reçoivent l'en-tête.
        assert!(entete.is_some());
    }
    // Époque suivante (même instant, pour l'essai) : plus d'en-tête, messages de station pas
    // encore dus, une synthèse de plus par tuile.
    let envois = s.epoque(&r, &Gardes::default());
    assert_eq!(s.syntheses, 4);
    let Envoi::Tuile { entete, octets, .. } = &envois[&2] else {
        panic!("rover 2");
    };
    assert!(entete.is_none());
    assert!(trames(octets).iter().all(|c| type_de(c) > 1070));
    // Un rover qui part ferme la tuile s'il était le dernier.
    s.retirer(4);
    s.retirer(5);
    assert_eq!(s.tuiles().count(), 1);
}

#[test]
fn la_sortie_suit_la_convention_centipede() {
    let ex = exemple();
    let p = pavage(&ex, 10.0);
    let mut s = ServiceTuiles::nouveau(p, sans_pente(), &ex.memoire.core).expect("svc");
    s.position(1, point(&p, 1_000.0, -2_000.0));
    let (bases, t) = reseau(&ex);
    let r = Reseau {
        core: &ex.memoire.core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    let envois = s.epoque(&r, &Gardes::default());
    let Envoi::Tuile {
        station_id,
        entete,
        octets,
        tuile,
    } = &envois[&1]
    else {
        panic!("rover non servi");
    };
    let entete = entete.as_ref().expect("en-tête à l'arrivée");
    let tout: Vec<u8> = entete.iter().chain(octets.iter()).copied().collect();
    let charges = trames(&tout);
    let types: Vec<u16> = charges.iter().map(|c| type_de(c)).collect();
    // En-tête d'arrivée, puis messages de station dus à la première époque, puis MSM7.
    assert_eq!(&types[..4], &[1005, 1006, 1033, 1008], "{types:?}");
    assert_eq!(&types[4..8], &[1005, 1006, 1033, 1008], "{types:?}");
    assert!(types.contains(&1077) && types.contains(&1097), "{types:?}");
    let p1005 = decode_1005(&charges[0]).expect("1005");
    let p1006 = decode_1005(&charges[1]).expect("1006");
    assert_eq!(p1005.station_id, *station_id);
    assert_eq!(p1006.station_id, *station_id);
    assert!(p1005.non_physical);
    assert!(p1005.antenna_height.is_none());
    assert_eq!(p1006.antenna_height, Some(0.0));
    // 1005 et 1006 identiques (même position, au dixième de millimètre de la trame).
    assert_eq!((p1005.x, p1005.y, p1005.z), (p1006.x, p1006.y, p1006.z));
    let centre = s.flux(*tuile).expect("flux").centre;
    let annonce = [p1005.x, p1005.y, p1005.z];
    assert!(norm(&sub(&annonce, &centre)) < 1e-3);
    // Hauteur : celle des bases (150 m), interpolée au centre.
    assert!((Geodetic::from_ecef(&centre).h - 150.0).abs() < 0.5);
    let i1033 = decode_1033(&charges[2]).expect("1033");
    let (id1008, nom1008, montage, serie) = lire_1008(&charges[3]).expect("1008");
    assert_eq!(i1033.antenna, ANTENNE_NULLE);
    assert_eq!(nom1008, ANTENNE_NULLE);
    assert_eq!(ANTENNE_NULLE.len(), 20);
    assert_eq!(ANTENNE_NULLE.trim_end(), "ADVNULLANTENNA  NONE");
    assert_eq!((i1033.antenna_setup_id, montage), (0, 0));
    assert!(i1033.antenna_serial.is_empty() && serie.is_empty());
    assert_eq!((i1033.station_id, id1008), (*station_id, *station_id));
    // Les MSM7 portent l'identifiant de la tuile.
    for c in &charges[8..] {
        let mut r = BitReader::new(c);
        r.u(12);
        assert_eq!(r.u(12), Some(u64::from(*station_id)));
    }
}

/// La station virtuelle d'une tuile est exactement celle que fabrique le mode VRS au centre.
#[test]
fn la_tuile_est_la_station_virtuelle_du_mode_vrs_a_son_centre() {
    let ex = exemple();
    let p = pavage(&ex, 15.0);
    let mut s = ServiceTuiles::nouveau(p, sans_pente(), &ex.memoire.core).expect("svc");
    s.position(7, point(&p, 4_000.0, 6_000.0));
    let (bases, t) = reseau(&ex);
    let r = Reseau {
        core: &ex.memoire.core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    s.epoque(&r, &Gardes::default());
    let f = s.flux(Tuile::new(0, 0)).expect("flux");
    let tuile = f.derniere.as_ref().expect("servie");
    let centre = f.centre;
    let (est, nord) = ex.memoire.plan.projeter(&centre);
    let vrs = juger(
        &ex.memoire.core,
        &ex.memoire.epoch,
        &Demande {
            nav: &ex.memoire.nav,
            coords: &ex.memoire.coords,
            est_m: est,
            nord_m: nord,
            position: centre,
            bases: &bases,
            station_id: f.station_id,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        },
    );
    let Some(Decision::Sert(v)) = vrs else {
        panic!("le mode VRS refuse le centre");
    };
    assert_eq!(&v.epoch, tuile);
}

#[test]
fn hors_du_reseau_le_rover_est_renvoye_vers_la_base_la_plus_proche() {
    let ex = exemple();
    let p = pavage(&ex, 10.0);
    let (_, dehors) = voisines_dedans_dehors(&ex, &p);
    let mut s = ServiceTuiles::nouveau(p, Reglages::default(), &ex.memoire.core).expect("svc");
    // Centre de la tuile hors du triangle, rover à son centre.
    let c = p.centre(dehors, 150.0);
    s.position(9, c);
    // Loin de tout : 80 km au-delà.
    let (ce, cn) = p.centre_plan(dehors);
    let loin = point(&p, ce * 5.0, cn * 5.0);
    s.position(10, loin);
    let (bases, t) = reseau(&ex);
    let r = Reseau {
        core: &ex.memoire.core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    let envois = s.epoque(&r, &Gardes::default());
    for (id, ou) in [(9, c), (10, loin)] {
        let Envoi::Repli { base, refus } = &envois[&id] else {
            panic!("rover {id} servi hors du réseau");
        };
        assert_eq!(*refus, Refus::Hors);
        assert_eq!(refus.regle(), "HORS");
        let proche = (0..3)
            .min_by(|a, b| {
                let m = &ex.memoire.core.stations;
                norm(&sub(&m[*a].marker, &ou)).total_cmp(&norm(&sub(&m[*b].marker, &ou)))
            })
            .expect("trois bases");
        assert_eq!(*base, Some(proche));
    }
    assert_eq!(s.syntheses, 0);
}

#[test]
fn un_triangle_ouvert_une_base_de_cote_ou_un_temoin_retirent_la_tuile() {
    let ex = exemple();
    let p = pavage(&ex, 10.0);
    let (bases, t) = reseau(&ex);
    let essai = |epoch: &gnss_engine::netrtk::NetEpoch, gardes: &Gardes<'_>| {
        let mut s = ServiceTuiles::nouveau(p, Reglages::default(), &ex.memoire.core).expect("s");
        s.position(1, point(&p, 0.0, 0.0));
        let r = Reseau {
            core: &ex.memoire.core,
            epoch,
            nav: &ex.memoire.nav,
            bases: &bases,
            t,
        };
        match &s.epoque(&r, gardes)[&1] {
            Envoi::Repli { refus, base } => {
                assert!(base.is_some());
                Some(*refus)
            }
            Envoi::Tuile { .. } => None,
            Envoi::Personnelle { .. } => panic!("au centre, pas de station personnelle"),
        }
    };
    assert_eq!(essai(&ex.memoire.epoch, &Gardes::default()), None);

    // Fermeture en échec sur le seul triangle.
    let mut ouvert = ex.memoire.epoch.clone();
    ouvert.failures.push(ClosureFailure {
        triangle: 0,
        sat: Sat::new(Sys::Gps, 5),
        stage: Stage::NarrowLane,
        misclosure: 1,
    });
    assert_eq!(essai(&ouvert, &Gardes::default()), Some(Refus::Ouvert));

    // Base 0 mise de côté (même scénario que l'essai du mode VRS : un saut de 20 cm).
    let reperes: Vec<V3> = ex.memoire.core.stations.iter().map(|s| s.marker).collect();
    let liens: Vec<(usize, usize, usize)> = ex
        .memoire
        .core
        .links
        .iter()
        .enumerate()
        .map(|(i, l)| (i, l.a, l.b))
        .collect();
    let mut sb = SurveillanceBases::new(
        3,
        ReglagesBases {
            liaisons_min: 2,
            ..ReglagesBases::default()
        },
    );
    for k in 0..12 {
        let saut = if k == 5 { 0.20 } else { 0.0 };
        let v: Vec<Variation> = liens
            .iter()
            .map(|&(lien, a, b)| Variation {
                lien,
                a,
                b,
                d_m: Some([
                    0.0,
                    0.0,
                    if b == 0 {
                        saut
                    } else if a == 0 {
                        -saut
                    } else {
                        0.0
                    },
                ]),
            })
            .collect();
        sb.avancer(Epoch::new(k * 30, 0.0), &v, &reperes);
    }
    assert!(sb.ecartee(0));
    let g = Gardes {
        bases: Some(&sb),
        temoin: None,
    };
    assert_eq!(essai(&ex.memoire.epoch, &g), Some(Refus::Base));

    // Zone retirée par le témoin : trois fixations fausses sur les dix dernières.
    let mut garde = temoin::Garde::new(ReglagesTemoin::default());
    for k in 0..10 {
        garde.noter(
            0,
            &Constat {
                t: Epoch::new(k * 30, 0.0),
                fixe: true,
                est_m: if k % 3 == 0 { 0.30 } else { 0.0 },
                nord_m: 0.0,
                haut_m: 0.0,
            },
        );
    }
    assert!(garde.retiree(0));
    let g = Gardes {
        bases: None,
        temoin: Some(&garde),
    };
    assert_eq!(essai(&ex.memoire.epoch, &g), Some(Refus::Temoin));
}

#[test]
fn changement_de_tuile_avec_marge_pour_un_rover_qui_roule() {
    let ex = exemple();
    let p = pavage(&ex, 10.0);
    let reglages = Reglages {
        marge_m: 1_000.0,
        ..Reglages::default()
    };
    let mut s = ServiceTuiles::nouveau(p, reglages, &ex.memoire.core).expect("svc");
    // Vers l'est, à 15 m/s, du centre de (0, 0) jusqu'au-delà du bord avec la voisine (1, 0).
    let bord = p.apotheme_m();
    let mut changements = Vec::new();
    let mut x = 0.0;
    let mut k = 0;
    while x < bord + 3_000.0 {
        // Bruit de position de la GGA : ±5 m.
        let bruit = if k % 2 == 0 { 5.0 } else { -5.0 };
        if let Some(c) = s.position(1, point(&p, x + bruit, 0.0)) {
            changements.push((x, c));
        }
        x += 15.0;
        k += 1;
    }
    assert_eq!(changements.len(), 1, "{changements:?}");
    let (ou, (de, vers)) = changements[0];
    assert_eq!((de, vers), (Tuile::new(0, 0), Tuile::new(1, 0)));
    // Le changement a lieu une fois la marge passée, pas sur le bord.
    assert!(
        ou > bord + 990.0 && ou < bord + 1_030.0,
        "{ou} pour un bord à {bord}"
    );
    assert!(s.flux(Tuile::new(0, 0)).is_none());
    assert_eq!(s.flux(Tuile::new(1, 0)).map(Flux::abonnes), Some(1));
    // Demi-tour : il garde (1, 0) jusqu'à 1 km au-delà du bord, de l'autre côté.
    let mut retour = None;
    while x > bord - 3_000.0 {
        if let Some(c) = s.position(1, point(&p, x, 0.0)) {
            retour.get_or_insert((x, c));
        }
        x -= 15.0;
    }
    let (ou, c) = retour.expect("retour");
    assert_eq!(c, (Tuile::new(1, 0), Tuile::new(0, 0)));
    assert!(ou < bord - 990.0 && ou > bord - 1_030.0, "{ou}");
}

/// Contrôle de pente : un rover proche du centre partage le flux de la tuile, un rover trop
/// loin pour la pente du champ reçoit sa propre station virtuelle (identifiant 0, à sa
/// position), et ne revient au flux de la tuile qu'après un calme assez long.
#[test]
fn un_rover_trop_loin_pour_la_pente_recoit_sa_propre_station() {
    let ex = exemple();
    let p = pavage(&ex, 10.0);
    let (bases, t) = reseau(&ex);
    let r = Reseau {
        core: &ex.memoire.core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    // Pente du champ au centre, pour placer le seuil entre les deux rovers.
    let sonde = ServiceTuiles::nouveau(p, sans_pente(), &ex.memoire.core).expect("svc");
    let centre = p.centre(Tuile::new(0, 0), 150.0);
    let g = sonde
        .pentes_au(&r, &centre)
        .expect("dans le maillage")
        .ecart_m(1.0);
    assert!(g > 0.0 && g < 1e-4, "pente {g}");
    let reglages = Reglages {
        ecart_max_m: Some(g * 3_000.0),
        retour_s: 600.0,
        ..Reglages::default()
    };
    let mut s = ServiceTuiles::nouveau(p, reglages, &ex.memoire.core).expect("svc");
    s.position(1, point(&p, 1_000.0, 0.0));
    let loin = point(&p, -6_000.0, 0.0);
    s.position(2, loin);
    let envois = s.epoque(&r, &Gardes::default());
    assert!(
        matches!(envois[&1], Envoi::Tuile { .. }),
        "{:?}",
        envois[&1]
    );
    let Envoi::Personnelle {
        entete,
        octets,
        ecart_m,
    } = &envois[&2]
    else {
        panic!("rover 2 : {:?}", envois[&2]);
    };
    assert!(*ecart_m > g * 3_000.0);
    assert_eq!((s.syntheses, s.personnelles), (2, 1));
    let entete = entete.as_ref().expect("en-tête de la station personnelle");
    let charges = trames(entete);
    let p1005 = decode_1005(&charges[0]).expect("1005");
    assert_eq!(p1005.station_id, ID_PERSONNELLE);
    assert!(norm(&sub(&[p1005.x, p1005.y, p1005.z], &loin)) < 1e-3);
    let i1033 = decode_1033(&charges[2]).expect("1033");
    assert_eq!(i1033.antenna, ANTENNE_NULLE);
    for c in trames(octets).iter().filter(|c| type_de(c) > 1070) {
        let mut b = BitReader::new(c);
        b.u(12);
        assert_eq!(b.u(12), Some(u64::from(ID_PERSONNELLE)));
    }
    // Seul dans sa tuile avec sa station personnelle : la tuile n'est plus fabriquée.
    s.retirer(1);
    s.epoque(&r, &Gardes::default());
    assert_eq!((s.syntheses, s.personnelles), (3, 2));
    // Il revient près du centre : il garde sa station 599 s, puis rejoint la tuile.
    s.position(2, point(&p, 300.0, 0.0));
    for (dt, attendu_tuile) in [(1, false), (300, false), (600, false), (1_200, true)] {
        let r = Reseau {
            core: &ex.memoire.core,
            epoch: &ex.memoire.epoch,
            nav: &ex.memoire.nav,
            bases: &bases,
            t: t + f64::from(dt),
        };
        let envois = s.epoque(&r, &Gardes::default());
        let tuile = matches!(envois[&2], Envoi::Tuile { .. });
        assert_eq!(tuile, attendu_tuile, "à {dt} s : {:?}", envois[&2]);
        if let Envoi::Tuile { entete, .. } = &envois[&2] {
            // De retour sur la tuile : l'en-tête lui est renvoyé.
            assert!(entete.is_some());
        }
    }
}
