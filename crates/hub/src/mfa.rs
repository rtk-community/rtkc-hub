//! Double authentification des comptes du back-office (jalon 9, demande du propriétaire du 4/11) :
//! code à usage unique TOTP (RFC 6238 : HMAC-SHA1, pas de 30 s, 6 chiffres), compatible avec toute
//! application d'authentification (le téléphone peut en plus exiger l'empreinte ou le visage pour
//! l'ouvrir). Facultative par compte ; une fois activée, la connexion la demande, et les actions
//! très sensibles (firmware des récepteurs, versions et plans OTA, jetons de station, comptes)
//! demandent un code frais au plus toutes les 5 minutes (« confirmation »).
//!
//! Le secret est gardé chiffré (ChaCha20-Poly1305, clé dérivée de `JWT_SECRET` par HKDF) : une
//! copie de la base de données seule ne le révèle pas. Un code accepté ne peut plus servir (pas
//! mémorisé par compte). Dix codes de secours (empreintes argon2) remplacent l'application perdue,
//! une fois chacun.

use anyhow::{anyhow, bail, Result};
use ring::aead::{Aad, LessSafeKey, Nonce, UnboundKey, CHACHA20_POLY1305};
use ring::rand::{SecureRandom, SystemRandom};

/// Pas TOTP (s) et nombre de chiffres.
pub const STEP_S: i64 = 30;
pub const DIGITS: u32 = 6;
/// Durée pendant laquelle un code frais vaut confirmation pour les actions sensibles.
pub const STEP_UP_S: i64 = 300;
pub const RECOVERY_CODES: usize = 10;
const B32: &[u8; 32] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

pub fn base32(b: &[u8]) -> String {
    let mut out = String::new();
    let (mut buf, mut bits) = (0u32, 0u32);
    for &x in b {
        buf = (buf << 8) | x as u32;
        bits += 8;
        while bits >= 5 {
            out.push(B32[((buf >> (bits - 5)) & 31) as usize] as char);
            bits -= 5;
        }
    }
    if bits > 0 {
        out.push(B32[((buf << (5 - bits)) & 31) as usize] as char);
    }
    out
}

pub fn unbase32(s: &str) -> Option<Vec<u8>> {
    let (mut buf, mut bits) = (0u32, 0u32);
    let mut out = Vec::new();
    for c in s.chars().filter(|c| !c.is_whitespace() && *c != '=') {
        let v = B32
            .iter()
            .position(|&x| x as char == c.to_ascii_uppercase())? as u32;
        buf = (buf << 5) | v;
        bits += 5;
        if bits >= 8 {
            out.push((buf >> (bits - 8)) as u8);
            bits -= 8;
        }
    }
    Some(out)
}

/// Code TOTP pour un pas donné.
pub fn code_at(secret: &[u8], step: i64) -> u32 {
    let key = ring::hmac::Key::new(ring::hmac::HMAC_SHA1_FOR_LEGACY_USE_ONLY, secret);
    let tag = ring::hmac::sign(&key, &(step as u64).to_be_bytes());
    let h = tag.as_ref();
    let off = (h[h.len() - 1] & 0x0f) as usize;
    let bin = ((h[off] as u32 & 0x7f) << 24)
        | ((h[off + 1] as u32) << 16)
        | ((h[off + 2] as u32) << 8)
        | h[off + 3] as u32;
    bin % 10u32.pow(DIGITS)
}

/// Vérifie un code à l'instant `now` (s), à un pas près de part et d'autre, strictement après le
/// dernier pas accepté (un code ne sert qu'une fois). Rend le pas accepté.
pub fn verify(secret: &[u8], code: &str, now: i64, last_step: i64) -> Option<i64> {
    let c: String = code.chars().filter(|c| !c.is_whitespace()).collect();
    if c.len() != DIGITS as usize || !c.chars().all(|x| x.is_ascii_digit()) {
        return None;
    }
    let want: u32 = c.parse().ok()?;
    let t = now.div_euclid(STEP_S);
    // Comparaison sans court-circuit sur les trois pas.
    let mut found = None;
    for step in [t - 1, t, t + 1] {
        if step > last_step && code_at(secret, step) == want && found.is_none() {
            found = Some(step);
        }
    }
    found
}

pub fn new_secret() -> Result<Vec<u8>> {
    let mut s = vec![0u8; 20];
    SystemRandom::new()
        .fill(&mut s)
        .map_err(|_| anyhow!("aléa indisponible"))?;
    Ok(s)
}

fn key(jwt_secret: &str) -> Result<LessSafeKey> {
    let salt = ring::hkdf::Salt::new(ring::hkdf::HKDF_SHA256, b"rtkc-hub-totp");
    let prk = salt.extract(jwt_secret.as_bytes());
    let okm = prk
        .expand(&[b"v1"], &CHACHA20_POLY1305)
        .map_err(|_| anyhow!("dérivation de clé"))?;
    let mut k = [0u8; 32];
    okm.fill(&mut k).map_err(|_| anyhow!("dérivation de clé"))?;
    Ok(LessSafeKey::new(
        UnboundKey::new(&CHACHA20_POLY1305, &k).map_err(|_| anyhow!("clé"))?,
    ))
}

/// Chiffre un secret pour la base de données : `v1:<base64(nonce ‖ chiffré)>`.
pub fn seal(jwt_secret: &str, secret: &[u8]) -> Result<String> {
    use base64::Engine;
    let k = key(jwt_secret)?;
    let mut nonce = [0u8; 12];
    SystemRandom::new()
        .fill(&mut nonce)
        .map_err(|_| anyhow!("aléa indisponible"))?;
    let mut buf = secret.to_vec();
    k.seal_in_place_append_tag(Nonce::assume_unique_for_key(nonce), Aad::empty(), &mut buf)
        .map_err(|_| anyhow!("chiffrement"))?;
    let mut out = nonce.to_vec();
    out.extend(buf);
    Ok(format!(
        "v1:{}",
        base64::engine::general_purpose::STANDARD.encode(out)
    ))
}

pub fn open(jwt_secret: &str, sealed: &str) -> Result<Vec<u8>> {
    use base64::Engine;
    let Some(b64) = sealed.strip_prefix("v1:") else {
        bail!("format de secret inconnu");
    };
    let raw = base64::engine::general_purpose::STANDARD.decode(b64)?;
    if raw.len() < 12 + 16 {
        bail!("secret tronqué");
    }
    let (n, c) = raw.split_at(12);
    let mut buf = c.to_vec();
    let nonce = Nonce::try_assume_unique_for_key(n).map_err(|_| anyhow!("nonce"))?;
    let plain = key(jwt_secret)?
        .open_in_place(nonce, Aad::empty(), &mut buf)
        .map_err(|_| anyhow!("secret illisible (JWT_SECRET changé ?)"))?;
    Ok(plain.to_vec())
}

fn pct(s: &str) -> String {
    s.bytes()
        .map(|b| match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'.' | b'_' | b'~' => {
                (b as char).to_string()
            }
            _ => format!("%{b:02X}"),
        })
        .collect()
}

/// Adresse `otpauth://` à scanner dans l'application d'authentification.
pub fn otpauth_uri(issuer: &str, account: &str, secret: &[u8]) -> String {
    format!(
        "otpauth://totp/{}:{}?secret={}&issuer={}&algorithm=SHA1&digits={DIGITS}&period={STEP_S}",
        pct(issuer),
        pct(account),
        base32(secret),
        pct(issuer)
    )
}

/// QR code SVG de l'adresse (rendu par le navigateur, aucune requête externe).
pub fn qr_svg(uri: &str) -> Result<String> {
    use qrcode::render::svg;
    let code = qrcode::QrCode::with_error_correction_level(uri, qrcode::EcLevel::M)?;
    Ok(code
        .render::<svg::Color>()
        .min_dimensions(200, 200)
        .quiet_zone(true)
        .dark_color(svg::Color("#000000"))
        .light_color(svg::Color("#ffffff"))
        .build())
}

/// Codes de secours lisibles « ABCDE-FGHJK » (sans I, O, 0, 1).
pub fn recovery_codes() -> Vec<String> {
    const A: &[u8] = b"ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    let rng = SystemRandom::new();
    (0..RECOVERY_CODES)
        .map(|_| {
            let mut b = [0u8; 10];
            let _ = rng.fill(&mut b);
            let s: String = b.iter().map(|x| A[*x as usize % A.len()] as char).collect();
            format!("{}-{}", &s[..5], &s[5..])
        })
        .collect()
}

/// Forme comparée d'un code de secours (majuscules, sans tiret ni espace).
pub fn normalize_recovery(s: &str) -> String {
    s.chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .map(|c| c.to_ascii_uppercase())
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn vecteurs_rfc6238_sha1() {
        // RFC 6238, annexe B (8 chiffres) : 94287082, 07081804, 14050471 → 6 derniers chiffres.
        let s = b"12345678901234567890";
        assert_eq!(code_at(s, 59 / 30), 287082);
        assert_eq!(code_at(s, 1111111109 / 30), 81804);
        assert_eq!(code_at(s, 1111111111 / 30), 50471);
        assert_eq!(base32(s), "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ");
        assert_eq!(
            unbase32("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ").unwrap(),
            s.to_vec()
        );
    }

    #[test]
    fn verification_fenetre_et_rejeu() {
        let s = b"12345678901234567890";
        let now = 1111111109;
        let t = now / 30;
        let c = format!("{:06}", code_at(s, t));
        assert_eq!(verify(s, &c, now, 0), Some(t));
        // Rejeu du même code : refusé.
        assert_eq!(verify(s, &c, now, t), None);
        // Pas précédent et suivant acceptés, deux pas d'écart refusés.
        assert!(verify(s, &format!("{:06}", code_at(s, t - 1)), now, 0).is_some());
        assert!(verify(s, &format!("{:06}", code_at(s, t + 1)), now, 0).is_some());
        assert!(verify(s, &format!("{:06}", code_at(s, t - 2)), now, 0).is_none());
        assert!(verify(s, "12345", now, 0).is_none());
        assert!(verify(s, "abcdef", now, 0).is_none());
        assert_eq!(
            verify(s, &format!("{} {}", &c[..3], &c[3..]), now, 0),
            Some(t)
        );
    }

    #[test]
    fn secret_chiffre_et_adresse() {
        let s = new_secret().unwrap();
        let sealed = seal("jwt-secret-de-test-0123456789abcdef", &s).unwrap();
        assert!(sealed.starts_with("v1:") && !sealed.contains(&base32(&s)));
        assert_eq!(
            open("jwt-secret-de-test-0123456789abcdef", &sealed).unwrap(),
            s
        );
        assert!(open("autre-secret", &sealed).is_err());
        let uri = otpauth_uri("Hub de RTK Community", "admin@hub 1", &s);
        assert!(
            uri.starts_with("otpauth://totp/Hub%20de%20RTK%20Community:admin%40hub%201?secret=")
        );
        assert!(qr_svg(&uri).unwrap().contains("<svg"));
        let r = recovery_codes();
        assert_eq!(r.len(), RECOVERY_CODES);
        assert!(r
            .iter()
            .all(|c| c.len() == 11 && !c.contains('O') && !c.contains('1')));
        assert_eq!(normalize_recovery("abcde fghjk"), "ABCDEFGHJK");
    }
}
