//! Oracle de `classify::decode_full_json` (port C : c_port/src/gc_rtcm_full.c). Commandes lues
//! sur l'entrée standard, une par ligne, réponses une par ligne :
//!
//! - `full HEX` : `serde_json::to_string(&decode_full_json(trame))`, ou `panic` si le Rust
//!   panique (la tâche du hub s'arrête alors sans réponse) ;
//! - `gen GRAINE N` : N trames tirées par le générateur de rtcm-rs (`build_generated_message`,
//!   fonctionnalité test_gen), message après message dans la liste de rtcm-rs ;
//! - `enc GRAINE N` : N trames des encodeurs de gnss-codec (1005, 1006, 1033, 1230, IGS SSR 4076
//!   de chaque constellation et de chaque sorte).
//!
//! Trames en hexadécimal.

use gnss_codec::classify::decode_full_json;
use gnss_codec::frame::encode_frame;
use gnss_codec::msm::Constellation;
use gnss_codec::ssr::{encode_ssr_igs, SsrBody, SsrFormat, SsrHeader, SsrKind, SsrMessage, Vtec};
use gnss_codec::station::{
    encode_1005, encode_1033, encode_1230, GlonassBias, ReceiverInfo, StationPosition,
};
use rand::rngs::SmallRng;
use rand::{Rng, SeedableRng};
use rtcm_rs::val_gen::ValGen;
use rtcm_rs::MessageBuilder;
use std::io::{BufRead, Write};

const NUMS: &[u16] = &[
    1001, 1002, 1003, 1004, 1005, 1006, 1007, 1008, 1009, 1010, 1011, 1012, 1013, 1014, 1015, 1016,
    1017, 1019, 1020, 1021, 1022, 1023, 1024, 1025, 1026, 1027, 1029, 1030, 1031, 1032, 1033, 1034,
    1035, 1037, 1038, 1039, 1041, 1042, 1044, 1045, 1046, 1057, 1058, 1059, 1060, 1061, 1062, 1063,
    1064, 1065, 1066, 1067, 1068, 1071, 1072, 1073, 1074, 1075, 1076, 1077, 1081, 1082, 1083, 1084,
    1085, 1086, 1087, 1091, 1092, 1093, 1094, 1095, 1096, 1097, 1101, 1102, 1103, 1104, 1105, 1106,
    1107, 1111, 1112, 1113, 1114, 1115, 1116, 1117, 1121, 1122, 1123, 1124, 1125, 1126, 1127, 1131,
    1132, 1133, 1134, 1135, 1136, 1137, 1230, 1300, 1301, 1302, 1303, 1304,
];

fn unhex(s: &str) -> Option<Vec<u8>> {
    if s.len() % 2 != 0 {
        return None;
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(s.get(i..i + 2)?, 16).ok())
        .collect()
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn gen(seed: u64, n: usize, out: &mut Vec<String>) {
    let mut vg = ValGen::new(
        SmallRng::seed_from_u64(seed),
        SmallRng::seed_from_u64(seed.wrapping_mul(31).wrapping_add(7)),
        SmallRng::seed_from_u64(seed.wrapping_mul(17).wrapping_add(3)),
    );
    let mut mb = MessageBuilder::new();
    let mut k = (seed as usize) % NUMS.len();
    let mut essais = 0usize;
    while out.len() < n && essais < 100 * n + 1000 {
        essais += 1;
        let num = NUMS[k % NUMS.len()];
        k += 1;
        let r = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            mb.build_generated_message(&mut vg, num).map(hex)
        }));
        if let Ok(Ok(f)) = r {
            out.push(f);
        } else {
            mb = MessageBuilder::new();
        }
    }
}

fn texte(r: &mut SmallRng) -> String {
    let n = r.gen_range(0..35);
    (0..n)
        .map(|_| match r.gen_range(0..10) {
            0 => char::from_u32(r.gen_range(0xa0..0x100)).unwrap_or('x'),
            1 => ' ',
            _ => char::from(r.gen_range(0x21u8..0x7f)),
        })
        .collect()
}

fn enc(seed: u64, n: usize, out: &mut Vec<String>) {
    let mut r = SmallRng::seed_from_u64(seed);
    let cons = [
        Constellation::Gps,
        Constellation::Glonass,
        Constellation::Galileo,
        Constellation::Qzss,
        Constellation::Beidou,
        Constellation::Sbas,
    ];
    let kinds = [
        SsrKind::Orbit,
        SsrKind::Clock,
        SsrKind::OrbitClock,
        SsrKind::HighRateClock,
        SsrKind::CodeBias,
        SsrKind::PhaseBias,
        SsrKind::Ura,
        SsrKind::Vtec,
    ];
    let mut essais = 0usize;
    while out.len() < n && essais < 100 * n + 1000 {
        essais += 1;
        let p = match r.gen_range(0..5) {
            0 | 1 => encode_1005(&StationPosition {
                msg_type: 1005,
                station_id: r.gen_range(0..4096),
                itrf_year: r.gen_range(0..64),
                gps: r.gen(),
                glonass: r.gen(),
                galileo: r.gen(),
                non_physical: r.gen(),
                single_oscillator: r.gen(),
                quarter_cycle: r.gen_range(0..4),
                x: r.gen_range(-6.4e6..6.4e6),
                y: r.gen_range(-6.4e6..6.4e6),
                z: r.gen_range(-6.4e6..6.4e6),
                antenna_height: if r.gen() {
                    Some(r.gen_range(0.0..6.5))
                } else {
                    None
                },
            }),
            2 => encode_1033(&ReceiverInfo {
                station_id: r.gen_range(0..4096),
                antenna: texte(&mut r),
                antenna_setup_id: r.gen(),
                antenna_serial: texte(&mut r),
                receiver: texte(&mut r),
                firmware: texte(&mut r),
                receiver_serial: texte(&mut r),
            }),
            3 => {
                let mut o = || {
                    if r.gen() {
                        Some(r.gen_range(-650.0..650.0))
                    } else {
                        None
                    }
                };
                let (a, b, c, d) = (o(), o(), o(), o());
                encode_1230(&GlonassBias {
                    station_id: 7,
                    aligned: true,
                    l1ca: a,
                    l1p: b,
                    l2ca: c,
                    l2p: d,
                })
            }
            _ => {
                let kind = kinds[r.gen_range(0..kinds.len())];
                let c = if kind == SsrKind::Vtec {
                    None
                } else {
                    Some(cons[r.gen_range(0..cons.len())])
                };
                let body = match kind {
                    SsrKind::Orbit => SsrBody::Orbit(vec![]),
                    SsrKind::Clock => SsrBody::Clock(vec![]),
                    SsrKind::OrbitClock => SsrBody::OrbitClock(vec![]),
                    SsrKind::HighRateClock => SsrBody::HighRateClock(vec![]),
                    SsrKind::CodeBias => SsrBody::CodeBias(vec![]),
                    SsrKind::PhaseBias => SsrBody::PhaseBias(vec![]),
                    SsrKind::Ura => SsrBody::Ura(vec![]),
                    SsrKind::Vtec => SsrBody::Vtec(Vtec {
                        quality_tecu: 0.5,
                        layers: vec![],
                    }),
                };
                let orbit = matches!(kind, SsrKind::Orbit | SsrKind::OrbitClock);
                let phase = kind == SsrKind::PhaseBias;
                let m = SsrMessage {
                    header: SsrHeader {
                        format: SsrFormat::Igs {
                            version: r.gen_range(0..8),
                        },
                        kind,
                        constellation: c,
                        epoch_s: r.gen_range(0..604800),
                        epoch_is_tod: false,
                        update_interval: r.gen_range(0..16),
                        multiple_message: r.gen(),
                        regional_crs: if orbit { Some(r.gen()) } else { None },
                        iod_ssr: r.gen_range(0..16),
                        provider_id: r.gen(),
                        solution_id: r.gen_range(0..16),
                        dispersive_bias_consistency: if phase { Some(r.gen()) } else { None },
                        mw_consistency: if phase { Some(r.gen()) } else { None },
                    },
                    body,
                };
                match encode_ssr_igs(&m) {
                    Ok(p) => p,
                    Err(_) => continue,
                }
            }
        };
        out.push(hex(&encode_frame(&p)));
    }
}

fn main() {
    std::panic::set_hook(Box::new(|_| {}));
    let stdin = std::io::stdin();
    let mut out = std::io::BufWriter::new(std::io::stdout());
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let f: Vec<&str> = line.split(' ').collect();
        match f.first().copied() {
            Some("full") => {
                let Some(b) = unhex(f.get(1).copied().unwrap_or("")) else {
                    let _ = writeln!(out, "skip");
                    continue;
                };
                let r = std::panic::catch_unwind(|| serde_json::to_string(&decode_full_json(&b)));
                let _ = match r {
                    Ok(Ok(s)) => writeln!(out, "{s}"),
                    Ok(Err(e)) => writeln!(out, "err {e}"),
                    Err(_) => writeln!(out, "panic"),
                };
            }
            Some(c @ ("gen" | "enc")) => {
                let seed: u64 = f.get(1).and_then(|s| s.parse().ok()).unwrap_or(1);
                let n: usize = f.get(2).and_then(|s| s.parse().ok()).unwrap_or(1);
                let mut v = Vec::new();
                if c == "gen" {
                    gen(seed, n, &mut v);
                } else {
                    enc(seed, n, &mut v);
                }
                let _ = writeln!(out, "{}", v.join(" "));
            }
            _ => {
                let _ = writeln!(out, "?");
            }
        }
        let _ = out.flush();
    }
}
