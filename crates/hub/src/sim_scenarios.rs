//! Scénarios de métier pour les rovers simulés (`gnss-sim rover` et `gnss-sim flotte`).
//!
//! Chaque scénario imite la façon dont un vrai client se sert du service : un géomètre qui
//! marche d'un point à l'autre et stationne, un tracteur en guidage sur des passes parallèles,
//! une voiture qui traverse des tunnels et change de zone de base, un drone en vol de
//! cartographie, un avion qui parcourt des centaines de kilomètres…
//!
//! Ce module ne fait **aucun calcul RTK** : la qualité annoncée (autonome, flottant, fixe) est
//! synthétique, tirée des événements du scénario (masques, coupures). Il sert à éprouver le
//! caster (connexions, GGA, choix NEAR/VBS, bascules, reconnexions), pas la précision.
//!
//! Tout le hasard vient d'un générateur à graine ([`Alea`]) : deux trajectoires de même graine
//! sont identiques, à l'octet près. L'état d'une trajectoire tient en quelques centaines
//! d'octets, sans allocation, pour que 10 000 rovers tiennent en mémoire.

use std::f64::consts::PI;

/// Générateur pseudo-aléatoire SplitMix64 : petit, rapide et reproductible (indépendant des
/// versions de `rand`).
#[derive(Clone, Debug)]
pub struct Alea(u64);

impl Alea {
    pub fn new(graine: u64) -> Self {
        Alea(graine ^ 0x9E37_79B9_7F4A_7C15)
    }

    /// Graine dérivée (rover n° `i` d'une flotte de graine `graine`).
    pub fn derivee(graine: u64, i: u64) -> u64 {
        let mut a = Alea::new(graine.wrapping_add(i.wrapping_mul(0xD1B5_4A32_D192_ED03)));
        a.suivant()
    }

    pub fn suivant(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }

    /// Réel uniforme dans [0, 1[.
    pub fn f64(&mut self) -> f64 {
        (self.suivant() >> 11) as f64 / (1u64 << 53) as f64
    }

    /// Réel uniforme dans [a, b].
    pub fn entre(&mut self, (a, b): (f64, f64)) -> f64 {
        a + (b - a) * self.f64()
    }

    pub fn chance(&mut self, p: f64) -> bool {
        self.f64() < p
    }

    /// Un événement de taux `par_h` (par heure) survient-il pendant `dt` secondes ?
    pub fn evenement(&mut self, par_h: f64, dt: f64) -> bool {
        par_h > 0.0 && self.chance(1.0 - (-par_h * dt / 3600.0).exp())
    }
}

/// Métiers simulés.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Scenario {
    Statique,
    Pieton,
    Geometre,
    Tracteur,
    Moissonneuse,
    Pulverisateur,
    Voiture,
    Train,
    Bateau,
    Drone,
    Avion,
}

/// Paramètres d'un scénario. Les couples sont des intervalles (min, max) dans lesquels chaque
/// rover tire sa valeur.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Parametres {
    /// Vitesse de travail ou de croisière (m/s).
    pub vitesse_m_s: (f64, f64),
    /// Vitesse verticale (montée, descente) pour le drone et l'avion (m/s).
    pub vitesse_verticale_m_s: (f64, f64),
    /// Écart entre passes (champ, grille de drone) ou entre points levés (géomètre), en m.
    pub espacement_m: (f64, f64),
    /// Longueur d'une passe ou d'une ligne de vol, d'une branche d'avion ; rayon de la zone de
    /// travail d'un géomètre ou d'un piéton (m).
    pub longueur_m: (f64, f64),
    /// Durée d'un arrêt : stationnement sur un point, vidange de trémie, feu rouge, gare (s).
    pub arret_s: (f64, f64),
    /// Temps de travail entre deux arrêts (s) ; (0, 0) : pas d'arrêt programmé.
    pub arret_intervalle_s: (f64, f64),
    /// Hauteur de l'antenne au-dessus du sol (canne, cabine) ou hauteur de vol (m).
    pub hauteur_m: (f64, f64),
    /// Durée d'une séance de travail (s).
    pub session_s: (f64, f64),
    /// Intervalle entre deux GGA envoyées au caster (s).
    pub gga_periode_s: (f64, f64),
    /// Masques de ciel (arbres, haies, ponts) par heure : la solution retombe en flottant ou
    /// en autonome, la connexion reste ouverte.
    pub masque_par_h: f64,
    pub masque_s: (f64, f64),
    /// Coupures totales (tunnel, zone blanche) par heure : plus de position du tout.
    pub coupure_par_h: f64,
    pub coupure_s: (f64, f64),
    /// Probabilité qu'une coupure fasse aussi tomber la connexion au caster (réseau mobile).
    pub coupure_reseau_proba: f64,
    /// Reconnexions volontaires (application relancée, changement de chantier) par heure.
    pub reconnexion_par_h: f64,
    /// Le client se présente comme un autopilote (passerelle MAVLink GPS_RTCM_DATA).
    pub mavlink: bool,
}

const AUCUN: (f64, f64) = (0.0, 0.0);

impl Scenario {
    pub const TOUS: [Scenario; 11] = [
        Scenario::Statique,
        Scenario::Pieton,
        Scenario::Geometre,
        Scenario::Tracteur,
        Scenario::Moissonneuse,
        Scenario::Pulverisateur,
        Scenario::Voiture,
        Scenario::Train,
        Scenario::Bateau,
        Scenario::Drone,
        Scenario::Avion,
    ];

    pub fn nom(self) -> &'static str {
        match self {
            Scenario::Statique => "statique",
            Scenario::Pieton => "pieton",
            Scenario::Geometre => "geometre",
            Scenario::Tracteur => "tracteur",
            Scenario::Moissonneuse => "moissonneuse",
            Scenario::Pulverisateur => "pulverisateur",
            Scenario::Voiture => "voiture",
            Scenario::Train => "train",
            Scenario::Bateau => "bateau",
            Scenario::Drone => "drone",
            Scenario::Avion => "avion",
        }
    }

    pub fn parse(s: &str) -> Option<Scenario> {
        let s = s.trim().to_ascii_lowercase();
        let s = match s.as_str() {
            "géomètre" => "geometre",
            "piéton" => "pieton",
            "pulvérisateur" => "pulverisateur",
            x => x,
        };
        Scenario::TOUS.into_iter().find(|x| x.nom() == s)
    }

    pub fn parametres(self) -> Parametres {
        let base = Parametres {
            vitesse_m_s: AUCUN,
            vitesse_verticale_m_s: AUCUN,
            espacement_m: AUCUN,
            longueur_m: AUCUN,
            arret_s: AUCUN,
            arret_intervalle_s: AUCUN,
            hauteur_m: (2.0, 2.0),
            session_s: (3600.0, 7200.0),
            gga_periode_s: (1.0, 1.0),
            masque_par_h: 0.0,
            masque_s: AUCUN,
            coupure_par_h: 0.0,
            coupure_s: AUCUN,
            coupure_reseau_proba: 0.0,
            reconnexion_par_h: 0.0,
            mavlink: false,
        };
        match self {
            Scenario::Statique => Parametres {
                session_s: (3600.0, 14_400.0),
                masque_par_h: 0.5,
                masque_s: (10.0, 60.0),
                reconnexion_par_h: 0.2,
                ..base
            },
            Scenario::Pieton => Parametres {
                vitesse_m_s: (1.0, 1.5),
                longueur_m: (300.0, 800.0),
                session_s: (1800.0, 7200.0),
                masque_par_h: 2.0,
                masque_s: (10.0, 60.0),
                reconnexion_par_h: 0.3,
                ..base
            },
            Scenario::Geometre => Parametres {
                vitesse_m_s: (1.0, 1.5),
                espacement_m: (15.0, 150.0),
                longueur_m: (150.0, 400.0),
                arret_s: (30.0, 180.0),
                hauteur_m: (1.5, 2.5),
                session_s: (3600.0, 14_400.0),
                masque_par_h: 4.0,
                masque_s: (20.0, 120.0),
                reconnexion_par_h: 0.5,
                ..base
            },
            Scenario::Tracteur => Parametres {
                vitesse_m_s: (2.2, 3.5),
                espacement_m: (3.0, 6.0),
                longueur_m: (300.0, 800.0),
                hauteur_m: (2.5, 3.5),
                session_s: (14_400.0, 36_000.0),
                masque_par_h: 3.0,
                masque_s: (2.0, 10.0),
                coupure_par_h: 0.1,
                coupure_s: (5.0, 20.0),
                coupure_reseau_proba: 0.5,
                reconnexion_par_h: 0.1,
                ..base
            },
            Scenario::Moissonneuse => Parametres {
                vitesse_m_s: (1.0, 2.0),
                espacement_m: (9.0, 12.0),
                longueur_m: (300.0, 800.0),
                arret_s: (60.0, 180.0),
                arret_intervalle_s: (480.0, 720.0),
                hauteur_m: (3.5, 4.0),
                session_s: (21_600.0, 43_200.0),
                masque_par_h: 2.0,
                masque_s: (2.0, 10.0),
                ..base
            },
            Scenario::Pulverisateur => Parametres {
                vitesse_m_s: (3.0, 5.0),
                espacement_m: (24.0, 36.0),
                longueur_m: (300.0, 800.0),
                arret_s: (600.0, 1200.0),
                arret_intervalle_s: (2700.0, 5400.0),
                hauteur_m: (3.0, 3.5),
                session_s: (7200.0, 21_600.0),
                masque_par_h: 3.0,
                masque_s: (2.0, 10.0),
                ..base
            },
            Scenario::Voiture => Parametres {
                vitesse_m_s: (13.0, 36.0),
                arret_s: (10.0, 60.0),
                arret_intervalle_s: (300.0, 1200.0),
                hauteur_m: (1.5, 1.8),
                session_s: (1800.0, 7200.0),
                gga_periode_s: (1.0, 5.0),
                masque_par_h: 6.0,
                masque_s: (2.0, 8.0),
                coupure_par_h: 3.0,
                coupure_s: (5.0, 60.0),
                coupure_reseau_proba: 0.5,
                reconnexion_par_h: 0.2,
                ..base
            },
            Scenario::Train => Parametres {
                vitesse_m_s: (22.0, 45.0),
                arret_s: (60.0, 180.0),
                arret_intervalle_s: (600.0, 1500.0),
                hauteur_m: (4.0, 4.5),
                session_s: (3600.0, 10_800.0),
                gga_periode_s: (1.0, 2.0),
                masque_par_h: 4.0,
                masque_s: (2.0, 10.0),
                coupure_par_h: 4.0,
                coupure_s: (10.0, 90.0),
                coupure_reseau_proba: 0.6,
                ..base
            },
            Scenario::Bateau => Parametres {
                vitesse_m_s: (3.0, 12.0),
                hauteur_m: (3.0, 6.0),
                session_s: (7200.0, 28_800.0),
                gga_periode_s: (1.0, 2.0),
                masque_par_h: 0.5,
                masque_s: (2.0, 10.0),
                coupure_par_h: 0.2,
                coupure_s: (30.0, 300.0),
                coupure_reseau_proba: 0.8,
                ..base
            },
            Scenario::Drone => Parametres {
                vitesse_m_s: (8.0, 15.0),
                vitesse_verticale_m_s: (2.0, 4.0),
                espacement_m: (30.0, 60.0),
                longueur_m: (200.0, 600.0),
                hauteur_m: (100.0, 120.0),
                session_s: (900.0, 1800.0),
                gga_periode_s: (0.2, 0.2),
                masque_par_h: 0.5,
                masque_s: (2.0, 5.0),
                mavlink: true,
                ..base
            },
            Scenario::Avion => Parametres {
                vitesse_m_s: (40.0, 70.0),
                vitesse_verticale_m_s: (2.5, 5.0),
                longueur_m: (100_000.0, 200_000.0),
                hauteur_m: (300.0, 3000.0),
                session_s: (3600.0, 7200.0),
                masque_par_h: 1.0,
                masque_s: (2.0, 10.0),
                coupure_par_h: 1.0,
                coupure_s: (10.0, 60.0),
                coupure_reseau_proba: 0.7,
                ..base
            },
        }
    }

    /// Pas de calcul maximal (s) : plus fin pour les mobiles rapides ou qui tournent serré.
    fn pas_max(self) -> f64 {
        match self {
            Scenario::Drone => 0.2,
            _ => 0.5,
        }
    }
}

/// Ce que le simulateur doit faire côté réseau.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Evenement {
    /// Coupure qui fait aussi tomber la connexion (tunnel, zone blanche) : on raccroche et on
    /// se reconnecte après `duree_s` secondes simulées.
    CoupureReseau { duree_s: f64 },
    /// Reconnexion volontaire immédiate (application relancée).
    Reconnexion,
    /// Fin de la séance de travail.
    FinSession,
}

/// Phase courante d'une trajectoire.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Phase {
    Immobile,
    Marche,
    Station,
    Passe,
    DemiTour,
    Arret,
    Route,
    Sol,
    Montee,
    Croisiere,
    Virage,
    Retour,
    Descente,
    Roulage,
    Fin,
}

/// Compteurs d'événements (pour le rapport et les essais).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Compteurs {
    pub masques: u32,
    pub coupures: u32,
    pub coupures_reseau: u32,
    pub reconnexions: u32,
    pub arrets: u32,
    pub demi_tours: u32,
    pub changements_canne: u32,
    pub distance_m: f64,
}

/// Position et état annoncés à un instant.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Echantillon {
    pub t_s: f64,
    /// Décalage par rapport au point de départ (m).
    pub est_m: f64,
    pub nord_m: f64,
    /// Altitude de l'antenne (m).
    pub alt_m: f64,
    pub vitesse_m_s: f64,
    /// 0 aucune position, 1 autonome, 4 RTK fixe, 5 RTK flottant (synthétique).
    pub qualite: u8,
    pub nsats: u8,
    pub hdop: f64,
}

/// Trajectoire d'un rover : état compact, avancé pas à pas.
#[derive(Clone, Debug)]
pub struct Trajectoire {
    pub scenario: Scenario,
    p: Parametres,
    rng: Alea,
    t: f64,
    e: f64,
    n: f64,
    sol: f64,
    hauteur: f64,
    agl: f64,
    cap: f64,
    vitesse: f64,
    vit_cible: f64,
    vit_verticale: f64,
    phase: Phase,
    reste: f64,
    // Champ (tracteur, moissonneuse, pulvérisateur) et grille de drone.
    cap_ab: f64,
    largeur: f64,
    longueur: f64,
    passe: i32,
    nb_passes: i32,
    sens: i32,
    aller: bool,
    s: f64,
    phi: f64,
    // Cibles (géomètre, piéton, drone) et routes.
    cible: (f64, f64),
    rayon_zone: f64,
    courbure: f64,
    segment: f64,
    travail: f64,
    prochain_arret: f64,
    // Avion : distance parcourue sur la branche, virage restant (rad, signé).
    branche: f64,
    virage: f64,
    // Qualité synthétique.
    autonome: f64,
    convergence: f64,
    masque: f64,
    masque_qualite: u8,
    coupure: f64,
    session: f64,
    gga_periode: f64,
    fini: bool,
    en_attente: f64,
    pub compteurs: Compteurs,
}

impl Trajectoire {
    /// Trajectoire de départ au point (0, 0), avec une altitude du sol de `sol_m`.
    pub fn new(scenario: Scenario, graine: u64, sol_m: f64) -> Self {
        Self::avec_parametres(scenario, scenario.parametres(), graine, sol_m)
    }

    pub fn avec_parametres(scenario: Scenario, p: Parametres, graine: u64, sol_m: f64) -> Self {
        let mut rng = Alea::new(graine);
        let session = rng.entre(p.session_s);
        let gga = rng.entre(p.gga_periode_s);
        let gga_periode = if gga >= 1.0 {
            gga.round()
        } else {
            gga.max(0.05)
        };
        let largeur = rng.entre(p.espacement_m);
        let longueur = rng.entre(p.longueur_m);
        let mut t = Trajectoire {
            scenario,
            p,
            t: 0.0,
            e: 0.0,
            n: 0.0,
            sol: sol_m,
            hauteur: rng.entre(p.hauteur_m),
            agl: 0.0,
            cap: rng.f64() * 2.0 * PI,
            vitesse: 0.0,
            vit_cible: rng.entre(p.vitesse_m_s),
            vit_verticale: rng.entre(p.vitesse_verticale_m_s),
            phase: Phase::Immobile,
            reste: 0.0,
            cap_ab: rng.f64() * 2.0 * PI,
            largeur,
            longueur,
            passe: 0,
            nb_passes: 1,
            sens: 1,
            aller: true,
            s: 0.0,
            phi: 0.0,
            cible: (0.0, 0.0),
            rayon_zone: longueur,
            courbure: 0.0,
            segment: 0.0,
            travail: 0.0,
            prochain_arret: 0.0,
            branche: 0.0,
            virage: 0.0,
            autonome: rng.entre((3.0, 10.0)),
            convergence: rng.entre((10.0, 40.0)),
            masque: 0.0,
            masque_qualite: 5,
            coupure: 0.0,
            session,
            gga_periode,
            fini: false,
            en_attente: 0.0,
            compteurs: Compteurs::default(),
            rng,
        };
        t.prochain_arret = t.tirer_intervalle_arret();
        match scenario {
            Scenario::Statique => t.phase = Phase::Immobile,
            Scenario::Pieton | Scenario::Voiture | Scenario::Train | Scenario::Bateau => {
                t.phase = Phase::Route;
                t.vitesse = t.vit_cible;
                t.nouveau_segment();
            }
            Scenario::Geometre => {
                t.phase = Phase::Station;
                t.reste = t.rng.entre(p.arret_s);
            }
            Scenario::Tracteur | Scenario::Moissonneuse | Scenario::Pulverisateur => {
                let largeur_champ = t.rng.entre((200.0, 600.0));
                t.nb_passes = ((largeur_champ / t.largeur) as i32).max(2);
                t.phase = Phase::Passe;
                t.vitesse = t.vit_cible;
            }
            Scenario::Drone => {
                t.nb_passes = t.rng.entre((4.0, 12.0)) as i32;
                t.phase = Phase::Sol;
                t.reste = t.rng.entre((10.0, 30.0));
            }
            Scenario::Avion => {
                t.phase = Phase::Roulage;
                t.reste = t.rng.entre((60.0, 180.0));
                t.virage = 0.0;
            }
        }
        t
    }

    pub fn parametres(&self) -> &Parametres {
        &self.p
    }

    pub fn phase(&self) -> Phase {
        self.phase
    }

    pub fn temps_s(&self) -> f64 {
        self.t
    }

    /// Durée prévue de la séance (s).
    pub fn session_s(&self) -> f64 {
        self.session
    }

    /// Intervalle entre deux GGA tiré pour ce rover (s).
    pub fn gga_periode_s(&self) -> f64 {
        self.gga_periode
    }

    /// Impose une cadence GGA (option `gga_hz` d'un groupe de la flotte).
    pub fn imposer_gga_hz(&mut self, hz: f64) {
        if hz > 0.0 && hz.is_finite() {
            self.gga_periode = (1.0 / hz).max(0.05);
        }
    }

    pub fn fini(&self) -> bool {
        self.fini
    }

    /// Largeur de passe (champ, grille de drone), en m.
    pub fn largeur_passe(&self) -> f64 {
        self.largeur
    }

    /// Écart latéral à la ligne AB passant par l'origine (m) ; utile aux essais de passes.
    pub fn ecart_ab_m(&self) -> f64 {
        self.e * self.cap_ab.cos() - self.n * self.cap_ab.sin()
    }

    /// Hauteur de l'antenne ou de vol au-dessus du sol (m).
    pub fn hauteur_sol_m(&self) -> f64 {
        match self.scenario {
            Scenario::Drone | Scenario::Avion => self.agl,
            _ => self.hauteur,
        }
    }

    pub fn echantillon(&self) -> Echantillon {
        let q = self.qualite();
        let (nsats, hdop) = match q {
            0 => (0, 99.9),
            1 => (8, 1.6),
            5 => (12, 1.0),
            _ => (18, 0.7),
        };
        let alt = match self.scenario {
            Scenario::Bateau => self.sol + self.hauteur + 0.8 * (2.0 * PI * self.t / 7.0).sin(),
            Scenario::Drone | Scenario::Avion => self.sol + self.agl,
            _ => self.sol + self.hauteur,
        };
        Echantillon {
            t_s: self.t,
            est_m: self.e,
            nord_m: self.n,
            alt_m: alt,
            vitesse_m_s: self.vitesse,
            qualite: q,
            nsats,
            hdop,
        }
    }

    /// Latitude et longitude à partir d'une origine (approximation locale, suffisante sur
    /// quelques centaines de kilomètres pour un essai de service).
    pub fn position(&self, lat0: f64, lon0: f64) -> (f64, f64) {
        let lat = lat0 + self.n / 111_195.0;
        let c = lat0.to_radians().cos().abs().max(0.01);
        let lon = lon0 + self.e / (111_195.0 * c);
        let lat = lat.clamp(-89.9, 89.9);
        let lon = ((lon + 180.0).rem_euclid(360.0)) - 180.0;
        (lat, lon)
    }

    fn qualite(&self) -> u8 {
        if self.coupure > 0.0 {
            0
        } else if self.autonome > 0.0 {
            1
        } else if self.masque > 0.0 {
            self.masque_qualite
        } else if self.convergence > 0.0 {
            5
        } else {
            4
        }
    }

    fn tirer_intervalle_arret(&mut self) -> f64 {
        if self.p.arret_intervalle_s.1 <= 0.0 {
            f64::INFINITY
        } else {
            self.rng.entre(self.p.arret_intervalle_s)
        }
    }

    /// Avance jusqu'au temps simulé `cible` (s depuis le départ), sans rien compter deux fois.
    pub fn avancer_jusqu_a(&mut self, cible: f64) -> Vec<Evenement> {
        self.avancer(cible - self.t - self.en_attente)
    }

    /// Avance de `dt` secondes simulées ; rend les événements réseau survenus.
    pub fn avancer(&mut self, dt: f64) -> Vec<Evenement> {
        let mut ev = Vec::new();
        if !dt.is_finite() || dt <= 0.0 {
            return ev;
        }
        // Pas fixes : la trajectoire ne dépend que de la graine et du temps écoulé, pas de la
        // façon dont on découpe ce temps (minuteries réelles, temps accéléré).
        let h = self.scenario.pas_max();
        self.en_attente += dt;
        while self.en_attente >= h - 1e-9 {
            self.en_attente -= h;
            if self.fini {
                // Le temps continue même une fois la séance finie (rover posé).
                self.t += h;
            } else {
                self.pas(h, &mut ev);
            }
        }
        ev
    }

    fn pas(&mut self, dt: f64, ev: &mut Vec<Evenement>) {
        self.t += dt;
        let (e0, n0) = (self.e, self.n);
        self.mouvement(dt);
        let d = ((self.e - e0).powi(2) + (self.n - n0).powi(2)).sqrt();
        self.compteurs.distance_m += d;
        self.qualite_pas(dt, ev);
        if self.rng.evenement(self.p.reconnexion_par_h, dt) && self.coupure <= 0.0 {
            self.compteurs.reconnexions += 1;
            ev.push(Evenement::Reconnexion);
        }
        let fin = match self.scenario {
            // Drone et avion finissent posés ; garde-fou si l'atterrissage traîne.
            Scenario::Drone | Scenario::Avion => {
                self.phase == Phase::Fin || self.t >= self.session + 1800.0
            }
            _ => self.t >= self.session,
        };
        if fin {
            self.fini = true;
            self.phase = Phase::Fin;
            self.vitesse = 0.0;
            ev.push(Evenement::FinSession);
        }
    }

    fn qualite_pas(&mut self, dt: f64, ev: &mut Vec<Evenement>) {
        let au_sol = matches!(self.phase, Phase::Sol | Phase::Fin);
        if self.coupure > 0.0 {
            self.coupure -= dt;
            if self.coupure <= 0.0 {
                self.coupure = 0.0;
                self.autonome = self.rng.entre((1.0, 3.0));
                self.convergence = self.rng.entre((5.0, 20.0));
            }
            return;
        }
        self.autonome = (self.autonome - dt).max(0.0);
        if self.autonome <= 0.0 && self.masque <= 0.0 {
            self.convergence = (self.convergence - dt).max(0.0);
        }
        if self.masque > 0.0 {
            self.masque -= dt;
            if self.masque <= 0.0 {
                self.masque = 0.0;
                self.convergence = self.rng.entre((5.0, 30.0));
            }
        }
        if au_sol {
            return;
        }
        if self.rng.evenement(self.p.coupure_par_h, dt) {
            self.coupure = self.rng.entre(self.p.coupure_s).max(dt);
            self.masque = 0.0;
            self.compteurs.coupures += 1;
            if self.rng.chance(self.p.coupure_reseau_proba) {
                self.compteurs.coupures_reseau += 1;
                ev.push(Evenement::CoupureReseau {
                    duree_s: self.coupure,
                });
            }
            return;
        }
        // Les tracteurs perdent le fixe près des haies, en bout de champ.
        let taux = match self.phase {
            Phase::Passe
                if matches!(
                    self.scenario,
                    Scenario::Tracteur | Scenario::Moissonneuse | Scenario::Pulverisateur
                ) =>
            {
                let pres_haie = self.s < 30.0 || self.s > self.longueur - 30.0;
                if pres_haie {
                    self.p.masque_par_h * (self.longueur / 60.0).max(1.0)
                } else {
                    0.0
                }
            }
            _ => self.p.masque_par_h,
        };
        if self.masque <= 0.0 && self.rng.evenement(taux, dt) {
            self.masque = self.rng.entre(self.p.masque_s).max(dt);
            self.masque_qualite = if self.rng.chance(0.3) { 1 } else { 5 };
            self.compteurs.masques += 1;
        }
    }

    fn mouvement(&mut self, dt: f64) {
        match self.scenario {
            Scenario::Statique => {}
            Scenario::Geometre => self.mouvement_geometre(dt),
            Scenario::Pieton | Scenario::Voiture | Scenario::Train | Scenario::Bateau => {
                self.mouvement_route(dt)
            }
            Scenario::Tracteur | Scenario::Moissonneuse | Scenario::Pulverisateur => {
                self.mouvement_champ(dt)
            }
            Scenario::Drone => self.mouvement_drone(dt),
            Scenario::Avion => self.mouvement_avion(dt),
        }
    }

    // ----- Géomètre : marche entre les points, stationne sur chacun.

    fn mouvement_geometre(&mut self, dt: f64) {
        match self.phase {
            Phase::Station => {
                self.vitesse = 0.0;
                self.reste -= dt;
                if self.reste <= 0.0 {
                    self.choisir_point();
                    self.phase = Phase::Marche;
                }
            }
            _ => {
                self.vitesse = self.vit_cible;
                let (de, dn) = (self.cible.0 - self.e, self.cible.1 - self.n);
                let d = (de * de + dn * dn).sqrt();
                let pas = self.vitesse * dt;
                if d <= pas {
                    self.e = self.cible.0;
                    self.n = self.cible.1;
                    self.phase = Phase::Station;
                    self.reste = self.rng.entre(self.p.arret_s);
                    self.compteurs.arrets += 1;
                    // Changement de hauteur de canne de temps en temps.
                    if self.rng.chance(0.3) {
                        const CANNES: [f64; 4] = [1.5, 1.8, 2.0, 2.5];
                        let i = (self.rng.f64() * CANNES.len() as f64) as usize;
                        self.hauteur = CANNES[i.min(CANNES.len() - 1)];
                        self.compteurs.changements_canne += 1;
                    }
                } else {
                    self.e += de / d * pas;
                    self.n += dn / d * pas;
                    self.cap = de.atan2(dn);
                }
            }
        }
    }

    fn choisir_point(&mut self) {
        let dist = self.rng.entre(self.p.espacement_m);
        let a = self.rng.f64() * 2.0 * PI;
        let mut c = (self.e + dist * a.sin(), self.n + dist * a.cos());
        if (c.0 * c.0 + c.1 * c.1).sqrt() > self.rayon_zone {
            // Hors du chantier : on revient vers son centre.
            let r = (self.e * self.e + self.n * self.n).sqrt().max(1e-9);
            let d = dist.min(r);
            c = (self.e - self.e / r * d, self.n - self.n / r * d);
        }
        self.cible = c;
    }

    // ----- Route (piéton, voiture, train, bateau) : cap qui varie doucement, arrêts.

    fn nouveau_segment(&mut self) {
        let (r, duree, droit) = match self.scenario {
            Scenario::Pieton => ((10.0, 60.0), (10.0, 60.0), 0.3),
            Scenario::Voiture => ((200.0, 1500.0), (20.0, 120.0), 0.6),
            Scenario::Train => ((1000.0, 5000.0), (30.0, 180.0), 0.7),
            _ => ((100.0, 1000.0), (30.0, 300.0), 0.5),
        };
        self.segment = self.rng.entre(duree);
        self.courbure = if self.rng.chance(droit) {
            0.0
        } else {
            let k = 1.0 / self.rng.entre(r);
            if self.rng.chance(0.5) {
                k
            } else {
                -k
            }
        };
        if self.phase != Phase::Arret {
            self.vit_cible = self.rng.entre(self.p.vitesse_m_s);
        }
    }

    fn mouvement_route(&mut self, dt: f64) {
        if self.phase == Phase::Arret {
            self.vitesse = 0.0;
            self.reste -= dt;
            if self.reste <= 0.0 {
                self.phase = Phase::Route;
                self.prochain_arret = self.tirer_intervalle_arret();
            }
            return;
        }
        let accel = match self.scenario {
            Scenario::Pieton => 10.0,
            Scenario::Voiture => 1.5,
            Scenario::Train => 0.5,
            _ => 0.3,
        };
        let dv = (self.vit_cible - self.vitesse).clamp(-accel * dt, accel * dt);
        self.vitesse = (self.vitesse + dv).clamp(0.0, self.p.vitesse_m_s.1);
        self.cap += self.courbure * self.vitesse * dt;
        if self.scenario == Scenario::Pieton {
            let r = (self.e * self.e + self.n * self.n).sqrt();
            if r > self.rayon_zone {
                // Demi-tour vers le centre de la zone.
                self.cap = (-self.e).atan2(-self.n);
            }
        }
        self.e += self.vitesse * dt * self.cap.sin();
        self.n += self.vitesse * dt * self.cap.cos();
        self.segment -= dt;
        if self.segment <= 0.0 {
            self.nouveau_segment();
        }
        self.travail += dt;
        if self.travail >= self.prochain_arret {
            self.travail = 0.0;
            self.phase = Phase::Arret;
            self.reste = self.rng.entre(self.p.arret_s);
            self.compteurs.arrets += 1;
        }
    }

    // ----- Champ : passes parallèles le long d'une ligne AB, demi-tours en bout.

    /// Point courant dans le repère du champ (u le long de AB, v en travers).
    fn point_champ(&self) -> (f64, f64) {
        let v_k = self.passe as f64 * self.largeur;
        match self.phase {
            Phase::DemiTour => {
                let r = self.largeur / 2.0;
                let (u_fin, du) = if self.aller {
                    (self.longueur, 1.0)
                } else {
                    (0.0, -1.0)
                };
                let sens = self.sens as f64;
                (
                    u_fin + du * r * self.phi.sin(),
                    v_k + sens * r - sens * r * self.phi.cos(),
                )
            }
            _ => {
                let u = if self.aller {
                    self.s
                } else {
                    self.longueur - self.s
                };
                (u, v_k)
            }
        }
    }

    fn placer_champ(&mut self) {
        let (u, v) = self.point_champ();
        let (s, c) = self.cap_ab.sin_cos();
        // Axe AB : (sin, cos) en (est, nord) ; travers : (cos, -sin).
        self.e = u * s + v * c;
        self.n = u * c - v * s;
    }

    /// Avance dans le champ ou la grille ; rend `true` à chaque fin de passe.
    fn avancer_passes(&mut self, dt: f64, vitesse_virage: f64) -> bool {
        let mut fin_passe = false;
        match self.phase {
            Phase::DemiTour => {
                self.vitesse = vitesse_virage;
                let r = (self.largeur / 2.0).max(0.1);
                self.phi += self.vitesse * dt / r;
                if self.phi >= PI {
                    self.phi = 0.0;
                    self.passe += self.sens;
                    self.aller = !self.aller;
                    self.s = 0.0;
                    self.phase = Phase::Passe;
                }
            }
            _ => {
                self.vitesse = self.vit_cible;
                self.s += self.vitesse * dt;
                if self.s >= self.longueur {
                    self.s = self.longueur;
                    fin_passe = true;
                    let suivante = self.passe + self.sens;
                    if suivante < 0 || suivante >= self.nb_passes {
                        self.sens = -self.sens;
                    }
                    self.phase = Phase::DemiTour;
                    self.phi = 0.0;
                    self.compteurs.demi_tours += 1;
                }
            }
        }
        self.placer_champ();
        fin_passe
    }

    fn mouvement_champ(&mut self, dt: f64) {
        if self.phase == Phase::Arret {
            self.vitesse = 0.0;
            self.reste -= dt;
            if self.reste <= 0.0 {
                self.phase = Phase::Passe;
                self.prochain_arret = self.tirer_intervalle_arret();
            }
            return;
        }
        let v_virage = self.vit_cible.min(1.5);
        self.avancer_passes(dt, v_virage);
        if self.phase == Phase::Passe {
            self.travail += dt;
            if self.travail >= self.prochain_arret {
                // Vidange de trémie, remplissage de cuve : arrêt sur place.
                self.travail = 0.0;
                self.phase = Phase::Arret;
                self.vitesse = 0.0;
                self.reste = self.rng.entre(self.p.arret_s);
                self.compteurs.arrets += 1;
            }
        }
    }

    // ----- Drone : décollage, montée, grille de lignes, retour, atterrissage.

    fn mouvement_drone(&mut self, dt: f64) {
        let cible_agl = self.hauteur;
        match self.phase {
            Phase::Sol => {
                self.vitesse = 0.0;
                self.reste -= dt;
                if self.reste <= 0.0 {
                    self.phase = Phase::Montee;
                }
            }
            Phase::Montee => {
                self.vitesse = 0.0;
                self.agl = (self.agl + self.vit_verticale * dt).min(cible_agl);
                if self.agl >= cible_agl {
                    self.phase = Phase::Passe;
                    self.s = 0.0;
                }
            }
            Phase::Passe | Phase::DemiTour => {
                let retour = (self.e * self.e + self.n * self.n).sqrt() / self.vit_cible
                    + self.agl / self.vit_verticale.max(0.5)
                    + 60.0;
                if self.t + retour >= self.session {
                    self.phase = Phase::Retour;
                    return;
                }
                let v = self.vit_cible * 0.5;
                self.avancer_passes(dt, v);
            }
            Phase::Retour => {
                self.vitesse = self.vit_cible;
                let d = (self.e * self.e + self.n * self.n).sqrt();
                let pas = self.vitesse * dt;
                if d <= pas {
                    self.e = 0.0;
                    self.n = 0.0;
                    self.vitesse = 0.0;
                    self.phase = Phase::Descente;
                } else {
                    self.e -= self.e / d * pas;
                    self.n -= self.n / d * pas;
                }
            }
            Phase::Descente => {
                self.vitesse = 0.0;
                self.agl = (self.agl - self.vit_verticale.min(3.0) * dt).max(0.0);
                if self.agl <= 0.0 {
                    self.phase = Phase::Fin;
                }
            }
            _ => self.vitesse = 0.0,
        }
    }

    // ----- Avion : roulage, décollage, montée, longues branches, virages, descente.

    fn mouvement_avion(&mut self, dt: f64) {
        let descente = self.agl / self.vit_verticale.max(0.5) + 300.0;
        if matches!(self.phase, Phase::Montee | Phase::Croisiere | Phase::Virage)
            && self.t + descente >= self.session
        {
            self.phase = Phase::Descente;
        }
        match self.phase {
            Phase::Roulage => {
                self.vitesse = 5.0;
                self.reste -= dt;
                if self.reste <= 0.0 {
                    self.phase = Phase::Montee;
                    self.vitesse = 30.0;
                }
            }
            Phase::Montee => {
                self.vitesse = (self.vitesse + 2.0 * dt).min(self.vit_cible);
                self.agl = (self.agl + self.vit_verticale * dt).min(self.hauteur);
                if self.agl >= self.hauteur {
                    self.phase = Phase::Croisiere;
                }
            }
            Phase::Croisiere => {
                self.vitesse = (self.vitesse + 2.0 * dt).min(self.vit_cible);
                if self.branche >= self.longueur {
                    self.branche = 0.0;
                    self.longueur = self.rng.entre(self.p.longueur_m);
                    let a = self.rng.entre((60f64.to_radians(), 150f64.to_radians()));
                    self.virage = if self.rng.chance(0.5) { a } else { -a };
                    self.phase = Phase::Virage;
                }
            }
            Phase::Virage => {
                // Virage au taux standard : 3°/s.
                let taux = 3f64.to_radians() * dt;
                let d = self.virage.clamp(-taux, taux);
                self.cap += d;
                self.virage -= d;
                if self.virage.abs() < 1e-9 {
                    self.phase = Phase::Croisiere;
                }
            }
            Phase::Descente => {
                self.agl = (self.agl - self.vit_verticale * dt).max(0.0);
                if self.agl <= 0.0 {
                    self.vitesse = (self.vitesse - 3.0 * dt).max(0.0);
                    if self.vitesse <= 0.0 {
                        self.phase = Phase::Fin;
                    }
                }
            }
            _ => self.vitesse = 0.0,
        }
        let pas = self.vitesse * dt;
        self.e += pas * self.cap.sin();
        self.n += pas * self.cap.cos();
        self.branche += pas;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Parcourt une trajectoire à pas fixe et rend les échantillons et les événements.
    fn parcourir(
        s: Scenario,
        graine: u64,
        duree: f64,
        dt: f64,
    ) -> (Trajectoire, Vec<(Echantillon, Phase)>, Vec<Evenement>) {
        let mut t = Trajectoire::new(s, graine, 100.0);
        let mut ech = vec![(t.echantillon(), t.phase())];
        let mut evs = Vec::new();
        let mut temps = 0.0;
        while temps < duree && !t.fini() {
            evs.extend(t.avancer(dt));
            temps += dt;
            ech.push((t.echantillon(), t.phase()));
        }
        (t, ech, evs)
    }

    fn vitesse_max_observee(ech: &[(Echantillon, Phase)]) -> f64 {
        ech.windows(2)
            .map(|w| {
                let (a, b) = (&w[0].0, &w[1].0);
                let d = ((b.est_m - a.est_m).powi(2) + (b.nord_m - a.nord_m).powi(2)).sqrt();
                d / (b.t_s - a.t_s).max(1e-9)
            })
            .fold(0.0, f64::max)
    }

    #[test]
    fn noms_et_parametres_coherents() {
        for s in Scenario::TOUS {
            assert_eq!(Scenario::parse(s.nom()), Some(s));
            let p = s.parametres();
            for (a, b) in [
                p.vitesse_m_s,
                p.espacement_m,
                p.longueur_m,
                p.session_s,
                p.gga_periode_s,
                p.masque_s,
                p.coupure_s,
                p.arret_s,
                p.hauteur_m,
            ] {
                assert!(a <= b && a >= 0.0, "{}: intervalle {a}..{b}", s.nom());
            }
            assert!((0.0..=1.0).contains(&p.coupure_reseau_proba));
        }
        assert_eq!(Scenario::parse("Géomètre"), Some(Scenario::Geometre));
        assert_eq!(Scenario::parse("inconnu"), None);
    }

    #[test]
    fn meme_graine_meme_trajectoire_et_memes_coupures() {
        for s in Scenario::TOUS {
            let (a, ea, va) = parcourir(s, 7, 4.0 * 3600.0, 1.0);
            let (b, eb, vb) = parcourir(s, 7, 4.0 * 3600.0, 1.0);
            assert_eq!(ea, eb, "{}", s.nom());
            assert_eq!(va, vb);
            assert_eq!(a.compteurs, b.compteurs);
        }
        // Une autre graine donne une autre séance.
        let (a, _, _) = parcourir(Scenario::Voiture, 1, 3600.0, 1.0);
        let (b, _, _) = parcourir(Scenario::Voiture, 2, 3600.0, 1.0);
        assert_ne!(a.compteurs, b.compteurs);
    }

    #[test]
    fn positions_finies_pour_toutes_les_graines() {
        for s in Scenario::TOUS {
            for g in 0..5 {
                let (t, ech, _) = parcourir(s, g, 3.0 * 3600.0, 1.0);
                for (e, _) in &ech {
                    assert!(e.est_m.is_finite() && e.nord_m.is_finite() && e.alt_m.is_finite());
                    assert!(matches!(e.qualite, 0 | 1 | 4 | 5));
                }
                let (lat, lon) = t.position(45.0, 3.0);
                assert!(lat.is_finite() && lon.is_finite());
            }
        }
    }

    #[test]
    fn vitesses_dans_les_bornes() {
        for s in Scenario::TOUS {
            let p = s.parametres();
            for g in 0..3 {
                let (_, ech, _) = parcourir(s, g, 2.0 * 3600.0, 1.0);
                let vmax = vitesse_max_observee(&ech);
                assert!(
                    vmax <= p.vitesse_m_s.1 * 1.01 + 0.01,
                    "{} : {vmax} m/s > {}",
                    s.nom(),
                    p.vitesse_m_s.1
                );
                for (e, _) in &ech {
                    assert!(e.vitesse_m_s <= p.vitesse_m_s.1 + 1e-9 && e.vitesse_m_s >= 0.0);
                }
            }
        }
    }

    #[test]
    fn geometre_stationne_et_reste_sur_le_chantier() {
        let (t, ech, _) = parcourir(Scenario::Geometre, 3, 4.0 * 3600.0, 1.0);
        assert!(t.compteurs.arrets >= 20, "{:?}", t.compteurs);
        assert!(t.compteurs.masques >= 1);
        let rayon = Scenario::Geometre.parametres().longueur_m.1;
        let pmax = Scenario::Geometre.parametres().espacement_m.1;
        for (e, _) in &ech {
            assert!((e.est_m.powi(2) + e.nord_m.powi(2)).sqrt() <= rayon + pmax);
        }
        // Des stationnements immobiles de 30 s à 3 min.
        let mut immobile = 0;
        let mut plus_long = 0;
        for w in ech.windows(2) {
            if w[1].1 == Phase::Station && w[0].0.est_m == w[1].0.est_m {
                immobile += 1;
                plus_long = plus_long.max(immobile);
            } else {
                immobile = 0;
            }
        }
        assert!((29..=181).contains(&plus_long), "{plus_long}");
        // Le masque fait retomber la solution, puis elle revient en fixe.
        let q: Vec<u8> = ech.iter().map(|(e, _)| e.qualite).collect();
        let retombe = q.windows(2).any(|w| w[0] == 4 && (w[1] == 5 || w[1] == 1));
        assert!(retombe);
        let revient = q.windows(2).any(|w| w[0] == 5 && w[1] == 4);
        assert!(revient);
    }

    #[test]
    fn tracteur_passes_paralleles_bien_espacees() {
        for g in 0..4 {
            let (t, ech, _) = parcourir(Scenario::Tracteur, g, 3.0 * 3600.0, 0.5);
            let w = t.largeur_passe();
            assert!((3.0..=6.0).contains(&w));
            assert!(t.compteurs.demi_tours >= 10);
            let mut passes = std::collections::BTreeSet::new();
            let mut tr = Trajectoire::new(Scenario::Tracteur, g, 100.0);
            for _ in 0..(2 * 3600) {
                tr.avancer(0.5);
                if tr.phase() == Phase::Passe {
                    let k = tr.ecart_ab_m() / w;
                    assert!((k - k.round()).abs() < 1e-6, "écart {k}");
                    passes.insert(k.round() as i64);
                }
            }
            assert!(passes.len() >= 5);
            // Vitesse de travail 8 à 12,6 km/h sur les passes.
            for w in ech.windows(2) {
                if w[0].1 == Phase::Passe && w[1].1 == Phase::Passe {
                    assert!((2.2..=3.5).contains(&w[1].0.vitesse_m_s));
                }
            }
        }
    }

    #[test]
    fn moissonneuse_vidange_toutes_les_dix_minutes() {
        let (t, _, _) = parcourir(Scenario::Moissonneuse, 5, 3.0 * 3600.0, 1.0);
        let w = t.largeur_passe();
        assert!((9.0..=12.0).contains(&w));
        // Environ une vidange toutes les 8 à 12 min de travail, plus la durée des arrêts.
        assert!((10..=23).contains(&t.compteurs.arrets), "{:?}", t.compteurs);
    }

    #[test]
    fn voiture_coupures_et_longue_distance() {
        let mut coupures = 0;
        let mut reseau = 0;
        for g in 0..6 {
            let (t, ech, evs) = parcourir(Scenario::Voiture, g, 2.0 * 3600.0, 1.0);
            coupures += t.compteurs.coupures;
            reseau += evs
                .iter()
                .filter(|e| matches!(e, Evenement::CoupureReseau { .. }))
                .count() as u32;
            assert_eq!(
                t.compteurs.coupures_reseau,
                evs.iter()
                    .filter(|e| matches!(e, Evenement::CoupureReseau { .. }))
                    .count() as u32
            );
            // Pendant une coupure, aucune position.
            assert!(ech.iter().all(|(e, _)| e.qualite != 0 || e.nsats == 0));
            if t.session_s() >= 3600.0 {
                assert!(t.compteurs.distance_m > 20_000.0, "{:?}", t.compteurs);
            }
        }
        assert!(coupures >= 5 && reseau >= 1, "{coupures} {reseau}");
    }

    #[test]
    fn drone_enveloppe_altitude_et_atterrissage() {
        for g in 0..4 {
            let (t, ech, evs) = parcourir(Scenario::Drone, g, 3600.0, 0.2);
            assert!(t.fini(), "le drone doit se poser");
            assert_eq!(evs.last(), Some(&Evenement::FinSession));
            let hmax = ech.iter().map(|(e, _)| e.alt_m - 100.0).fold(0.0, f64::max);
            assert!((100.0..=120.0 + 1e-6).contains(&hmax), "{hmax}");
            assert!(ech.iter().all(|(e, _)| e.alt_m >= 100.0 - 1e-6));
            let fin = ech.last().map(|(e, _)| *e);
            assert!(fin.is_some_and(|e| (e.alt_m - 100.0).abs() < 1e-6));
            assert!(
                (900.0..=1800.0 + 600.0).contains(&t.temps_s()),
                "{}",
                t.temps_s()
            );
            assert!((t.gga_periode_s() - 0.2).abs() < 1e-9);
            assert!(t.parametres().mavlink);
            // Grille : vitesse de vol 8 à 15 m/s.
            for w in ech.windows(2) {
                if w[0].1 == Phase::Passe && w[1].1 == Phase::Passe {
                    assert!((8.0..=15.0).contains(&w[1].0.vitesse_m_s));
                }
            }
        }
    }

    #[test]
    fn avion_longues_branches_en_altitude() {
        for g in 0..3 {
            let (t, ech, _) = parcourir(Scenario::Avion, g, 4.0 * 3600.0, 1.0);
            assert!(t.fini());
            let hmax = ech.iter().map(|(e, _)| e.alt_m - 100.0).fold(0.0, f64::max);
            assert!((300.0..=3000.0 + 1e-6).contains(&hmax), "{hmax}");
            assert!(t.compteurs.distance_m >= 100_000.0, "{:?}", t.compteurs);
            for (e, ph) in &ech {
                if *ph == Phase::Croisiere {
                    assert!((30.0..=70.0).contains(&e.vitesse_m_s));
                }
            }
        }
    }

    #[test]
    fn bateau_et_train_restent_plausibles() {
        let (t, ech, _) = parcourir(Scenario::Bateau, 1, 3.0 * 3600.0, 1.0);
        assert!(ech.iter().all(|(e, _)| (e.alt_m - 100.0).abs() < 8.0));
        assert!(t.compteurs.distance_m > 10_000.0);
        let (t, _, _) = parcourir(Scenario::Train, 1, 3.0 * 3600.0, 1.0);
        assert!(t.compteurs.arrets >= 1);
    }

    #[test]
    fn decoupage_du_temps_sans_effet() {
        // Même graine, temps découpé autrement : mêmes événements, même position.
        for s in Scenario::TOUS {
            let mut a = Trajectoire::new(s, 11, 100.0);
            let mut b = Trajectoire::new(s, 11, 100.0);
            let mut ea = Vec::new();
            let mut eb = Vec::new();
            for _ in 0..3600 {
                ea.extend(a.avancer(1.0));
            }
            let mut alea = Alea::new(3);
            let mut cible = 0.0;
            while cible < a.temps_s() {
                cible = (cible + alea.entre((0.01, 3.0))).min(a.temps_s());
                eb.extend(b.avancer_jusqu_a(cible));
            }
            assert_eq!(ea, eb, "{}", s.nom());
            assert_eq!(a.compteurs, b.compteurs, "{}", s.nom());
            assert!((a.echantillon().est_m - b.echantillon().est_m).abs() < 1e-6);
        }
    }

    #[test]
    fn gga_hz_impose() {
        let mut t = Trajectoire::new(Scenario::Tracteur, 1, 0.0);
        assert!((t.gga_periode_s() - 1.0).abs() < 1e-9);
        t.imposer_gga_hz(10.0);
        assert!((t.gga_periode_s() - 0.1).abs() < 1e-9);
        t.imposer_gga_hz(f64::NAN);
        assert!((t.gga_periode_s() - 0.1).abs() < 1e-9);
    }
}
