/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Codes stables des messages du hub (voir messages_hub.h), PROPRE AU HUB C. La table reprend le
 * texte exact des messages écrits par src/ (alertes et causes) ; vigie/messages.js porte les mêmes
 * gabarits en français et leur traduction anglaise (tests/test_messages_hub.c vérifie l'accord).
 */
#include "messages_hub.h"

#include <stdlib.h>
#include <string.h>

const mh_msg_gabarit mh_msg_gabarits[] = {
	/* GABARITS-DEBUT */
	{"decipede.pps", "PPS du récepteur absent"},
	{"decipede.inclinaison", "inclinaison de l'antenne changée de {0}° (seuil {1}°) ; le PPP du hub confirmera ou non un déplacement"},
	{"securite.rafale", "Rafale d'échecs de connexion ({0*}) : connexion suspendue {1} s, puis attente doublée à chaque nouvel échec. Cause probable : quelqu'un essaie des mots de passe, ou un mot de passe oublié. Que faire : si ce n'est pas vous, vérifiez que l'administration n'est pas joignable d'internet (redirections de la box, UPnP, IPv6), gardez HUB_AUTH=on et activez la double authentification ; si c'est vous, attendez la fin du délai ou réinitialisez le mot de passe sur la machine."},
	{"securite.leurre", "Identifiant piège « {0} » essayé depuis {1}. Aucun compte ne porte ce nom : c'est la signature d'un robot qui essaie des mots de passe. Cause probable : l'administration est joignable par quelqu'un qui ne devrait pas la voir (internet, ou un appareil compromis du réseau local). Que faire : vérifiez les redirections de la box, l'UPnP et l'IPv6 ; si l'adresse est du réseau local, un appareil de votre réseau est peut-être compromis : identifiez-le et isolez-le."},
	{"securite.piege", "Appareil suspect sur le réseau local : {0} a tenté le(s) port(s) piège {1} ({2}). Aucun service n'y répond ici : seul un balayage ou un logiciel malveillant les essaie. Cause probable : un appareil de votre réseau est peut-être compromis, ou un outil d'inventaire. Que faire : identifiez l'appareil {3} (liste des appareils de la box), isolez-le ou débranchez-le s'il n'est pas à vous, puis changez les mots de passe qu'il a pu voir."},
	{"securite.reinit_lien", "Mot de passe du compte n° {0} réinitialisé par le lien envoyé par courriel, depuis {1} ; toutes ses sessions sont déconnectées. Cause probable : mot de passe oublié. Que faire : si personne ne l'a demandé, la boîte aux lettres du compte est peut-être compromise ; réinitialisez sur la machine (hubctl reset-password) et changez le mot de passe du courriel."},
	{"securite.nouvelle_adresse", "Connexion de l'administrateur n° {0} depuis une adresse jamais vue : {1}. Cause probable : un nouvel appareil ou un nouveau réseau à vous ; sinon, le mot de passe est connu de quelqu'un d'autre. Que faire : si ce n'est pas vous, changez le mot de passe (toutes les sessions sont alors déconnectées) et activez la double authentification."},
	{"securite.courriel_clair", "Les courriels du hub partent en clair, ou le peuvent si le serveur ne propose pas le chiffrement : les liens « mot de passe oublié », et le mot de passe SMTP s'il y en a un, peuvent être lus en chemin. Cause probable : SMTP_URL sans chiffrement exigé, ou avec ?tls=none. Que faire : dans .env, ajouter ?tls=required à la fin de SMTP_URL (à la place du tls= déjà écrit). Si les courriels ne partent plus, la raison est dans docker compose logs backoffice : sans STARTTLS, employer smtps://…:465 ; certificat refusé, en mettre un valable sur le serveur. Un serveur de votre réseau qui ne sait pas chiffrer : ?tls=none, tout part alors en clair. Puis docker compose up -d backoffice (docs/exploitation/securite-par-defaut.md, § 5)."},
	{"securite.courriel_starttls", "SMTP_URL porte un mot de passe sans exiger le chiffrement : le hub exige maintenant STARTTLS, et n'envoie plus aucun courriel si le serveur ne le propose pas ou si son certificat n'est pas reconnu. Cause probable : SMTP_URL sans ?tls=required. Que faire : dans .env, ajouter ?tls=required à la fin de SMTP_URL (à la place du tls= déjà écrit). Si les courriels ne partent plus, la raison est dans docker compose logs backoffice : sans STARTTLS, employer smtps://…:465 ; certificat refusé, en mettre un valable sur le serveur. Un serveur de votre réseau qui ne sait pas chiffrer : ?tls=none, tout part alors en clair. Puis docker compose up -d backoffice (docs/exploitation/securite-par-defaut.md, § 5)."},
	{"securite.evenement", "{0*} Cause probable : une action d'un administrateur. Que faire : si personne ne l'a faite, traitez-la comme une intrusion : changez les mots de passe administrateur (hubctl reset-password), annulez ce qui n'est pas de vous (versions et déploiements, pairs, comptes) et lisez docs/securite/audit-exterieur-2026-11.md § 5.4."},
	{"securite.publication", "L'administration du hub est publiée sur « {0} », hors du réseau local déclaré (toutes les interfaces, ou une adresse publique). Cause probable : un ancien réglage HUB_HTTP_BIND, HUB_LAN_ADDR ou HUB_TLS_BIND. Que faire : publier sur l'adresse locale de la machine (HUB_LAN_ADDR), puis docker compose up -d backoffice."},
	{"securite.sans_connexion", "Le hub a démarré avec HUB_AUTH=off : l'administration est ouverte sans mot de passe à tout le réseau local déclaré (HUB_ADMIN_NETWORKS). Cause probable : un réglage d'essai resté en place. Que faire : retirer HUB_AUTH=off de .env (docs/exploitation/securite-par-defaut.md), puis docker compose up -d backoffice."},
	{"securite.balayage", "Balayage de ports depuis {0} : ports {1} essayés en peu de temps ({2}){3!}. Cause probable : un robot d'internet qui cherche des services ouverts{4*}. Que faire : rien si l'adresse est inconnue et bloquée ; vérifiez que la box ne redirige que WireGuard (UDP 51820), que l'UPnP est coupé et qu'aucune machine n'est en DMZ."},
	{"securite.reinit_locale", "Mot de passe du compte n° {0} réinitialisé sur la machine du hub ; toutes ses sessions sont déconnectées. Cause probable : mot de passe oublié. Que faire : si personne ne l'a fait, quelqu'un a la main sur la machine elle-même (SSH, console) : changez les accès SSH."},
	{"hub.archives_fermees", "le dossier des archives du hub ne s'écrit plus : des enregistrements peuvent manquer, et un blocage des tâches de fond ne se verrait pas (elles tournent toujours). Cause probable : disque en panne ou passé en lecture seule, ou droits du dossier changés. Que faire : docker compose logs backoffice, puis l'état du disque des archives. L'alerte se referme quand il s'écrit de nouveau."},
	{"hub.taches_arretees", "tâches de fond du hub arrêtées ({0*}) : surveillance des bases, collecte et alertes interrompues. Le hub les relance seul ; l'alerte se referme après {1} min sans nouvel arrêt. Si elle reste : docker compose logs backoffice, et la mémoire de la machine."},
	{"recepteur.maj_bloquee", "ordre de mise à jour du récepteur {0} {1} lu par la station il y a plus de 30 min, sans suite : clé de publication du hub à épingler ([hub] update_signing_key de station.toml), récepteur absent ou station arrêtée"},
	{"rtk.saut", "saut sur la ligne de base {0} ← {1} ({2!}), vu par cette seule liaison : antenne de l'une des deux stations déplacée, ou mauvaise fixation ; à confirmer par une autre liaison ou l'ajustement réseau"},
	{"qc.doublon", "observations identiques à {0} ({1}/{2} C/N0 égaux) : même récepteur derrière deux mountpoints ? Vérifier le port série de chacun (de préférence /dev/serial/by-id)"},
	{"frontal.autosigne", "certificat provisoire autosigné encore servi : Let's Encrypt n'a rien délivré (nom DNS vers ce serveur ? port 80 joignable ? journal du service certbot)"},
	{"ppp.ecart_repere", "position PPP à {0} m (horizontal) / {1} m (vertical) de la référence ; la référence semble exprimée en {2} : vérifier le repère déclaré de la base"},
	{"hub.copie_nuit", "sauvegarde de la nuit en échec, ou aucune copie depuis plus de 26 h : la cause est dans « docker compose logs backup » (disque plein, base bloquée, mot de passe de la base, ou machine éteinte à l'heure de la copie). L'alerte se ferme à la prochaine copie réussie ; pour la faire tout de suite : docker compose exec backup sh /usr/local/bin/hub-backup maintenant"},
	{"surv.incertain_reseau_contraire", "ne peut pas juger : écart réseau {0} m (horizontal) / {1} m (vertical) sous le seuil, alors que le contrôle du réseau dit que l'antenne a bougé"},
	{"surv.incertain_reseau_partage", "ne peut pas juger : écart réseau {0} m (horizontal) / {1} m (vertical) au-delà du seuil, mais le contrôle du réseau ne dit pas que l'antenne a bougé"},
	{"surv.incertain_partage", "ne peut pas juger : écart {0*} {1} m (horizontal) / {2} m (vertical) au-delà du seuil, mais pour {3} % des solutions seulement (il en faut {4} %)"},
	{"appairage.demande", "demande d'appairage : Station « {0} » ({1}) : à accepter ou refuser dans Bases › Appairages"},
	{"appairage.demande_ancienne", "demande d'appairage : Station « {0} » ({1}) : à accepter ou refuser dans Bases › Appairages, avec le code affiché sur la Station"},
	{"appairage.auto", "validée automatiquement : Station « {0} » ({1}) reliée à la nouvelle base {2}, en validation ; annulable dans Bases › Appairages"},
	{"base.silence_ensemble", "{0} bases sur {1} sans source connectée en même temps ({2}) : vérifier le caster et l'accès réseau du hub"},
	{"base.silence_ensemble_plus", "{0} bases sur {1} sans source connectée en même temps ({2} et {3} de plus) : vérifier le caster et l'accès réseau du hub"},
	{"rtk.mouvement_reference", "mouvement brusque de l'antenne de {0}, vu depuis deux bases qui la prennent pour référence ({1!} vu par {2}) : vérifier son support"},
	{"ginan.muet", "Ginan ne publie pas sur {0} : conteneur ginan démarré (profil compose « ginan ») ? journal : docker compose logs ginan"},
	{"surv.incertain_sans_position", "ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée (PPP, RTK ou réseau)"},
	{"frontal.echeance", "certificat public : échéance dans {0} jours, renouvellement pas encore fait (Let's Encrypt renouvelle à 30 jours)"},
	{"frontal.expire", "certificat public expiré : les rovers en TLS sont refusés ; vérifier le service certbot (nom DNS, port 80)"},
	{"gnss.desaccord", "RTK et PPP en désaccord depuis {0} min ({1;}) : base déplacée, référence voisine ou produits SSR à vérifier"},
	{"surv.incertain_peu", "ne peut pas juger : {0} solution(s) {1*} seulement, il en faut {2} au moins (écart {3} m (horizontal) / {4} m (vertical))"},
	{"surv.incertain_disperse", "ne peut pas juger : écart {0*} {1} m (horizontal) / {2} m (vertical) sous le seuil, mais {3} % des solutions au-delà"},
	{"reseau.cause_sys", "constellation indisponible ou en maintenance (avis NANU, NAGU, CSNO), ou mise à jour commune de firmware"},
	{"reseau.cause_antennes", "corrections PPP/SSR fausses, référence du réseau ou repère changé : ce ne sont pas les antennes"},
	{"surv.position_1005", "position déclarée (RTCM 1005) à {0} m de la référence : antenne déplacée ou nouvelle coordonnée"},
	{"frontal.echeance_echec", "certificat public : échéance dans {0} jour(s), renouvellement en échec (journal du service certbot)"},
	{"reseau.cause_muettes", "côté hub ou caster (service arrêté, pare-feu, certificat) : les stations ne sont pas en cause"},
	{"reseau.cause_sats", "constellation réduite (satellites en maintenance), ionosphère, ou corrections de flux retirées"},
	{"rtk.mouvement_base", "mouvement brusque de l'antenne de {0}, vu depuis deux voisines ({1!} depuis {2}) : vérifier son support"},
	{"reseau.cause_cn0", "ionosphère (scintillation), météo spatiale, ou neige et pluie verglaçante sur une région"},
	{"securite.version_station", "Version de Station publiée : {0} {1} ({2}), par « {3} ». Elle peut être déployée sur les stations."},
	{"service.mesure_interne_seul", "mesuré par le caster interne {0} : adresse publique non configurée, chemin public non essayé"},
	{"surv.ecart_attendu", "écart attendu : changement de référence déclaré par la station ({0}, effectif le {1}) ; {2*}"},
	{"ppp.obs_retard", "{0} — observations en retard sur les corrections SSR de {1} s (au plus {2} s d'écart)"},
	{"ppp.ssr_retard", "{0} — corrections SSR en retard sur les observations de {1} s (au plus {2} s d'écart)"},
	{"frontal.injoignable", "frontal public injoignable ({0}) : NTRIP en TLS et API des rovers hors service"},
	{"surv.satellites", "{0} satellites contre {1} habituellement (antenne, câble d'antenne ou masque)"},
	{"reseau.cause_latence", "réseau entre les bases et le hub (fournisseur, tunnel, serveur du hub)"},
	{"reseau.cause_internet", "panne d'un fournisseur d'accès commun ou du réseau électrique local"},
	{"surv.cause_instable", "accès internet instable (reconnexions répétées avant le silence)"},
	{"reseau.cause_equipement", "cause commune côté flux : décodage du hub, corrections ou caster"},
	{"securite.admin_role", "Le compte n° {0} reçoit le rôle administrateur, par le compte n° {1}."},
	{"vie_privee.sessions_fines", "{0} sessions de rover terminées avec une position plus fine que 0,1°"},
	{"ppp.ecart", "position PPP à {0} m (horizontal) / {1} m (vertical) de la référence"},
	{"reseau.mode_commun", "mode commun sur le réseau : {0*} sur {1} bases sur {2} ; cause probable : {3*}"},
	{"reseau.reference_alignee_compte", "référence alignée sur le réseau par le compte n° {0} : E {1} N {2} U {3} m"},
	{"surv.epoques", "{0} % d'époques manquantes (récepteur ou micro-ordinateur saturé)"},
	{"reseau.mode_commun_base", "mode commun : {0} bases sur {1} au même moment ({2*}) ; cause probable : {3*}"},
	{"surv.trames", "{0} % de trames corrompues (câble ou liaison série du récepteur)"},
	{"banc.ecart", "banc {0} : positions 1005 écartées de {1} m pour une même antenne"},
	{"reseau.cause_recepteurs", "mise à jour commune (firmware, système) ou panne électrique"},
	{"securite.admin_cree", "Nouveau compte administrateur n° {0}, créé par le compte n° {1}."},
	{"surv.deplacee", "antenne déplacée : {0*} de {1} m (horizontal) / {2} m (vertical) par {3*}"},
	{"vie_privee.retention_invalide", "RETENTION_DAYS={0} invalide (au moins 1 jour) : purge suspendue"},
	{"reseau.cause_bande", "brouillage régional ou signal retiré par la constellation"},
	{"securite.balayage_appareil", ", ou un appareil du réseau local compromis (à identifier)"},
	{"reseau.cause_caster_refus", "comptes ou points de montage du caster central modifiés"},
	{"hub.machine_muette", "la machine ne donne plus de nouvelles depuis plus de 10 min"},
	{"hub.disque_reserve", "disque presque plein ({0}) : {1} Go libres, réserve de {2} Go ; le hub n'y écrit plus de gros fichier"},
	{"hub.disque_reserve_mo", "disque presque plein ({0}) : {1} Mo libres, réserve de {2} Mo ; le hub n'y écrit plus de gros fichier"},
	{"hub.archive_jours", "l'enregistrement des bases s'arrêtera dans {0} jour(s), faute de place ({1} Go libres, réserve de {2} Go) : baisser le nombre de jours gardés, ou agrandir le disque"},
	{"hub.archive_jours_mo", "l'enregistrement des bases s'arrêtera dans {0} jour(s), faute de place ({1} Mo libres, réserve de {2} Mo) : baisser le nombre de jours gardés, ou agrandir le disque"},
	{"hub.disque_absent", "le disque des enregistrements manque ({0}) : rien n'est écrit sur le disque du système. Rebrancher le disque puis relancer le hub, ou éteindre puis rallumer l'enregistrement pour écrire ici"},
	{"hub.machine_muette_disque", "la machine ne donne plus de nouvelles depuis plus de 10 min : la température, la mémoire et le disque de la base de données ne sont plus surveillés"},
	{"hub.machine_jamais_vue", "l'agent de la machine n'a encore rien envoyé : la température, la mémoire et le disque de la base de données ne sont pas surveillés"},
	{"hub.qc_arrete", "le service QC n'écrit plus de résultats depuis 5 min"},
	{"reseau.reference_alignee", "référence alignée sur le réseau par {0} : E {1} N {2} U {3} m"},
	{"service.age", "corrections vieilles de {0} ms en moyenne (plus de {1} ms)"},
	{"ssr.bascule", "source SSR {0} hors service : bascule dans le groupe {1}"},
	{"surv.cause_hors_ligne", "micro-ordinateur, alimentation ou accès internet"},
	{"vie_privee.retention", "données de rovers au-delà de leur rétention : {0;}"},
	{"ppp.sans_solution_neuve_cause", "PPP sans solution nouvelle depuis plus de {0*} : {1*}"},
	{"surv.stable", "stable : écart {0*} {1} m (horizontal) / {2} m (vertical)"},
	{"vie_privee.sessions", "{0} sessions de rover gardées au-delà de {1} jours"},
	{"ppp.sans_solution_neuve", "PPP sans solution nouvelle depuis plus de {0*}"},
	{"reseau.cause_caster", "caster central ou son accès réseau en panne"},
	{"surv.peu_observations", "pas assez d'observations (QC ou PPP inactifs)"},
	{"surv.regulier", "flux régulier, pas de signe de déplacement"},
	{"service.etat", "le service rendu aux rovers sur {0} est {1*} : {2;} ({3!})"},
	{"reseau.cause_alimentation", "réseau électrique local (micro-coupures)"},
	{"service.sans_position", "position de la base (1005/1006) non reçue"},
	{"securite.balayage_locale", " ; adresse du réseau local, non bloquée"},
	{"securite.pair_wireguard", "Pair WireGuard {0*} pour la base {1} (adresse {2})."},
	{"surv.action", "base passée automatiquement en « {0*} » : {1*}"},
	{"hub.relais_muets", "relais sans compte rendu depuis 5 min : {0,}"},
	{"service.premiere_trame", "première trame après {0} ms (plus de {1} ms)"},
	{"service.identifiants", "identifiants de station RTCM incohérents"},
	{"service.interruption", "observations interrompues au-delà de trois intervalles mesurés"},
	{"service.sans_msm", "aucune observation (messages MSM) reçue"},
	{"recepteur.maj_echec", "mise à jour du récepteur {0} vers {1} : {2*} ({3*})"},
	{"hub.taches_memoire", "tuées par le signal {0}, souvent le manque de mémoire"},
	{"hub.taches_bloquees", "bloquées, sans signe de vie depuis {0} s"},
	{"surv.source_reseau", "ajustement du réseau de lignes de base"},
	{"vbs.sonde_muette", "sonde VBS {0} : aucune donnée reçue sur {1}"},
	{"ppp.sans_ssr", "{0} — aucune correction SSR reçue sur {1}"},
	{"base.etat_auto", "état → {0} (surveillance automatique)"},
	{"qc.position", "position 1005 à {0} m de la référence"},
	{"vie_privee.gga", "{0} GGA de rover gardées au-delà de {1} h"},
	{"reseau.recepteurs", "récepteurs muets ou qui décrochent"},
	{"service.cycles", "cycles précédents insatisfaisants"},
	{"vpn.hors_tunnel", "source refusée hors tunnel depuis {0}"},
	{"reseau.sats", "moins de satellites que d'habitude"},
	{"securite.sujet_inconnu", "compte inconnu, dernière adresse {0}"},
	{"service.peu_sats", "{0} satellites seulement (moins de {1})"},
	{"reseau.cause_commune", "cause commune à plusieurs bases"},
	{"ssr.non_publie", "flux SSR combiné non publié : {0}"},
	{"surv.latence", "latence {0} ms (habituellement {1} ms)"},
	{"securite.sujet_compte", "compte n° {0}, dernière adresse {1}"},
	{"service.mesure_publique", "mesuré par l'adresse publique {0}"},
	{"service.mesure_interne", "mesuré par le caster interne {0}"},
	{"service.sans_trame", "aucune trame RTCM valide en {0} s"},
	{"securite.balayage_bloquee", " ; adresse bloquée une heure"},
	{"surv.hors_ligne", "station hors ligne depuis {0*} : {1*}"},
	{"qc.crc", "{0} % de trames rejetées (CRC)"},
	{"reseau.latence", "latence ou réseau dégradé"},
	{"surv.connexions_avant", "connexions répétées avant le silence, cause à vérifier"},
	{"surv.liaison", "liaison instable, cause à vérifier — {0,}"},
	{"surv.connexions", "{0} connexions en une heure"},
	{"surv.internet", "accès internet dégradé : {0,}"},
	{"base.inscription", "nouvelle base en validation"},
	{"qc.latence", "latence moyenne {0} ms (> {1} ms)"},
	{"rtk.saut_valeurs", "est {0} cm, nord {1} cm, haut {2} cm"},
	{"surv.deplacement_saut", "déplacement récent (saut)"},
	{"hub.taches_non_lancees", "programme non lancé"},
	{"hub.taches_signal", "tuées par le signal {0}"},
	{"ia.proposition", "proposition de l'agent {0} : {1}"},
	{"recepteur.maj", "récepteur mis à jour : {0} {1}"},
	{"surv.reconnexions", "{0} reconnexions en une heure"},
	{"ppp.flux_interrompu", "flux de la base interrompu"},
	{"reseau.cause_chaleur", "épisode de forte chaleur"},
	{"hub.taches_code", "code de sortie {0}"},
	{"base.instable", "base instable, coupures répétées en moins de 15 minutes"},
	{"base.sans_source", "aucune source connectée"},
	{"recepteur.refusee", "refusée par la station"},
	{"reseau.internet", "accès internet coupé"},
	{"caster.injoignable", "caster injoignable : {0}"},
	{"ppp.sans_solution", "PPP sans solution : {0*}"},
	{"relais.interrompu", "relais interrompu : {0}"},
	{"reseau.antennes", "antennes déplacées"},
	{"service.connexion", "connexion impossible"},
	{"qc.injoignable", "flux injoignable : {0}"},
	{"surv.deplacement_stable", "déplacement stable"},
	{"reseau.caster", "caster injoignable"},
	{"surv.source_rtk", "ligne de base RTK"},
	{"reseau.bande", "bande {0} affaiblie"},
	{"reseau.equipement", "équipement (QC)"},
	{"reseau.caster_refus", "refus du caster"},
	{"reseau.cn0", "C/N0 en baisse"},
	{"surv.equipement", "équipement : {0,}"},
	{"qc.score", "score santé {0}"},
	{"reseau.muettes", "bases muettes"},
	{"gnss.ecarte", "{0*} écarté : {1}"},
	{"recepteur.sans_detail", "sans détail"},
	{"reseau.alimentation", "alimentation"},
	{"surv.deplacement", "déplacement"},
	{"surv.quarantaine", "quarantaine"},
	{"base.etat", "état → {0}"},
	{"service.erreur_apres", "{0} après {1} s"},
	{"surv.degradee", "dégradée"},
	{"securite.pair_remplace", "remplacé"},
	{"service.degrade", "dégradé"},
	{"securite.sujet_adresse", "adresse {0}"},
	{"service.panne", "en panne"},
	{"service.retabli", "rétabli"},
	{"reseau.chaleur", "chaleur"},
	{"reseau.sys_absent", "{0} absent"},
	{"securite.pair_nouveau", "nouveau"},
	{"surv.court_reseau", "réseau"},
	{"recepteur.echec", "échec"},
	{"surv.avec_mode_commun", "{0!} — {1!}"},
	{"duree.min", "{0} min"},
	{"frontal.certificat", "{0} : {1!}"},
	{"surv.court_rtk", "RTK"},
	{"surv.source_ppp", "PPP"},
	{"duree.h", "{0} h"},
	{"duree.j", "{0} j"},
	{"dns.panne_presente", "DNS {0} : le serveur {1} est en panne et encore présent dans le DNS ; aucun retrait automatique : lancer le cycle"},
	{"dns.panne_gardee", "DNS {0} : le serveur {1} est en panne et gardé dans le DNS : minimum réglé, dernière adresse de sa famille ou aucun serveur sain"},
	{"dns.panne_suspendu", "DNS {0} : le serveur {1} est en panne et présent dans le DNS ; groupe suspendu : le hub n'y écrit rien"},
	{"dns.panne_absente", "DNS {0} : le serveur {1} est en panne ; il n'est pas dans la réponse DNS publiée par le hub"},
	{"dns.panne_inconnue", "DNS {0} : le serveur {1} est en panne ; le hub ne sait pas s'il est encore dans le DNS : lancer le cycle, après « Reprendre » si le groupe est suspendu"},
	{"dns.panne_blanc", "DNS {0} (à blanc) : le serveur {1} est en panne ; rien n'est écrit chez le fournisseur"},
	{"dns.degrade", "DNS {0} : le serveur {1} est dégradé"},
	{"dns.pas_revenu", "DNS {0} : le serveur {1} répond de nouveau mais n'est pas revenu dans le DNS ; lancer le cycle"},
	{"dns.tous_blanc", "DNS {0} : tous les serveurs sont en panne (à blanc : rien n'est écrit)"},
	{"dns.tous_remis", "DNS {0} : tous les serveurs sont en panne (un cycle les remet tous dans le DNS)"},
	{"dns.tous_garde", "DNS {0} : tous les serveurs sont en panne (dernier état gardé, aucun retrait)"},
	/* GABARITS-FIN */
};
const size_t mh_msg_ngabarits = sizeof mh_msg_gabarits / sizeof mh_msg_gabarits[0];

/* Profondeur de messages imbriqués (une cause dans un résumé dans une alerte), et travail permis
 * pour un texte (essais de gabarits et de découpes) : au-delà, le texte n'a pas de code. */
enum { PROF_MAX = 4, TRAVAIL_MAX = 50000, MEMO = 4096 };

/* Résultat : valeur (nullptr : pas de correspondance) et « couverture » = octets de texte fixe des
 * gabarits reconnus. Parmi plusieurs lectures possibles, celle qui explique le plus de texte gagne
 * (à égalité, le premier gabarit de la table, puis la découpe la plus courte d'abord). */
typedef struct {
	json_t *v;
	long cov;
} res;

typedef struct {
	size_t off, n;
	int prof;
	bool pris;
	res r;
} memo_e;

typedef struct {
	const char *base;
	long travail;
	memo_e *memo;
} ctx;

static const res RIEN = {nullptr, -1};

static res reco(ctx *x, const char *s, size_t n, int prof);

/* Longueur du texte fixe de `g` jusqu'au prochain emplacement (ou la fin). */
static size_t fixe(const char *g)
{
	const char *p = strchr(g, '{');
	return p ? (size_t)(p - g) : strlen(g);
}

/* Emplacement « {n} », « {n*} »… au début de `g` : sa longueur (0 si ce n'en est pas un) et sa marque. */
static size_t emplacement(const char *g, char *marque)
{
	if (g[0] != '{' || g[1] < '0' || g[1] > '9')
		return 0;
	if (g[2] == '}') {
		*marque = 0;
		return 3;
	}
	if (g[2] && strchr("*!;,", g[2]) && g[3] == '}') {
		*marque = g[2];
		return 4;
	}
	return 0;
}

static bool trop(ctx *x)
{
	return ++x->travail > TRAVAIL_MAX;
}

/* Message reconnu si possible, sinon le texte (couverture 0). */
static res reco_ou_texte(ctx *x, const char *s, size_t n, int prof)
{
	res r = reco(x, s, n, prof);
	if (r.v)
		return r;
	return (res){json_stringn(s, n), 0};
}

/* Liste (s, n) séparée par `sep` : la découpe qui couvre le plus (programmation dynamique sur
 * les séparateurs ; un élément peut contenir le séparateur). */
static res liste(ctx *x, const char *s, size_t n, const char *sep, int prof)
{
	if (n == 0)
		return (res){json_array(), 0};
	size_t ls = strlen(sep), k = 0;
	for (size_t p = 0; p + ls <= n; p++)
		if (!memcmp(s + p, sep, ls))
			k++;
	/* Débuts possibles d'un élément : 0 et après chaque séparateur ; fins : chaque séparateur et n. */
	size_t *deb = malloc((k + 1) * sizeof *deb), *fin = malloc((k + 1) * sizeof *fin);
	long *meil = malloc((k + 1) * sizeof *meil);
	size_t *choix = malloc((k + 1) * sizeof *choix);
	json_t *arr = nullptr;
	long total = -1;
	if (!deb || !fin || !meil || !choix)
		goto out;
	deb[0] = 0;
	for (size_t p = 0, j = 0; p + ls <= n; p++)
		if (!memcmp(s + p, sep, ls)) {
			fin[j] = p;
			deb[++j] = p + ls;
		}
	fin[k] = n;
	/* meil[i] : meilleure couverture de la liste qui commence à deb[i] ; choix[i] : fin retenue. */
	for (size_t i = k + 1; i-- > 0;) {
		meil[i] = -1;
		for (size_t j = i; j <= k; j++) {
			if (x->travail > TRAVAIL_MAX)
				goto out;
			if (fin[j] < deb[i] || (j < k && meil[j + 1] < 0))
				continue;
			res it = reco_ou_texte(x, s + deb[i], fin[j] - deb[i], prof);
			if (!it.v)
				continue;
			long c = it.cov + (j < k ? (long)ls + meil[j + 1] : 0);
			json_decref(it.v);
			if (c > meil[i]) {
				meil[i] = c;
				choix[i] = j;
			}
		}
	}
	if (meil[0] < 0 || !(arr = json_array()))
		goto out;
	for (size_t i = 0;;) {
		size_t j = choix[i];
		res it = reco_ou_texte(x, s + deb[i], fin[j] - deb[i], prof);
		if (!it.v || json_array_append_new(arr, it.v) != 0) {
			json_decref(arr);
			arr = nullptr;
			goto out;
		}
		if (j == k)
			break;
		i = j + 1;
	}
	total = meil[0];
out:
	free(deb);
	free(fin);
	free(meil);
	free(choix);
	return arr ? (res){arr, total} : RIEN;
}

/* Valeur d'un emplacement capturé (s, n) ; RIEN si la marque n'est pas satisfaite. */
static res valeur(ctx *x, char marque, const char *s, size_t n, int prof)
{
	if (marque == '*')
		return reco_ou_texte(x, s, n, prof + 1);
	if (marque == '!')
		return reco(x, s, n, prof + 1);
	if (marque == ';' || marque == ',')
		return liste(x, s, n, marque == ';' ? " ; " : ", ", prof + 1);
	json_t *t = json_stringn(s, n);
	return t ? (res){t, 0} : RIEN;
}

/* Le texte (s, n) suit-il le gabarit `g` ? Rend la liste des paramètres de la meilleure lecture. */
static res apparier(ctx *x, const char *g, const char *s, size_t n, int prof)
{
	if (trop(x))
		return RIEN;
	if (!*g)
		return n == 0 ? (res){json_array(), 0} : RIEN;
	char marque;
	size_t le = emplacement(g, &marque);
	if (!le) {
		/* un « { » qui n'ouvre pas d'emplacement est du texte */
		size_t l = g[0] == '{' ? fixe(g + 1) + 1 : fixe(g);
		if (l > n || memcmp(g, s, l))
			return RIEN;
		res r = apparier(x, g + l, s + l, n - l, prof);
		if (r.v)
			r.cov += (long)l;
		return r;
	}
	const char *suite = g + le;
	size_t ls = fixe(suite);
	res best = RIEN;
	for (size_t e = 0; e <= n && x->travail <= TRAVAIL_MAX; e++) {
		if (!*suite ? e != n : (ls > n - e || memcmp(s + e, suite, ls)))
			continue;
		res v = valeur(x, marque, s, e, prof);
		if (!v.v)
			continue;
		res r = apparier(x, suite, s + e, n - e, prof);
		if (r.v && v.cov + r.cov > best.cov && json_array_insert_new(r.v, 0, v.v) == 0) {
			json_decref(best.v);
			best = (res){r.v, v.cov + r.cov};
			continue;
		}
		if (!r.v || v.cov + r.cov <= best.cov)
			json_decref(v.v);
		json_decref(r.v);
	}
	return best;
}

static memo_e *memo_case(ctx *x, size_t off, size_t n, int prof)
{
	size_t h = (off * 2654435761u + n * 40503u + (size_t)prof * 97u) % MEMO;
	for (size_t i = 0; i < 16; i++) {
		memo_e *m = &x->memo[(h + i) % MEMO];
		if (!m->pris || (m->off == off && m->n == n && m->prof == prof))
			return m;
	}
	return nullptr;
}

static res reco(ctx *x, const char *s, size_t n, int prof)
{
	if (prof > PROF_MAX || trop(x))
		return RIEN;
	size_t off = (size_t)(s - x->base);
	memo_e *m = memo_case(x, off, n, prof);
	if (m && m->pris) {
		json_incref(m->r.v);
		return m->r;
	}
	res best = RIEN;
	size_t qui = 0;
	for (size_t i = 0; i < mh_msg_ngabarits && x->travail <= TRAVAIL_MAX; i++) {
		const char *g = mh_msg_gabarits[i].fr;
		/* Tri rapide : début et fin fixes du gabarit. */
		size_t l0 = fixe(g);
		if (l0 > n || memcmp(g, s, l0))
			continue;
		const char *der = strrchr(g, '}');
		const char *queue = der && strchr(g, '{') ? der + 1 : g;
		size_t lq = strlen(queue);
		if (lq > n || memcmp(queue, s + n - lq, lq))
			continue;
		res r = apparier(x, g, s, n, prof);
		if (r.v && r.cov > best.cov) {
			json_decref(best.v);
			best = r;
			qui = i;
		} else
			json_decref(r.v);
	}
	res out = RIEN;
	if (best.v) {
		json_t *o = json_object();
		if (o && json_object_set_new(o, "msg_code", json_string(mh_msg_gabarits[qui].code)) == 0 &&
		    json_object_set_new(o, "params", best.v) == 0)
			out = (res){o, best.cov};
		else {
			json_decref(o);
			json_decref(best.v);
		}
	}
	/* La case est recherchée de nouveau : les appels imbriqués ont pu prendre celle de la lecture. */
	m = x->travail <= TRAVAIL_MAX ? memo_case(x, off, n, prof) : nullptr;
	if (m && !m->pris) {
		*m = (memo_e){off, n, prof, true, out};
		json_incref(out.v);
	}
	return out;
}

json_t *mh_msg_reconnaitre(const char *texte, size_t n)
{
	if (!texte)
		return nullptr;
	ctx x = {texte, 0, calloc(MEMO, sizeof(memo_e))};
	if (!x.memo)
		return nullptr;
	res r = reco(&x, texte, n, 0);
	for (size_t i = 0; i < MEMO; i++)
		if (x.memo[i].pris)
			json_decref(x.memo[i].r.v);
	free(x.memo);
	if (x.travail > TRAVAIL_MAX) {
		json_decref(r.v);
		return nullptr;
	}
	return r.v;
}

void mh_msg_annoter(json_t *items, const char *champ, const char *code, const char *params)
{
	size_t i;
	json_t *it;
	json_array_foreach(items, i, it)
	{
		json_t *t = json_object_get(it, champ);
		if (!json_is_string(t))
			continue;
		json_t *r = mh_msg_reconnaitre(json_string_value(t), json_string_length(t));
		if (!r)
			continue;
		if (json_object_set(it, code, json_object_get(r, "msg_code")) != 0 ||
		    json_object_set(it, params, json_object_get(r, "params")) != 0) {
			json_object_del(it, code);
			json_object_del(it, params);
		}
		json_decref(r);
	}
}

bool mh_msg_codes_demandes(bool present, const char *v, size_t n)
{
	return present && v && ((n == 4 && !memcmp(v, "true", 4)) || (n == 1 && v[0] == '1'));
}
