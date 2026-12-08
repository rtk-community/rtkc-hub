//! Flux SBF brut d'un Septentrio (port série ou TCP de la Station) : tramage et conversion en RTCM.
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let mut c = gnss_engine::sbf::Converter::new(1);
    let _ = c.push(data);
    // Bloc à CRC valide : identifiant, révision et corps arbitraires.
    if data.len() >= 3 {
        let id = u16::from_le_bytes([data[0], data[1]]) & 0x1fff;
        let mut c = gnss_engine::sbf::Converter::new(1);
        let _ = c.push(&gnss_engine::sbf::block(id, data[2] & 7, &data[3..]));
    }
});
