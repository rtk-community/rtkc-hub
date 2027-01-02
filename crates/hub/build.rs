// SPDX-License-Identifier: AGPL-3.0-or-later
// Leaflet est inclus à la compilation et n'est pas dans le dépôt : la même étape que le reste de la
// construction le télécharge, vérifié (tiers/bibliotheques.sh).
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-changed=../../c/rtkc-hub/static/vendor/leaflet");
    println!("cargo:rerun-if-changed=../../tiers/leaflet/MANIFESTE.sha256");
    println!("cargo:rerun-if-changed=../../tiers/bibliotheques.sh");
    let statique = concat!(env!("CARGO_MANIFEST_DIR"), "/../../c/rtkc-hub/static");
    let outil = concat!(env!("CARGO_MANIFEST_DIR"), "/../../tiers/bibliotheques.sh");
    let fait = Command::new("bash")
        .arg(outil)
        .arg("leaflet")
        .env("TIERS_STATIC", statique)
        .status()
        .is_ok_and(|s| s.success());
    assert!(
        fait,
        "Leaflet n'a pas pu être préparé (tiers/bibliotheques.sh leaflet, voir ci-dessus)"
    );
}
