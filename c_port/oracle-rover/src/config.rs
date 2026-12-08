//! Oracle de rover-core config.rs : `rover.toml` (toml 0.8 / serde), `validate`, libellés,
//! `open_to_network`, et les adresses (`SocketAddr`, `IpAddr`) de la bibliothèque standard.

use std::io::Write;
use std::net::{IpAddr, SocketAddr};

use rover_core::config::{Config, NmeaOutput, Receiver};

use crate::tok::{Corpus, Rng, W};

const ADDRS: &[&str] = &[
    "127.0.0.1:10110", "127.0.0.1:8090", "0.0.0.0:8090", "127.0.0.1:2947", "[::1]:2947", "[::]:0", "127.0.0.1:0",
    "localhost:80", "127.0.0.01:80", "1.2.3.4:65536", "[fe80::1%2]:5", "::1:80", "1.2.3.4:080", "10.0.0.255:10111",
    "192.168.1.10:2101", "[::ffff:127.0.0.1]:9", "[0:0:0:0:0:0:0:1]:7", "[1::2:3]:4", "h:1", "x", "", "1.2.3:4",
    "256.1.1.1:5", "[::1]", "[::1]:", "1.2.3.4:+5", " 1.2.3.4:5", "[1:2:3:4:5:6:7:8:9]:1", "[1::2::3]:1",
    "[::1.2.3.4]:5", "[1:2:3:4:5:6:1.2.3.4]:5", "[1:2:3:4:5:6:7:1.2.3.4]:5", "[ABCD::ef]:1", "[12345::]:1",
];

fn tstr(g: &mut Rng, s: &str) -> String {
    match g.below(12) {
        0 => format!("'{s}'"),
        1 if !s.contains('\n') => format!("\"\"\"{}\"\"\"", s.replace('\\', "\\\\")),
        2 => format!("'''{s}'''"),
        _ => format!("\"{}\"", s.replace('\\', "\\\\").replace('"', "\\\"")),
    }
}

/// Valeur quelconque (pour les erreurs de type).
fn tpick(g: &mut Rng, v: &[&str]) -> String {
    let s = g.pick(v).to_string();
    tstr(g, &s)
}

fn odd(g: &mut Rng) -> String {
    g.pick(&[
        "1", "-1", "1.5", "true", "\"x\"", "[]", "[1, 2]", "{}", "{ a = 1 }", "1979-05-27", "07:32:00",
        "1979-05-27T07:32:00Z", "1e300", "inf", "-inf", "nan", "0x1F", "300", "70000", "4294967296",
        "9223372036854775807", "-9223372036854775808", "\"é\\u0001\\t\"", "+0", "1_000", "0o17", "0b101",
        "1.0", "-0.0", "1e400", "99999999999999999999",
    ])
    .to_string()
}

fn port(g: &mut Rng) -> String {
    match g.below(10) {
        0 => odd(g),
        1 => "0".into(),
        2 => "65535".into(),
        3 => "65536".into(),
        _ => format!("{}", 1 + g.below(65535)),
    }
}

fn addr(g: &mut Rng) -> String {
    let a = g.pick(ADDRS).to_string();
    tstr(g, &a)
}

struct Tab {
    lines: Vec<(String, String)>,
}

impl Tab {
    fn new() -> Self {
        Tab { lines: Vec::new() }
    }
    fn kv(&mut self, k: &str, v: String) {
        self.lines.push((k.to_string(), v));
    }
    /// Forme `[nom]` ou `nom = { … }` ou clés pointées.
    fn render(&self, g: &mut Rng, name: &str, header: &str) -> String {
        match g.below(8) {
            0 => {
                let inner: Vec<String> = self.lines.iter().map(|(k, v)| format!("{k} = {v}")).collect();
                format!("{name} = {{ {} }}\n", inner.join(", "))
            }
            1 => self.lines.iter().map(|(k, v)| format!("{name}.{k} = {v}\n")).collect(),
            _ => {
                let mut s = format!("{header}\n");
                for (k, v) in &self.lines {
                    let sp = *g.pick(&[" = ", "=", "  =\t", " = "]);
                    let c = if g.below(8) == 0 { " # commentaire" } else { "" };
                    s.push_str(&format!("{k}{sp}{v}{c}\n"));
                }
                s
            }
        }
    }
}

fn maybe(g: &mut Rng, t: &mut Tab, k: &str, p: u64, v: impl FnOnce(&mut Rng) -> String) {
    if g.below(100) < p {
        let val = if g.below(25) == 0 { odd(g) } else { v(g) };
        t.kv(k, val);
    }
}

fn receiver(g: &mut Rng) -> String {
    let mut t = Tab::new();
    let kind = match g.below(20) {
        0 => None,
        1 => Some(odd(g)),
        2 => Some("\"usb\"".to_string()),
        _ => Some(tpick(g, &["serial", "tcp", "mavlink"])),
    };
    let first = g.below(2) == 0;
    if first {
        if let Some(k) = &kind {
            t.kv("kind", k.clone());
        }
    }
    let k = kind.clone().unwrap_or_default();
    if k.contains("serial") {
        maybe(g, &mut t, "device", 90, |g| tpick(g, &["/dev/ttyACM0", " ", "", "/dev/rfcomm0", "COM5"]));
        maybe(g, &mut t, "baud", 50, |g| g.pick(&["115200", "0", "9600", "4294967295"]).to_string());
    } else if k.contains("mavlink") {
        maybe(g, &mut t, "device", 50, |g| tpick(g, &["/dev/ttyUSB0", " ", ""]));
        maybe(g, &mut t, "address", 50, |g| tpick(g, &["127.0.0.1:5760", "nohost", ":"]));
        maybe(g, &mut t, "baud", 30, |g| g.pick(&["57600", "0"]).to_string());
        maybe(g, &mut t, "system_id", 30, |g| g.pick(&["255", "1", "256"]).to_string());
        maybe(g, &mut t, "component_id", 30, |g| g.pick(&["191", "0"]).to_string());
        maybe(g, &mut t, "target_system", 30, |g| g.pick(&["1", "2"]).to_string());
        maybe(g, &mut t, "second_gps", 30, |g| g.pick(&["true", "false"]).to_string());
    } else {
        maybe(g, &mut t, "address", 90, |g| tpick(g, &["127.0.0.1:5017", "h:1", "pas-de-port", "[::1]:23"]));
    }
    if g.below(12) == 0 {
        t.kv(*g.pick(&["baud", "port", "nom"]), "1".into());
    }
    if !first {
        if let Some(k) = &kind {
            t.kv("kind", k.clone());
        }
    }
    if g.below(30) == 0 {
        return format!("receiver = [{}, \"h:1\"]\n", kind.unwrap_or_else(|| "\"tcp\"".into()));
    }
    t.render(g, "receiver", "[receiver]")
}

fn ntrip(g: &mut Rng, name: &str) -> String {
    let mut t = Tab::new();
    maybe(g, &mut t, "host", 93, |g| tpick(g, &["caster.example", " ", "127.0.0.1"]));
    maybe(g, &mut t, "port", 40, port);
    maybe(g, &mut t, "mountpoint", 93, |g| tpick(g, &["NEAR", "A/B", "BA SE", "", "MÉ", "M"]));
    maybe(g, &mut t, "version", 40, |g| g.pick(&["1", "2", "3", "256"]).to_string());
    maybe(g, &mut t, "user", 40, |g| tpick(g, &["u", " ", ""]));
    let f = g.below(4);
    if f == 0 || f == 3 {
        maybe(g, &mut t, "password_file", 80, |g| tpick(g, &["secrets/ntrip", "/abs/s"]));
    }
    if f == 1 || f == 3 {
        maybe(g, &mut t, "password_env", 80, |g| tstr(g, "ROVER_PW"));
    }
    if name == "ntrip" {
        maybe(g, &mut t, "send_gga", 30, |g| g.pick(&["true", "false"]).to_string());
        maybe(g, &mut t, "gga_interval_s", 30, |g| g.pick(&["10", "0", "600", "601", "-1"]).to_string());
        maybe(g, &mut t, "wait_position_s", 30, |g| g.pick(&["30", "600", "601"]).to_string());
    } else {
        maybe(g, &mut t, "raw", 30, |g| g.pick(&["true", "false"]).to_string());
    }
    maybe(g, &mut t, "tls", 20, |g| g.pick(&["true", "false"]).to_string());
    if g.below(15) == 0 {
        t.kv(*g.pick(&["password", "nom"]), "\"en clair\"".into());
    }
    t.render(g, name, &format!("[{name}]"))
}

fn local(g: &mut Rng) -> String {
    let mut t = Tab::new();
    maybe(g, &mut t, "listen", 92, addr);
    maybe(g, &mut t, "mountpoint", 40, |g| tpick(g, &["ROVER", "A-B", "", "R_2"]));
    maybe(g, &mut t, "max_clients", 30, |g| g.pick(&["4", "0", "18446744073709551615", "-3"]).to_string());
    maybe(g, &mut t, "password_file", 20, |g| tstr(g, "pw"));
    maybe(g, &mut t, "password_env", 20, |g| tstr(g, "PW"));
    t.render(g, "ntrip_local", "[ntrip_local]")
}

fn api(g: &mut Rng) -> String {
    let mut t = Tab::new();
    maybe(g, &mut t, "enabled", 40, |g| g.pick(&["true", "false"]).to_string());
    maybe(g, &mut t, "listen", 70, addr);
    maybe(g, &mut t, "allowed_origins", 30, |g| {
        g.pick(&["[]", "[\"https://hub.example\"]", "[\"a\", 1]", "\"x\""]).to_string()
    });
    if g.below(15) == 0 {
        t.kv("port", "1".into());
    }
    t.render(g, "api", "[api]")
}

fn hub(g: &mut Rng) -> String {
    let mut t = Tab::new();
    maybe(g, &mut t, "url", 92, |g| {
        tpick(g, &[
            "https://hub.example:8443", "https://hub.example/", "http://127.0.0.1:8080", "http://localhost/",
            "http://[::1]:80", "http://hub.example", "ftp://x", "https://", "http://", "http://127.0.0.1",
            "http://10.0.0.1:80", "https://h//",
        ])
    });
    maybe(g, &mut t, "token_file", 85, |g| tstr(g, "secrets/rover-token"));
    maybe(g, &mut t, "ca_file", 30, |g| tstr(g, "hub-ca.pem"));
    maybe(g, &mut t, "events", 30, |g| g.pick(&["true", "false"]).to_string());
    t.render(g, "hub", "[hub]")
}

fn nmea_item(g: &mut Rng) -> Tab {
    let mut t = Tab::new();
    let kind = *g.pick(&["tcp_server", "gpsd", "tcp_client", "udp", "serie", ""]);
    if g.below(15) != 0 {
        let k = tstr(g, kind);
        t.kv("kind", k);
    }
    match kind {
        "tcp_server" | "gpsd" => {
            maybe(g, &mut t, "listen", 60, addr);
            maybe(g, &mut t, "max_clients", 30, |g| g.pick(&["8", "0", "1"]).to_string());
        }
        "tcp_client" => maybe(g, &mut t, "address", 90, |g| {
            tpick(g, &["serveur.example:5000", ":5000", "h:0", "h:65536", "h:+7", "sansport", "a:b:1"])
        }),
        _ => {
            maybe(g, &mut t, "target", 60, addr);
            maybe(g, &mut t, "bind", 30, addr);
        }
    }
    if g.below(15) == 0 {
        t.kv("baud", "1".into());
    }
    t
}

fn nmea(g: &mut Rng) -> String {
    match g.below(6) {
        0 => "nmea = []\n".into(),
        1 => {
            let items: Vec<String> = (0..1 + g.below(3))
                .map(|_| {
                    let t = nmea_item(g);
                    let inner: Vec<String> = t.lines.iter().map(|(k, v)| format!("{k} = {v}")).collect();
                    format!("{{ {} }}", inner.join(", "))
                })
                .collect();
            format!("nmea = [{}]\n", items.join(", "))
        }
        2 => format!("nmea = {}\n", odd(g)),
        _ => {
            let mut s = String::new();
            for _ in 0..1 + g.below(3) {
                let t = nmea_item(g);
                s.push_str("[[nmea]]\n");
                for (k, v) in &t.lines {
                    s.push_str(&format!("{k} = {v}\n"));
                }
            }
            s
        }
    }
}

fn document(g: &mut Rng) -> String {
    let mut root = String::new();
    let mut sections: Vec<String> = Vec::new();
    if g.below(3) == 0 {
        root.push_str(&format!("version = {}\n", if g.below(5) == 0 { odd(g) } else { g.pick(&["1", "2"]).to_string() }));
    }
    if g.below(20) == 0 {
        root.push_str("nom = 1\n");
    }
    if g.below(25) != 0 {
        sections.push(receiver(g));
    }
    if g.below(2) == 0 {
        sections.push(ntrip(g, "ntrip"));
    }
    if g.below(2) == 0 {
        sections.push(nmea(g));
    }
    if g.below(3) == 0 {
        sections.push(api(g));
    }
    if g.below(4) == 0 {
        sections.push(ntrip(g, "ntrip_server"));
    }
    if g.below(4) == 0 {
        sections.push(local(g));
    }
    if g.below(4) == 0 {
        sections.push(hub(g));
    }
    // Les sections « clé = valeur » de la racine doivent précéder la première table.
    let (inline, tables): (Vec<String>, Vec<String>) =
        sections.into_iter().partition(|s| !s.starts_with('[') || s.starts_with("[["));
    let (aot, inl): (Vec<String>, Vec<String>) = inline.into_iter().partition(|s| s.starts_with("[["));
    for s in inl {
        root.push_str(&s);
    }
    let mut out = root;
    if g.below(6) == 0 {
        out.insert_str(0, "# Rover de RTK Community\n\n");
    }
    for s in tables.into_iter().chain(aot) {
        out.push_str(&s);
        if g.below(2) == 0 {
            out.push('\n');
        }
    }
    if g.below(10) == 0 {
        out = out.replace('\n', "\r\n");
    }
    if g.below(8) == 0 {
        // Altération : syntaxe ou structure.
        let mut b = out.into_bytes();
        match g.below(6) {
            0 if !b.is_empty() => {
                let n = g.below(b.len() as u64) as usize;
                b.truncate(n);
            }
            1 if !b.is_empty() => {
                let n = g.below(b.len() as u64) as usize;
                b.remove(n);
            }
            2 => {
                let n = g.below(b.len() as u64 + 1) as usize;
                let c = *g.pick(b"[]{}=\"'#,.\n\r \t\\x1_-+");
                b.insert(n, c);
            }
            3 => b.extend_from_slice(b"[receiver]\nkind = \"tcp\"\n"),
            4 => b.extend_from_slice(b"[api]\nenabled = true\n"),
            _ => b.extend_from_slice(g.pick(&[&b"x = 1\n"[..], b"[a.b]\nc = 1\n[a]\nd = 2\n", b"[[nmea]]\n[nmea]\n"])),
        }
        out = String::from_utf8_lossy(&b).into_owned();
    }
    out
}

fn ostr(w: &mut W, s: &Option<String>) {
    match s {
        Some(s) => w.x(s.as_bytes()),
        None => w.none(),
    };
}

fn opath(w: &mut W, s: &Option<std::path::PathBuf>) {
    match s {
        Some(s) => w.x(s.to_str().unwrap().as_bytes()),
        None => w.none(),
    };
}

fn dump(c: &Config, o: &mut W) {
    o.t(c.version);
    o.x(c.receiver.label().as_bytes());
    match &c.receiver {
        Receiver::Serial { device, baud } => {
            o.t(0).x(device.as_bytes()).t(baud);
        }
        Receiver::Tcp { address } => {
            o.t(1).x(address.as_bytes());
        }
        Receiver::Mavlink { device, baud, address, system_id, component_id, target_system, second_gps } => {
            o.t(2);
            ostr(o, device);
            o.t(baud);
            ostr(o, address);
            o.t(system_id).t(component_id).t(target_system).b(*second_gps);
        }
    }
    match c.receiver.mavlink() {
        Some(m) => o.t(m.system_id).t(m.component_id).t(m.target_system).b(m.second_gps),
        None => o.none(),
    };
    match &c.ntrip {
        None => {
            o.none();
        }
        Some(n) => {
            o.x(n.label().as_bytes()).x(n.host.as_bytes()).t(n.port).x(n.mountpoint.as_bytes()).t(n.version);
            ostr(o, &n.user);
            opath(o, &n.password_file);
            ostr(o, &n.password_env);
            o.b(n.send_gga).t(n.gga_interval_s).t(n.wait_position_s).b(n.tls).b(n.secret().is_set());
        }
    }
    o.t(c.nmea.len());
    for n in &c.nmea {
        o.x(n.label().as_bytes());
        match n {
            NmeaOutput::TcpServer { listen, max_clients } => o.t(0).x(listen.as_bytes()).t(max_clients),
            NmeaOutput::Gpsd { listen, max_clients } => o.t(1).x(listen.as_bytes()).t(max_clients),
            NmeaOutput::TcpClient { address } => o.t(2).x(address.as_bytes()),
            NmeaOutput::Udp { target, bind } => {
                o.t(3).x(target.as_bytes());
                ostr(o, bind);
                &mut *o
            }
        };
    }
    o.b(c.api.enabled).x(c.api.listen.as_bytes()).t(c.api.allowed_origins.len());
    for a in &c.api.allowed_origins {
        o.x(a.as_bytes());
    }
    match &c.hub {
        None => {
            o.none();
        }
        Some(h) => {
            o.x(h.label().as_bytes()).x(h.url.as_bytes()).x(h.token_file.to_str().unwrap().as_bytes());
            opath(o, &h.ca_file);
            o.b(h.events);
            match h.validate() {
                Ok(()) => o.t("ok"),
                Err(e) => o.x(format!("{e:#}").as_bytes()),
            };
        }
    }
    match &c.ntrip_server {
        None => {
            o.none();
        }
        Some(n) => {
            o.x(n.label().as_bytes()).x(n.host.as_bytes()).t(n.port).x(n.mountpoint.as_bytes()).t(n.version);
            ostr(o, &n.user);
            opath(o, &n.password_file);
            ostr(o, &n.password_env);
            o.b(n.tls).b(n.raw);
        }
    }
    match &c.ntrip_local {
        None => {
            o.none();
        }
        Some(n) => {
            o.x(n.listen.as_bytes()).x(n.mountpoint.as_bytes()).t(n.max_clients);
            opath(o, &n.password_file);
            ostr(o, &n.password_env);
        }
    }
    match c.validate() {
        Ok(()) => o.t("ok"),
        Err(e) => o.x(format!("{e:#}").as_bytes()),
    };
    let open = c.open_to_network();
    o.t(open.len());
    for s in open {
        o.x(s.as_bytes());
    }
}

fn semantic(msg: &str) -> bool {
    ["unknown field", "missing field", "invalid type", "invalid value", "unknown variant", "invalid length", "duplicate field"]
        .iter()
        .any(|p| msg.starts_with(p))
}

fn configs<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x70_4D4C);
    let exemple = include_str!("../../../espace-rover/rover/rover.example.toml");
    let mut docs: Vec<String> = vec![exemple.to_string(), String::new(), "\u{feff}nmea = []\n".into()];
    for _ in 0..30000 {
        docs.push(document(&mut g));
    }
    for d in docs {
        let mut i = W::new();
        i.x(d.as_bytes());
        let mut o = W::new();
        match Config::parse(&d) {
            Ok(cfg) => {
                o.t("O");
                dump(&cfg, &mut o);
            }
            Err(e) => {
                let te = e.root_cause().downcast_ref::<toml::de::Error>().expect("erreur toml");
                if semantic(te.message()) {
                    o.t("E").x(format!("{e:#}").as_bytes());
                } else {
                    o.t("S");
                }
            }
        }
        c.case("rv_config", &i, &o);
    }
}

fn adresses<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x50_CADD);
    let mut cases: Vec<String> = ADDRS.iter().map(|s| s.to_string()).collect();
    for _ in 0..6000 {
        let s = match g.below(6) {
            0 => format!("{}.{}.{}.{}:{}", g.below(300), g.below(300), g.below(300), g.below(300), g.below(70000)),
            1 => {
                let n = g.below(9) as usize;
                let parts: Vec<String> = (0..n)
                    .map(|_| if g.below(5) == 0 { String::new() } else { format!("{:x}", g.below(0x1ffff)) })
                    .collect();
                format!("[{}]:{}", parts.join(":"), g.below(70000))
            }
            2 => {
                let n = g.below(9) as usize;
                let parts: Vec<String> = (0..n).map(|_| format!("{:x}", g.below(0x10000))).collect();
                parts.join(":")
            }
            3 => format!("{}.{}.{}.{}", g.below(260), g.below(10), g.pick(&["0", "00", "01", "255"]), g.below(256)),
            4 => {
                let n = g.below(12) as usize;
                (0..n).map(|_| *g.pick(b"0123456789abcdef:.[]%") as char).collect()
            }
            _ => g.pick(ADDRS).to_string(),
        };
        cases.push(s);
    }
    for s in cases {
        let mut i = W::new();
        i.x(s.as_bytes());
        let mut o = W::new();
        match s.parse::<SocketAddr>() {
            Ok(a) => {
                o.x(a.to_string().as_bytes()).b(a.ip().is_loopback()).t(a.port());
            }
            Err(_) => {
                o.none();
            }
        }
        match s.parse::<IpAddr>() {
            Ok(a) => o.x(a.to_string().as_bytes()).b(a.is_loopback()),
            Err(_) => o.none(),
        };
        c.case("rv_addr", &i, &o);
    }
}

pub fn tout<O: Write>(c: &mut Corpus<O>, veut: &dyn Fn(&str) -> bool) {
    if veut("adresses") {
        adresses(c);
    }
    if veut("config") {
        configs(c);
    }
}
