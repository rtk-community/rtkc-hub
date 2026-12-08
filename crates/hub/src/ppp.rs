//! PPP temps réel sur les bases (service `gnss-ppp live`) : réglages, écriture des solutions,
//! adoption d'une solution comme coordonnées de référence.
//!
//! Le moteur (crate `gnss-engine`) calcule la position d'une base à partir de son propre flux
//! (observations MSM, éphémérides) et de corrections SSR lues sur un mountpoint du caster :
//! la sortie combinée de `gnss-ssr` par défaut, ou un flux désigné dans `ssr_config`.
//! L'écart entre la solution et la référence déclarée de la base (E, N, U) est le contrôle de
//! coordonnées ; une solution fixée stable peut être adoptée comme référence (`ref_source = ppp`).

use crate::alerts::{self, Level};
use gnss_engine::frames::RefFrame;
use gnss_engine::models::Geodetic;
use gnss_engine::ppp::Solution;
use serde::Serialize;
use serde_json::json;
use sqlx::PgPool;

/// Réglages du PPP (ligne `ssr_config`).
#[derive(Debug, Clone, Serialize)]
pub struct PppSettings {
    /// Mountpoint SSR utilisé (sortie combinée si `ppp_mountpoint` est vide).
    pub ssr_mountpoint: String,
    pub interval_s: f64,
    pub log_interval_s: f64,
    pub offset_warn_m: f64,
    pub ar: bool,
    /// Extraction de l'atmosphère des bases fixées (ZWD, STEC) pour le champ régional.
    pub atmo: bool,
    /// Contrainte ionosphérique du message VTEC reçu (PPP-RTK).
    pub iono_constraint: bool,
    /// La combinaison SSR du hub est-elle active (sinon le mountpoint doit exister par ailleurs) ?
    pub combined_enabled: bool,
    /// Rayon de recherche d'une référence pour les lignes de base RTK (km).
    pub rtk_max_km: f64,
    /// Nombre de voisines par base contrôlée (ajustement réseau à partir de 2).
    pub rtk_neighbours: i32,
}

#[derive(sqlx::FromRow)]
struct Row {
    enabled: bool,
    output_mountpoint: String,
    ppp_mountpoint: Option<String>,
    ppp_interval_s: f64,
    ppp_log_interval_s: f64,
    ppp_offset_warn_m: f64,
    ppp_ar: bool,
    atmo_enabled: bool,
    ppp_iono_constraint: bool,
    rtk_max_km: f64,
    rtk_neighbours: i32,
}

pub async fn settings(pool: &PgPool) -> anyhow::Result<PppSettings> {
    let r: Row = sqlx::query_as(
        "SELECT enabled, output_mountpoint, ppp_mountpoint, ppp_interval_s, ppp_log_interval_s, ppp_offset_warn_m, ppp_ar,
                atmo_enabled, ppp_iono_constraint, rtk_max_km, rtk_neighbours
           FROM ssr_config WHERE id = 1",
    )
    .fetch_one(pool)
    .await?;
    let ssr_mountpoint = match r.ppp_mountpoint.as_deref().map(str::trim) {
        Some(m) if !m.is_empty() => m.to_string(),
        _ => r.output_mountpoint.clone(),
    };
    Ok(PppSettings {
        ssr_mountpoint,
        interval_s: r.ppp_interval_s.max(1.0),
        log_interval_s: r.ppp_log_interval_s.max(5.0),
        offset_warn_m: r.ppp_offset_warn_m.max(0.001),
        ar: r.ppp_ar,
        atmo: r.atmo_enabled,
        iono_constraint: r.ppp_iono_constraint,
        combined_enabled: r.enabled,
        rtk_max_km: r.rtk_max_km,
        rtk_neighbours: r.rtk_neighbours,
    })
}

/// Base suivie en PPP.
#[derive(sqlx::FromRow, Clone, PartialEq, Debug)]
pub struct Target {
    pub mountpoint: String,
    pub origin: String,
    pub ref_x: Option<f64>,
    pub ref_y: Option<f64>,
    pub ref_z: Option<f64>,
    /// Type d'antenne (1033 vue par le QC, nom IGS attendu) pour le modèle ANTEX.
    pub antenna: Option<String>,
    pub antenna_serial: Option<String>,
    /// Repère des coordonnées de référence (NULL : repère du réseau, `REF_FRAME`).
    pub ref_frame: Option<String>,
    /// Antenne annoncée par la base (1033), avant substitution de l'antenne réelle.
    pub announced_antenna: Option<String>,
    /// Point de la référence (`arp`, `apc_l1`, `marker` ; NULL : déduit de l'antenne annoncée).
    pub ref_point: Option<String>,
    pub arp_height_m: Option<f64>,
}

impl Target {
    /// Point auquel se rapporte la position de référence.
    pub fn ref_point(&self) -> RefPoint {
        ref_point_of(self.ref_point.as_deref(), self.announced_antenna.as_deref())
    }

    pub fn reference(&self) -> Option<[f64; 3]> {
        Some([self.ref_x?, self.ref_y?, self.ref_z?])
    }

    /// Repère dans lequel exprimer les solutions PPP de cette base.
    pub fn frame(&self) -> RefFrame {
        frame_of(self.ref_frame.as_deref())
    }
}

/// Repère du réseau (`REF_FRAME`, ETRF2000 par défaut : RGF93 v2b / ETRS89).
pub fn network_frame() -> RefFrame {
    std::env::var("REF_FRAME")
        .ok()
        .and_then(|s| RefFrame::parse(&s))
        .unwrap_or(RefFrame::Etrf2000)
}

/// Repère d'une base : le sien s'il est renseigné et reconnu, sinon celui du réseau.
pub fn frame_of(base: Option<&str>) -> RefFrame {
    base.and_then(RefFrame::parse).unwrap_or_else(network_frame)
}

/// Point auquel se rapporte une position de référence.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RefPoint {
    /// Point de référence de l'antenne (ARP) : RTCM 1005 avec une antenne réelle annoncée.
    Arp,
    /// Centre de phase L1 : bases qui annoncent ADVNULLANTENNA (convention Centipède).
    ApcL1,
    /// Repère au sol : ARP moins la hauteur d'antenne.
    Marker,
}

impl RefPoint {
    pub fn parse(s: &str) -> Option<Self> {
        match s.trim().to_ascii_lowercase().as_str() {
            "arp" => Some(Self::Arp),
            "apc_l1" | "l1_pc" => Some(Self::ApcL1),
            "marker" => Some(Self::Marker),
            _ => None,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::Arp => "arp",
            Self::ApcL1 => "apc_l1",
            Self::Marker => "marker",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Arp => "ARP",
            Self::ApcL1 => "centre de phase L1",
            Self::Marker => "repère au sol",
        }
    }
}

/// Antenne « nulle » annoncée (ADVNULLANTENNA, NONE, rien) : la position annoncée est alors celle
/// du centre de phase, pas d'un ARP.
pub fn is_null_antenna(a: Option<&str>) -> bool {
    crate::survey::is_null_antenna(a.unwrap_or(""))
}

/// Point de la référence : celui enregistré, sinon déduit de l'antenne annoncée (une antenne
/// nulle annoncée → centre de phase L1 ; antenne réelle **ou 1033 pas encore vue** → ARP,
/// définition de la 1005).
pub fn ref_point_of(stored: Option<&str>, announced_antenna: Option<&str>) -> RefPoint {
    let announced = announced_antenna.map(str::trim).filter(|a| !a.is_empty());
    stored.and_then(RefPoint::parse).unwrap_or(match announced {
        Some(a) if is_null_antenna(Some(a)) => RefPoint::ApcL1,
        _ => RefPoint::Arp,
    })
}

/// Décalage local (Est, Nord, Haut, m) de l'ARP vers le point `p` : PCO L1 GPS de l'antenne réelle
/// (centre de phase L1), moins la hauteur d'antenne (repère au sol). `None` si l'information
/// manque (antenne sans PCO dans l'ANTEX, hauteur inconnue).
pub fn arp_to_point_enu(
    p: RefPoint,
    model: Option<&gnss_engine::models::AntennaModel>,
    arp_height_m: Option<f64>,
) -> Option<[f64; 3]> {
    match p {
        RefPoint::Arp => Some([0.0; 3]),
        RefPoint::ApcL1 => {
            // ANTEX : (Nord, Est, Haut).
            let pco = model?.pco.get(&('G', 1))?;
            Some([pco[1], pco[0], pco[2]])
        }
        RefPoint::Marker => Some([0.0, 0.0, -arp_height_m?]),
    }
}

/// Déplace une position ECEF d'un décalage local (Est, Nord, Haut).
pub fn shift_enu(pos: &[f64; 3], d: &[f64; 3]) -> [f64; 3] {
    let (e, n, u) = Geodetic::from_ecef(pos).enu_axes();
    let mut out = *pos;
    for k in 0..3 {
        out[k] += e[k] * d[0] + n[k] * d[1] + u[k] * d[2];
    }
    out
}

/// Position du repère `from` exprimée dans le repère `to` à l'époque `t` (via ITRF2020).
pub fn change_frame(
    p: &[f64; 3],
    from: RefFrame,
    to: RefFrame,
    t: gnss_engine::time::Epoch,
) -> [f64; 3] {
    if from == to {
        return *p;
    }
    to.from_itrf2020(&from.to_itrf2020(p, t), t)
}

/// Écart dont le repère serait la cause : la solution exprimée dans l'autre repère (ITRF2020 ↔
/// ETRF2000, ≈ 1 m en 2026) colle à la référence alors que la solution dans le repère déclaré s'en
/// écarte. Renvoie le nom du repère qui semble être celui de la référence.
pub fn frame_mismatch(
    declared: &[f64; 3],
    in_frame: &[f64; 3],
    frame: RefFrame,
    itrf: &[f64; 3],
    t: gnss_engine::time::Epoch,
) -> Option<&'static str> {
    let other = match frame {
        RefFrame::Etrf2000 => RefFrame::Itrf2020,
        RefFrame::Itrf2020 => RefFrame::Etrf2000,
    };
    let alt = other.from_itrf2020(itrf, t);
    let d = |a: &[f64; 3]| gnss_engine::models::norm(&gnss_engine::models::sub(a, declared));
    (d(&alt) < 0.10 && d(in_frame) > 0.30).then_some(other.name())
}

/// Solution PPP (IGS20 ≈ ITRF2020, époque de la mesure) exprimée dans le repère `frame` : position
/// transformée ; la covariance est inchangée (rotations de l'ordre de 1e-7).
pub fn to_frame(mut s: gnss_engine::ppp::Solution, frame: RefFrame) -> gnss_engine::ppp::Solution {
    s.pos = frame.from_itrf2020(&s.pos, s.t);
    s
}

/// ANTEX des antennes récepteur : le fichier `PPP_ANTEX` (p. ex. igs20.atx, aussi les antennes
/// satellites) et tous les autres `*.atx` de son dossier (calibrations individuelles, NGS…).
pub fn load_antex() -> Option<gnss_engine::products::Antex> {
    let main = std::env::var("PPP_ANTEX")
        .ok()
        .filter(|p| !p.trim().is_empty())?;
    let main = std::path::PathBuf::from(main.trim());
    let mut atx = match crate::textfile::read_lossy(&main)
        .map_err(|e| e.to_string())
        .and_then(|t| gnss_engine::products::parse_antex(&t).map_err(|e| e.to_string()))
    {
        Ok(a) => {
            tracing::info!("ANTEX {} chargé", main.display());
            a
        }
        Err(e) => {
            tracing::warn!("ANTEX {} : {e} (PCO/PCV récepteur ignorés)", main.display());
            gnss_engine::products::Antex::default()
        }
    };
    if let Some(dir) = main.parent() {
        let mut extra: Vec<_> = std::fs::read_dir(dir)
            .into_iter()
            .flatten()
            .flatten()
            .map(|e| e.path())
            .filter(|p| p != &main && p.extension().is_some_and(|x| x.eq_ignore_ascii_case("atx")))
            .collect();
        extra.sort();
        for p in extra {
            match crate::textfile::read_lossy(&p)
                .map_err(|e| e.to_string())
                .and_then(|t| gnss_engine::products::parse_antex(&t).map_err(|e| e.to_string()))
            {
                Ok(a) => {
                    tracing::info!("ANTEX {} : {} antennes", p.display(), a.receivers.len());
                    atx.merge_receivers(a);
                }
                Err(e) => tracing::warn!("ANTEX {} illisible : {e}", p.display()),
            }
        }
    }
    (!atx.receivers.is_empty() || !atx.satellites.is_empty()).then_some(atx)
}

pub async fn targets(pool: &PgPool) -> anyhow::Result<Vec<Target>> {
    Ok(sqlx::query_as(
        "SELECT mountpoint, origin, ref_x, ref_y, ref_z, base_antenna(mountpoint, receiver) AS antenna,
                receiver->>'antenna_serial' AS antenna_serial, ref_frame,
                receiver->>'antenna' AS announced_antenna, ref_point, arp_height_m
           FROM bases WHERE ppp_enabled AND state NOT IN ('archived') ORDER BY mountpoint",
    )
    .fetch_all(pool)
    .await?)
}

/// État sans solution (connexion, attente, erreur).
pub async fn set_status(pool: &PgPool, mp: &str, status: &str, detail: Option<&str>) {
    let _ = sqlx::query(
        "INSERT INTO base_ppp_state (mountpoint, status, detail, updated_at, since)
         VALUES ($1, $2, $3, now(), now())
         ON CONFLICT (mountpoint) DO UPDATE SET
            status = EXCLUDED.status, detail = EXCLUDED.detail, updated_at = now(),
            since = CASE WHEN base_ppp_state.status = EXCLUDED.status THEN base_ppp_state.since ELSE now() END",
    )
    .bind(mp)
    .bind(status)
    .bind(detail)
    .execute(pool)
    .await;
}

/// Moyenne glissante des solutions fixées.
#[derive(Debug, Default, Clone)]
pub struct Mean {
    pub sum: [f64; 3],
    pub n: i64,
}

impl Mean {
    pub fn push(&mut self, p: &[f64; 3]) {
        for (s, v) in self.sum.iter_mut().zip(p) {
            *s += v;
        }
        self.n += 1;
    }
    pub fn value(&self) -> Option<[f64; 3]> {
        (self.n > 0).then(|| {
            let n = self.n as f64;
            [self.sum[0] / n, self.sum[1] / n, self.sum[2] / n]
        })
    }
}

/// Informations de flux jointes à l'état.
#[derive(Debug, Clone, Serialize, Default)]
pub struct FeedInfo {
    pub frames: u64,
    pub ephemerides: u64,
    pub msm: u64,
    pub epochs: u64,
    pub processed: u64,
    pub errors: u64,
    pub last_error: Option<String>,
    pub ssr_sats: usize,
    pub ssr_messages: u64,
    pub provider: String,
    /// Modèle d'antenne récepteur appliqué (nom ANTEX), ou None (PCO/PCV ignorés).
    pub antenna_model: Option<String>,
    /// Point auquel les solutions sont exprimées (celui de la référence), en clair.
    pub point: Option<String>,
    /// Époques sautées parce qu'en retard sur le fil de l'eau du flux ([`LiveEdge`]) : le service
    /// ne tient pas la cadence (machine surchargée).
    pub late: u64,
    /// Retard (s) de la dernière époque traitée sur le fil de l'eau de son flux.
    pub lag_s: f64,
}

/// Retard maximal (s) d'une époque sur le fil de l'eau de son flux ; au-delà elle est sautée.
/// Loin sous l'âge maximal des corrections d'horloge SSR (60 s, `SsrOptions::max_age_clock_s`) :
/// le magasin SSR ne garde que les dernières corrections reçues, et des observations traitées
/// avec plus d'une minute de retard n'en trouvent plus aucune d'utilisable.
pub const MAX_LAG_S: f64 = 10.0;

/// Durée (s) pendant laquelle toutes les époques se présentent en retard, sans que ce retard se
/// résorbe, avant qu'il soit tenu pour la nouvelle latence du flux (liaison dégradée, horloge du
/// récepteur recalée).
const LAG_REBASE_AFTER_S: f64 = 30.0;

/// Fil de l'eau d'un flux d'observations temps réel.
///
/// Un service qui calcule moins vite que le flux n'arrive (machine surchargée, binaire non
/// optimisé) prend du retard sans limite si chaque époque est traitée à son tour : les octets
/// s'accumulent dans la connexion. Les corrections SSR, elles, avancent en temps réel ; au-delà de
/// leur âge maximal, plus aucun satellite n'est utilisable (« pas assez de satellites utilisables
/// (0) », essai de bout en bout du 10/11/2026). Le temps réel ne traite donc pas le passé : une
/// époque en retard de plus de [`MAX_LAG_S`] est sautée (cela ne coûte rien, le retard se résorbe),
/// et le filtre continue à la cadence que la machine soutient.
///
/// Le retard se mesure par rapport à la latence propre du flux (la plus petite vue entre l'heure
/// d'une époque et son traitement), pas à l'heure de l'époque : un flux qui arrive avec 20 s de
/// délai (relais, liaison lente) ou d'un récepteur mal à l'heure est traité normalement.
#[derive(Debug, Default, Clone)]
pub struct LiveEdge {
    /// Latence propre du flux (s) : la plus petite vue.
    latency_s: Option<f64>,
    /// Série en cours d'époques en retard : instant (s) et retard (s) à son début, ou au dernier
    /// moment où ce retard s'est résorbé d'au moins une seconde.
    late_since: Option<(f64, f64)>,
    /// Retard (s) de la dernière époque présentée sur le fil de l'eau.
    pub lag_s: f64,
    /// Époques sautées.
    pub skipped: u64,
}

impl LiveEdge {
    /// L'époque datée `epoch_s`, sur le point d'être traitée à l'instant `now_s` (même échelle de
    /// temps, en secondes), est-elle en retard sur le fil de l'eau ? Vrai : à sauter.
    pub fn late(&mut self, epoch_s: f64, now_s: f64) -> bool {
        let latency = now_s - epoch_s;
        let base = self.latency_s.map_or(latency, |b| b.min(latency));
        self.latency_s = Some(base);
        self.lag_s = latency - base;
        if self.lag_s <= MAX_LAG_S {
            self.late_since = None;
            return false;
        }
        // En retard. Un rattrapage résorbe le retard (sauter ne coûte rien) ; des époques qui se
        // présentent toutes avec le même retard pendant longtemps, c'est le flux qui arrive
        // désormais plus tard : sa latence est mise à jour, pour ne pas tout refuser indéfiniment.
        match self.late_since {
            Some((_, lag0)) if self.lag_s > lag0 - 1.0 => {}
            _ => self.late_since = Some((now_s, self.lag_s)),
        }
        if self
            .late_since
            .is_some_and(|(since, _)| now_s - since > LAG_REBASE_AFTER_S)
        {
            self.latency_s = Some(latency);
            self.late_since = None;
            self.lag_s = 0.0;
            return false;
        }
        self.skipped += 1;
        true
    }
}

/// Fixation « solide » : ambiguïtés fixées **et** position resserrée (une fixation partielle sur
/// un arc court laisse la position incertaine ; elle ne compte ni pour l'alerte ni pour la moyenne).
pub fn solid_fix(s: &Solution) -> bool {
    let sh = (s.sigma_enu[0].powi(2) + s.sigma_enu[1].powi(2)).sqrt();
    s.fixed && sh < 0.02 && s.sigma_enu[2] < 0.05
}

/// Qualificatif d'une solution.
pub fn status_of(s: &Solution) -> &'static str {
    let sh = (s.sigma_enu[0].powi(2) + s.sigma_enu[1].powi(2)).sqrt();
    if solid_fix(s) {
        "fixed"
    } else if sh < 0.1 {
        "float"
    } else {
        "converging"
    }
}

/// Écart ENU (m) d'une position à la référence.
pub fn offset_enu(pos: &[f64; 3], reference: &[f64; 3]) -> [f64; 3] {
    Geodetic::from_ecef(reference).to_enu(&gnss_engine::models::sub(pos, reference))
}

/// Écrit la solution dans l'état de la base et, si `log`, dans l'historique.
#[allow(clippy::too_many_arguments)]
pub async fn store_solution(
    pool: &PgPool,
    mp: &str,
    s: &Solution,
    reference: Option<[f64; 3]>,
    mean: &Mean,
    ssr_mountpoint: &str,
    ssr_age_s: Option<f64>,
    feed: &FeedInfo,
    log: bool,
) -> anyhow::Result<()> {
    let geo = s.geodetic();
    let d = reference.map(|r| offset_enu(&s.pos, &r));
    let status = status_of(s);
    let at = horodate::Horodate::from_timestamp_millis((s.t.to_unix_utc() * 1000.0) as i64);
    let m = mean.value();
    sqlx::query(
        "INSERT INTO base_ppp_state (mountpoint, status, detail, updated_at, since, at, x, y, z, lat, lon, h,
            sigma_e, sigma_n, sigma_u, de, dn, du, n_sat, n_obs, n_rejected, fixed, ratio, rms_code, rms_phase,
            ztd_wet, epochs, mean_x, mean_y, mean_z, mean_n, ssr_mountpoint, ssr_age_s, feed, ar)
         VALUES ($1, $2, NULL, now(), now(), $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18,
            $19, $20, $21, $22, $23, $24, $25, $26, $27, $28, $29, $30, $31, $32)
         ON CONFLICT (mountpoint) DO UPDATE SET
            status = EXCLUDED.status, detail = NULL, updated_at = now(),
            since = CASE WHEN base_ppp_state.status = EXCLUDED.status THEN base_ppp_state.since ELSE now() END,
            at = EXCLUDED.at, x = EXCLUDED.x, y = EXCLUDED.y, z = EXCLUDED.z, lat = EXCLUDED.lat, lon = EXCLUDED.lon,
            h = EXCLUDED.h, sigma_e = EXCLUDED.sigma_e, sigma_n = EXCLUDED.sigma_n, sigma_u = EXCLUDED.sigma_u,
            de = EXCLUDED.de, dn = EXCLUDED.dn, du = EXCLUDED.du, n_sat = EXCLUDED.n_sat, n_obs = EXCLUDED.n_obs,
            n_rejected = EXCLUDED.n_rejected, fixed = EXCLUDED.fixed, ratio = EXCLUDED.ratio,
            rms_code = EXCLUDED.rms_code, rms_phase = EXCLUDED.rms_phase, ztd_wet = EXCLUDED.ztd_wet,
            epochs = EXCLUDED.epochs, mean_x = EXCLUDED.mean_x, mean_y = EXCLUDED.mean_y, mean_z = EXCLUDED.mean_z,
            mean_n = EXCLUDED.mean_n, ssr_mountpoint = EXCLUDED.ssr_mountpoint, ssr_age_s = EXCLUDED.ssr_age_s,
            feed = EXCLUDED.feed, ar = EXCLUDED.ar",
    )
    .bind(mp)
    .bind(status)
    .bind(at)
    .bind(s.pos[0])
    .bind(s.pos[1])
    .bind(s.pos[2])
    .bind(geo.lat.to_degrees())
    .bind(geo.lon.to_degrees())
    .bind(geo.h)
    .bind(s.sigma_enu[0])
    .bind(s.sigma_enu[1])
    .bind(s.sigma_enu[2])
    .bind(d.map(|v| v[0]))
    .bind(d.map(|v| v[1]))
    .bind(d.map(|v| v[2]))
    .bind(s.n_sat as i32)
    .bind(s.n_obs as i32)
    .bind(s.n_rejected as i32)
    .bind(s.fixed)
    .bind(s.ratio)
    .bind(s.rms_code)
    .bind(s.rms_phase)
    .bind(s.ztd_wet)
    .bind(s.epochs as i64)
    .bind(m.map(|v| v[0]))
    .bind(m.map(|v| v[1]))
    .bind(m.map(|v| v[2]))
    .bind(mean.n as i32)
    .bind(ssr_mountpoint)
    .bind(ssr_age_s)
    .bind(json!(feed))
    .bind(s.ar.as_ref().map(|a| json!(a)))
    .execute(pool)
    .await?;
    if log {
        sqlx::query(
            "INSERT INTO base_ppp (mountpoint, at, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, ztd_wet, x, y, z)
             VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14)",
        )
        .bind(mp)
        .bind(d.map(|v| v[0]))
        .bind(d.map(|v| v[1]))
        .bind(d.map(|v| v[2]))
        .bind(s.sigma_enu[0])
        .bind(s.sigma_enu[1])
        .bind(s.sigma_enu[2])
        .bind(s.n_sat as i32)
        .bind(s.fixed)
        .bind(s.ratio)
        .bind(s.ztd_wet)
        .bind(s.pos[0])
        .bind(s.pos[1])
        .bind(s.pos[2])
        .execute(pool)
        .await?;
        alerts::notify_event(
            pool,
            json!({
                "type": "ppp_state", "mountpoint": mp, "status": status, "fixed": s.fixed,
                "de": d.map(|v| v[0]), "dn": d.map(|v| v[1]), "du": d.map(|v| v[2]),
                "sigma_enu": s.sigma_enu, "n_sat": s.n_sat,
            }),
        )
        .await;
    }
    Ok(())
}

/// Alerte d'écart à la référence : ouverte quand une solution fixée s'écarte de plus de
/// `warn_m` (horizontal ou vertical), résolue quand elle revient dessous.
pub async fn check_offset(
    pool: &PgPool,
    mp: &str,
    s: &Solution,
    reference: Option<[f64; 3]>,
    warn_m: f64,
    frame_hint: Option<&str>,
) {
    let Some(r) = reference else {
        return;
    };
    if !solid_fix(s) {
        return;
    }
    let d = offset_enu(&s.pos, &r);
    let dh = (d[0] * d[0] + d[1] * d[1]).sqrt();
    let off = dh > warn_m || d[2].abs() > warn_m;
    let hint = frame_hint
        .map(|f| {
            format!(
                " ; la référence semble exprimée en {f} : vérifier le repère déclaré de la base"
            )
        })
        .unwrap_or_default();
    alerts::set(
        pool,
        off,
        &format!("ppp:offset:{mp}"),
        Level::Warning,
        "ppp",
        Some(mp),
        &format!(
            "position PPP à {:.3} m (horizontal) / {:+.3} m (vertical) de la référence{hint}",
            dh, d[2]
        ),
        Some(json!({"de": d[0], "dn": d[1], "du": d[2], "sigma_enu": s.sigma_enu, "frame_hint": frame_hint})),
    )
    .await;
}

/// Adopte la moyenne des solutions fixées comme référence de la base (`ref_source = ppp`).
/// Retourne la position adoptée et le nombre de solutions moyennées.
pub async fn adopt_reference(
    pool: &PgPool,
    mp: &str,
    min_n: i64,
) -> anyhow::Result<Option<([f64; 3], i64)>> {
    type MeanRow = (Option<f64>, Option<f64>, Option<f64>, Option<i32>);
    let r: Option<MeanRow> = sqlx::query_as(
        "SELECT mean_x, mean_y, mean_z, mean_n FROM base_ppp_state WHERE mountpoint = $1",
    )
    .bind(mp)
    .fetch_optional(pool)
    .await?;
    let Some((Some(x), Some(y), Some(z), Some(n))) = r else {
        return Ok(None);
    };
    if (n as i64) < min_n {
        return Ok(None);
    }
    sqlx::query(
        "UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = 'ppp', updated_at = now() WHERE mountpoint = $1",
    )
    .bind(mp)
    .bind(x)
    .bind(y)
    .bind(z)
    .execute(pool)
    .await?;
    sqlx::query(
        "INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES ($1, 'ppp', $2, $3, $4)",
    )
    .bind(mp)
    .bind(x)
    .bind(y)
    .bind(z)
    .execute(pool)
    .await
    .ok();
    Ok(Some(([x, y, z], n as i64)))
}

/// Écrit l'atmosphère extraite d'une base (une ligne par base, remplacée).
pub async fn store_atmo(pool: &PgPool, a: &gnss_engine::atmo::StationAtmo) -> anyhow::Result<()> {
    let (w, tow) = a.t.to_gps();
    sqlx::query(
        "INSERT INTO base_atmo (mountpoint, at, t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma, slants)
         VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9)
         ON CONFLICT (mountpoint) DO UPDATE SET at = now(), t_gps_s = EXCLUDED.t_gps_s, lat = EXCLUDED.lat,
            lon = EXCLUDED.lon, h = EXCLUDED.h, zhd = EXCLUDED.zhd, zwd = EXCLUDED.zwd, zwd_sigma = EXCLUDED.zwd_sigma,
            slants = EXCLUDED.slants",
    )
    .bind(&a.station)
    .bind(w as f64 * 604_800.0 + tow)
    .bind(a.pos.lat.to_degrees())
    .bind(a.pos.lon.to_degrees())
    .bind(a.pos.h)
    .bind(a.zhd)
    .bind(a.zwd)
    .bind(a.zwd_sigma)
    .bind(json!(a.slants))
    .execute(pool)
    .await?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_engine::models::{norm, sub, AntennaModel};
    use gnss_engine::time::Epoch;

    // Point fictif (45° N, 4° E, 200 m).
    const P: [f64; 3] = [4506727.331382301, 315141.0745822487, 4487489.830222157];

    #[test]
    fn convention_de_point() {
        assert!(is_null_antenna(Some("ADVNULLANTENNA")));
        assert!(is_null_antenna(Some("ADVNULLANTENNA NONE")));
        assert!(is_null_antenna(Some("  ")));
        assert!(is_null_antenna(None));
        assert!(!is_null_antenna(Some("TWIVC6050       NONE")));
        assert_eq!(ref_point_of(None, Some("ADVNULLANTENNA")), RefPoint::ApcL1);
        assert_eq!(
            ref_point_of(None, Some("HXCGPS500       NONE")),
            RefPoint::Arp
        );
        assert_eq!(
            ref_point_of(Some("marker"), Some("ADVNULLANTENNA")),
            RefPoint::Marker
        );
        assert_eq!(RefPoint::parse("l1_pc"), Some(RefPoint::ApcL1));
        // 1033 pas encore vue : définition de la 1005 (ARP).
        assert_eq!(ref_point_of(None, None), RefPoint::Arp);
        assert_eq!(ref_point_of(None, Some(" ")), RefPoint::Arp);
    }

    /// Centre de phase L1 = ARP + PCO L1 (ANTEX en Nord, Est, Haut) ; repère = ARP − hauteur.
    #[test]
    fn decalage_arp_vers_point() {
        let mut m = AntennaModel::default();
        m.pco.insert(('G', 1), [0.001, -0.002, 0.065]);
        let d = arp_to_point_enu(RefPoint::ApcL1, Some(&m), None).unwrap();
        assert_eq!(d, [-0.002, 0.001, 0.065]);
        assert_eq!(arp_to_point_enu(RefPoint::Arp, None, None), Some([0.0; 3]));
        assert_eq!(
            arp_to_point_enu(RefPoint::Marker, None, Some(1.5)),
            Some([0.0, 0.0, -1.5])
        );
        assert_eq!(arp_to_point_enu(RefPoint::ApcL1, None, None), None);
        // Un décalage vertical de 6,5 cm relève la position de 6,5 cm.
        let up = shift_enu(&P, &[0.0, 0.0, 0.065]);
        let enu = offset_enu(&up, &P);
        assert!((enu[2] - 0.065).abs() < 1e-9 && enu[0].abs() < 1e-9 && enu[1].abs() < 1e-9);
    }

    /// Une référence déclarée dans le mauvais repère : l'écart d'environ 1 m disparaît dans l'autre.
    #[test]
    fn repere_suspect() {
        let t = Epoch::from_utc(2026, 11, 3, 10, 0, 0.0);
        let itrf = P;
        let etrf = RefFrame::Etrf2000.from_itrf2020(&itrf, t);
        // Base déclarée « ETRF2000 » mais coordonnées ITRF2020 (PPP brut recopié).
        assert_eq!(
            frame_mismatch(&itrf, &etrf, RefFrame::Etrf2000, &itrf, t),
            Some("ITRF2020")
        );
        // Déclaration juste : rien à signaler.
        assert_eq!(
            frame_mismatch(&etrf, &etrf, RefFrame::Etrf2000, &itrf, t),
            None
        );
        // Aller-retour entre repères.
        let back = change_frame(&etrf, RefFrame::Etrf2000, RefFrame::Itrf2020, t);
        assert!(norm(&sub(&back, &itrf)) < 1e-6);
        assert_eq!(
            change_frame(&P, RefFrame::Itrf2020, RefFrame::Itrf2020, t),
            P
        );
    }

    /// Boucle temps réel simulée : époques à 1 Hz reçues `latency` s après leur date, `cost` s de
    /// calcul par époque traitée (une époque sautée ne coûte rien). Rend le nombre d'époques
    /// traitées, le plus grand retard d'une époque traitée sur son arrivée et le retard final (s).
    fn slow_consumer(
        live: Option<&mut LiveEdge>,
        cost: f64,
        latency: f64,
        n: usize,
    ) -> (usize, f64, f64) {
        let mut live = live;
        // La première époque est vue à son arrivée (connexion fraîche : rien en attente).
        let (mut clock, mut done, mut worst, mut last) = (f64::NEG_INFINITY, 0, 0.0f64, 0.0f64);
        for k in 0..n {
            let (t, arrival) = (k as f64, k as f64 + latency);
            clock = clock.max(arrival);
            if live.as_mut().is_some_and(|l| l.late(t, clock)) {
                continue;
            }
            last = clock - arrival;
            worst = worst.max(last);
            done += 1;
            clock += cost;
        }
        (done, worst, last)
    }

    /// Le service calcule moins vite que le flux n'arrive (2,5 s par époque à 1 Hz) : sans fil de
    /// l'eau, le retard croît sans limite et passe l'âge maximal des corrections d'horloge SSR
    /// (60 s) en moins de deux minutes — plus aucun satellite utilisable, c'est l'échec de l'essai
    /// de bout en bout du 10/11/2026. Avec, les époques en retard sont sautées : le retard reste
    /// sous `MAX_LAG_S` et la machine traite ce qu'elle peut (une époque sur 2,5).
    #[test]
    fn fil_de_l_eau_service_plus_lent_que_le_flux() {
        let n = 600;
        let (done, worst, last) = slow_consumer(None, 2.5, 0.4, n);
        assert_eq!(done, n);
        assert!(last > 300.0 && worst > 60.0, "{last} {worst}");
        // Latence propre du flux quelconque (0,4 s, 20 s de relais, horloge en avance de 5 s).
        for latency in [0.4, 20.0, -5.0] {
            let mut live = LiveEdge::default();
            let (done, worst, last) = slow_consumer(Some(&mut live), 2.5, latency, n);
            assert!(worst <= MAX_LAG_S + 1e-6, "{worst} {last}");
            assert!((230..=245).contains(&done), "{done}");
            assert_eq!(live.skipped as usize, n - done);
            assert!(live.lag_s <= MAX_LAG_S + 2.5, "{}", live.lag_s);
        }
    }

    /// Un service qui tient la cadence ne saute rien, quelle que soit la latence du flux, même
    /// s'il arrive par paquets de quelques secondes.
    #[test]
    fn fil_de_l_eau_service_a_l_heure() {
        for latency in [0.4, 20.0, -5.0] {
            let mut live = LiveEdge::default();
            let (done, worst, _) = slow_consumer(Some(&mut live), 0.2, latency, 600);
            assert_eq!((done, live.skipped), (600, 0));
            assert!(worst < 1e-9 && live.lag_s.abs() < 1e-9, "{worst}");
        }
        // Paquets de 5 s : la première époque d'un paquet a 4 s de plus que la dernière.
        let mut live = LiveEdge::default();
        for k in 0..600u32 {
            let arrival = ((k / 5) * 5 + 4) as f64 + 0.4;
            assert!(!live.late(k as f64, arrival), "époque {k}");
            assert!(live.lag_s <= 4.0 + 1e-9);
        }
    }

    /// La latence du flux change pour de bon (liaison dégradée : 1 s puis 40 s) : les époques sont
    /// d'abord prises pour un retard du service et sautées, puis, le retard durant, la nouvelle
    /// latence est admise — le flux n'est pas refusé indéfiniment. Quand la liaison se rétablit,
    /// la latence retenue redescend aussitôt.
    #[test]
    fn fil_de_l_eau_latence_du_flux_qui_change() {
        let mut live = LiveEdge::default();
        for k in 0..100 {
            assert!(!live.late(k as f64, k as f64 + 1.0));
        }
        let mut skipped = Vec::new();
        for k in 100..300 {
            if live.late(k as f64, k as f64 + 40.0) {
                skipped.push(k);
            }
        }
        // Sautées pendant `LAG_REBASE_AFTER_S` (30 s) exactement, puis plus aucune.
        assert_eq!(skipped, (100..=130).collect::<Vec<_>>());
        assert!(live.lag_s.abs() < 1e-9);
        for k in 300..400 {
            assert!(!live.late(k as f64, k as f64 + 1.0));
        }
        // De retour à 1 s : 12 s de retard sont de nouveau un retard.
        assert!(live.late(400.0, 413.0));
        assert_eq!(live.skipped, 32);
    }

    /// Un long retard qui se résorbe lentement (100 s d'époques en attente, lues deux fois plus
    /// vite qu'elles n'arrivent : 50 s de rattrapage) n'est pas pris pour la latence du flux : tout
    /// est sauté jusqu'au fil de l'eau, et le retard toléré reste compté depuis la vraie latence.
    #[test]
    fn fil_de_l_eau_rattrapage_lent() {
        let mut live = LiveEdge::default();
        assert!(!live.late(0.0, 0.5));
        // Époque k présentée à l'instant 100 + k / 2 : 100 s de retard d'abord, plus rien à k = 200.
        let mut first_kept = None;
        for k in 1..=200 {
            let (t, now) = (k as f64, 100.0 + k as f64 / 2.0 + 0.5);
            if !live.late(t, now) && first_kept.is_none() {
                first_kept = Some(k);
                assert!(live.lag_s <= MAX_LAG_S, "{}", live.lag_s);
            }
        }
        // 100 − k / 2 ≤ 10 à partir de k = 180.
        assert_eq!(first_kept, Some(180));
        assert_eq!(live.skipped, 179);
        // Le retard est toujours compté depuis la latence d'origine (0,5 s).
        assert!(live.late(300.0, 311.0));
    }
}
