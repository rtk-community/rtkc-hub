#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essai par mutation de src/acces/xcrypt.c (yescrypt et bcrypt par libxcrypt) et de leur
# aiguillage dans shacrypt.c : chaque règle est retirée à son tour, tests/test_auth (ou
# test_comptes) doit alors échouer (« TUÉE »). Fichiers toujours remis en état. Non mutée :
# « strlen(r) == n » avant CRYPTO_memcmp (défense : pour un réglage donné, crypt_rn rend
# toujours une sortie de la longueur de l'empreinte ; mutation équivalente) ; l'alphabet du sel
# yescrypt (le calcul d'essai au coût minimal refuse les mêmes sels : mutation équivalente).
# Usage, depuis la racine du dépôt : python3 -I outils/mutations-xcrypt.py
# Une mutation n'est « TUÉE » que si un essai lui-même échoue : une compilation impossible est
# une ERREUR du script, jamais une mutation tuée.
import subprocess, sys
M = [
    ("bcrypt : coût minimal", "src/acces/xcrypt.c", "if (cout < XCRYPT_BCRYPT_COUT_MIN || cout > XCRYPT_BCRYPT_COUT_MAX) {",
     "if (cout > XCRYPT_BCRYPT_COUT_MAX) {"),
    ("bcrypt : coût maximal", "src/acces/xcrypt.c", "if (cout < XCRYPT_BCRYPT_COUT_MIN || cout > XCRYPT_BCRYPT_COUT_MAX) {",
     "if (cout < XCRYPT_BCRYPT_COUT_MIN) {"),
    ("bcrypt : longueur 60", "src/acces/xcrypt.c", "if (n != 60 || t[6] != '$'", "if (n < 60 || t[6] != '$'"),
    ("bcrypt : chiffres du coût", "src/acces/xcrypt.c", "t[4] < '0' || t[4] > '9' || t[5] < '0' || t[5] > '9'", "false"),
    ("bcrypt : alphabet", "src/acces/xcrypt.c", "\tif (!alphabet_seul(t + 7, 53)) {", "\tif (false) {"),
    ("yescrypt : N maximal", "src/acces/xcrypt.c", " || rn > XCRYPT_YESCRYPT_N_MAX", ""),
    ("yescrypt : r maximal", "src/acces/xcrypt.c", " || rr > XCRYPT_YESCRYPT_R_MAX", ""),
    ("yescrypt : saveur j seule", "src/acces/xcrypt.c", " || t[3] != 'j' || t[6] != '$') {", " || t[6] != '$') {"),
    ("yescrypt : trois paramètres", "src/acces/xcrypt.c", " || t[3] != 'j' || t[6] != '$') {", " || t[3] != 'j') {"),
    ("yescrypt : sel non vide", "src/acces/xcrypt.c", "fin_sel == nullptr || fin_sel == sel ||", "fin_sel == nullptr ||"),
    ("yescrypt : condensé de 43", "src/acces/xcrypt.c", "if (reste != 43 || !alphabet_seul(fin_sel + 1, reste)) {",
     "if (!alphabet_seul(fin_sel + 1, reste)) {"),
    ("yescrypt : alphabet du condensé", "src/acces/xcrypt.c", "if (reste != 43 || !alphabet_seul(fin_sel + 1, reste)) {",
     "if (reste != 43) {"),
    ("yescrypt : N non nul", "src/acces/xcrypt.c", "\tif (rn < 1) {", "\tif (false) {"),
    ("vérification : comparaison", "src/acces/xcrypt.c", "strlen(r) == n && CRYPTO_memcmp(r, e->texte, n) == 0",
     "strlen(r) == n"),
    ("vérification : mot de passe trop long", "src/acces/xcrypt.c",
     "longueur > SHACRYPT_MOT_DE_PASSE_MAX ||\n\t    memchr(mdp, '\\0', longueur) != nullptr) {",
     "memchr(mdp, '\\0', longueur) != nullptr) {"),
    ("vérification : octet nul", "src/acces/xcrypt.c",
     "longueur > SHACRYPT_MOT_DE_PASSE_MAX ||\n\t    memchr(mdp, '\\0', longueur) != nullptr) {",
     "longueur > SHACRYPT_MOT_DE_PASSE_MAX) {"),
    ("vérification : calcul compté", "src/acces/xcrypt.c", "\tshacrypt_compter_calcul();\n\tchar phrase", "\tchar phrase"),
    ("aiguillage : $2b$ lu", "src/acces/shacrypt.c",
     "if ((longueur >= 4 && memcmp(texte, \"$2b$\", 4) == 0) || (longueur >= 3 && memcmp(texte, \"$y$\", 3) == 0)) {",
     "if (longueur >= 3 && memcmp(texte, \"$y$\", 3) == 0) {"),
    ("aiguillage : vérification par libxcrypt", "src/acces/shacrypt.c",
     "\tif (e->algo == SHACRYPT_BCRYPT || e->algo == SHACRYPT_YESCRYPT) {\n\t\treturn xcrypt_verifier(e, mdp, longueur);",
     "\tif (false) {\n\t\treturn xcrypt_verifier(e, mdp, longueur);"),
    ("calcul SHA refusé pour libxcrypt", "src/acces/shacrypt.c",
     " ||\n\t    (modele->algo != SHACRYPT_SHA256 && modele->algo != SHACRYPT_SHA512)) {", ") {"),
]
res = []
orig = {}
try:
    for nom, p, a, b in M:
        if p not in orig:
            orig[p] = open(p).read()
        assert orig[p].count(a) == 1, nom
        open(p, "w").write(orig[p].replace(a, b, 1))
        c = subprocess.run(["make", "-s", "build/test/test_auth", "build/test/test_comptes"], capture_output=True,
                           text=True)
        if c.returncode != 0:
            etat = "ERREUR (compilation impossible) " + c.stderr[-200:]
        else:
            # Lancés sans shell : un programme absent lève une exception (arrêt du script).
            tue = any(subprocess.run([e], capture_output=True).returncode != 0
                      for e in ("./build/test/test_auth", "./build/test/test_comptes"))
            etat = "TUÉE" if tue else "SURVIT"
        open(p, "w").write(orig[p])
        res.append("%-42s %s" % (nom, etat))
        print(res[-1], flush=True)
finally:
    for p, t in orig.items():
        open(p, "w").write(t)
    subprocess.run(["make", "-s", "build/test/test_auth", "build/test/test_comptes"], capture_output=True)
sys.exit(0 if all(r.endswith(" TUÉE") for r in res) else 1)
