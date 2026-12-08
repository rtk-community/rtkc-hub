#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essai par mutation des règles d'accès de l'étape 4 (extensions : comptes des rovers,
# bannissement, plafond global ; docs/extensions/acces.md) : chaque règle est retirée à son tour,
# et au moins un essai doit alors échouer (« TUÉE »). Essais joués : unitaires (test_comptes,
# test_bannissement, test_config, test_reponse) puis tests/service.py sur la variante test. Les
# fichiers sont toujours remis en état. Usage, depuis la racine du dépôt :
#   python3 -I outils/mutations-acces.py [NOM…]     (sans NOM : toutes)
import os
import subprocess
import sys

M = [
    ("comptes : calcul factice pour un nom inconnu", "src/acces/comptes.c",
     "\tbool juste = shacrypt_verifier(c != nullptr ? &c->empreinte : &t->factice, mdp, longueur);",
     "\tbool juste = c != nullptr && shacrypt_verifier(&c->empreinte, mdp, longueur);"),
    ("comptes : mot de passe en clair refusé", "src/acces/comptes.c",
     "\tif (ch->n[2] < 3 || ch->d[2][0] != '$') {", "\tif (ch->n[2] < 3) {"),
    ("comptes : droit vérifié", "src/acces/comptes.c",
     "\treturn comptes_droit(t, c, montage) ? COMPTES_ACCEPTE : COMPTES_SANS_DROIT;",
     "\t(void)montage;\n\treturn COMPTES_ACCEPTE;"),
    ("comptes : droits directs (dichotomie)", "src/acces/comptes.c",
     "\tif (dans(c->montages, c->nb_montages, montage)) {", "\tif (c->nb_montages > 0) {"),
    ("comptes : droits par groupe", "src/acces/comptes.c",
     "\t\tif (dans(g->montages, g->nb, montage)) {", "\t\tif (g->nb > 0) {"),
    ("comptes : compte désactivé", "src/acces/comptes.c",
     "\tif (c->sessions_max == 0) {\n\t\treturn COMPTES_DESACTIVE;", "\tif (false) {\n\t\treturn COMPTES_DESACTIVE;"),
    ("comptes : mot de passe faux refusé", "src/acces/comptes.c",
     "\tif (c == nullptr || !juste) {", "\tif (c == nullptr || (!juste && false)) {"),
    ("comptes : groupe inconnu refusé", "src/acces/comptes.c",
     "\t\t\tif (g == nullptr) {\n\t\t\t\terreur_fixer(err, numero, \"droits : groupe inconnu (aucune",
     "\t\t\tif (g == nullptr && false) {\n\t\t\t\terreur_fixer(err, numero, \"droits : groupe inconnu (aucune"),
    ("comptes : doublon refusé", "src/acces/comptes.c",
     "\t\t\tif (strcmp(t->comptes[k - 1].nom, t->comptes[k].nom) == 0) {",
     "\t\t\tif (false) {"),
    ("service : contrôle des rovers appliqué", "src/ntrip/connexion.c",
     "\t\tint code = acces_rover(c, m);\n\t\tif (code != 0) {", "\t\tint code = acces_rover(c, m);\n\t\tif (false) {"),
    ("service : plafond de sessions", "src/ntrip/acces.c",
     "\tif (e->sessions_max >= 0 && n >= (uint32_t)e->sessions_max) {", "\tif (false) {"),
    ("service : session rendue à la fermeture", "src/ntrip/acces.c",
     "\t\tsessions_retirer(&c->service->sessions, c->compte);\n", ""),
    ("service : revalidation au rechargement", "src/ntrip/acces.c",
     "\t\tif (rover && !encore_admise(s, c)) {", "\t\tif (rover && !encore_admise(s, c) && false) {"),
    ("service : empreinte changée au rechargement", "src/ntrip/acces.c",
     "\treturn e != nullptr && strcmp(e->empreinte.texte, c->empreinte_compte) == 0 && e->sessions_max != 0 &&",
     "\treturn e != nullptr && e->sessions_max != 0 &&"),
    ("service : échec d'un rover compté", "src/ntrip/acces.c",
     "authentication failed for %s\", c->prefixe, me);\n\t\tacces_echec(c);",
     "authentication failed for %s\", c->prefixe, me);"),
    ("service : échec SOURCE compté", "src/ntrip/connexion.c",
     "\t\tacces_echec(c);\n\t\trepondre_texte(c, \"ERROR - Bad Password\\r\\n\");",
     "\t\trepondre_texte(c, \"ERROR - Bad Password\\r\\n\");"),
    ("service : échec POST compté", "src/ntrip/connexion.c",
     "\t\tacces_echec(c);\n\t\trepondre_erreur(c, 401);\n\t} else if", "\t\trepondre_erreur(c, 401);\n\t} else if"),
    ("service : bannissement à l'ouverture", "src/ntrip/connexion.c",
     "\tif (!service_mandataire(s, &a) && acces_banni(s, &a)) {", "\tif (false) {"),
    ("service : bannissement de l'adresse annoncée", "src/ntrip/connexion.c",
     "\tif (acces_banni(s, &c->client)) {\n\t\tconnexion_fermer(c);", "\tif (false) {\n\t\tconnexion_fermer(c);"),
    ("gardes : une par clé", "src/acces/gardes.c",
     "\t\tif (adresse_egale(&g->g[k].cle, &cle)) {", "\t\tif (false) {"),
    ("gardes : clé /64 (pas l'adresse exacte)", "src/acces/gardes.c",
     "\tban_cle(a, &cle);", "\tcle = *a;\n\tcle.port = 0;"),
    ("gardes : retrait sans trou (la dernière déplacée)", "src/acces/gardes.c",
     "\tg->g[k] = g->g[--g->nb];", "\t--g->nb;"),
    ("gardes : la case déplacée n'est pas sautée", "src/acces/gardes.c",
     "\t\t\tsortie[n++] = retirer(g, k); // la dernière vient en k : k n'avance pas",
     "\t\t\tsortie[n++] = retirer(g, k++);"),
    ("gardes : budget", "src/acces/gardes.c", "\tif (g->nb >= g->max) {", "\tif (false) {"),
    ("gardes : budget au plus GARDES_MAX", "src/acces/gardes.c",
     "\tg->max = max < GARDES_MAX ? max : GARDES_MAX;", "\tg->max = max;"),
    ("gardes : vidées à l'arrêt", "src/acces/gardes.c",
     "\twhile (g->nb > 0) {\n\t\tsortie[n++] = retirer(g, 0);", "\twhile (false) {\n\t\tsortie[n++] = retirer(g, 0);"),
    ("gardes : budget, clients sans la part des gardes", "src/acces/gardes.c",
     "\t*clients = reste > *gardes ? (size_t)(reste - *gardes) : 1;", "\t*clients = reste > 0 ? (size_t)reste : 1;"),
    ("gardes : budget, part du caster ôtée", "src/acces/gardes.c",
     "\tuint64_t reste = limite > propres ? limite - propres : 0;", "\tuint64_t reste = limite;\n\t(void)propres;"),
    ("service : part du caster mesurée (écoutes comprises)", "src/ntrip/acces.c",
     "\treturn (ouverts > autres ? ouverts - autres : 0) + MARGE_DESCRIPTEURS;",
     "\t(void)autres;\n\t(void)ouverts;\n\treturn 12;"),
    ("service : marge (accept qui refuse, réouvertures)", "src/ntrip/acces.c",
     "\tMARGE_DESCRIPTEURS = 6,", "\tMARGE_DESCRIPTEURS = 0,"),
    ("service : écoute nouvelle ouverte seulement s'il reste la marge", "src/ntrip/service.c",
     "\t\tif (!acces_place_pour_une_ecoute(s, false)) {", "\t\tif (false) {"),
    ("main : signaux bloqués dès le début (SIGHUP au démarrage)", "src/main.c",
     "\t\t(void)sigprocmask(SIG_BLOCK, &bloques, nullptr);", "\t\t(void)bloques;"),
    ("main : signaux bloqués seulement pour le service (--check interrompu)", "src/main.c",
     "\tif (!verifier_seulement && !resume && !yaml_seul) {", "\tif (true) {"),
    ("service : écoutes retirées fermées une à une pour faire la place", "src/ntrip/service.c",
     "\t\twhile (n > 0 && j < s->nb_ecoutes && !acces_place_pour_une_ecoute(s, false)) {", "\t\twhile (false) {"),
    ("service : première écoute nouvelle dans la marge si aucune n'est ouverte", "src/ntrip/service.c",
     "ouvrir_si_place(s, &cfg->listen[k], n == 0 && anciennes > 0)", "ouvrir_si_place(s, &cfg->listen[k], false)"),
    ("service : au démarrage, jamais dans la marge (refus plutôt qu'EMFILE)", "src/ntrip/service.c",
     "ouvrir_si_place(s, &cfg->listen[k], n == 0 && anciennes > 0)", "ouvrir_si_place(s, &cfg->listen[k], n == 0)"),
    ("service : marge entière exigée hors de ce cas", "src/ntrip/acces.c",
     "(dans_la_marge ? 0 : MARGE_DESCRIPTEURS)", "(dans_la_marge ? 0 : 0)"),
    ("service : écoute gardée reconnue à l'adresse lue", "src/ntrip/service.c",
     "e->port == l->port && config_meme_adresse(e->ip, l->ip)", "e->port == l->port"),
    ("service : jamais zéro écoute après un rechargement", "src/ntrip/service.c",
     "\tif (n == 0 && anciennes > 0) {", "\tif (false && anciennes > 0) {"),
    ("service : part mesurée après écoutes et signaux", "src/ntrip/service.c",
     "\tacces_regler(s); // part du caster mesurée maintenant", "\t// part du caster mesurée maintenant"),
    ("service : budget des gardes appliqué", "src/ntrip/acces.c",
     "\tgardes_regler(&s->gardes, budget_gardes);", "\t(void)budget_gardes;"),
    ("service : place de session rendue au début de la fin", "src/ntrip/connexion.c",
     "\tacces_session_rendre(c); // la place", "\t(void)0; // la place"),
    ("service : rover qui vide sa file revu au rechargement", "src/ntrip/acces.c",
     "(c->etat == CNX_FERMETURE && c->flux_rover)", "false"),
    ("service : gardes hors plafond global", "src/ntrip/acces.c",
     "\tif (s->max_clients == 0 || s->nb_connexions < s->max_clients) {",
     "\tif (s->max_clients == 0 || s->nb_connexions + s->gardes.nb < s->max_clients) {"),
    ("gardes : finie au bout de 10 s", "src/acces/gardes.c",
     "\t\tif (g->g[k].fin <= maintenant) {", "\t\tif (g->g[k].fin <= maintenant - 600000) {"),
    ("gardes : 10 s (pas moins)", "src/acces/gardes.c",
     ".fin = maintenant + GARDES_DUREE_MS,", ".fin = maintenant + 2000,"),
    ("service : mandataire banni sans adresse annoncée", "src/ntrip/connexion.c",
     "\tif (service_mandataire(c->service, &c->client) && acces_banni(c->service, &c->client)) {", "\tif (false) {"),
    ("service : revalidation, droit retiré", "src/ntrip/acces.c",
     "e->sessions_max != 0 &&\n\t       comptes_droit(t, e, c->montage_compte);", "e->sessions_max != 0;"),
    ("service : revalidation, compte désactivé", "src/ntrip/acces.c",
     "== 0 && e->sessions_max != 0 &&", "== 0 &&"),
    ("service : sans droit compté comme échec", "src/ntrip/acces.c",
     "has no right on %s, refused\", c->prefixe, ne, me);\n\t\tacces_echec(c);",
     "has no right on %s, refused\", c->prefixe, ne, me);"),
    ("service : désactivé compté comme échec", "src/ntrip/acces.c",
     "is disabled, refused\", c->prefixe, ne);\n\t\tacces_echec(c);", "is disabled, refused\", c->prefixe, ne);"),
    ("service : plafond global", "src/ntrip/connexion.c",
     "\tif (acces_plafond(s)) {", "\tif (false) {"),
    ("service : WWW-Authenticate", "src/ntrip/reponse.c",
     "code == 401 ? \"WWW-Authenticate: Basic realm=\\\"NTRIP\\\"\\r\\n\" : \"\"", "\"\""),
    ("service : écoute suspendue sur EMFILE", "src/ntrip/service.c",
     "\tif (err == EMFILE || err == ENFILE || err == ENOBUFS || err == ENOMEM) {", "\tif (false) {"),
    ("bannissement : seuil", "src/acces/bannissement.c", "\tif (e->echecs < r->echecs) {", "\tif (e->echecs < 1) {"),
    ("bannissement : fenêtre", "src/acces/bannissement.c",
     "\tif (maintenant - e->debut_fenetre >= r->fenetre * 1000) {", "\tif (false) {"),
    ("bannissement : doublement", "src/acces/bannissement.c", "\t\tduree *= 2;", "\t\tduree *= 1;"),
    ("bannissement : plafond", "src/acces/bannissement.c", "\tif (duree > r->maximum) {", "\tif (false) {"),
    ("bannissement : préfixe /64 en IPv6", "src/acces/bannissement.c",
     "\t\tmemcpy(cle->octets, a->octets, 8);", "\t\tmemcpy(cle->octets, a->octets, 16);"),
    ("bannissement : durée à la milliseconde", "src/acces/bannissement.c",
     "\te->fin = maintenant + duree * 1000;", "\te->fin = maintenant / 1000 * 1000 + duree * 1000;"),
    ("bannissement : table pleine, éviction", "src/acces/bannissement.c",
     "\t\t\tif (b->nb >= b->max) {\n\t\t\t\tevincer(b, maintenant);", "\t\t\tif (false) {\n\t\t\t\tevincer(b, maintenant);"),
    ("bannissement : éviction de la moins active", "src/acces/bannissement.c",
     "\t\tstruct ban_entree *e = b->tete;", "\t\tstruct ban_entree *e = b->queue;"),
    ("bannissement : activité remet en fin de liste", "src/acces/bannissement.c",
     "\tliste_retirer(b, e); // activité : en fin de liste\n\tliste_en_fin(b, e);", "\t(void)0;"),
    ("bannissement : éviction jamais d'une bannie", "src/acces/bannissement.c",
     "\t\tif (e->fin > maintenant) {\n\t\t\tliste_retirer(b, e);", "\t\tif (e->fin > maintenant && false) {\n\t\t\tliste_retirer(b, e);"),
    ("bannissement : place recherchée après l'oubli", "src/acces/bannissement.c",
     "\t\t\tp = chercher(b, &cle); // l'entrée oubliée", "\t\t\t// l'entrée oubliée"),
    ("bannissement : une purge par seconde au plus (table pleine)", "src/acces/bannissement.c",
     "\t\t\tif (maintenant - b->derniere_purge_pleine >= 1000) {", "\t\t\tif (true) {"),
    ("bannissement : oubli d'échecs récents signalé", "src/acces/bannissement.c",
     "\t\t\tb->evince_actif = true;", "\t\t\t(void)0;"),
    ("bannissement : IPv4 vue en IPv6", "src/acces/bannissement.c",
     "\tif (a->famille == AF_INET6 && memcmp(a->octets, MAPPEE, sizeof MAPPEE) == 0) {",
     "\tif (a->famille == AF_INET6 && memcmp(a->octets, MAPPEE, sizeof MAPPEE) == 0 && false) {"),
    ("bannissement : purge retire de la liste", "src/acces/bannissement.c",
     "\t\t\t\tliste_retirer(b, e);\n\t\t\t\tfree(e);\n\t\t\t\tb->nb--;\n\t\t\t} else {",
     "\t\t\t\tfree(e);\n\t\t\t\tb->nb--;\n\t\t\t} else {"),
    ("bannissement : vidage remet la liste à zéro", "src/acces/bannissement.c",
     "\tb->tete = b->queue = nullptr;", ""),
    ("bannissement : 64 adresses vues (pas 63)", "src/acces/bannissement.c",
     "\tfor (int k = 0; k < BAN_EVICTION_ESSAIS && b->tete != nullptr; k++) {",
     "\tfor (int k = 0; k < BAN_EVICTION_ESSAIS - 1 && b->tete != nullptr; k++) {"),
    ("bannissement : oubli après un jour", "src/acces/bannissement.c",
     "\t\te->niveau = 0; // un jour sans échec", "\t\t(void)0; // un jour sans échec"),
    ("config : ban_duration <= ban_max_duration", "src/config/config.c",
     "\tif (cfg->ban_duration > cfg->ban_max_duration) {", "\tif (false) {"),
]

UNITAIRES = ["test_comptes", "test_bannissement", "test_gardes", "test_config", "test_reponse"]


def jouer():
    b = subprocess.run(["make", "-s", "-j4", "build/test/caster"] + ["build/test/" + u for u in UNITAIRES],
                       capture_output=True, text=True)
    if b.returncode != 0:
        return "COMPILATION IMPOSSIBLE : " + b.stderr.strip().splitlines()[-1][:120]
    for u in UNITAIRES:
        r = subprocess.run(["./build/test/" + u], capture_output=True, text=True)
        if r.returncode != 0:
            ligne = [l for l in (r.stdout + r.stderr).splitlines() if "ÉCHEC" in l or "échec" in l][:1]
            return "TUÉE par %s %s" % (u, ligne[0][:100] if ligne else "")
    r = subprocess.run(["python3", "-I", "tests/service.py", "build/test/caster"],
                       env=dict(os.environ, CASTER_ESSAI_PORT="24400"), capture_output=True, text=True)
    if r.returncode != 0:
        ligne = [l for l in r.stdout.splitlines() if l.startswith("ÉCHEC")][:2]
        return "TUÉE par service.py : %s" % " | ".join(x[8:90] for x in ligne)
    return "SURVIT"


def principal():
    choix = sys.argv[1:]
    originaux = {}
    res = []
    try:
        for nom, chemin, avant, apres in M:
            if choix and not any(c in nom for c in choix):
                continue
            if chemin not in originaux:
                originaux[chemin] = open(chemin).read()
            texte = originaux[chemin]
            assert texte.count(avant) == 1, nom
            open(chemin, "w").write(texte.replace(avant, apres, 1))
            v = jouer()
            open(chemin, "w").write(texte)
            res.append(v)
            print("%-52s %s" % (nom, v), flush=True)
    finally:
        for chemin, texte in originaux.items():
            open(chemin, "w").write(texte)
        subprocess.run(["make", "-s", "-j4", "build/test/caster"], capture_output=True)
    sys.exit(0 if all(v.startswith("TUÉE") for v in res) else 1)


if __name__ == "__main__":
    principal()
