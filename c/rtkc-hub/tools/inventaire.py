#!/usr/bin/env python3
"""Inventaire chiffré du hub Rust, pour docs/hub-c/inventaire.md et l'estimation.

Lit crates/hub, ntrip, pairing-protocol, gnss-codec et gnss-engine : lignes totales, lignes hors
essais (tout ce qui suit `#[cfg(test)]` dans un fichier est compté comme essai), nombre d'essais,
requêtes SQL, crates Rust employées. Le rôle, la classe et le type de travail de chaque module
sont écrits à la main ci-dessous (MODULES). Usage : inventaire.py RACINE_DU_DÉPÔT [--md]
"""
import glob
import os
import re
import sys

# classe : I = indispensable au service, U = utile, A = accessoire
# type   : L = logique pure (lecture, règles), H = routes HTTP + SQL, N = service réseau ou boucle
#          de fond, E = calcul GNSS numérique, T = outil ou simulateur, S = socle (remplacé par le
#          socle C, pas converti ligne à ligne)
MODULES = {
    # --- socle
    "src/lib.rs": ("I", "S", "Liste des modules de la bibliothèque."),
    "src/state.rs": ("I", "S", "État partagé du back-office (pool PostgreSQL, configuration)."),
    "src/config.rs": ("I", "S", "Configuration par variables d'environnement (.env)."),
    "src/db.rs": ("I", "S", "Connexion PostgreSQL avec reprise, migrations, premier démarrage."),
    "src/error.rs": ("I", "S", "Erreurs de l'API converties en réponses JSON {\"error\": …}."),
    "src/sync.rs": ("I", "S", "Verrous sans panique en cascade."),
    "src/api/mod.rs": ("I", "S", "Routeur HTTP /api/v1 : 170 routes, WebSocket, fichiers statiques."),
    "src/bin/backoffice.rs": ("I", "S", "Programme principal : HTTP, HTTPS des stations, tâches de fond."),
    # --- comptes et sécurité
    "src/auth.rs": ("I", "L", "Mots de passe argon2, jetons JWT, rôles (CONVERTI : c/rtkc-hub)."),
    "src/sessions.rs": ("I", "H", "Sessions du navigateur (cookie), empreinte SHA-256 en base."),
    "src/securite.rs": ("I", "H", "Journal des connexions et alertes de sécurité."),
    "src/garde.rs": ("I", "L", "Sécurité par défaut : qui peut administrer sans compte (audit F-01 à F-04)."),
    "src/clientip.rs": ("I", "L", "Adresse réelle du client derrière les proxys de confiance."),
    "src/mfa.rs": ("I", "L", "Double authentification (TOTP, codes de secours, QR code)."),
    "src/api/core.rs": ("I", "H", "Connexion, comptes, vue d'ensemble, état du caster, WebSocket."),
    "src/api/password.rs": ("I", "H", "Mot de passe oublié (jeton à usage unique, courriel)."),
    "src/api/mfa.rs": ("I", "H", "Routes de la double authentification."),
    "src/tls.rs": ("I", "N", "HTTPS de l'API des stations : autorité de certification, certificats."),
    "src/vpn.rs": ("I", "N", "Tunnel WireGuard bases ↔ caster (clés X25519, pairs)."),
    # --- bases, flux, caster
    "src/api/bases.rs": ("I", "H", "Bases, bancs d'essai, séries QC, positions, télémétrie."),
    "src/api/ops.rs": ("I", "H", "Exploitation : sessions, carte, statistiques, alertes, relais."),
    "src/api/rovers.rs": ("I", "H", "Rovers : sessions en cours, détail, statistiques."),
    "src/castercfg.rs": ("I", "N", "Écrit sourcetable.dat, source.auth, blocklist du caster."),
    "src/mapi.rs": ("I", "N", "Client de l'API d'administration du caster d'origine."),
    "src/poller.rs": ("I", "N", "Boucles de fond : sessions (5 s), sourcetables (60 s), positions."),
    "src/streams.rs": ("I", "L", "Où lire le flux d'un mountpoint (caster local ou externe)."),
    "src/rovers.rs": ("I", "L", "Évaluation des rovers d'après leurs trames GGA."),
    "src/rover_watch.rs": ("I", "H", "Suivi des rovers par le poller (alimente l'évaluation)."),
    # --- alertes
    "src/alerts.rs": ("I", "N", "Alertes : ouverture idempotente, résolution, webhook, Telegram, courriel."),
    "src/watch.rs": ("I", "H", "Surveillance automatique des bases : diagnostic par règles."),
    # --- API des stations
    "src/api/station.rs": ("I", "H", "API des stations v1 (contrats 1 à 15) : jetons st1, santé, réglages."),
    "src/api/pairing.rs": ("I", "H", "Appairage d'une Station (contrat 20)."),
    "src/api/pairing_auto.rs": ("I", "H", "Validation automatique de l'appairage d'une nouvelle base."),
    "src/pairing_proof.rs": ("I", "L", "Réexport des preuves d'appairage (paquet pairing-protocol)."),
    "src/api/updates.rs": ("U", "H", "Mises à jour des stations (contrat 17) : plans, suivi."),
    "src/updates.rs": ("U", "L", "Manifeste signé Ed25519, découpage d'un plan en lots."),
    "src/api/receivers.rs": ("U", "H", "Firmwares des récepteurs (contrat 18)."),
    # --- utiles
    "src/bin/gnss_qc.rs": ("U", "N", "Service de contrôle qualité temps réel des bases."),
    "src/qc.rs": ("U", "L", "Contrôle qualité d'un flux RTCM par fenêtres."),
    "src/service_probe.rs": ("U", "N", "Rover de contrôle : se connecte comme un client et mesure."),
    "src/service_probe_api.rs": ("U", "H", "Rovers de contrôle : base de données et routes."),
    "src/sky.rs": ("U", "E", "Ciel d'une base : azimut/élévation, qualité par signal."),
    "src/transform.rs": ("U", "L", "Règles du relais transformateur RTCM, trame par trame."),
    "src/bin/gnss_transform.rs": ("U", "N", "Relais transformateur : lit, transforme, republie."),
    "src/ephstream.rs": ("U", "L", "Flux d'éphémérides du réseau (1019, 1020, 1042…)."),
    "src/archive.rs": ("U", "E", "Archive RTCM des bases et production de RINEX."),
    "src/reports.rs": ("U", "H", "Rapports d'erreur reçus, masquage des secrets."),
    "src/api/reports.rs": ("U", "H", "Réception des rapports d'erreur (stations, rovers, applis)."),
    "src/api/host.rs": ("U", "H", "État du serveur (matériel, système, conteneurs)."),
    "src/bin/hub_host.rs": ("U", "N", "Agent hub-host : relève le matériel de l'hôte."),
    "src/frontal.rs": ("U", "N", "Surveillance du certificat du frontal public (443)."),
    "src/survey.rs": ("U", "E", "Levé absolu d'une base (24 h d'enregistrement, PPP)."),
    "src/api/survey.rs": ("U", "H", "Routes du levé absolu."),
    "src/rtk.rs": ("U", "E", "Contrôle des bases par lignes de base RTK depuis leurs voisines."),
    "src/hybrid.rs": ("U", "E", "Couplage RTK + PPP des bases suivies."),
    "src/ppp.rs": ("U", "E", "PPP temps réel sur les bases : réglages, solutions."),
    "src/api/engine.rs": ("U", "H", "Routes PPP et SSR."),
    "src/bin/gnss_ppp.rs": ("U", "E", "Service PPP / PPP-AR temps réel et hors ligne."),
    "src/ssr.rs": ("U", "E", "Combinaison de flux SSR : configuration, sources, états."),
    "src/bin/gnss_ssr.rs": ("U", "E", "Service de combinaison SSR."),
    "src/ginan.rs": ("U", "E", "Ginan en mode réseau (PPP-SSR régional)."),
    "src/vbs.rs": ("U", "H", "Station virtuelle : ce que lit le service VBS, suivi."),
    "src/api/vbs.rs": ("U", "H", "Routes de la station virtuelle."),
    "src/api/decipede.rs": ("U", "H", "Stations Decipede (contrat 16)."),
    "src/api/search.rs": ("U", "H", "Moteur de recherche du back-office."),
    "src/fleet.rs": ("U", "H", "Agent réseau interne : contrôle et suivi."),
    "src/api/rover.rs": ("U", "H", "API publique des rovers (carte des bases, R3, R4)."),
    "src/api/rover_apps.rs": ("U", "H", "Applications de flotte (R2, R11)."),
    "src/api/rover_devices.rs": ("U", "H", "Appareils de rover, quotas (R2, R6)."),
    "src/api/rover_events.rs": ("U", "H", "Événements des appareils de rover (R7)."),
    "src/api/rover_ws.rs": ("U", "N", "Passerelle WebSocket des rovers (R5)."),
    "src/api/rover_rinex.rs": ("U", "H", "RINEX de la base pour le post-traitement (R9)."),
    "src/api/rover_ppk.rs": ("U", "H", "Service PPK (R9 bis) : dépôt du journal, calcul."),
    "src/ppk.rs": ("U", "E", "Post-traitement cinématique (PPK)."),
    "src/api/rinex_portal.rs": ("U", "H", "Portail RINEX du back-office."),
    "src/api/public_casters.rs": ("U", "H", "Catalogue des casters publics."),
    "src/public_caster_snapshot.rs": ("U", "H", "Projection cohérente d'un caster public."),
    "src/api/dns_credentials.rs": ("U", "H", "Inventaire des identifiants DNS (administrateur)."),
    "src/dns_probe.rs": ("U", "N", "Sonde DNS en lecture seule."),
    "src/dns_vault.rs": ("U", "L", "Identifiants DNS chiffrés."),
    "src/api/failover.rs": ("U", "H", "Commande de bascule, auditée."),
    "src/failover_control.rs": ("U", "L", "Commandes de bascule validées."),
    "src/redundancy.rs": ("U", "L", "Lecture du rapport du contrôleur de redondance."),
    "src/api/storage.rs": ("U", "H", "Tâches de stockage locales, auditées."),
    "src/api/resources.rs": ("U", "H", "Budget de ressources Ginan souhaité."),
    "src/api/invitations.rs": ("U", "H", "Invitations d'opérateurs."),
    "src/bin/hubctl.rs": ("U", "T", "Outil d'exploitation en ligne de commande."),
    "src/textfile.rs": ("U", "L", "Lecture des fichiers de produits GNSS."),
    "src/api/help.rs": ("A", "H", "Page Aide : manuel Markdown rendu en HTML."),
    "src/api/branding.rs": ("A", "H", "Sous-titre affiché à côté du nom du hub."),
    "src/api/privacy.rs": ("A", "H", "Page publique « Vie privée »."),
    # --- accessoires
    "src/ai.rs": ("A", "N", "« Demander à l’assistant IA » : appel à un modèle d’IA."),
    "src/api/agent.rs": ("A", "H", "Comptes IA : missions d'analyse, propositions."),
    "src/bin/mcp.rs": ("A", "T", "Serveur MCP pour agents (un agent…)."),
    "src/bin/gnss_sim.rs": ("A", "T", "Simulateur de bases et rovers pour essais."),
    "src/sim_scenarios.rs": ("A", "T", "Scénarios des rovers simulés."),
    "src/sim_flotte/mod.rs": ("A", "T", "Flotte de rovers simulés (essais de charge)."),
    "src/sim_flotte/client.rs": ("A", "T", "Client NTRIP allégé de la flotte."),
    "src/sim_flotte/essais.rs": ("A", "T", "Essais de la flotte contre un faux caster."),
    "src/sim_flotte/faux_caster.rs": ("A", "T", "Faux caster NTRIP en mémoire."),
    "src/sim_flotte/garde.rs": ("A", "T", "Garde de sécurité des essais de charge."),
    "src/sim_flotte/rapport.rs": ("A", "T", "Rapport de la flotte simulée."),
    "src/bin/gnss_net.rs": ("A", "E", "Cœur réseau hors ligne (déjà en cours en C : PR #266, #273)."),
}
# Paquets dont le hub dépend : (nom affiché, paquet, fichiers, classe, type, rôle)
OTHER = [
    ("crates/ntrip", "ntrip", "**/*.rs", "I", "N", "Client, source et sourcetable NTRIP v1/v2, TCP ou TLS."),
    ("crates/pairing-protocol", "pairing-protocol", "**/*.rs", "I", "L",
     "Preuves d'appairage (contrat 20) : SHA-256, base64."),
    ("crates/gnss-codec (partie essentielle)", "gnss-codec",
     "src/{lib,bits,classify,eph,frame,geo,msm,nmea,sat,station,time}.rs", "I", "L",
     "Trames RTCM3 et CRC, 1005/1006/1033, GGA, géodésie, temps GNSS."),
    ("crates/gnss-codec (SSR, systèmes de référence)", "gnss-codec",
     "src/{ssr,crs}.rs;src/crs/transfo.rs", "U", "L",
     "Messages SSR, transformations entre systèmes de référence (relais transformateur)."),
    ("crates/gnss-engine", "gnss-engine", "**/*.rs", "U", "E",
     "Moteur GNSS : PPP, RTK, lignes de base, produits IGS, simulation."),
]

ETAPES = {
    0: "Socle C et banc d'équivalence",
    1: "Comptes et sécurité",
    2: "Bases, flux, caster",
    3: "Alertes",
    4: "API des stations",
    5: "Fonctions utiles hors moteur GNSS",
    6: "Moteur GNSS (PPP, RTK, levé, PPK, SSR)",
    7: "Accessoires (IA, simulateurs, MCP)",
}
STEP1 = {"src/auth.rs", "src/sessions.rs", "src/securite.rs", "src/garde.rs", "src/clientip.rs",
         "src/mfa.rs", "src/api/core.rs", "src/api/password.rs", "src/api/mfa.rs"}
STEP2 = {"src/api/bases.rs", "src/api/ops.rs", "src/api/rovers.rs", "src/castercfg.rs", "src/mapi.rs",
         "src/poller.rs", "src/streams.rs", "src/rovers.rs", "src/rover_watch.rs", "crates/ntrip",
         "crates/gnss-codec (partie essentielle)"}
STEP3 = {"src/alerts.rs", "src/watch.rs"}
STEP4 = {"src/api/station.rs", "src/api/pairing.rs", "src/api/pairing_auto.rs", "src/pairing_proof.rs",
         "src/tls.rs", "src/vpn.rs", "crates/pairing-protocol"}


def etape(rel, cl, ty):
    if ty == "S":
        return 0
    for n, st in ((1, STEP1), (2, STEP2), (3, STEP3), (4, STEP4)):
        if rel in st:
            return n
    if cl == "U":
        return 6 if ty == "E" else 5
    return 7

CRATES = {"axum": "axum", "tokio": "tokio", "sqlx": "sqlx", "serde_json": "serde_json",
          "rustls": "rustls", "axum_server": "axum-server", "tower_http": "tower-http",
          "argon2": "argon2", "jsonwebtoken": "jsonwebtoken", "ring": "ring", "reqwest": "reqwest",
          "lettre": "lettre", "rcgen": "rcgen", "x509_parser": "x509-parser", "chrono": "chrono",
          "uuid": "uuid", "flate2": "flate2", "pulldown_cmark": "pulldown-cmark",
          "x25519_dalek": "x25519-dalek", "qrcode": "qrcode", "toml": "toml", "sha_crypt": "sha-crypt",
          "gnss_engine": "gnss-engine", "gnss_codec": "gnss-codec", "ntrip": "ntrip",
          "rtkc_pairing": "pairing-protocol", "rand": "rand", "base64": "base64", "libc": "libc",
          "pem": "pem", "urlencoding": "urlencoding", "rtcm_rs": "rtcm-rs", "nalgebra": "nalgebra",
          "tokio_rustls": "tokio-rustls", "webpki_roots": "webpki-roots"}
C_EQ = {"axum": "libevent (evhttp)", "tokio": "libevent + pthreads", "tower-http": "libevent (evhttp)",
        "axum-server": "OpenSSL", "rustls": "OpenSSL", "tokio-rustls": "OpenSSL",
        "webpki-roots": "magasin CA système", "sqlx": "libpq", "serde_json": "jansson",
        "argon2": "libargon2", "jsonwebtoken": "OpenSSL HMAC", "ring": "OpenSSL",
        "reqwest": "libcurl", "lettre": "libcurl (SMTP)", "rcgen": "OpenSSL X509",
        "x509-parser": "OpenSSL X509", "pem": "OpenSSL PEM", "chrono": "time.h",
        "uuid": "getrandom", "flate2": "zlib", "pulldown-cmark": "cmark",
        "x25519-dalek": "OpenSSL X25519", "qrcode": "QR-Code-generator (nayuki)",
        "toml": "tomlc99", "sha-crypt": "libxcrypt", "rand": "getrandom", "base64": "maison",
        "urlencoding": "maison", "libc": "libc", "rtcm-rs": "décodeur RTCM (RTKLIB)",
        "nalgebra": "matrices (RTKLIB)"}

# Rythme (lignes Rust hors essais converties ET prouvées équivalentes, par jour d'agent).
# A priori (avant la preuve de faisabilité) puis corrigé par la mesure (docs/hub-c/estimation.md) :
# seul le type L a été mesuré ; H, N, E, T restent à leur valeur a priori.
RATE_APRIORI = {"L": 300, "H": 350, "N": 250, "E": 300, "T": 500}
RATE = {"L": 600, "H": 350, "N": 250, "E": 300, "T": 500}
SOCLE_APRIORI, SOCLE = 30, 22


def scan(path):
    t = open(path, encoding="utf-8").read()
    total = t.count("\n")
    cut = t.find("#[cfg(test)]")
    code = t[:cut].count("\n") if cut >= 0 else total
    if "/tests/" in path or path.endswith("/essais.rs"):
        code = 0
    tests = len(re.findall(r"#\[(?:tokio::)?test", t))
    sql = len(re.findall(r"sqlx::query", t))
    used = sorted({v for k, v in CRATES.items() if re.search(r"\b" + k + r"::", t)})
    return total, code, tests, sql, used


def main():
    root = sys.argv[1]
    md = "--md" in sys.argv
    hub = os.path.join(root, "crates/hub")
    rows = []
    for f in sorted(glob.glob(os.path.join(hub, "src/**/*.rs"), recursive=True)):
        rel = os.path.relpath(f, hub)
        if rel not in MODULES:
            sys.exit(f"module non classé : {rel}")
        rows.append((rel,) + MODULES[rel] + scan(f))
    for f in sorted(glob.glob(os.path.join(hub, "tests/*.rs"))):
        rel = os.path.relpath(f, hub)
        rows.append((rel, "-", "-", "Essai d'intégration (réutilisé en boîte noire contre le hub C).") + scan(f))
    other = []
    for label, name, pats, cl, ty, role in OTHER:
        tot = code = tests = sql = 0
        used = set()
        files = set()
        for pat in pats.split(";"):
            m = re.match(r"(.*)\{(.*)\}(.*)", pat)
            alts = [m.group(1) + x + m.group(3) for x in m.group(2).split(",")] if m else [pat]
            for a in alts:
                files |= set(glob.glob(os.path.join(root, "crates", name, a), recursive=True))
        for f in sorted(files):
            a, b, c, d, e = scan(f)
            tot, code, tests, sql = tot + a, code + b, tests + c, sql + d
        cargo = open(os.path.join(root, "crates", name, "Cargo.toml"), encoding="utf-8").read()
        cargo = re.split(r"^\[", cargo.split("[dependencies]", 1)[-1], flags=re.M)[0]
        for k, v in CRATES.items():
            if re.search(r"^" + v.replace("-", "[-_]") + r"\s*=", cargo, re.M):
                used.add(v)
        other.append((label, cl, ty, role, tot, code, tests, sql, sorted(used)))

    if md:
        print("| Module | Classe | Type | Rôle | Lignes | dont hors essais | Essais | SQL | Paquets Rust | Équivalent C |")
        print("|---|---|---|---|---:|---:|---:|---:|---|---|")
        for r in rows + other:
            ceq = sorted({C_EQ.get(u, u) for u in r[8] if u not in ("gnss-engine", "gnss-codec", "ntrip", "pairing-protocol")})
            print(f"| `{r[0]}` | {r[1]} | {r[2]} | {r[3]} | {r[4]} | {r[5]} | {r[6]} | {r[7]} | "
                  f"{', '.join(r[8])} | {', '.join(ceq)} |")
    # Sommes par classe, par type et par étape, avec les deux rythmes.
    allr = [(r, etape(r[0], r[1], r[2])) for r in rows + other if r[1] != "-"]

    def days(rs, rate):
        return sum(0 if r[2] == "S" else r[5] / rate[r[2]] for r, _ in rs)

    print()
    print("| Classe | Modules | Lignes | dont hors essais | Essais |")
    print("|---|---:|---:|---:|---:|")
    for cl, name in (("I", "Indispensable"), ("U", "Utile"), ("A", "Accessoire")):
        sel = [r for r, _ in allr if r[1] == cl]
        print(f"| {name} | {len(sel)} | {sum(r[4] for r in sel)} | {sum(r[5] for r in sel)} | "
              f"{sum(r[6] for r in sel)} |")
    print()
    print("| Étape | Contenu | Lignes hors essais | Jours a priori | Jours corrigés |")
    print("|---|---|---:|---:|---:|")
    cum_a = cum_c = 0.0
    for n, name in ETAPES.items():
        sel = [(r, e) for r, e in allr if e == n]
        code = sum(r[5] for r, _ in sel)
        da, dc = days(sel, RATE_APRIORI), days(sel, RATE)
        if n == 0:
            da, dc = SOCLE_APRIORI, SOCLE
        cum_a += da
        cum_c += dc
        print(f"| {n} | {name} | {code} | {da:.0f} | {dc:.0f} |")
        if n == 4:
            print(f"| **0–4** | **Hub essentiel en C** | | **{cum_a:.0f}** | **{cum_c:.0f}** |")
    print(f"| **0–7** | **Tout le hub** | | **{cum_a:.0f}** | **{cum_c:.0f}** |")
    hub_total = sum(r[4] for r in rows)
    print(f"\ncrates/hub : {hub_total} lignes (src + tests)")

if __name__ == "__main__":
    main()
