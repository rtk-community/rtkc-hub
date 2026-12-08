//! Station de référence virtuelle, au-dessus du cœur réseau ([`gnss_engine::netrtk`]).
//!
//! Le cœur fixe les ambiguïtés et fournit, liaison par liaison, la part dispersive
//! (ionosphère sur la première fréquence) et la part non dispersive (troposphère et orbite).
//! Ce crate ne refait pas ce calcul : il assemble ces corrections par triangle et les
//! interpole en un point quelconque. [`synthetiser`] en fait des observations virtuelles
//! (code et phase, toutes bandes) et les trames RTCM 3 (1005 ou 1006, puis MSM7).
//! [`servir`] refuse hors du triangle, ou si ce triangle ne ferme pas, et publie un indicateur.
//! [`service`] parle le contrat du caster (le même que vbsd) sans remplacer vbsd.
//! [`preuve`] rejoue des stations publiques en en retirant une.
//! [`etat_service`] écrit l'état du moteur pour le back-office du hub (contrat 22).
//! Un terme commun à chaque constellation (horloges,
//! biais, origine des entiers) reste dans les valeurs ; il disparaît en double différence,
//! et le récepteur virtuel l'absorbe dans son horloge.
//!
//! Deux lectures du même champ :
//! - [`Methode::Lineaire`] : coordonnées barycentriques dans le triangle qui contient le
//!   point (ou le plus proche, si le point est hors du réseau) ;
//! - [`Methode::MoindresCarres`] : plan ajusté sur toutes les bases qui voient le satellite,
//!   nul à la base la plus proche.

pub mod biais_site;
pub mod champ;
pub mod etat_service;
pub mod geometrie;
pub mod humide;
pub mod ligne;
pub mod preuve;
pub mod repetition;
pub mod service;
pub mod synthese;
pub mod temoin;
mod tropo;
pub mod tuiles;

pub use champ::{
    erreurs_triangle, interpoler, ErreurPoint, ErreurSommet, ErreurTriangle, Methode, Resultat,
};
pub use geometrie::Plan;
pub use synthese::{juger, servir, synthetiser, Decision, Demande, Motif, Qualite, Synthese};

#[cfg(test)]
mod essais;
#[cfg(test)]
mod essais_obs;
