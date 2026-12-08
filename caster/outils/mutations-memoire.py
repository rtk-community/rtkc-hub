#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essai par mutation de l'effacement des secrets reçus (ligne SOURCE, Authorization) : chaque
# effacement est retiré à son tour, puis tests/service.py est joué sur les variantes demandées
# (test : gcc ; asan : clang + ASan ; valgrind : variante test sous valgrind). Pour chacune, on
# note si l'essai « secrets effacés de la mémoire du caster » échoue (« TUÉE ») et quels restes il
# a trouvés. Un effacement doublé par un autre (le même bloc effacé deux fois) survit : c'est
# attendu, et dit. Les fichiers sont toujours remis en état.
#
# Code de sortie 1 (ÉCHEC) si : une compilation est impossible ; un outil manque (valgrind pour
# la variante valgrind) ; l'essai ne peut pas lire la mémoire (« NON ESSAYÉE ») ou finit mal
# sans dire pourquoi ; la référence (rien de retiré) ne passe pas ; une mutation survit alors
# que sa survie n'est pas admise (SURVIE_ADMISE ci-dessous, raisons écrites) ; une mutation
# survivante fait échouer un autre essai (à examiner).
#
# Usage, depuis la racine du dépôt : python3 -I outils/mutations-memoire.py [test] [asan] [valgrind]
import os
import re
import shutil
import subprocess
import sys

M = [
    ("aucune (référence : l'essai doit passer)", "src/http/requete.c"),
    ("requete : Authorization remplacée ou libérée (liberer_secret)", "src/http/requete.c",
     "\t\tOPENSSL_cleanse(*p, n);\n", "\t\t(void)n;\n"),
    ("requete : ligne de requête (effacer)", "src/http/requete.c",
     "\t\tOPENSSL_cleanse(r->ligne, r->longueur_ligne + 1); // « SOURCE motdepasse /M »\n", ""),
    ("requete : Authorization (effacer)", "src/http/requete.c",
     "\t\tOPENSSL_cleanse(r->authorization, r->longueur_authorization);\n\t}\n}", "\t}\n}"),
    ("requete : base64 décodé", "src/http/requete.c", "\tOPENSSL_cleanse(d, taille_d);\n", ""),
    ("requete : pile du décodage base64", "src/http/requete.c",
     "\tOPENSSL_cleanse(v, sizeof v);\n\tOPENSSL_cleanse(&bloc, sizeof bloc);\n", ""),
    ("requete : mot de passe décodé", "src/http/requete.c",
     "\t\tOPENSSL_cleanse(mot_de_passe, longueur_mdp);\n", "\t\t(void)longueur_mdp;\n"),
    ("requete : Authorization, les deux effacements", "src/http/requete.c",
     "\t\tOPENSSL_cleanse(r->authorization, r->longueur_authorization);\n\t}\n}", "\t}\n}",
     "\t\tOPENSSL_cleanse(*p, n);\n", "\t\t(void)n;\n"),
    ("connexion : ligne dans le tampon de libevent", "src/ntrip/connexion.c",
     "\t\ttampon_effacer(e, n + longueur_fin);\n", ""),
    ("connexion : copie de la ligne lue", "src/ntrip/connexion.c",
     "\t\tenum suite_ligne suite = traiter_ligne(c, ligne, n);\n\t\tOPENSSL_cleanse(ligne, taille);\n",
     "\t\tenum suite_ligne suite = traiter_ligne(c, ligne, n);\n"),
    ("connexion : requête non lue à la fermeture", "src/ntrip/connexion.c",
     "\t\ttampon_vider(bufferevent_get_input(c->bev)); // une requête non lue peut porter un secret\n", ""),
    ("connexion : requête non lue, les deux effacements", "src/ntrip/connexion.c",
     "\t\ttampon_vider(bufferevent_get_input(c->bev)); // une requête non lue peut porter un secret\n", "",
     "\ttampon_vider(bufferevent_get_input(c->bev));\n\tevutil_socket_t fd", "\tevutil_socket_t fd"),
    ("connexion : octets jetés après la réponse", "src/ntrip/connexion.c",
     "\tOPENSSL_cleanse(poubelle, sizeof poubelle);\n", ""),
]

# Survies admises, par variante (tableau et raisons : docs/analyse-statique.md § 7) :
#  - « doublé » : le même bloc est effacé par un autre effacement, qui suffit ;
#  - pile du décodage base64 (quelques octets) : invisible pour cet essai, et pour tout autre
#    (non essayé) ; effacée quand même ;
#  - variante test (glibc) seulement : le bloc libéré est souvent réutilisé et réécrit avant la
#    lecture de la mémoire, le reste disparaît de lui-même ; ASan et valgrind gardent les blocs
#    libérés et le voient (tuée ou survivante selon le passage : les deux sont admis).
TOUTES = {"test", "asan", "valgrind"}
SURVIE_ADMISE = {
    "requete : Authorization (effacer)": TOUTES,
    "requete : pile du décodage base64": TOUTES,
    "connexion : requête non lue à la fermeture": TOUTES,
    "requete : ligne de requête (effacer)": {"test"},
    "requete : mot de passe décodé": {"test"},
    "connexion : ligne dans le tampon de libevent": {"test"},
    "connexion : requête non lue, les deux effacements": {"test"},
}
REFERENCE = M[0][0]

ASAN_ENV = {"ASAN_OPTIONS": "detect_leaks=1:exitcode=99:halt_on_error=1",
            "UBSAN_OPTIONS": "print_stacktrace=1:halt_on_error=1:exitcode=99"}
VALGRIND = ["valgrind", "-q", "--leak-check=full", "--show-leak-kinds=all", "--errors-for-leak-kinds=all",
            "--error-exitcode=99"]


def jouer(variante, port):
    env = dict(os.environ, CASTER_ESSAI_PORT=str(port))
    if variante == "asan":
        env.update(ASAN_ENV)
        cmd = ["python3", "-I", "tests/service.py", "build/asan/caster"]
    elif variante == "valgrind":
        cmd = ["python3", "-I", "tests/service.py", "build/test/caster"] + VALGRIND
    else:
        cmd = ["python3", "-I", "tests/service.py", "build/test/caster"]
    r = subprocess.run(cmd, env=env, capture_output=True, text=True)
    # Essai de la mémoire de l'instance « cœur », ou de l'instance « accès » (mots de passe faux
    # des rovers, dont un compte $2b$).
    m = re.search(r"ÉCHEC : (?:secrets effacés de la mémoire du caster \(restes trouvés : |accès : mots de passe"
                  r" faux d'un rover .*effacés de la mémoire \()(.*)\)", r.stdout)
    if m:
        return "TUÉE (%s)" % m.group(1)
    if "/proc/" in r.stdout and "illisible" in r.stdout:
        return "NON ESSAYÉE (mémoire illisible)"
    autres = [l for l in r.stdout.splitlines() if l.startswith("ÉCHEC")]
    if autres:
        return "SURVIT (autres échecs : %s)" % autres[:2]
    if r.returncode != 0:
        return "ERREUR (code %d, sans ÉCHEC : %s)" % (r.returncode, r.stderr[-200:])
    return "SURVIT"


def accepte(nom, variante, verdict):
    """Vrai si ce verdict est le résultat attendu de cette règle pour cette variante."""
    if nom == REFERENCE:
        return verdict == "SURVIT"
    if verdict.startswith("TUÉE"):
        return True
    return verdict == "SURVIT" and variante in SURVIE_ADMISE.get(nom, set())


def principal():
    variantes = sys.argv[1:] or ["test", "asan"]
    inconnues = [v for v in variantes if v not in TOUTES]
    if inconnues:
        sys.exit("mutations : variante inconnue : %s" % " ".join(inconnues))
    if "valgrind" in variantes and shutil.which("valgrind") is None:
        sys.exit("mutations : valgrind absent (variante valgrind)")
    cibles = sorted({"build/asan/caster" if v == "asan" else "build/test/caster" for v in variantes})
    originaux = {}
    res = []
    try:
        for nom, chemin, *paires in M:
            if chemin not in originaux:
                originaux[chemin] = open(chemin).read()
            texte = originaux[chemin]
            mute = texte
            for avant, apres in zip(paires[0::2], paires[1::2]):
                assert mute.count(avant) == 1, nom
                mute = mute.replace(avant, apres, 1)
            open(chemin, "w").write(mute)
            b = subprocess.run(["make", "-s", "-j2"] + cibles, capture_output=True, text=True)
            if b.returncode != 0:
                res.append((nom, {v: "COMPILATION IMPOSSIBLE " + b.stderr[-200:] for v in variantes}))
            else:
                res.append((nom, {v: jouer(v, 24300 + 10 * k) for k, v in enumerate(variantes)}))
            open(chemin, "w").write(texte)
            print("%-62s %s" % (nom, "  ".join("%s=%s" % kv for kv in res[-1][1].items())), flush=True)
    finally:
        for chemin, texte in originaux.items():
            open(chemin, "w").write(texte)
        subprocess.run(["make", "-s", "-j2"] + cibles, capture_output=True)
    rates = ["%s [%s] : %s" % (nom, v, verdict) for nom, d in res for v, verdict in d.items()
             if not accepte(nom, v, verdict)]
    if rates:
        print("mutations : ÉCHEC, résultat non attendu :")
        print("\n".join(rates))
        sys.exit(1)
    print("mutations : %d règle(s) x %d variante(s), résultats attendus" % (len(res), len(variantes)))


if __name__ == "__main__":
    principal()
