//! En-tête de requête reçu par le caster local de la Station (réseau du site).
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    if let Ok(s) = std::str::from_utf8(data) {
        let _ = station_core::localcaster::parse_request(s);
    }
});
