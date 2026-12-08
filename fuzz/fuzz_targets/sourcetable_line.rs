//! Lignes de sourcetable reçues d'un caster amont (crtk.net, autres casters).
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    if let Ok(s) = std::str::from_utf8(data) {
        for line in s.lines() {
            let _ = ntrip::parse_str_line(line);
        }
    }
});
