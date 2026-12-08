//! GGA envoyée par un rover au caster, relue par le hub et la passerelle.
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    if let Ok(s) = std::str::from_utf8(data) {
        let _ = gnss_codec::nmea::parse_gga(s);
    }
});
