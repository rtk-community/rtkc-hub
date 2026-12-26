// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : messages du hub (alertes, causes, résumés de la surveillance) dans la
// langue affichée. Le hub garde son texte français et, sur demande (?codes=1), y joint un code
// stable et ses paramètres (src/messages_hub.c) ; ce catalogue rend ce code en français ou en
// anglais. Un code absent du catalogue, ou un message sans code, s'affiche avec le texte du hub.
// Une ligne par message : "code": ["gabarit français (texte exact du hub)", "anglais"]. Les
// emplacements {n} reçoivent les paramètres : {n*} et {n!} un message (code et paramètres),
// {n;} et {n,} une liste. tests/test_messages_hub.c vérifie que chaque code du hub est ici, avec
// le même gabarit français et un anglais aux mêmes emplacements.
(function () {
  "use strict";
  var CATALOGUE = {
  /* CATALOGUE-DEBUT */
    "base.inscription": ["nouvelle base en validation", "new base awaiting approval"],
    "base.etat": ["état → {0}", "state → {0}"],
    "base.etat_auto": ["état → {0} (surveillance automatique)", "state → {0} (automatic monitoring)"],
    "base.sans_source": ["aucune source connectée", "no source connected"],
    "caster.injoignable": ["caster injoignable : {0}", "caster unreachable: {0}"],
    "hub.machine_muette": ["la machine ne donne plus de nouvelles depuis plus de 10 min", "no news from the machine for more than 10 min"],
    "hub.qc_arrete": ["le service QC n'écrit plus de résultats depuis 5 min", "the QC service has written no results for 5 min"],
    "hub.relais_muets": ["relais sans compte rendu depuis 5 min : {0,}", "relays without a report for 5 min: {0,}"],
    "relais.interrompu": ["relais interrompu : {0}", "relay interrupted: {0}"],
    "vpn.hors_tunnel": ["source refusée hors tunnel depuis {0}", "source refused outside the tunnel, from {0}"],
    "vie_privee.retention": ["données de rovers au-delà de leur rétention : {0;}", "rover data kept beyond its retention: {0;}"],
    "vie_privee.gga": ["{0} GGA de rover gardées au-delà de {1} h", "{0} rover GGA sentences kept beyond {1} h"],
    "vie_privee.sessions_fines": ["{0} sessions de rover terminées avec une position plus fine que 0,1°", "{0} finished rover sessions with a position finer than 0.1°"],
    "vie_privee.sessions": ["{0} sessions de rover gardées au-delà de {1} jours", "{0} rover sessions kept beyond {1} days"],
    "vie_privee.retention_invalide": ["RETENTION_DAYS={0} invalide (au moins 1 jour) : purge suspendue", "RETENTION_DAYS={0} is invalid (at least 1 day): purge suspended"],
    "reseau.mode_commun": ["mode commun sur le réseau : {0*} sur {1} bases sur {2} ; cause probable : {3*}", "common mode on the network: {0} on {1} of {2} bases; probable cause: {3}"],
    "reseau.mode_commun_base": ["mode commun : {0} bases sur {1} au même moment ({2*}) ; cause probable : {3*}", "common mode: {0} of {1} bases at the same time ({2}); probable cause: {3}"],
    "reseau.cn0": ["C/N0 en baisse", "C/N0 dropping"],
    "reseau.sats": ["moins de satellites que d'habitude", "fewer satellites than usual"],
    "reseau.sys_absent": ["{0} absent", "{0} missing"],
    "reseau.bande": ["bande {0} affaiblie", "band {0} weakened"],
    "reseau.caster": ["caster injoignable", "caster unreachable"],
    "reseau.caster_refus": ["refus du caster", "caster refusals"],
    "reseau.internet": ["accès internet coupé", "internet access down"],
    "reseau.recepteurs": ["récepteurs muets ou qui décrochent", "receivers silent or dropping out"],
    "reseau.latence": ["latence ou réseau dégradé", "latency or degraded network"],
    "reseau.alimentation": ["alimentation", "power supply"],
    "reseau.chaleur": ["chaleur", "heat"],
    "reseau.equipement": ["équipement (QC)", "equipment (QC)"],
    "reseau.antennes": ["antennes déplacées", "antennas moved"],
    "reseau.muettes": ["bases muettes", "silent bases"],
    "reseau.cause_cn0": ["ionosphère (scintillation), météo spatiale, ou neige et pluie verglaçante sur une région", "ionosphere (scintillation), space weather, or snow and freezing rain over a region"],
    "reseau.cause_sats": ["constellation réduite (satellites en maintenance), ionosphère, ou corrections de flux retirées", "reduced constellation (satellites under maintenance), ionosphere, or stream corrections withdrawn"],
    "reseau.cause_sys": ["constellation indisponible ou en maintenance (avis NANU, NAGU, CSNO), ou mise à jour commune de firmware", "constellation unavailable or under maintenance (NANU, NAGU, CSNO notices), or a shared firmware update"],
    "reseau.cause_bande": ["brouillage régional ou signal retiré par la constellation", "regional jamming or signal withdrawn by the constellation"],
    "reseau.cause_caster": ["caster central ou son accès réseau en panne", "central caster or its network access down"],
    "reseau.cause_caster_refus": ["comptes ou points de montage du caster central modifiés", "accounts or mountpoints of the central caster changed"],
    "reseau.cause_internet": ["panne d'un fournisseur d'accès commun ou du réseau électrique local", "outage of a shared internet provider or of the local power grid"],
    "reseau.cause_recepteurs": ["mise à jour commune (firmware, système) ou panne électrique", "shared update (firmware, system) or power outage"],
    "reseau.cause_latence": ["réseau entre les bases et le hub (fournisseur, tunnel, serveur du hub)", "network between the bases and the hub (provider, tunnel, hub server)"],
    "reseau.cause_alimentation": ["réseau électrique local (micro-coupures)", "local power grid (brief outages)"],
    "reseau.cause_chaleur": ["épisode de forte chaleur", "heat wave"],
    "reseau.cause_equipement": ["cause commune côté flux : décodage du hub, corrections ou caster", "shared cause on the stream side: hub decoding, corrections or caster"],
    "reseau.cause_antennes": ["corrections PPP/SSR fausses, référence du réseau ou repère changé : ce ne sont pas les antennes", "wrong PPP/SSR corrections, network reference or frame changed: the antennas are not at fault"],
    "reseau.cause_muettes": ["côté hub ou caster (service arrêté, pare-feu, certificat) : les stations ne sont pas en cause", "on the hub or caster side (service stopped, firewall, certificate): the stations are not at fault"],
    "reseau.cause_commune": ["cause commune à plusieurs bases", "cause shared by several bases"],
    "surv.hors_ligne": ["station hors ligne depuis {0*} : {1*}", "station offline for {0}: {1}"],
    "surv.cause_instable": ["accès internet instable (reconnexions répétées avant le silence)", "unstable internet access (repeated reconnections before the silence)"],
    "surv.cause_hors_ligne": ["micro-ordinateur, alimentation ou accès internet", "single-board computer, power supply or internet access"],
    "duree.min": ["{0} min", "{0} min"],
    "duree.h": ["{0} h", "{0} h"],
    "duree.j": ["{0} j", "{0} d"],
    "surv.deplacee": ["antenne déplacée : {0*} de {1} m (horizontal) / {2} m (vertical) par {3*}", "antenna moved: {0} of {1} m (horizontal) / {2} m (vertical) according to {3}"],
    "surv.deplacement": ["déplacement", "displacement"],
    "surv.deplacement_stable": ["déplacement stable", "steady displacement"],
    "surv.deplacement_saut": ["déplacement récent (saut)", "recent displacement (jump)"],
    "surv.source_rtk": ["ligne de base RTK", "RTK baseline"],
    "surv.source_reseau": ["ajustement du réseau de lignes de base", "baseline network adjustment"],
    "surv.source_ppp": ["PPP", "PPP"],
    "surv.position_1005": ["position déclarée (RTCM 1005) à {0} m de la référence : antenne déplacée ou nouvelle coordonnée", "declared position (RTCM 1005) {0} m from the reference: antenna moved or new coordinate"],
    "surv.internet": ["accès internet dégradé : {0,}", "degraded internet access: {0,}"],
    "surv.reconnexions": ["{0} reconnexions en une heure", "{0} reconnections in one hour"],
    "surv.latence": ["latence {0} ms (habituellement {1} ms)", "latency {0} ms (usually {1} ms)"],
    "surv.equipement": ["équipement : {0,}", "equipment: {0,}"],
    "surv.trames": ["{0} % de trames corrompues (câble ou liaison série du récepteur)", "{0} % corrupted frames (cable or serial link of the receiver)"],
    "surv.epoques": ["{0} % d'époques manquantes (récepteur ou micro-ordinateur saturé)", "{0} % missing epochs (receiver or single-board computer overloaded)"],
    "surv.satellites": ["{0} satellites contre {1} habituellement (antenne, câble d'antenne ou masque)", "{0} satellites instead of {1} usually (antenna, antenna cable or obstruction)"],
    "surv.peu_observations": ["pas assez d'observations (QC ou PPP inactifs)", "not enough observations (QC or PPP inactive)"],
    "surv.stable": ["stable : écart {0*} {1} m (horizontal) / {2} m (vertical)", "stable: {0} offset {1} m (horizontal) / {2} m (vertical)"],
    "surv.court_rtk": ["RTK", "RTK"],
    "surv.court_reseau": ["réseau", "network"],
    "surv.incertain_sans_position": ["ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée (PPP, RTK ou réseau)", "cannot judge: steady stream, but no position accurate enough has been computed (PPP, RTK or network)"],
    "surv.incertain_partage": ["ne peut pas juger : écart {0*} {1} m (horizontal) / {2} m (vertical) au-delà du seuil, mais pour {3} % des solutions seulement (il en faut {4} %)", "cannot judge: {0} offset {1} m (horizontal) / {2} m (vertical) beyond the threshold, but for only {3} % of the solutions ({4} % needed)"],
    "surv.incertain_reseau_partage": ["ne peut pas juger : écart réseau {0} m (horizontal) / {1} m (vertical) au-delà du seuil, mais le contrôle du réseau ne dit pas que l'antenne a bougé", "cannot judge: network offset {0} m (horizontal) / {1} m (vertical) beyond the threshold, but the network check does not say the antenna has moved"],
    "surv.incertain_reseau_contraire": ["ne peut pas juger : écart réseau {0} m (horizontal) / {1} m (vertical) sous le seuil, alors que le contrôle du réseau dit que l'antenne a bougé", "cannot judge: network offset {0} m (horizontal) / {1} m (vertical) under the threshold, although the network check says the antenna has moved"],
    "surv.incertain_peu": ["ne peut pas juger : {0} solution(s) {1*} seulement, il en faut {2} au moins (écart {3} m (horizontal) / {4} m (vertical))", "cannot judge: only {0} {1} solution(s), at least {2} needed (offset {3} m (horizontal) / {4} m (vertical))"],
    "surv.incertain_disperse": ["ne peut pas juger : écart {0*} {1} m (horizontal) / {2} m (vertical) sous le seuil, mais {3} % des solutions au-delà", "cannot judge: {0} offset {1} m (horizontal) / {2} m (vertical) under the threshold, but {3} % of the solutions beyond it"],
    "surv.regulier": ["flux régulier, pas de signe de déplacement", "steady stream, no sign of displacement"],
    "surv.avec_mode_commun": ["{0!} — {1!}", "{0} — {1}"],
    "surv.ecart_attendu": ["écart attendu : changement de référence déclaré par la station ({0}, effectif le {1}) ; {2*}", "expected offset: reference change declared by the station ({0}, effective {1}); {2}"],
    "surv.action": ["base passée automatiquement en « {0*} » : {1*}", "base automatically set to “{0}”: {1}"],
    "surv.quarantaine": ["quarantaine", "quarantine"],
    "surv.degradee": ["dégradée", "degraded"],
    "frontal.injoignable": ["frontal public injoignable ({0}) : NTRIP en TLS et API des rovers hors service", "public front end unreachable ({0}): NTRIP over TLS and the rover API are down"],
    "frontal.certificat": ["{0} : {1!}", "{0}: {1}"],
    "frontal.expire": ["certificat public expiré : les rovers en TLS sont refusés ; vérifier le service certbot (nom DNS, port 80)", "public certificate expired: rovers using TLS are refused; check the certbot service (DNS name, port 80)"],
    "frontal.autosigne": ["certificat provisoire autosigné encore servi : Let's Encrypt n'a rien délivré (nom DNS vers ce serveur ? port 80 joignable ? journal du service certbot)", "temporary self-signed certificate still served: Let's Encrypt issued nothing (DNS name pointing to this server? port 80 reachable? certbot service log)"],
    "frontal.echeance_echec": ["certificat public : échéance dans {0} jour(s), renouvellement en échec (journal du service certbot)", "public certificate: expires in {0} day(s), renewal failing (certbot service log)"],
    "frontal.echeance": ["certificat public : échéance dans {0} jours, renouvellement pas encore fait (Let's Encrypt renouvelle à 30 jours)", "public certificate: expires in {0} days, not renewed yet (Let's Encrypt renews at 30 days)"],
    "ginan.muet": ["Ginan ne publie pas sur {0} : conteneur ginan démarré (profil compose « ginan ») ? journal : docker compose logs ginan", "Ginan is not publishing on {0}: is the ginan container started (compose profile “ginan”)? log: docker compose logs ginan"],
    "gnss.desaccord": ["RTK et PPP en désaccord depuis {0} min ({1;}) : base déplacée, référence voisine ou produits SSR à vérifier", "RTK and PPP disagree for {0} min ({1;}): base moved, neighbouring reference or SSR products to check"],
    "gnss.ecarte": ["{0*} écarté : {1}", "{0} discarded: {1}"],
    "ppp.ecart": ["position PPP à {0} m (horizontal) / {1} m (vertical) de la référence", "PPP position {0} m (horizontal) / {1} m (vertical) from the reference"],
    "ppp.ecart_repere": ["position PPP à {0} m (horizontal) / {1} m (vertical) de la référence ; la référence semble exprimée en {2} : vérifier le repère déclaré de la base", "PPP position {0} m (horizontal) / {1} m (vertical) from the reference; the reference seems to be expressed in {2}: check the declared frame of the base"],
    "ppp.sans_solution": ["PPP sans solution : {0*}", "PPP without a solution: {0}"],
    "ppp.sans_solution_neuve": ["PPP sans solution nouvelle depuis plus de {0*}", "no new PPP solution for more than {0}"],
    "ppp.sans_solution_neuve_cause": ["PPP sans solution nouvelle depuis plus de {0*} : {1*}", "no new PPP solution for more than {0}: {1}"],
    "ppp.flux_interrompu": ["flux de la base interrompu", "the base stream is interrupted"],
    "ppp.sans_ssr": ["{0} — aucune correction SSR reçue sur {1}", "{0} — no SSR correction received on {1}"],
    "ppp.ssr_retard": ["{0} — corrections SSR en retard sur les observations de {1} s (au plus {2} s d'écart)", "{0} — SSR corrections {1} s behind the observations (at most {2} s apart)"],
    "ppp.obs_retard": ["{0} — observations en retard sur les corrections SSR de {1} s (au plus {2} s d'écart)", "{0} — observations {1} s behind the SSR corrections (at most {2} s apart)"],
    "rtk.mouvement_base": ["mouvement brusque de l'antenne de {0}, vu depuis deux voisines ({1!} depuis {2}) : vérifier son support", "sudden movement of the antenna of {0}, seen from two neighbours ({1} from {2}): check its mount"],
    "rtk.mouvement_reference": ["mouvement brusque de l'antenne de {0}, vu depuis deux bases qui la prennent pour référence ({1!} vu par {2}) : vérifier son support", "sudden movement of the antenna of {0}, seen from two bases that use it as reference ({1} seen by {2}): check its mount"],
    "rtk.saut": ["saut sur la ligne de base {0} ← {1} ({2!}), vu par cette seule liaison : antenne de l'une des deux stations déplacée, ou mauvaise fixation ; à confirmer par une autre liaison ou l'ajustement réseau", "jump on the baseline {0} ← {1} ({2}), seen by this link only: antenna of one of the two stations moved, or poor mounting; to be confirmed by another link or the network adjustment"],
    "rtk.saut_valeurs": ["est {0} cm, nord {1} cm, haut {2} cm", "east {0} cm, north {1} cm, up {2} cm"],
    "reseau.reference_alignee_compte": ["référence alignée sur le réseau par le compte n° {0} : E {1} N {2} U {3} m", "reference aligned on the network by account no. {0}: E {1} N {2} U {3} m"],
    "reseau.reference_alignee": ["référence alignée sur le réseau par {0} : E {1} N {2} U {3} m", "reference aligned on the network by {0}: E {1} N {2} U {3} m"],
    "ssr.bascule": ["source SSR {0} hors service : bascule dans le groupe {1}", "SSR source {0} out of service: failover within group {1}"],
    "ssr.non_publie": ["flux SSR combiné non publié : {0}", "combined SSR stream not published: {0}"],
    "qc.doublon": ["observations identiques à {0} ({1}/{2} C/N0 égaux) : même récepteur derrière deux mountpoints ? Vérifier le port série de chacun (de préférence /dev/serial/by-id)", "observations identical to {0} ({1}/{2} equal C/N0): the same receiver behind two mountpoints? Check the serial port of each (preferably /dev/serial/by-id)"],
    "qc.latence": ["latence moyenne {0} ms (> {1} ms)", "mean latency {0} ms (> {1} ms)"],
    "qc.position": ["position 1005 à {0} m de la référence", "1005 position {0} m from the reference"],
    "qc.crc": ["{0} % de trames rejetées (CRC)", "{0} % frames rejected (CRC)"],
    "qc.score": ["score santé {0}", "health score {0}"],
    "qc.injoignable": ["flux injoignable : {0}", "stream unreachable: {0}"],
    "vbs.sonde_muette": ["sonde VBS {0} : aucune donnée reçue sur {1}", "VBS probe {0}: no data received on {1}"],
    "banc.ecart": ["banc {0} : positions 1005 écartées de {1} m pour une même antenne", "test bench {0}: 1005 positions {1} m apart for the same antenna"],
    "service.etat": ["le service rendu aux rovers sur {0} est {1*} : {2;} ({3!})", "the service to rovers on {0} is {1}: {2;} ({3})"],
    "service.retabli": ["rétabli", "restored"],
    "service.degrade": ["dégradé", "degraded"],
    "service.panne": ["en panne", "down"],
    "service.cycles": ["cycles précédents insatisfaisants", "previous cycles unsatisfactory"],
    "service.connexion": ["connexion impossible", "connection impossible"],
    "service.sans_trame": ["aucune trame RTCM valide en {0} s", "no valid RTCM frame in {0} s"],
    "service.erreur_apres": ["{0} après {1} s", "{0} after {1} s"],
    "service.sans_msm": ["aucune observation (messages MSM) reçue", "no observation (MSM messages) received"],
    "service.peu_sats": ["{0} satellites seulement (moins de {1})", "only {0} satellites (fewer than {1})"],
    "service.sans_position": ["position de la base (1005/1006) non reçue", "base position (1005/1006) not received"],
    "service.premiere_trame": ["première trame après {0} ms (plus de {1} ms)", "first frame after {0} ms (more than {1} ms)"],
    "service.age": ["corrections vieilles de {0} ms en moyenne (plus de {1} ms)", "corrections {0} ms old on average (more than {1} ms)"],
    "service.mesure_publique": ["mesuré par l'adresse publique {0}", "measured through the public address {0}"],
    "service.mesure_interne": ["mesuré par le caster interne {0}", "measured through the internal caster {0}"],
    "service.mesure_interne_seul": ["mesuré par le caster interne {0} : adresse publique non configurée, chemin public non essayé", "measured through the internal caster {0}: public address not configured, public path not tried"],
    "appairage.auto": ["validée automatiquement : Station « {0} » ({1}) reliée à la nouvelle base {2}, en validation ; annulable dans Bases › Appairages", "approved automatically: Station “{0}” ({1}) linked to the new base {2}, awaiting approval; can be cancelled in Bases › Pairings"],
    "appairage.demande": ["demande d'appairage : Station « {0} » ({1}) : à accepter ou refuser dans Bases › Appairages, avec le code affiché sur la Station", "pairing request: Station “{0}” ({1}): accept or refuse it in Bases › Pairings, with the code shown on the Station"],
    "recepteur.maj": ["récepteur mis à jour : {0} {1}", "receiver updated: {0} {1}"],
    "recepteur.maj_echec": ["mise à jour du récepteur {0} vers {1} : {2*} ({3*})", "update of receiver {0} to {1}: {2} ({3})"],
    "recepteur.echec": ["échec", "failed"],
    "recepteur.refusee": ["refusée par la station", "refused by the station"],
    "recepteur.sans_detail": ["sans détail", "no detail"],
    "recepteur.maj_bloquee": ["ordre de mise à jour du récepteur {0} {1} lu par la station il y a plus de 30 min, sans suite : clé de publication du hub à épingler ([hub] update_signing_key de station.toml), récepteur absent ou station arrêtée", "update order for receiver {0} {1} read by the station more than 30 min ago, with no result: hub publishing key to pin ([hub] update_signing_key in station.toml), receiver missing or station stopped"],
    "ia.proposition": ["proposition de l'agent {0} : {1}", "proposal from agent {0}: {1}"],
    "securite.rafale": ["Rafale d'échecs de connexion ({0*}) : connexion suspendue {1} s, puis attente doublée à chaque nouvel échec. Cause probable : quelqu'un essaie des mots de passe, ou un mot de passe oublié. Que faire : si ce n'est pas vous, vérifiez que l'administration n'est pas joignable d'internet (redirections de la box, UPnP, IPv6), gardez HUB_AUTH=on et activez la double authentification ; si c'est vous, attendez la fin du délai ou réinitialisez le mot de passe sur la machine.", "Burst of failed logins ({0}): login suspended for {1} s, then the wait doubles at each new failure. Probable cause: someone is trying passwords, or a forgotten password. What to do: if it is not you, check that the administration is not reachable from the internet (router forwarding, UPnP, IPv6), keep HUB_AUTH=on and turn on two-factor authentication; if it is you, wait for the delay to end or reset the password on the machine."],
    "securite.sujet_adresse": ["adresse {0}", "address {0}"],
    "securite.sujet_compte": ["compte n° {0}, dernière adresse {1}", "account no. {0}, last address {1}"],
    "securite.sujet_inconnu": ["compte inconnu, dernière adresse {0}", "unknown account, last address {0}"],
    "securite.leurre": ["Identifiant piège « {0} » essayé depuis {1}. Aucun compte ne porte ce nom : c'est la signature d'un robot qui essaie des mots de passe. Cause probable : l'administration est joignable par quelqu'un qui ne devrait pas la voir (internet, ou un appareil compromis du réseau local). Que faire : vérifiez les redirections de la box, l'UPnP et l'IPv6 ; si l'adresse est du réseau local, un appareil de votre réseau est peut-être compromis : identifiez-le et isolez-le.", "Decoy user name “{0}” tried from {1}. No account has this name: it is the signature of a robot trying passwords. Probable cause: the administration is reachable by someone who should not see it (the internet, or a compromised device on the local network). What to do: check the router forwarding, UPnP and IPv6; if the address is on the local network, a device on your network may be compromised: identify it and isolate it."],
    "securite.nouvelle_adresse": ["Connexion de l'administrateur n° {0} depuis une adresse jamais vue : {1}. Cause probable : un nouvel appareil ou un nouveau réseau à vous ; sinon, le mot de passe est connu de quelqu'un d'autre. Que faire : si ce n'est pas vous, changez le mot de passe (toutes les sessions sont alors déconnectées) et activez la double authentification.", "Login of administrator no. {0} from an address never seen before: {1}. Probable cause: a new device or a new network of yours; otherwise, someone else knows the password. What to do: if it is not you, change the password (all sessions are then logged out) and turn on two-factor authentication."],
    "securite.reinit_lien": ["Mot de passe du compte n° {0} réinitialisé par le lien envoyé par courriel, depuis {1} ; toutes ses sessions sont déconnectées. Cause probable : mot de passe oublié. Que faire : si personne ne l'a demandé, la boîte aux lettres du compte est peut-être compromise ; réinitialisez sur la machine (hubctl reset-password) et changez le mot de passe du courriel.", "Password of account no. {0} reset with the link sent by email, from {1}; all its sessions are logged out. Probable cause: forgotten password. What to do: if nobody asked for it, the account's mailbox may be compromised; reset it on the machine (hubctl reset-password) and change the email password."],
    "securite.reinit_locale": ["Mot de passe du compte n° {0} réinitialisé sur la machine du hub ; toutes ses sessions sont déconnectées. Cause probable : mot de passe oublié. Que faire : si personne ne l'a fait, quelqu'un a la main sur la machine elle-même (SSH, console) : changez les accès SSH.", "Password of account no. {0} reset on the hub machine; all its sessions are logged out. Probable cause: forgotten password. What to do: if nobody did it, someone has control of the machine itself (SSH, console): change the SSH access."],
    "securite.evenement": ["{0*} Cause probable : une action d'un administrateur. Que faire : si personne ne l'a faite, traitez-la comme une intrusion : changez les mots de passe administrateur (hubctl reset-password), annulez ce qui n'est pas de vous (versions et déploiements, pairs, comptes) et lisez docs/securite/audit-exterieur-2026-11.md § 5.4.", "{0} Probable cause: an action by an administrator. What to do: if nobody did it, treat it as an intrusion: change the administrator passwords (hubctl reset-password), undo what is not yours (versions and deployments, peers, accounts) and read docs/securite/audit-exterieur-2026-11.md § 5.4."],
    "securite.version_station": ["Version de Station publiée : {0} {1} ({2}), par « {3} ». Elle peut être déployée sur les stations.", "Station version published: {0} {1} ({2}), by “{3}”. It can be deployed to the stations."],
    "securite.admin_cree": ["Nouveau compte administrateur n° {0}, créé par le compte n° {1}.", "New administrator account no. {0}, created by account no. {1}."],
    "securite.admin_role": ["Le compte n° {0} reçoit le rôle administrateur, par le compte n° {1}.", "Account no. {0} receives the administrator role, from account no. {1}."],
    "securite.pair_wireguard": ["Pair WireGuard {0*} pour la base {1} (adresse {2}).", "WireGuard peer {0} for the base {1} (address {2})."],
    "securite.pair_nouveau": ["nouveau", "new"],
    "securite.pair_remplace": ["remplacé", "replaced"],
    "securite.sans_connexion": ["Le hub a démarré avec HUB_AUTH=off : l'administration est ouverte sans mot de passe à tout le réseau local déclaré (HUB_ADMIN_NETWORKS). Cause probable : un réglage d'essai resté en place. Que faire : retirer HUB_AUTH=off de .env (docs/exploitation/securite-par-defaut.md), puis docker compose up -d backoffice.", "The hub started with HUB_AUTH=off: the administration is open without a password to the whole declared local network (HUB_ADMIN_NETWORKS). Probable cause: a test setting left in place. What to do: remove HUB_AUTH=off from .env (docs/exploitation/securite-par-defaut.md), then docker compose up -d backoffice."],
    "securite.publication": ["L'administration du hub est publiée sur « {0} », hors du réseau local déclaré (toutes les interfaces, ou une adresse publique). Cause probable : un ancien réglage HUB_HTTP_BIND, HUB_LAN_ADDR ou HUB_TLS_BIND. Que faire : publier sur l'adresse locale de la machine (HUB_LAN_ADDR), puis docker compose up -d backoffice.", "The hub administration is published on “{0}”, outside the declared local network (all interfaces, or a public address). Probable cause: an old HUB_HTTP_BIND, HUB_LAN_ADDR or HUB_TLS_BIND setting. What to do: publish on the machine's local address (HUB_LAN_ADDR), then docker compose up -d backoffice."],
    "securite.piege": ["Appareil suspect sur le réseau local : {0} a tenté le(s) port(s) piège {1} ({2}). Aucun service n'y répond ici : seul un balayage ou un logiciel malveillant les essaie. Cause probable : un appareil de votre réseau est peut-être compromis, ou un outil d'inventaire. Que faire : identifiez l'appareil {3} (liste des appareils de la box), isolez-le ou débranchez-le s'il n'est pas à vous, puis changez les mots de passe qu'il a pu voir.", "Suspicious device on the local network: {0} tried the trap port(s) {1} ({2}). No service answers there: only a scan or malware tries them. Probable cause: a device on your network may be compromised, or an inventory tool. What to do: identify the device {3} (the router's device list), isolate or unplug it if it is not yours, then change the passwords it may have seen."],
    "securite.balayage": ["Balayage de ports depuis {0} : ports {1} essayés en peu de temps ({2}){3!}. Cause probable : un robot d'internet qui cherche des services ouverts{4*}. Que faire : rien si l'adresse est inconnue et bloquée ; vérifiez que la box ne redirige que WireGuard (UDP 51820), que l'UPnP est coupé et qu'aucune machine n'est en DMZ.", "Port scan from {0}: ports {1} tried in a short time ({2}){3}. Probable cause: an internet robot looking for open services{4}. What to do: nothing if the address is unknown and blocked; check that the router only forwards WireGuard (UDP 51820), that UPnP is off and that no machine is in the DMZ."],
    "securite.balayage_bloquee": [" ; adresse bloquée une heure", "; address blocked for one hour"],
    "securite.balayage_locale": [" ; adresse du réseau local, non bloquée", "; address on the local network, not blocked"],
    "securite.balayage_appareil": [", ou un appareil du réseau local compromis (à identifier)", ", or a compromised device on the local network (to identify)"],
    "dns.panne_presente": ["DNS {0} : le serveur {1} est en panne et encore présent dans le DNS ; aucun retrait automatique : lancer le cycle", "DNS {0}: server {1} is down and still in the DNS; no automatic removal: run the round"],
    "dns.panne_gardee": ["DNS {0} : le serveur {1} est en panne et gardé dans le DNS : minimum réglé, dernière adresse de sa famille ou aucun serveur sain", "DNS {0}: server {1} is down and kept in the DNS: minimum set, last address of its family, or no healthy server"],
    "dns.panne_suspendu": ["DNS {0} : le serveur {1} est en panne et présent dans le DNS ; groupe suspendu : le hub n'y écrit rien", "DNS {0}: server {1} is down and present in the DNS; group suspended: the hub writes nothing there"],
    "dns.panne_absente": ["DNS {0} : le serveur {1} est en panne ; il n'est pas dans la réponse DNS publiée par le hub", "DNS {0}: server {1} is down; it is not in the DNS answer published by the hub"],
    "dns.panne_inconnue": ["DNS {0} : le serveur {1} est en panne ; le hub ne sait pas s'il est encore dans le DNS : lancer le cycle, après « Reprendre » si le groupe est suspendu", "DNS {0}: server {1} is down; the hub does not know whether it is still in the DNS: run the round, after “Resume” if the group is suspended"],
    "dns.panne_blanc": ["DNS {0} (à blanc) : le serveur {1} est en panne ; rien n'est écrit chez le fournisseur", "DNS {0} (dry run): server {1} is down; nothing is written at the provider"],
    "dns.degrade": ["DNS {0} : le serveur {1} est dégradé", "DNS {0}: server {1} is degraded"],
    "dns.pas_revenu": ["DNS {0} : le serveur {1} répond de nouveau mais n'est pas revenu dans le DNS ; lancer le cycle", "DNS {0}: server {1} answers again but is not back in the DNS; run the round"],
    "dns.tous_blanc": ["DNS {0} : tous les serveurs sont en panne (à blanc : rien n'est écrit)", "DNS {0}: all servers are down (dry run: nothing is written)"],
    "dns.tous_remis": ["DNS {0} : tous les serveurs sont en panne (un cycle les remet tous dans le DNS)", "DNS {0}: all servers are down (a round puts them all back in the DNS)"],
    "dns.tous_garde": ["DNS {0} : tous les serveurs sont en panne (dernier état gardé, aucun retrait)", "DNS {0}: all servers are down (last state kept, no removal)"]
  /* CATALOGUE-FIN */
  };
  var SEP = { ";": [" ; ", "; "], ",": [", ", ", "] };
  // Rend une valeur (texte, message {msg_code, params} ou liste) ; null si un code est inconnu.
  function rendre(v, en, marque) {
    if (typeof v === "string") { return v; }
    if (Array.isArray(v)) {
      var sep = (SEP[marque] || SEP[","])[en ? 1 : 0], out = [];
      for (var i = 0; i < v.length; i++) { var x = rendre(v[i], en, ""); if (x === null) { return null; } out.push(x); }
      return out.join(sep);
    }
    if (!v || typeof v !== "object") { return null; }
    var g = CATALOGUE[v.msg_code], p = Array.isArray(v.params) ? v.params : [];
    if (!g) { return null; }
    var echec = false;
    var t = g[en ? 1 : 0].replace(/\{(\d)([*!;,]?)\}/g, function (_, n, m) {
      var x = rendre(p[+n], en, m);
      if (x === null) { echec = true; return ""; }
      return x;
    });
    return echec ? null : t;
  }
  // Texte d'un message du hub dans la langue `lg` ("fr" ou "en") : `texte` est le texte du hub,
  // `code` et `params` ce que le hub y a joint (absents : le texte du hub tel quel).
  function texte(texteHub, code, params, lg) {
    if (lg !== "en" || !code) { return texteHub; }
    var r = rendre({ msg_code: code, params: params }, true, "");
    return r === null ? texteHub : r;
  }
  window.VigieMessages = { texte: texte, catalogue: CATALOGUE };
})();
