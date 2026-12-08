//! Charge utile RTCM arbitraire, déjà tramée avec un CRC valide : atteint les décodeurs sans que le
//! fuzzeur ait à deviner le CRC 24 bits.
#![no_main]
use libfuzzer_sys::fuzz_target;

#[path = "common.rs"]
mod common;

fuzz_target!(|data: &[u8]| {
    let p = &data[..data.len().min(1023)];
    common::decode_all(p);
    let framed = gnss_codec::encode_frame(p);
    let mut feeder = gnss_engine::stream::Feeder::new();
    let _ = feeder.push(&framed, gnss_engine::time::Epoch::from_unix_utc(1.79e9));
});
