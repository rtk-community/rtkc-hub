//! Lecteurs de fichiers du moteur : RINEX d'observations et de navigation, SP3, CLK, Bias-SINEX,
//! ANTEX, BLQ. Le premier octet choisit le lecteur, pour que le corpus se spécialise par format.
#![no_main]
use gnss_engine::products;
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let Some((&which, rest)) = data.split_first() else {
        return;
    };
    let Ok(s) = std::str::from_utf8(rest) else {
        return;
    };
    match which % 6 {
        0 => {
            if let Ok(r) = products::parse_rinex_obs(s) {
                let _ = products::write_rinex_obs(&r.header, &r.epochs);
            }
        }
        1 => {
            let mut nav = gnss_engine::eph::NavStore::new();
            let _ = products::parse_rinex_nav(s, &mut nav);
        }
        2 => {
            let _ = products::parse_sp3(s);
        }
        3 => {
            let _ = products::parse_clk(s);
        }
        4 => {
            let _ = products::parse_bia(s);
        }
        _ => {
            let _ = products::parse_antex(s);
            // Fichier BLQ de surcharge océanique : même branche, pour garder le corpus existant.
            let t = gnss_engine::time::Epoch::from_gps(2400, 1000.0);
            for o in gnss_engine::tides::parse_blq(s).stations {
                let _ = o.displacement_enu(t);
            }
        }
    }
});
