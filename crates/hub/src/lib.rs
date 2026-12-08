//! Hub de RTK Community : back-office, contrôle qualité et relais de correction autour du caster d'origine.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

pub mod ai;
pub mod alerts;
pub mod api;
pub mod archive;
pub mod auth;
pub mod castercfg;
pub mod clientip;
pub mod config;
pub mod db;
pub mod dns_probe;
pub mod dns_vault;
pub mod ephstream;
pub mod error;
pub mod failover_control;
pub mod fleet;
pub mod frontal;
pub mod garde;
pub mod ginan;
pub mod hybrid;
pub mod mapi;
pub mod mfa;
pub mod pairing_proof;
pub mod poller;
pub mod ppk;
pub mod ppp;
pub mod public_caster_snapshot;
pub mod qc;
pub mod redundancy;
pub mod reports;
pub mod rover_watch;
pub mod rovers;
pub mod rtk;
pub mod securite;
pub mod service_probe;
pub mod service_probe_api;
pub mod sessions;
pub mod sim_flotte;
pub mod sim_scenarios;
pub mod sky;
pub mod ssr;
pub mod state;
#[path = "../../storage_inventory.rs"]
pub mod storage_inventory;
pub mod streams;
pub mod survey;
pub mod sync;
pub mod textfile;
pub mod tls;
pub mod transform;
pub mod updates;
pub mod vbs;
pub mod vpn;
pub mod watch;

#[path = "../../local_control.rs"]
pub mod local_control;
#[path = "../../storage_control.rs"]
pub mod storage_control;

#[path = "../../storage_lease.rs"]
pub mod storage_lease;
