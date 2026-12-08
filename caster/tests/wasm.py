#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais des modules WebAssembly du caster (docs/extensions/modules-externes.md § 4,
docs/contrats/caster-yaml.md § Modules WebAssembly) contre le binaire.

    python3 -I tests/wasm.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Modules d'essai compilés par le Makefile (tests/wasm/*.c) dans CASTER_WASM_DOSSIER (défaut
build/wasm). Instances lancées comme celles de tests/evenements.py (faux caster-nats ouvert avant
le démarrage : les événements du chargement sont reçus). Instance « wasm » : règle d'accès
(refus 403 ajouté, événement acces.refus « regle_wasm » ; boucle sans fin, piège, mémoire,
valeur refusée : le rover est servi quand même, événement wasm.regle et métrique), règle jamais
appelée pour un point de montage que le cœur ne sert pas ; filtre RTCM d'une base (trame
réécrite et revérifiée, trame retirée, CRC faux ou boucle : trame d'origine envoyée) ; module
absent au démarrage (événement, métrique, le service tourne) ; alerte des erreurs répétées ;
rechargement avec des modules abîmés (les précédents gardés, rechargement_partiel et fichiers
gardés wasm_regle, wasm_filtre) ; module qui demande un import refusé ; clés retirées. Instance
« sans wasm » : aucune clé, aucune ligne WASM au journal, métriques à 0. Chaque attente porte sur
une ligne du journal ou un événement, jamais sur un délai fixe (le caster accepte des connexions
avant d'avoir chargé ses modules). Ports : CASTER_ESSAI_PORT + 8 et + 9. Bibliothèque standard
seulement.
"""
import hashlib
import importlib.util
import os
import re
import shutil
import signal
import sys

_ici = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("evenements", os.path.join(_ici, "evenements.py"))
E = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(E)
S = E.S
verifie = S.verifie

PORT = E.PORT
MDP_ADMIN = "mdp-essai-admin-wasm"
DOSSIER = os.environ.get("CASTER_WASM_DOSSIER", os.path.join(_ici, "..", "build", "wasm"))
AUTH = S.AUTH + "chef:surveillant:%s\n" % MDP_ADMIN
BASES = ["BASE1", "BASE2", "REFUS", "BOUCLE", "PIEGE", "SORTIE", "GRANDIR"]
SOURCETABLE = S.SOURCETABLE + "".join("STR;%s;Essai;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n" % b
                                      for b in BASES[2:])

CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
metrics: true
ban_failures: 0
idle_max_delay: 60
events_socket: evt/prise
events_key_file: cles
events_name: essai
""" % PORT


def empreinte(chemin):
    with open(chemin, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def copier(travail, nom, dest=None):
    dest = dest or nom + ".wasm"
    shutil.copyfile(os.path.join(DOSSIER, nom + ".wasm"), os.path.join(travail, dest))
    return empreinte(os.path.join(travail, dest))


def cles_wasm(travail, regle="regle.wasm", h_regle=None, filtre="filtre.wasm", h_filtre=None):
    h_regle = h_regle or empreinte(os.path.join(travail, regle))
    h_filtre = h_filtre or empreinte(os.path.join(travail, filtre))
    return ("wasm_access_rule_file: %s\nwasm_access_rule_sha256: %s\nwasm_access_rule_max_instructions: 100000\n"
            "wasm_rtcm_filter:\n"
            "  - file: %s\n    sha256: %s\n    apply: BASE1\n"
            "  - file: absent.wasm\n    sha256: %s\n    apply: BASE2\n"
            "wasm_alert_errors: 3\nwasm_alert_window: 3600\n") % (regle, h_regle, filtre, h_filtre, "0" * 64)


def ecrire_config(travail, extra):
    S.ecrire(travail, "caster.yaml", CONFIG + extra)


def metriques():
    d, _ = S.requete("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Basic %s\r\n\r\n"
                     % S.b64("surveillant", MDP_ADMIN), PORT)
    texte = d.partition(b"\r\n\r\n")[2].decode("latin-1")
    valeurs = {}
    for ligne in texte.splitlines():
        if ligne and not ligne.startswith("#"):
            serie, _, v = ligne.rpartition(" ")
            valeurs[serie] = int(v)
    return valeurs


def m_erreurs(m, crochet, raison):
    return m.get('caster_wasm_errors_total{hook="%s",reason="%s"}' % (crochet, raison), -1)


def rover_code(montage):
    """Statut de la réponse au rover (« 200 », « 403 »…) ; la connexion est fermée ensuite."""
    r = E.rover(montage)
    d, _ = S.lire(r, 3, jusqua=b"\r\n\r\n")
    r.close()
    m = re.match(rb"HTTP/1\.1 (\d{3}) ", d)
    return m.group(1).decode() if m else repr(d[:40])


def preparer(travail):
    for nom, texte in (("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    copier(travail, "regle")
    copier(travail, "filtre")
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(CONFIG + cles_wasm(travail))
    jouer.ecouteur = E.Ecouteur(os.path.join(travail, "evt", "prise"))


def jouer(travail, proc):
    ec = jouer.ecouteur
    sources = []
    try:
        scenarios(travail, proc, ec, sources)
    finally:
        for s in sources:
            s.close()
        ec.arreter()
        date, _, kq = E.cles(travail)
        E.verifier_messages("wasm", ec.tous(), {date: kq})


def scenarios(travail, proc, ec, sources):
    # Chargement : attendu au journal (le caster accepte des connexions avant).
    verifie(S.attendre_journal(travail, "WASM: regle_acces regle.wasm loaded"), "chargement : règle (journal)")
    verifie(S.attendre_journal(travail, "WASM: filtre_rtcm filtre.wasm for BASE1 loaded"), "chargement : filtre")
    verifie(S.attendre_journal(travail, "WASM: can't load filtre_rtcm absent.wasm for BASE2"),
            "chargement : module absent dit (ERR)")
    e = ec.attendre(E.de_type("wasm.filtre", reason_code="module_absent"))
    verifie(e is not None and e["source_module"] == "wasm" and e.get("montage") == "BASE2" and e.get("nombre") == 1,
            "module absent : événement wasm.filtre module_absent (%r)" % e)
    m = metriques()
    verifie(m.get('caster_wasm_modules{hook="regle_acces",state="actif"}') == 1
            and m.get('caster_wasm_modules{hook="filtre_rtcm",state="actif"}') == 1
            and m.get('caster_wasm_modules{hook="filtre_rtcm",state="absent"}') == 1,
            "métriques : modules actifs et absent")
    verifie(m_erreurs(m, "filtre_rtcm", "module_absent") == 1, "métriques : module_absent compté")

    # Sources : BASE1 (mot de passe de la base), les autres par le joker.
    for b in BASES:
        s, d = E.source_acceptee(b, "mdp-essai-un" if b == "BASE1" else
                                 "mdp-essai-deux" if b == "BASE2" else "mdp-essai-joker")
        verifie(d == b"ICY 200 OK\r\n\r\n", "source %s acceptée" % b)
        sources.append(s)
    for b in BASES:
        verifie(S.attendre_journal(travail, "livesource %s created" % b), "source %s vivante" % b)

    # NEAR : la trame de position gardée pour les rovers qui basculent passe aussi par le filtre.
    near(travail, sources[0])

    # Règle : admis, refus ajouté.
    n0 = ec.nb()
    verifie(rover_code("BASE1") == "200", "règle : BASE1 servie")
    verifie(rover_code("REFUS") == "403", "règle : REFUS refusé (403)")
    e = ec.attendre(E.de_type("acces.refus", reason_code="regle_wasm"), depuis=n0)
    verifie(e is not None and e.get("montage") == "REFUS" and e["source_module"] == "acces" and "adresse" in e,
            "règle : acces.refus regle_wasm (%r)" % e)
    verifie(S.attendre_journal(travail, "rover refused by the access rule module for REFUS"), "règle : journal du refus")
    # Point de montage que le cœur ne sert pas : 404, la règle n'est pas appelée.
    appels = metriques().get('caster_wasm_calls_total{hook="regle_acces"}')
    verifie(rover_code("INCONNU") == "404", "règle : point de montage inconnu, 404 du cœur")
    verifie(metriques().get('caster_wasm_calls_total{hook="regle_acces"}') == appels,
            "règle : pas appelée pour un point de montage que le cœur ne sert pas")

    # Modules hostiles : le cœur décide (rover servi), une erreur comptée et publiée.
    for montage, raison in (("BOUCLE", "plafond_instructions"), ("PIEGE", "piege"), ("SORTIE", "sortie_refusee"),
                            ("GRANDIR", "piege")):
        n0 = ec.nb()
        avant = m_erreurs(metriques(), "regle_acces", raison)
        verifie(rover_code(montage) == "200", "règle %s : le cœur garde sa décision (servi)" % montage)
        verifie(m_erreurs(metriques(), "regle_acces", raison) == avant + 1,
                "règle %s : métrique %s + 1" % (montage, raison))
        # Une publiée par seconde et par raison au plus : GRANDIR (piège) peut suivre PIEGE.
        if montage != "GRANDIR":
            e = ec.attendre(E.de_type("wasm.regle", reason_code=raison), depuis=n0)
            verifie(e is not None and e.get("montage") == montage and "connexion" in e and e.get("nombre", 0) >= 1,
                    "règle %s : événement wasm.regle %s (%r)" % (montage, raison, e))
    verifie(S.attendre_journal(travail, "WASM: regle_acces error on BOUCLE: plafond_instructions, core decision kept\n"),
            "règle : erreur au journal")
    # Alerte : trois erreurs (wasm_alert_errors) dans la fenêtre.
    e = ec.attendre(E.de_type("alerte", reason_code="wasm_erreurs"))
    verifie(e is not None and e["source_module"] == "wasm", "alerte wasm_erreurs (%r)" % e)
    # La troisième erreur, celle qui lève l'alerte (après le module absent de BASE2 et BOUCLE) :
    # PIEGE, un piège de la règle.
    verifie(e is not None and e.get("crochet") == "regle_acces" and e.get("cause") == "piege",
            "alerte wasm_erreurs : crochet et raison de l'erreur qui la lève (%r)" % e)
    verifie(metriques().get('caster_alerts_total{reason="wasm_erreurs"}') == 1, "alerte : métrique")
    verifie(S.attendre_journal(travail, "WASM: 3 module errors in less than 3600 s"), "alerte : journal")

    # Filtre de BASE1 : chaque trame, dans l'ordre.
    flux(travail, ec, sources[0], "démarrage")

    # Rechargement avec des modules abîmés : les précédents gardés.
    with open(os.path.join(travail, "regle.wasm"), "wb") as f:
        f.write(b"\x00asm\x01\x00\x00\x00abime")
    with open(os.path.join(travail, "filtre.wasm"), "r+b") as f:
        f.truncate(100)
    n0 = ec.nb()
    proc.send_signal(signal.SIGHUP)
    e = ec.attendre(E.de_type("config.revision", reason_code="rechargement_partiel"), depuis=n0)
    verifie(e is not None and set(e.get("fichiers_gardes", [])) == {"wasm_regle", "wasm_filtre"},
            "rechargement abîmé : rechargement_partiel, fichiers gardés wasm_regle et wasm_filtre (%r)" % e)
    verifie(S.attendre_journal(travail, "WASM: previous regle_acces kept"), "rechargement abîmé : règle gardée")
    verifie(S.attendre_journal(travail, "WASM: previous filtre_rtcm for BASE1 kept"), "rechargement abîmé : filtre gardé")
    verifie(rover_code("REFUS") == "403", "rechargement abîmé : l'ancienne règle refuse encore")
    # NEAR après un rechargement, sans nouvelle trame de position (relecture de la PR 78) : la
    # trame gardée avant le rechargement (la 1006 d'origine de flux("démarrage"), sur laquelle le
    # filtre rend une sortie refusée) est périmée, le rover ne la reçoit pas ; il reçoit la
    # suivante par le flux, filtrée.
    abonnements = S.journal(travail).count("subscription done to BASE1")
    r, debut = rover_near("après rechargement")
    verifie(S.attendre_journal_n(travail, "subscription done to BASE1", abonnements + 1),
            "NEAR après rechargement : abonné")
    suivante = position(1234)
    sources[0].sendall(suivante)
    attendue = position(4001)
    recu, _ = S.lire(r, 3, n=len(attendue) - len(debut))
    verifie(debut + recu == attendue, "NEAR après rechargement : pas de trame périmée, puis la 1005 "
            "suivante réécrite par le filtre (%r)" % (debut + recu))
    fin = S.trame(1034, 12)
    sources[0].sendall(fin)
    recu, _ = S.lire(r, 3, n=len(fin))
    verifie(recu == fin, "NEAR après rechargement : une seule trame de position reçue (%r)" % recu[:12])
    r.close()
    flux(travail, ec, sources[0], "après rechargement abîmé")

    # Mêmes fichiers abîmés, cette fois avec leur empreinte juste dans caster.yaml : le refus ne
    # vient plus de l'empreinte mais du chargement lui-même ; les précédents sont encore gardés.
    motif_empreinte = "empreinte SHA-256 différente de celle de caster.yaml"
    journal = S.journal(travail)
    n_regle = journal.count("WASM: previous regle_acces kept")
    n_filtre = journal.count("WASM: previous filtre_rtcm for BASE1 kept")
    n_empreinte = journal.count(motif_empreinte)
    verifie(n_empreinte >= 2, "rechargement abîmé : refusé par l'empreinte (%d lignes)" % n_empreinte)
    ecrire_config(travail, cles_wasm(travail))
    n0 = ec.nb()
    proc.send_signal(signal.SIGHUP)
    e = ec.attendre(E.de_type("config.revision", reason_code="rechargement_partiel"), depuis=n0)
    verifie(e is not None and set(e.get("fichiers_gardes", [])) == {"wasm_regle", "wasm_filtre"},
            "abîmé à l'empreinte juste : rechargement_partiel, fichiers gardés (%r)" % e)
    verifie(S.attendre_journal_n(travail, "WASM: previous regle_acces kept", n_regle + 1),
            "abîmé à l'empreinte juste : règle gardée")
    verifie(S.attendre_journal_n(travail, "WASM: previous filtre_rtcm for BASE1 kept", n_filtre + 1),
            "abîmé à l'empreinte juste : filtre gardé")
    verifie(S.journal(travail).count(motif_empreinte) == n_empreinte,
            "abîmé à l'empreinte juste : le refus ne vient pas de l'empreinte")
    verifie(rover_code("REFUS") == "403", "abîmé à l'empreinte juste : l'ancienne règle refuse encore")
    flux(travail, ec, sources[0], "après rechargement abîmé à l'empreinte juste")

    # Module qui demande un import : refusé au chargement.
    copier(travail, "import")
    ecrire_config(travail, cles_wasm(travail, regle="import.wasm", h_filtre=empreinte(os.path.join(DOSSIER, "filtre.wasm"))))
    copier(travail, "filtre")
    n0 = ec.nb()
    proc.send_signal(signal.SIGHUP)
    verifie(ec.attendre(E.de_type("config.revision"), depuis=n0) is not None, "import : rechargement")
    verifie(S.attendre_journal(travail, "WASM: can't load regle_acces import.wasm: module refusé : il demande des imports"),
            "import : module refusé (journal)")
    # Empreinte fausse : refusé aussi.
    copier(travail, "regle")
    ecrire_config(travail, cles_wasm(travail, h_regle="ab" * 32))
    # La ligne existe déjà au journal (rechargement abîmé) : on attend une ligne de plus.
    n_empreinte = S.journal(travail).count(motif_empreinte)
    proc.send_signal(signal.SIGHUP)
    verifie(S.attendre_journal_n(travail, motif_empreinte, n_empreinte + 1), "empreinte fausse refusée")
    verifie(rover_code("REFUS") == "403", "empreinte fausse : la règle précédente reste")

    ecart(travail, proc, ec, sources[0])

    # Clés retirées : plus de module, REFUS servi.
    ecrire_config(travail, "")
    proc.send_signal(signal.SIGHUP)
    verifie(S.attendre_journal(travail, "WASM: no module configured any more"), "clés retirées : journal")
    verifie(rover_code("REFUS") == "200", "clés retirées : REFUS servi")
    m = metriques()
    verifie(all(m.get('caster_wasm_modules{hook="%s",state="%s"}' % (c, t)) == 0
                for c in ("regle_acces", "filtre_rtcm") for t in ("actif", "absent")), "clés retirées : métriques à 0")


def etat(m, crochet, t):
    return m.get('caster_wasm_modules{hook="%s",state="%s"}' % (crochet, t))


def ecart(travail, proc, ec, source):
    """Décision Q8 : wasm_disable_after_errors erreurs de suite (3 ici) mettent un module de côté
    jusqu'au prochain rechargement ; un appel réussi remet le compte à zéro. Le cœur décide seul
    (règle) ou envoie les trames d'origine (filtre) ; événement mis_de_cote, alerte
    wasm_mis_de_cote avec crochet et raison, métrique state="mis_de_cote"."""
    copier(travail, "regle")
    copier(travail, "filtre")
    ecrire_config(travail, cles_wasm(travail) + "wasm_disable_after_errors: 3\n")
    n0 = ec.nb()
    proc.send_signal(signal.SIGHUP)
    verifie(ec.attendre(E.de_type("config.revision"), depuis=n0) is not None, "mise de côté : rechargement")
    verifie(S.attendre_ch(lambda: rover_code("REFUS") == "403", 5), "mise de côté : règle rechargée")
    # Deux erreurs, un appel réussi, deux erreurs : jamais trois de suite.
    for montage in ("PIEGE", "PIEGE", "BASE1", "PIEGE", "PIEGE"):
        verifie(rover_code(montage) == "200", "mise de côté : %s servi" % montage)
    m = metriques()
    verifie(etat(m, "regle_acces", "actif") == 1 and etat(m, "regle_acces", "mis_de_cote") == 0,
            "mise de côté : pas après des erreurs séparées par un appel réussi")
    n0 = ec.nb()
    verifie(rover_code("PIEGE") == "200", "mise de côté : troisième erreur de suite, servi")
    e = ec.attendre(E.de_type("wasm.regle", reason_code="mis_de_cote"), depuis=n0)
    verifie(e is not None and e.get("nombre") == 3 and e["source_module"] == "wasm",
            "mise de côté : événement wasm.regle mis_de_cote (%r)" % e)
    e = ec.attendre(E.de_type("alerte", reason_code="wasm_mis_de_cote"), depuis=n0)
    verifie(e is not None and e.get("crochet") == "regle_acces" and e.get("cause") == "piege",
            "mise de côté : alerte wasm_mis_de_cote avec crochet et raison (%r)" % e)
    verifie(S.attendre_journal(travail, "WASM: regle_acces set aside after 3 errors in a row (last: piege) "
                               "until the next reload, core decides alone"), "mise de côté : journal")
    appels = metriques().get('caster_wasm_calls_total{hook="regle_acces"}')
    verifie(rover_code("REFUS") == "200", "mise de côté : REFUS servi, le cœur décide seul")
    m = metriques()
    verifie(m.get('caster_wasm_calls_total{hook="regle_acces"}') == appels, "mise de côté : règle plus appelée")
    verifie(etat(m, "regle_acces", "actif") == 0 and etat(m, "regle_acces", "mis_de_cote") == 1,
            "mise de côté : métrique state=mis_de_cote")
    verifie(m.get('caster_alerts_total{reason="wasm_mis_de_cote"}') == 1, "mise de côté : alerte comptée")
    # Filtre de BASE1 : une trame de position gardée filtrée (4 001), trois trames 1007 (boucle)
    # de suite, puis la 1005 part d'origine.
    r = E.rover("BASE1")
    d, _ = S.lire(r, 3, jusqua=b"\r\n\r\n")
    t1007 = S.trame(1007, 10)
    t1005 = S.trame(1005, 19)
    n0 = ec.nb()
    source.sendall(position(1234) + t1007 * 3)
    attendu = position(4001) + t1007 * 3
    recu, _ = S.lire(r, 5, n=len(attendu) - len(d.partition(b"\r\n\r\n")[2]))
    verifie(d.partition(b"\r\n\r\n")[2] + recu == attendu,
            "mise de côté : 1005 réécrite, puis trois 1007 d'origine")
    e = ec.attendre(E.de_type("wasm.filtre", reason_code="mis_de_cote"), depuis=n0)
    # NEAR après la mise de côté, sans rechargement (relecture de la PR 78) : la trame de position
    # gardée est la filtrée (4 001), d'un état qui n'est plus celui du filtre ; le rover ne la
    # reçoit pas, il reçoit la 1005 suivante, d'origine.
    abonnements = S.journal(travail).count("subscription done to BASE1")
    rn, debut = rover_near("après mise de côté")
    verifie(S.attendre_journal_n(travail, "subscription done to BASE1", abonnements + 1),
            "NEAR après mise de côté : abonné")
    source.sendall(t1005)
    recu, _ = S.lire(r, 5, n=len(t1005))
    verifie(recu == t1005, "mise de côté : filtre écarté, la 1005 part d'origine")
    r.close()
    recu, _ = S.lire(rn, 3, n=len(t1005) - len(debut))
    verifie(debut + recu == t1005, "NEAR après mise de côté : pas de trame gardée filtrée, puis la "
            "1005 suivante d'origine (%r)" % (debut + recu))
    fin = S.trame(1034, 12)
    source.sendall(fin)
    recu, _ = S.lire(rn, 3, n=len(fin))
    verifie(recu == fin, "NEAR après mise de côté : une seule trame de position reçue (%r)" % recu[:12])
    rn.close()
    e = ec.attendre(E.de_type("wasm.filtre", reason_code="mis_de_cote"), depuis=n0)
    verifie(e is not None and e.get("montage") == "BASE1" and e.get("nombre") == 3,
            "mise de côté : événement wasm.filtre mis_de_cote (%r)" % e)
    verifie(etat(metriques(), "filtre_rtcm", "mis_de_cote") == 1, "mise de côté : filtre compté de côté")
    # Rechargement : les modules reprennent du service.
    n0 = ec.nb()
    proc.send_signal(signal.SIGHUP)
    verifie(ec.attendre(E.de_type("config.revision"), depuis=n0) is not None, "mise de côté : second rechargement")
    verifie(S.attendre_ch(lambda: rover_code("REFUS") == "403", 5), "mise de côté : la règle reprend au rechargement")
    m = metriques()
    verifie(etat(m, "regle_acces", "mis_de_cote") == 0 and etat(m, "filtre_rtcm", "mis_de_cote") == 0,
            "mise de côté : levée au rechargement")


def position(station):
    """Trame 1005 de BASE1 au numéro de station donné (CRC refait)."""
    t = bytearray(S.trame(1005, 19))
    t[4] = (t[4] & 0xF0) | (station >> 8)
    t[5] = station & 0xFF
    c = S.crc24q(bytes(t[:-3]))
    t[-3:] = bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])
    return bytes(t)


def paquets_base1():
    return metriques().get('caster_rtcm_packets_total{mountpoint="BASE1"}', 0)


def rover_near(quand):
    """Rover NEAR près de BASE1 (Paris) : il bascule sur BASE1 et reçoit d'abord sa trame de position."""
    r = E.rover("NEAR", ntrip2=False)
    d, _ = S.lire(r, 3, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"ICY 200 OK"), "NEAR (%s) : rover servi (%r)" % (quand, d[:20]))
    r.sendall(S.gga_vbs(48.86, 2.36))
    return r, d.partition(b"\r\n\r\n")[2]


def near(travail, source):
    """Le cœur garde la trame de position d'origine (position de la base) ; un rover NEAR qui
    bascule sur la base reçoit la version filtrée : retirée ici (numéro de station 4 095), puis
    réécrite (4 001). Défaut corrigé : la trame d'origine partait au rover sans le filtre."""
    avant = paquets_base1()
    source.sendall(position(4095))
    verifie(S.attendre_ch(lambda: paquets_base1() == avant + 1, 5), "NEAR : trame de position reçue par BASE1")
    r, debut = rover_near("retirée")
    verifie(S.attendre_journal(travail, "subscription done to BASE1"), "NEAR : abonné à BASE1")
    fin = S.trame(1034, 12)
    source.sendall(fin)
    recu, _ = S.lire(r, 3, n=len(fin) - len(debut))
    verifie(debut + recu == fin, "NEAR : la 1005 retirée par le filtre n'est pas envoyée au rover "
            "(%d octets reçus, %d attendus)" % (len(debut + recu), len(fin)))
    r.close()
    avant = paquets_base1()
    source.sendall(position(1234))
    verifie(S.attendre_ch(lambda: paquets_base1() == avant + 1, 5), "NEAR : seconde trame de position reçue")
    r, debut = rover_near("réécrite")
    attendue = position(4001)
    recu, _ = S.lire(r, 3, n=len(attendue) - len(debut))
    verifie(debut + recu == attendue, "NEAR : le rover reçoit la 1005 réécrite par le filtre (%r)" % (debut + recu))
    r.close()


def flux(travail, ec, source, quand):
    """Un rover de BASE1 reçoit les trames passées par le filtre."""
    r = E.rover("BASE1")
    d, _ = S.lire(r, 3, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "filtre (%s) : rover servi" % quand)
    m0 = metriques()
    t1004 = S.trame(1004, 30)
    t1005 = S.trame(1005, 19)
    attendue = bytearray(t1005)
    attendue[4] = (attendue[4] & 0xF0) | (4001 >> 8)
    attendue[5] = 4001 & 0xFF
    c = S.crc24q(bytes(attendue[:-3]))
    attendue[-3:] = bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])
    t1230 = S.trame(1230, 8)
    t1006 = S.trame(1006, 21)
    t1007 = S.trame(1007, 10)
    fin = S.trame(1033 + 1, 12)  # 1034 : rendue telle quelle, marque la fin
    n0 = ec.nb()
    source.sendall(t1004 + t1005 + t1230 + t1006 + t1007 + fin)
    attendu = t1004 + bytes(attendue) + t1006 + t1007 + fin
    recu, _ = S.lire(r, 5, n=len(d.partition(b"\r\n\r\n")[2]) + len(attendu))
    corps = (d.partition(b"\r\n\r\n")[2] + recu)[:len(attendu) + 64]
    verifie(corps == attendu, "filtre (%s) : 1004 telle quelle, 1005 réécrite, 1230 retirée, 1006 et 1007 "
            "d'origine (%d octets reçus, %d attendus)" % (quand, len(corps), len(attendu)))
    r.close()
    m = metriques()
    verifie(m.get('caster_wasm_filter_frames_total{result="changee"}', 0) - m0.get(
        'caster_wasm_filter_frames_total{result="changee"}', 0) == 1, "filtre (%s) : une trame changée" % quand)
    verifie(m.get('caster_wasm_filter_frames_total{result="retiree"}', 0) - m0.get(
        'caster_wasm_filter_frames_total{result="retiree"}', 0) == 1, "filtre (%s) : une trame retirée" % quand)
    verifie(m.get('caster_wasm_filter_frames_total{result="inchangee"}', 0) - m0.get(
        'caster_wasm_filter_frames_total{result="inchangee"}', 0) == 4, "filtre (%s) : quatre inchangées" % quand)
    verifie(m_erreurs(m, "filtre_rtcm", "sortie_refusee") - m_erreurs(m0, "filtre_rtcm", "sortie_refusee") == 1
            and m_erreurs(m, "filtre_rtcm", "plafond_instructions") - m_erreurs(m0, "filtre_rtcm", "plafond_instructions") == 1,
            "filtre (%s) : erreurs comptées" % quand)
    if quand == "démarrage":  # une publiée par seconde et par raison au plus : la première seule
        e = ec.attendre(E.de_type("wasm.filtre", reason_code="sortie_refusee"), depuis=n0)
        verifie(e is not None and e.get("montage") == "BASE1" and "connexion" in e and e.get("nombre") == 1,
                "filtre (%s) : événement wasm.filtre sortie_refusee (%r)" % (quand, e))


def preparer_sans(travail):
    for nom, texte in (("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH), ("caster.yaml", CONFIG)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)


def jouer_sans(travail, proc):
    verifie(S.attendre_journal(travail, "Events: "), "sans wasm : démarré")
    s, d = E.source_acceptee("BASE1", "mdp-essai-un")
    verifie(d == b"ICY 200 OK\r\n\r\n", "sans wasm : source")
    verifie(rover_code("BASE1") == "200", "sans wasm : rover servi")
    s.close()
    m = metriques()
    verifie(m.get('caster_wasm_calls_total{hook="regle_acces"}') == 0
            and m.get('caster_wasm_calls_total{hook="filtre_rtcm"}') == 0, "sans wasm : aucun appel")
    verifie("WASM" not in S.journal(travail) and "WASM" not in S.journal(travail, "sortie.txt"),
            "sans wasm : aucune ligne WASM au journal")


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        S.LENT = 8
    if not os.path.exists(os.path.join(DOSSIER, "regle.wasm")):
        sys.exit("wasm : modules d'essai absents de %s (make les construit)" % DOSSIER)
    E.instance(binaire, lanceur, "wasm", preparer, jouer, secrets=[MDP_ADMIN, "mdp-essai-un", "mdp-essai-joker"])
    E.instance(binaire, lanceur, "sans wasm", preparer_sans, jouer_sans, secrets=[MDP_ADMIN])
    print("wasm : %d vérification(s), %d échec(s)" % (S.nb, len(S.echecs)))
    sys.exit(1 if S.echecs else 0)


if __name__ == "__main__":
    principal()
