//! Encrypted DNS credentials. No read-back API and no network operations.
use anyhow::{anyhow, Result};
use base64::Engine;
use ring::{
    aead::{Aad, LessSafeKey, Nonce, UnboundKey, CHACHA20_POLY1305},
    rand::{SecureRandom, SystemRandom},
};
fn key(root: &str) -> Result<LessSafeKey> {
    let salt = ring::hkdf::Salt::new(ring::hkdf::HKDF_SHA256, b"rtkc-dns-vault-v1");
    let prk = salt.extract(root.as_bytes());
    let info = [b"credentials".as_slice()];
    let okm = prk
        .expand(&info, &CHACHA20_POLY1305)
        .map_err(|_| anyhow!("vault key"))?;
    let mut bytes = [0; 32];
    okm.fill(&mut bytes).map_err(|_| anyhow!("vault key"))?;
    Ok(LessSafeKey::new(
        UnboundKey::new(&CHACHA20_POLY1305, &bytes).map_err(|_| anyhow!("vault key"))?,
    ))
}
pub fn seal(root: &str, identity: &str, secret: &[u8]) -> Result<String> {
    let mut nonce = [0; 12];
    SystemRandom::new()
        .fill(&mut nonce)
        .map_err(|_| anyhow!("vault randomness"))?;
    let mut body = secret.to_vec();
    key(root)?
        .seal_in_place_append_tag(
            Nonce::assume_unique_for_key(nonce),
            Aad::from(identity.as_bytes()),
            &mut body,
        )
        .map_err(|_| anyhow!("vault seal"))?;
    let mut out = nonce.to_vec();
    out.extend(body);
    Ok(format!(
        "v1:{}",
        base64::engine::general_purpose::STANDARD.encode(out)
    ))
}
pub fn open(root: &str, identity: &str, sealed: &str) -> Result<Vec<u8>> {
    let text = sealed
        .strip_prefix("v1:")
        .ok_or_else(|| anyhow!("vault version"))?;
    let raw = base64::engine::general_purpose::STANDARD
        .decode(text)
        .map_err(|_| anyhow!("vault encoding"))?;
    if raw.len() < 28 {
        return Err(anyhow!("vault length"));
    }
    let mut body = raw[12..].to_vec();
    let nonce = Nonce::try_assume_unique_for_key(&raw[..12]).map_err(|_| anyhow!("vault nonce"))?;
    let n = key(root)?
        .open_in_place(nonce, Aad::from(identity.as_bytes()), &mut body)
        .map_err(|_| anyhow!("vault authentication"))?
        .len();
    body.truncate(n);
    Ok(body)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn dns_vault_identity_and_root_bound() {
        let c = seal("fixture-root", "cf:zone", b"fixture-token").unwrap();
        assert_eq!(
            open("fixture-root", "cf:zone", &c).unwrap(),
            b"fixture-token"
        );
        assert!(open("wrong", "cf:zone", &c).is_err());
        assert!(open("fixture-root", "cf:other", &c).is_err());
        assert_ne!(
            c,
            seal("fixture-root", "cf:zone", b"fixture-token").unwrap()
        );
    }
    #[test]
    fn dns_vault_rejects_corruption() {
        let c = seal("fixture-root", "id", b"token").unwrap();
        for s in ["v2:bad", "v1:!", "v1:AA==", &c[..c.len() - 4]] {
            assert!(open("fixture-root", "id", s).is_err());
        }
    }
}
