#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essai par mutation de src/acces/shacrypt.c : chaque règle de lecture est retirée à son tour,
# tests/test_auth doit alors échouer (« TUÉE »). À lancer depuis la racine du dépôt ; le fichier
# est toujours remis en état. Les règles « VG » se jouent sous valgrind. Usage : python3 -I outils/mutations-shacrypt.py
# Une mutation n'est « TUÉE » que si l'essai lui-même échoue : une compilation impossible ou un
# outil absent (valgrind) est une ERREUR du script, jamais une mutation tuée.
import shutil, subprocess, sys
if shutil.which("valgrind") is None:
    sys.exit("mutations : valgrind absent (règles « VG »)")
p='src/acces/shacrypt.c'
orig=open(p).read()
M=[("tours bornes", "if (t < SHACRYPT_TOURS_MIN || t > SHACRYPT_TOURS_MAX) {", "if (false) {"),
   ("tours minimum seul", "if (t < SHACRYPT_TOURS_MIN || t > SHACRYPT_TOURS_MAX) {", "if (t > SHACRYPT_TOURS_MAX) {"),
   ("tours maximum seul", "if (t < SHACRYPT_TOURS_MIN || t > SHACRYPT_TOURS_MAX) {", "if (t < SHACRYPT_TOURS_MIN) {"),
   ("zéro en tête", "if (i < longueur && texte[i] == '0') {", "if (false) {"),
   ("trop de chiffres", "if (++chiffres > 9) {", "if (++chiffres > 99) {"),
   ("sel > 16", "sel > SHACRYPT_SEL_MAX ||", "sel > 32 ||"),
   ("sel vide", "if (sel == 0 ||", "if ("),
   ("longueur condensé", "if (longueur - i != condense) {", "if (longueur - i < condense) {"),
   ("alphabet", "if (!est_alphabet(texte[i])) {", "if (!est_alphabet(texte[i]) && false) {"),
   ("mot de passe max", "if (longueur > SHACRYPT_MOT_DE_PASSE_MAX ||", "if (longueur > 4096 ||"),
   # Vue seulement sous valgrind (octets non écrits lus si libcrypto échoue) : « VG » en tête.
   ("VG A mis à zéro", "unsigned char a[CONDENSE_MAX] = {};", "unsigned char a[CONDENSE_MAX];"),
]
res=[]
try:
    for nom,a,b in M:
        assert a in orig, nom
        s=orig.replace(a,b,1)
        if nom=="mot de passe max":
            s=s.replace("unsigned char p[SHACRYPT_MOT_DE_PASSE_MAX > 0 ? SHACRYPT_MOT_DE_PASSE_MAX : 1];","unsigned char p[4096];")
        open(p,'w').write(s)
        lanceur = "valgrind -q --error-exitcode=1 " if nom.startswith("VG ") else ""
        c=subprocess.run(["make", "-s", "build/test/test_auth"], capture_output=True, text=True)
        if c.returncode != 0:
            res.append("%-22s ERREUR (compilation impossible) %s" % (nom, c.stderr[-200:]))
            continue
        r=subprocess.run(lanceur.split() + ["./build/test/test_auth"], capture_output=True, text=True)
        last=[l for l in r.stdout.splitlines() if "essai(s)" in l]
        # Lancé sans shell : un programme absent lève une exception (arrêt du script), il ne
        # peut pas passer pour un échec de l'essai.
        etat = "TUÉE" if r.returncode != 0 else "SURVIT"
        res.append("%-22s %s  %s" % (nom, etat, last[-1] if last else r.stderr[-200:]))
finally:
    open(p,'w').write(orig)
print("\n".join(res))
subprocess.run(["make", "-s", "build/test/test_auth"], capture_output=True)
sys.exit(0 if all(" TUÉE " in r for r in res) else 1)
