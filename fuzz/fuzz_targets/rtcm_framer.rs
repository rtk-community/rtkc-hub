//! Octets bruts d'un flux NTRIP (base, caster amont) : tramage RTCM 3 puis décodage de chaque trame
//! retenue, comme le font le QC du hub et la Station.
#![no_main]
use libfuzzer_sys::fuzz_target;

#[path = "common.rs"]
mod common;

fuzz_target!(|data: &[u8]| {
    let mut f = gnss_codec::Framer::new();
    // Deux poussées : le découpage du flux ne doit rien changer à la robustesse.
    let cut = data.len() / 2;
    f.push(&data[..cut]);
    f.push(&data[cut..]);
    while let Some(fr) = f.next_frame() {
        common::decode_all(fr.payload());
    }
    let mut feeder = gnss_engine::stream::Feeder::new();
    let _ = feeder.push(data, gnss_engine::time::Epoch::from_unix_utc(1.79e9));
});
