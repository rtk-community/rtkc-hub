//! Altitudes NGF : grilles de conversion altimétrique de l'IGN, **RAF20** (France continentale,
//! NGF-IGN69) et **RAC23** (Corse, NGF-IGN78), toutes deux vers RGF93 v2b. Altitude
//! H = h − N, h hauteur ellipsoïdale RGF93 v2b, N valeur de la grille interpolée bilinéairement
//! entre les quatre nœuds voisins (comme PROJ `vgridshift`, essais ci-dessous).
//!
//! Les grilles sont dans le binaire (≈ 650 ko, `data/`, Licence Ouverte de l'IGN, source citée
//! dans `data/LISEZMOI.md`). Format, petit-boutiste : `MGRD`, u16 version 1, u16 0, f64
//! longitude et latitude du nœud nord-ouest, f64 pas en longitude et en latitude (degrés,
//! rangées vers le sud), u32 colonnes, u32 rangées, puis les N en f32 rangée par rangée depuis le
//! nord (`scripts/grilles-ign.py`).

use std::sync::OnceLock;

use anyhow::{bail, Result};

/// Grille régulière en longitude et latitude, valeurs aux nœuds.
#[derive(Debug, Clone)]
pub struct Grid {
    pub lon0: f64,
    pub lat0: f64,
    pub dlon: f64,
    pub dlat: f64,
    pub cols: usize,
    pub rows: usize,
    vals: Vec<f32>,
}

impl Grid {
    pub fn parse(b: &[u8]) -> Result<Grid> {
        if b.len() < 48 || &b[..4] != b"MGRD" || b[4..6] != [1, 0] {
            bail!("grille : en-tête MGRD version 1 attendu");
        }
        let f = |o: usize| f64::from_le_bytes(b[o..o + 8].try_into().unwrap());
        let u = |o: usize| u32::from_le_bytes(b[o..o + 4].try_into().unwrap()) as usize;
        let (cols, rows) = (u(40), u(44));
        if cols < 2 || rows < 2 || b.len() != 48 + 4 * cols * rows {
            bail!("grille : taille incohérente");
        }
        let vals = b[48..]
            .as_chunks::<4>()
            .0
            .iter()
            .map(|c| f32::from_le_bytes(*c))
            .collect();
        Ok(Grid {
            lon0: f(8),
            lat0: f(16),
            dlon: f(24),
            dlat: f(32),
            cols,
            rows,
            vals,
        })
    }

    /// Valeur interpolée au point ; `None` hors de la grille.
    pub fn value(&self, lat: f64, lon: f64) -> Option<f64> {
        let x = (lon - self.lon0) / self.dlon;
        let y = (self.lat0 - lat) / self.dlat;
        let (xmax, ymax) = ((self.cols - 1) as f64, (self.rows - 1) as f64);
        // Tolérance d'un milliardième de pas : un point posé sur le bord de la grille reste dedans.
        const EPS: f64 = 1e-9;
        if !(x > -EPS && y > -EPS && x < xmax + EPS && y < ymax + EPS) {
            return None;
        }
        let (x, y) = (x.clamp(0.0, xmax), y.clamp(0.0, ymax));
        let (i, j) = (
            (x.floor() as usize).min(self.cols - 2),
            (y.floor() as usize).min(self.rows - 2),
        );
        let (fx, fy) = (x - i as f64, y - j as f64);
        let v = |c: usize, r: usize| self.vals[r * self.cols + c] as f64;
        let top = v(i, j) * (1.0 - fx) + v(i + 1, j) * fx;
        let bottom = v(i, j + 1) * (1.0 - fx) + v(i + 1, j + 1) * fx;
        Some(top * (1.0 - fy) + bottom * fy)
    }
}

fn raf20() -> &'static Grid {
    static G: OnceLock<Grid> = OnceLock::new();
    G.get_or_init(|| Grid::parse(include_bytes!("../data/raf20.bin")).expect("RAF20"))
}

fn rac23() -> &'static Grid {
    static G: OnceLock<Grid> = OnceLock::new();
    G.get_or_init(|| Grid::parse(include_bytes!("../data/rac23.bin")).expect("RAC23"))
}

/// Altitude au-dessus du niveau de référence français.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Altitude {
    /// Altitude H (m) ; `None` si la hauteur ellipsoïdale n'est pas connue.
    pub h: Option<f64>,
    /// Ondulation de la grille N (m) : h = H + N.
    pub n: f64,
    /// « RAF20 » ou « RAC23 ».
    pub grille: &'static str,
    /// « NGF-IGN69 » (continent) ou « NGF-IGN78 » (Corse).
    pub systeme: &'static str,
}

/// Conversion d'une position RGF93 v2b : RAC23 sur la Corse, sinon RAF20 ; `None` hors des deux
/// grilles (pas d'altitude NGF : hors de France métropolitaine).
pub fn altitude_ngf(lat: f64, lon: f64, h_ell: Option<f64>) -> Option<Altitude> {
    let (n, grille, systeme) = match rac23().value(lat, lon) {
        Some(n) => (n, "RAC23", "NGF-IGN78"),
        None => (raf20().value(lat, lon)?, "RAF20", "NGF-IGN69"),
    };
    Some(Altitude {
        h: h_ell.map(|h| h - n),
        n,
        grille,
        systeme,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    /// (lat, lon, N) : PROJ 9.8.1, `+proj=vgridshift +grids=fr_ign_RAF20.tif +multiplier=1`.
    const RAF20: &[(f64, f64, f64)] = &[
        (48.8566, 2.3522, 43.7919),
        (43.6047, 1.4442, 48.8259),
        (45.1885, 5.7245, 50.5375),
        (47.2184, -1.5536, 47.1348),
        (49.4431, 1.0993, 44.3389),
        (42.6977, 2.8956, 49.6561),
        (50.6292, 3.0573, 43.9430),
        (44.8378, -0.5792, 46.0339),
        (46.5, 3.0, 48.1530),
        (48.5734, 7.7521, 47.7105),
        (47.719245, 4.794873, 46.9078),
        (49.218184, 7.363364, 48.1049),
        (48.737118, 7.10576, 48.2993),
        (42.552345, 1.25997, 53.2208),
        (50.507203, 3.606874, 44.2430),
        (50.137834, -3.250964, 50.0641),
        (46.380901, -1.543868, 47.1368),
        (47.030719, 2.646447, 47.0172),
        (42.414093, -1.925859, 49.9075),
        (44.731497, 7.029221, 54.3301),
    ];

    /// Corse, PROJ 9.8.1 avec fr_ign_RAC23.tif.
    const RAC23: &[(f64, f64, f64)] = &[
        (41.9192, 8.7386, 47.6226),
        (42.6977, 9.4508, 48.5594),
        (42.3, 9.15, 49.9704),
        (41.6, 9.28, 47.9187),
    ];

    #[test]
    fn raf20_et_rac23_conformes_a_proj() {
        for &(lat, lon, n) in RAF20 {
            let a = altitude_ngf(lat, lon, Some(n + 100.0)).unwrap();
            assert_eq!(a.grille, "RAF20", "{lat} {lon}");
            assert!(
                (a.n - n).abs() < 1e-4,
                "{lat} {lon} : {} au lieu de {n}",
                a.n
            );
            assert!((a.h.unwrap() - 100.0).abs() < 1e-4);
        }
        for &(lat, lon, n) in RAC23 {
            let a = altitude_ngf(lat, lon, None).unwrap();
            assert_eq!((a.grille, a.systeme), ("RAC23", "NGF-IGN78"), "{lat} {lon}");
            assert!(
                (a.n - n).abs() < 1e-4,
                "{lat} {lon} : {} au lieu de {n}",
                a.n
            );
            assert!(a.h.is_none());
        }
    }

    #[test]
    fn noeuds_bords_et_hors_grille() {
        let g = raf20();
        assert_eq!((g.cols, g.rows), (421, 381));
        // Sur un nœud : la valeur du nœud, sans interpolation.
        let (lat, lon) = (g.lat0 - 10.0 * g.dlat, g.lon0 + 7.0 * g.dlon);
        assert_eq!(g.value(lat, lon).unwrap(), g.vals[10 * g.cols + 7] as f64);
        // Coin sud-est, posé sur le bord : dans la grille.
        let (la, lo) = (
            g.lat0 - (g.rows - 1) as f64 * g.dlat,
            g.lon0 + (g.cols - 1) as f64 * g.dlon,
        );
        assert!(g.value(la, lo).is_some());
        assert!(g.value(la - 0.01, lo).is_none());
        // Hors de France : pas d'altitude NGF.
        assert!(altitude_ngf(40.4, -3.7, Some(700.0)).is_none(), "Madrid");
        assert!(Grid::parse(b"MGRD").is_err());
    }
}
