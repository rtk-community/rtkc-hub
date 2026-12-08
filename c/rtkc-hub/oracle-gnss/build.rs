//! Services du hub pour l'oracle : les VRAIS fichiers `crates/hub/src/bin/gnss_ssr.rs`,
//! `crates/hub/src/bin/gnss_ppp.rs`, `crates/hub/src/bin/gnss_sim.rs` et `crates/hub/src/survey.rs`, recopiés dans OUT_DIR sans leurs
//! lignes de documentation de tête (`//!`) ni leurs attributs internes (`#![…]`), qu'un `include!`
//! refuse. main.rs les inclut dans des modules, où l'oracle appelle leurs fonctions privées.
//!
//! Seuls changements, mécaniques : dans gnss_ppp.rs, `rtkc_hub::survey::` devient
//! `crate::leve::survey::` (la copie ci-dessous) ; dans survey.rs, `crate::` devient
//! `rtkc_hub::` et `https://` devient `http://127.0.0.1:18573/` : les produits se téléchargent
//! alors depuis le miroir local des essais (tools/compare_survey.py), jamais depuis Internet.
use std::io::Write;

fn copy(src: &str, name: &str, subst: &[(&str, &str)]) {
    println!("cargo:rerun-if-changed={src}");
    let text = std::fs::read_to_string(src).unwrap_or_default();
    let out = std::path::PathBuf::from(std::env::var("OUT_DIR").unwrap_or_default()).join(name);
    let mut f = match std::fs::File::create(&out) {
        Ok(f) => f,
        Err(e) => panic!("{}: {e}", out.display()),
    };
    for line in text.lines() {
        let t = line.trim_start();
        if t.starts_with("//!") || t.starts_with("#![") {
            continue;
        }
        let mut l = line.to_string();
        for (a, b) in subst {
            l = l.replace(a, b);
        }
        let _ = writeln!(f, "{l}");
    }
}

fn main() {
    copy(
        "../../../crates/hub/src/bin/gnss_ssr.rs",
        "gnss_ssr.rs",
        &[],
    );
    copy(
        "../../../crates/hub/src/bin/gnss_sim.rs",
        "gnss_sim.rs",
        &[],
    );
    copy(
        "../../../crates/hub/src/bin/gnss_ppp.rs",
        "gnss_ppp.rs",
        &[("rtkc_hub::survey::", "crate::leve::survey::")],
    );
    copy(
        "../../../crates/hub/src/survey.rs",
        "survey.rs",
        &[
            ("crate::", "rtkc_hub::"),
            ("https://", "http://127.0.0.1:18573/"),
        ],
    );
}
