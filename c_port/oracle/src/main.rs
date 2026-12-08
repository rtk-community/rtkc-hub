//! Oracle de parité : appelle chaque fonction publique de `gnss-codec` sur un corpus de cas
//! (nominaux, limites, erreurs) et écrit `nom<TAB>entrée<TAB>sortie` pour le programme d'essai C.

mod basic;
mod ssr_gen;
mod tok;
mod transfo_gen;

use std::io::{BufWriter, Write};
use tok::Corpus;

fn main() {
    let stdout = std::io::stdout();
    let mut c = Corpus::new(BufWriter::with_capacity(1 << 20, stdout.lock()));
    basic::bits(&mut c);
    basic::frame(&mut c);
    basic::framer(&mut c);
    basic::nmea(&mut c);
    basic::geo(&mut c);
    basic::time(&mut c);
    basic::sat(&mut c);
    basic::msm(&mut c);
    basic::station(&mut c);
    basic::classify(&mut c);
    basic::eph(&mut c);
    basic::crs(&mut c);
    transfo_gen::all(&mut c);
    ssr_gen::all(&mut c);
    let n = c.count;
    drop(c);
    std::io::stderr()
        .write_all(format!("oracle : {n} cas écrits\n").as_bytes())
        .ok();
}
