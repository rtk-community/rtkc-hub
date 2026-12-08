//! VBS RTK Community : une station virtuelle par tuile, partagée par tous les rovers de la tuile.
//!
//! Le mode VRS de ce crate fabrique une station virtuelle **par rover**, à sa position. Le mode
//! tuiles découpe le territoire en hexagones de taille réglable ([`pavage`]) et fabrique une
//! station virtuelle **par tuile occupée**, au centre de la tuile, avec la même synthèse et le
//! même cœur réseau ([`service`]). Le coût dépend du nombre de tuiles occupées, plus celui des
//! rovers qui ont leur propre station.
//!
//! Un rover est à une distance de la station virtuelle de sa tuile qui va de zéro au rayon de
//! la tuile, et il voit en plus ce que le champ d'erreurs change sur cette distance. Le service
//! le mesure à chaque époque (pente du champ pour le pire satellite, [`Pentes`]) : un rover
//! pour qui l'écart prévu dépasse [`ECART_MAX_M`] reçoit sa propre station virtuelle, comme en
//! mode VRS, jusqu'à ce que le champ se calme.
//!
//! Conception, mesures et limites : `docs/vbs/vbs-rtkc.md`. Ce module est écrit en salle
//! blanche (`docs/vbs/salle-blanche.md`) : aucun code de vbsd n'a été lu ni repris.
//!
//! [`banc`] : commandes hors ligne du banc `bench/vbs-alternative` (`gnss-vrs tuiles …`).

pub mod banc;
pub mod pavage;
pub mod service;

pub use pavage::{Affectation, Pavage, Tuile};
pub use service::{
    pentes, trames_station, Abonne, Envoi, Flux, Gardes, Hauteur, Pentes, Personnelle, Refus,
    Reglages, Reseau, ServiceTuiles, ANTENNE_NULLE, ECART_MAX_M, ID_PERSONNELLE,
};

#[cfg(test)]
mod essais;
