//! Messages RTCM de transformation de coordonnées (1021, 1023, 1025, 1026, 1027) : charge utile
//! arbitraire, préfixée d'un des cinq numéros pour atteindre le décodeur à chaque essai. Un message
//! décodé puis réencodé doit se relire à l'identique (aucun repli silencieux d'une valeur).
#![no_main]
use gnss_codec::crs::transfo::*;
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let Some((&choix, reste)) = data.split_first() else {
        return;
    };
    let t = [1021u16, 1023, 1025, 1026, 1027][choix as usize % 5];
    let mut w = gnss_codec::bits::BitWriter::new();
    w.u(t as u64, 12);
    for &b in reste.iter().take(1023) {
        w.u(b as u64, 8);
    }
    let p = w.into_bytes();
    let Ok(m) = decode_transfo(&p) else {
        return;
    };
    let encode = match &m {
        TransfoMessage::Helmert(m) => encode_1021(m),
        TransfoMessage::Residuals(m) => encode_1023(m),
        TransfoMessage::Projection(m) => encode_1025(m),
        TransfoMessage::Lcc2sp(m) => encode_1026(m),
        TransfoMessage::ObliqueMercator(m) => encode_1027(m),
    };
    // Une valeur décodable peut sortir de l'étendue admise (latitude > 90°) : refus, pas panique.
    if let Ok(e) = encode {
        assert_eq!(decode_transfo(&e).ok(), Some(m));
    }
});
