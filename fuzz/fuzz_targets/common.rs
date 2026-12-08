//! Décodage de tout ce qu'une trame RTCM peut contenir, sans rien supposer de son type.

pub fn decode_all(p: &[u8]) {
    use gnss_codec::*;
    let _ = frame::msg_type(p);
    let _ = classify::decode_full_json(p);
    let _ = msm::decode_msm_header(p);
    let _ = ssr::decode_ssr(p);
    let _ = ssr::decode_igs_ssr_header(p);
    let _ = station::decode_1005(p);
    let _ = station::decode_1033(p);
    let _ = station::decode_1230(p);
    let _ = crs::decode_crs(p);
    let _ = crs::transfo::decode_transfo(p);
    let _ = eph::ephemeris_id(p);
}
