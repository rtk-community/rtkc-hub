//! Flux UBX brut d'un u-blox (port série ou TCP de la Station) : tramage et conversion en RTCM.
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let mut c = gnss_engine::ubx::Converter::new(1);
    let _ = c.push(data);
    // Trame à somme de contrôle valide : classe, identifiant et charge utile arbitraires.
    if data.len() >= 2 {
        let mut c = gnss_engine::ubx::Converter::new(1);
        let _ = c.push(&gnss_engine::ubx::frame(data[0], data[1], &data[2..]));
    }
});
