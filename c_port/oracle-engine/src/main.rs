//! Oracle de parité du port C de gnss-engine : appelle les fonctions portées (et nalgebra,
//! rand, rand_distr pour les briques communes) sur un corpus de cas, et écrit
//! `nom<TAB>entrée<TAB>sortie` pour le programme d'essai C (c_port/engine/tests).

mod combine;
mod rx;
mod netrtk;
mod baseline;
mod simnet;
mod hybrid;
mod crinex;
mod frames_rtcm;
mod eph;
mod eph_rtcm;
mod la;
mod la2b;
mod rinexqc;
mod lambda;
mod models;
mod motion;
mod obs;
mod ppp;
mod products;
mod time;
mod rng;
mod series_net;
mod sim;
mod spp;
mod sigqc;
mod ssr;
mod tok;

use std::io::{BufWriter, Write};
use tok::Corpus;

fn main() {
    let stdout = std::io::stdout();
    let mut c = Corpus::new(BufWriter::with_capacity(1 << 20, stdout.lock()));
    // GE_ORACLE_SEULS=models,ppp : n'écrit que ces parties (mise au point) ; vide : tout.
    let seuls = std::env::var("GE_ORACLE_SEULS").unwrap_or_default();
    let veut = |nom: &str| seuls.is_empty() || seuls.split(',').any(|s| s == nom);
    if veut("la") {
        la::all(&mut c);
    }
    if veut("la2b") {
        la2b::all(&mut c);
    }
    if veut("rng") {
        rng::all(&mut c);
    }
    if veut("time") {
        time::all(&mut c);
    }
    if veut("motion") {
        motion::motion(&mut c);
    }
    if veut("motion") {
        motion::frames(&mut c);
    }
    if veut("lambda") {
        lambda::all(&mut c);
    }
    if veut("rinexqc") {
        rinexqc::all(&mut c);
    }
    if veut("eph") {
        eph::all(&mut c);
    }
    if veut("eph_rtcm") {
        eph_rtcm::all(&mut c);
    }
    if veut("series_net") {
        series_net::series(&mut c);
    }
    if veut("series_net") {
        series_net::network(&mut c);
    }
    if veut("obs") {
        obs::all(&mut c);
    }
    if veut("sigqc") {
        sigqc::all(&mut c);
    }
    if veut("ssr") {
        ssr::all(&mut c);
    }
    if veut("models") {
        models::all(&mut c);
    }
    if veut("simatmo") {
        models::simatmo_all(&mut c);
    }
    if veut("combine") {
        combine::all(&mut c);
    }
    if veut("products") {
        products::all(&mut c);
    }
    if veut("sim") {
        sim::all(&mut c);
    }
    if veut("ppp") {
        ppp::all(&mut c);
    }
    if veut("spp") {
        spp::all(&mut c);
    }
    if veut("crinex") {
        crinex::all(&mut c);
    }
    if veut("frames_rtcm") {
        frames_rtcm::all(&mut c);
    }
    if veut("hybrid") {
        hybrid::all(&mut c);
    }
    if veut("simnet") {
        simnet::all(&mut c);
    }
    if veut("baseline") {
        baseline::all(&mut c);
    }
    if veut("netrtk") {
        netrtk::all(&mut c);
    }
    if veut("bases") {
        netrtk::bases_avancer(&mut c);
    }
    if veut("rx") {
        rx::all(&mut c);
    }
    let n = c.count;
    drop(c);
    std::io::stderr()
        .write_all(format!("oracle-engine : {n} cas écrits\n").as_bytes())
        .ok();
}
