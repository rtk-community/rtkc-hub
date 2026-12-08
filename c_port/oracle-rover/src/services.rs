//! Oracle des parties pures des services de rover-core : gpsd (objets, WATCH, commandes), hub
//! (`HubStatus`), api (`host_allowed`, `origin_allowed`), backoff de station-core.

use std::io::Write;
use std::time::Duration;

use rover_core::fix::{Fix, FixTracker};
use rover_core::gpsd::{self, Command, Watch};
use rover_core::hub::HubStatus;
use serde_json::{json, Value};
use station_core::backoff::{Backoff, Cause};

use crate::coeur::epoch_lines;
use crate::tok::{Corpus, Rng, W};

fn gpsd_objets<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x2947);
    {
        let mut i = W::new();
        i.t(0);
        let mut o = W::new();
        o.x(gpsd::version().to_string().as_bytes()).x(gpsd::devices(false).to_string().as_bytes());
        let f = Fix::default();
        o.x(gpsd::tpv(&f).to_string().as_bytes());
        match gpsd::sky(&f) {
            Some(s) => o.x(s.to_string().as_bytes()),
            None => o.none(),
        };
        c.case("rv_gpsd_fixe", &i, &o);
    }
    for _ in 0..4000 {
        let ms: i64 = match g.below(4) {
            0 => g.next() as i64 / 1000,
            1 => -(g.below(1 << 50) as i64),
            _ => 1_700_000_000_000 + g.below(1 << 40) as i64,
        };
        let mut i = W::new();
        i.t(ms);
        let mut o = W::new();
        o.x(gpsd::iso_from_ms(ms).as_bytes());
        c.case("rv_iso", &i, &o);
    }
    for _ in 0..3000 {
        let mut tr = FixTracker::new();
        let mut now: i64 = 1_790_000_000_000 + g.below(1_000_000_000) as i64;
        let mut i = W::new();
        let mut o = W::new();
        let n = 1 + g.below(5);
        i.t(n);
        for k in 0..n {
            let lines = epoch_lines(&mut g, 30_000 + k);
            i.t(lines.len());
            for l in &lines {
                now += g.below(300) as i64;
                i.x(l.as_bytes()).t(now);
                tr.push_line(l, now);
            }
            let at = now + if g.below(5) == 0 { 20_000 } else { g.below(3000) as i64 };
            i.t(at);
            let f = tr.snapshot(at);
            o.x(gpsd::tpv(&f).to_string().as_bytes());
            match gpsd::sky(&f) {
                Some(s) => o.x(s.to_string().as_bytes()),
                None => o.none(),
            };
        }
        c.case("rv_gpsd_tpv", &i, &o);
    }
}

fn jsonish(g: &mut Rng) -> String {
    let vals = ["true", "false", "1", "0", "2", "-1", "1.5", "null", "\"x\"", "[]", "{}"];
    match g.below(8) {
        0 => g.pick(&["", "x", "[1]", "{", "true", "{\"enable\":}"]).to_string(),
        _ => {
            let mut parts = Vec::new();
            for k in ["enable", "json", "nmea", "raw", "scaled"] {
                if g.below(2) == 0 {
                    parts.push(format!("\"{k}\":{}", g.pick(&vals)));
                }
            }
            format!("{{{}}}", parts.join(","))
        }
    }
}

fn watch_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x3A7C4);
    for _ in 0..4000 {
        let mut w = Watch::default();
        let mut i = W::new();
        let mut o = W::new();
        let n = 1 + g.below(4);
        i.t(n);
        for _ in 0..n {
            let a = jsonish(&mut g);
            i.x(a.as_bytes());
            let v: Value = serde_json::from_str(&a).unwrap_or_else(|_| json!({}));
            w.apply(&v);
            o.b(w.enable).b(w.json).b(w.nmea);
        }
        c.case("rv_watch", &i, &o);
    }
    const CMDS: &[&str] = &[
        "?WATCH={\"enable\":true,\"json\":true};", "?WATCH={\"enable\":true,\"nmea\":true}", "?POLL;", "?VERSION;",
        "?DEVICES;", "?FOO;", ";", "\n", "\r\n", " ?POLL ;", "?WATCH;", "?WATCH = {\"raw\":1};", "?WATCH={bad};",
        "?ÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉ;", "?POLL=1;", "  ;  ;", "?DEV", "ICES;", "?\u{a0}POLL\u{a0};",
        "?WATCH={\"enable\":false}\n",
    ];
    for _ in 0..4000 {
        let mut buf = String::new();
        let mut i = W::new();
        let mut o = W::new();
        let n = 1 + g.below(5);
        i.t(n);
        for _ in 0..n {
            let mut chunk = String::new();
            for _ in 0..1 + g.below(3) {
                chunk.push_str(g.pick(CMDS));
            }
            if g.below(4) == 0 {
                let mut k = g.below(chunk.len() as u64) as usize;
                while !chunk.is_char_boundary(k) {
                    k -= 1;
                }
                chunk.truncate(k);
            }
            i.x(chunk.as_bytes());
            buf.push_str(&chunk);
            let cmds = gpsd::take_commands(&mut buf);
            o.t(cmds.len());
            for cmd in cmds {
                match cmd {
                    Command::Watch(v) => o.t("W").x(v.to_string().as_bytes()),
                    Command::Poll => o.t("P"),
                    Command::Version => o.t("V"),
                    Command::Devices => o.t("D"),
                    Command::Unknown(s) => o.t("U").x(s.as_bytes()),
                };
            }
            o.x(buf.as_bytes());
        }
        c.case("rv_gpsd_cmd", &i, &o);
    }
}

fn hub_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x40B);
    const TYPES: &[&str] = &[
        "base_degraded", "base_quarantined", "base_restored", "base_switched", "out_of_coverage", "operator_message",
        "reference_changed", "", "x",
    ];
    const MPS: &[&str] = &["CT01", "CT02", "@coverage", "", "a", "Z9", "é"];
    for _ in 0..3000 {
        let dis = g.below(2) == 0;
        let mut h = if dis { HubStatus::disabled() } else { HubStatus::default() };
        let mut i = W::new();
        let mut o = W::new();
        let n = g.below(30);
        i.b(dis).t(n);
        for _ in 0..n {
            let mut ev = serde_json::Map::new();
            if g.below(10) != 0 {
                ev.insert("type".into(), json!(g.pick(TYPES)));
            }
            if g.below(6) != 0 {
                ev.insert("mountpoint".into(), if g.below(8) == 0 { Value::Null } else { json!(g.pick(MPS)) });
            }
            if g.below(3) == 0 {
                ev.insert("from".into(), json!(g.pick(MPS)));
            }
            if g.below(5) != 0 {
                ev.insert("seq".into(), match g.below(6) { 0 => json!(-1), 1 => json!(1.5), _ => json!(g.below(100)) });
            }
            ev.insert("message".into(), json!("m"));
            let ev = Value::Object(ev);
            i.x(ev.to_string().as_bytes());
            h.apply(&ev);
        }
        o.x(serde_json::to_value(&h).unwrap().to_string().as_bytes());
        c.case("rv_hub_status", &i, &o);
    }
}

fn api_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xA91);
    const HOSTS: &[&str] = &[
        "localhost", "LOCALHOST:8090", "127.0.0.1:8090", "127.0.0.1", "[::1]:8090", "[::1]", "::1", "evil.com",
        "192.168.1.5:80", "localhost.evil.com", "", ":80", "[", "[::1", "1.2.3.4:5:6", "127.0.0.01", "0.0.0.0:1",
        "[fe80::1%2]:1", "xn--localhost", "127.1",
    ];
    const ORIGINS: &[&str] = &[
        "http://localhost:3000", "https://localhost", "http://127.0.0.1:8090", "http://evil.com", "https://hub.example",
        "HTTPS://HUB.EXAMPLE", "null", "", "http://[::1]:80", "http://192.168.1.5:8090", "file://", "http://",
        "http://127.0.0.2", "https://LocalHost:1",
    ];
    for _ in 0..6000 {
        let h = g.pick(HOSTS).to_string();
        let o_ = g.pick(ORIGINS).to_string();
        let has_host = g.below(4) != 0;
        let host = if g.below(3) == 0 { g.pick(HOSTS).to_string() } else { h.clone() };
        let allowed: Vec<String> = (0..g.below(3)).map(|_| g.pick(ORIGINS).to_string()).collect();
        let mut i = W::new();
        i.x(h.as_bytes()).x(o_.as_bytes()).b(has_host).x(host.as_bytes()).t(allowed.len());
        for a in &allowed {
            i.x(a.as_bytes());
        }
        let mut o = W::new();
        o.b(rover_core::api::host_allowed(&h))
            .b(rover_core::api::origin_allowed(&o_, has_host.then_some(host.as_str()), &allowed));
        c.case("rv_api_guard", &i, &o);
    }
}

fn backoff_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xB0FF);
    for _ in 0..4000 {
        let mut b = Backoff::new();
        let mut i = W::new();
        let mut o = W::new();
        let n = 1 + g.below(25);
        i.t(n);
        for _ in 0..n {
            if g.below(5) == 0 {
                let s = *g.pick(&[0u64, 59, 60, 61, 3600]);
                i.t("S").t(s);
                b.session_ended(Duration::from_secs(s));
                continue;
            }
            let cause = g.below(4);
            let j = match g.below(6) {
                0 => g.f64_any(),
                1 => *g.pick(&[0.5, 1.0, 0.0, 2.0, 0.75]),
                _ => 0.5 + (g.below(1 << 30) as f64) / (1u64 << 31) as f64,
            };
            let j = if j.is_nan() { 0.75 } else { j };
            i.t("N").t(cause).f(j);
            let cs = [Cause::Disconnect, Cause::Conflict, Cause::Unauthorized, Cause::NotFound][cause as usize];
            let d = b.next(cs, j);
            o.t(d.wait.as_secs()).t(d.wait.subsec_nanos()).b(d.conflict_hint).t(d.wait.as_millis()).t(b.attempts());
        }
        c.case("rv_backoff", &i, &o);
    }
    for _ in 0..3000 {
        let x = match g.below(4) {
            0 => g.f64_in(1.0).abs(),
            1 => (g.below(1 << 40) as f64) / 1024.0,
            2 => g.f64_in(1e-8).abs(),
            _ => *g.pick(&[0.0, 1e-9, 5e-10, 1.5e-9, 2.5e-9, 0.9999999995, 0.99999999949, 4.4e-10, 3e-10]),
        };
        let mut i = W::new();
        i.f(x);
        let d = Duration::from_secs_f64(x);
        let mut o = W::new();
        o.t(d.as_secs()).t(d.subsec_nanos());
        c.case("rv_duration", &i, &o);
    }
}

pub fn tout<O: Write>(c: &mut Corpus<O>, veut: &dyn Fn(&str) -> bool) {
    if veut("gpsd") {
        gpsd_objets(c);
        watch_cases(c);
    }
    if veut("hub") {
        hub_cases(c);
    }
    if veut("guards") {
        api_cases(c);
    }
    if veut("backoff") {
        backoff_cases(c);
    }
}
