//! Fichiers d'observations déposés par un utilisateur : contrôle de conformité RINEX, compression
//! et décompression CRINEX (sortie bornée à 1 Mio).
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    if let Ok(s) = std::str::from_utf8(data) {
        let _ = gnss_engine::rinexqc::check_obs(s);
        let _ = gnss_engine::crinex::compress(s, "fuzz", "fuzz");
        let _ = gnss_engine::crinex::decompress_limited(s, 1 << 20);
    }
});
