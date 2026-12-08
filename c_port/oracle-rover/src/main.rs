//! Oracle du port C d'espace-rover (lot D) : releve (couches comprises) et rover-core. Même format
//! de corpus que les autres oracles (`tok.rs`, partagé avec oracle-engine). `RV_ORACLE_SEULS`
//! restreint aux familles nommées (séparées par des virgules).

#[path = "../../oracle-engine/src/tok.rs"]
mod tok;
mod coeur;
mod couches;
mod config;
mod services;
mod releve;

use std::io::{BufWriter, Write};

use tok::Corpus;

fn main() {
    if std::env::args().nth(1).as_deref() == Some("faille-photos") {
        // Démonstration du défaut 17 (chemin des photos) sur le Rust, dans un dossier temporaire.
        let ok = couches::faille_photos();
        println!("faille des photos : {}", if ok { "CONFIRMÉE" } else { "non reproduite" });
        return;
    }
    let stdout = std::io::stdout();
    let mut c = Corpus::new(BufWriter::with_capacity(1 << 20, stdout.lock()));
    let seuls = std::env::var("RV_ORACLE_SEULS").unwrap_or_default();
    // Les paniques attendues (défauts du Rust, notées « P ») ne sont pas affichées.
    std::panic::set_hook(Box::new(|_| {}));
    let veut = |nom: &str| seuls.is_empty() || seuls.split(',').any(|s| s == nom);
    releve::tout(&mut c, &veut);
    couches::tout(&mut c, &veut);
    couches::dates(&mut c, &veut);
    coeur::tout(&mut c, &veut);
    config::tout(&mut c, &veut);
    services::tout(&mut c, &veut);
    eprintln!("oracle rover : {} cas", c.count);
    let _ = std::io::stdout().flush();
}
