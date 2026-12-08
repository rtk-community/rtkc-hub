#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais rouges des preuves en boîte noire (tests/preuves/CRITERES.md, « Défauts provoqués »).

Pour chaque défaut de la liste : une copie d'un seul fichier de src/ reçoit le défaut (le dépôt
n'est jamais modifié), un caster est construit avec elle, et la preuve du point est jouée contre
lui. Elle doit échouer, sur le critère nommé : « ROUGE ». Un défaut que la preuve ne voit pas
(« NON VU ») fait échouer cet outil. Lancé par `make preuves-rouge`, qui donne le compilateur et
les options de la variante « test » du Makefile :

    python3 -I tests/preuves/rouge.py --cc CC --cflags "…" --modules "src/…c …" --objets "…" \
        --libs "…" --sortie build/preuves [NOM…]        (sans NOM : tous les défauts)
"""
import argparse
import concurrent.futures
import os
import re
import shlex
import subprocess
import sys

ICI = os.path.dirname(os.path.abspath(__file__))

# (nom, preuve, critère attendu, [(fichier, texte d'origine, texte du défaut)…]). Critère None : défaut
# attendu « SANS EFFET » (la preuve reste verte), gardé pour que le constat se rejoue.
DEFAUTS = [
    ("R-TLS-1", "tls", None, [("src/net/tls.c",
      "\tint v = version_min == TLS_VERSION_1_3 ? TLS1_3_VERSION : TLS1_2_VERSION;",
      "\tint v = version_min == TLS_VERSION_1_3 ? TLS1_3_VERSION : TLS1_VERSION;")]),
    ("R-TLS-1b", "tls", "T4", [("src/net/tls.c",
      "\tint v = version_min == TLS_VERSION_1_3 ? TLS1_3_VERSION : TLS1_2_VERSION;",
      "\tint v = version_min == TLS_VERSION_1_3 ? TLS1_3_VERSION : TLS1_VERSION;"),
     ("src/net/tls.c",
      "\tif (SSL_CTX_set_cipher_list(ctx, TLS_SUITES_12) != 1) {",
      "\tif (SSL_CTX_set_cipher_list(ctx, \"ALL:@SECLEVEL=0\") != 1) {")]),
    ("R-TLS-2", "tls", "T6", [("src/net/tls.c",
      "\tif (SSL_CTX_set_cipher_list(ctx, TLS_SUITES_12) != 1) {",
      "\tif (SSL_CTX_set_cipher_list(ctx, \"ALL:@SECLEVEL=0\") != 1) {")]),
    ("R-TLS-3", "tls", "T9", [("src/ntrip/service.c",
      "\tSSL_CTX_free(e->tls);\n\te->tls = ctx;\n\treturn true;",
      "\tSSL_CTX_free(ctx);\n\treturn true;")]),
    ("R-TLS-4", "tls", "T8", [("src/net/tls.c",
      "\tint v = version_min == TLS_VERSION_1_3 ? TLS1_3_VERSION : TLS1_2_VERSION;",
      "\tint v = TLS1_2_VERSION;\n\t(void)version_min;")]),
    ("R-PRX-1", "proxy", "P5", [("src/amont/amont.c",
      "\t\tif (ckd_mul(&a, a, (int64_t)2)) {",
      "\t\tif (ckd_mul(&a, a, (int64_t)1)) {")]),
    ("R-PRX-2", "proxy", "P3", [("src/ntrip/amont.c",
      "\tif (!c->src->chunked) {\n\t\tbase_relayer(c->service, c, o, n);",
      "\tif (true) {\n\t\tbase_relayer(c->service, c, o, n);")]),
    ("R-PRX-3", "proxy", "P8", [("src/amont/amont.c",
      "\t} else if (st.st_uid != geteuid() || ((st.st_mode & 07777) != 0600 && (st.st_mode & 07777) != 0400)) {",
      "\t} else if (st.st_uid != geteuid()) {")]),
    ("R-SYN-1", "synchro", "S3", [("src/ntrip/api.c",
      "\t\trepondre(c, 401, false); // synchronisation entre nœuds",
      "\t\trepondre(c, 200, false); // synchronisation entre nœuds")]),
    ("R-GLF-1", "gelf", "G2", [("src/evt/gelf.c",
      "poser(g, \"version\", json_string(\"1.1\"))",
      "poser(g, \"version\", json_string(\"1.0\"))")]),
    ("R-GLF-2", "gelf", "G3", [("src/evt/gelf.c",
      "\tif (strcmp(type, \"acces.refus\") == 0 || strcmp(type, \"acces.ban\") == 0) {",
      "\tif (strcmp(type, \"acces.ban\") == 0) {")]),
    ("R-GLF-3", "gelf", "G4", [("src/ntrip/evenements.c",
      "\tevt_adresse_texte(a, t, sizeof t);\n\tif (v->hmac_pret) {",
      "\tevt_adresse_texte(a, t, sizeof t);\n\tif (snprintf(hex, EVT_HEX + 1, \"%s\", t) > 0) {\n\t\treturn;\n\t}\n\tif (v->hmac_pret) {")]),
    ("R-GLF-3b", "gelf", "G7", [("src/ntrip/evenements.c",
      "\tevt_adresse_texte(a, t, sizeof t);\n\tif (v->hmac_pret) {",
      "\tevt_adresse_texte(a, t, sizeof t);\n\tif (snprintf(hex, EVT_HEX + 1, \"%s\", t) > 0) {\n\t\treturn;\n\t}\n\tif (v->hmac_pret) {"),
     ("src/evt/evt.c",
      "\t    strlen(heure) != EVT_HEURE_TAILLE - 1 || (e->adresse != nullptr && !hex64(e->adresse)) ||",
      "\t    strlen(heure) != EVT_HEURE_TAILLE - 1 ||")]),
    ("R-RTC-1", "rtcm", "C3", [("src/rtcm/msm.c",
      "\t\tecrire(&e, champ_signe(arrondi(v, 32), 15, v == -(INT32_C(1) << 19)), 15);",
      "\t\tecrire(&e, champ_signe(v / 32, 15, v == -(INT32_C(1) << 19)), 15);")]),
    ("R-RTC-2", "rtcm", "C5", [("src/rtcm/msm.c",
      "\treturn (uint32_t)(v < 1 ? 1 : v > 63 ? 63 : v);",
      "\treturn (uint32_t)(v < 1 ? 1 : v) & 63U;")]),
    ("R-RTC-3", "rtcm", "C9", [("src/rtcm/filtre.c",
      "\tif (a != RTCM_PASSER && p->genre == RTCM_TRAME_CRC_FAUX) {",
      "\tif (a != RTCM_PASSER && p->genre == RTCM_TRAME_CRC_FAUX && false) {")]),
    ("R-RTC-4", "rtcm", "C1", [("src/rtcm/msm.c",
      "\tecrire(&e, type - 3, 12);",
      "\tecrire(&e, type, 12);")]),
    ("R-QTA-1", "quotas", "Q1", [("src/ntrip/connexion.c",
      "\tbool depasse = q >= 0 && n > (uint32_t)q && !service_exemptee(s, &a);\n\tchar t[ADRESSE_TEXTE_MAX];",
      "\tbool depasse = q >= 0 && n > (uint32_t)q + 1 && !service_exemptee(s, &a);\n\tchar t[ADRESSE_TEXTE_MAX];")]),
    ("R-QTA-2", "quotas", "Q2", [("src/ntrip/connexion.c",
      "\tif (c->quota_compte) {\n\t\tquota_rendre(s, &c->client);\n\t}\n\tif (c->precedente != nullptr) {",
      "\tif (c->precedente != nullptr) {")]),
    ("R-QTA-3", "quotas", "Q4", [("src/acces/blocklist.c",
      "\t\t    (meilleure == nullptr || r->longueur >= meilleure->longueur)) {",
      "\t\t    meilleure == nullptr) {")]),
    ("R-IP6-1", "ipv6", "I5", [("src/acces/blocklist.c",
      "\t\tif (r->famille == famille && dans_prefixe(r, adresse) &&",
      "\t\tif (r->famille == famille && famille == AF_INET && dans_prefixe(r, adresse) &&")]),
    ("R-IP6-2", "ipv6", "I1", [("src/ntrip/service.c",
      "\tevutil_socket_t fd = socket(a.famille, SOCK_STREAM, 0);",
      "\tevutil_socket_t fd = socket(a.famille == AF_INET6 ? -1 : a.famille, SOCK_STREAM, 0);"),
     ("src/ntrip/service.c",
      "\t\tnouvelles[k] = ouvrir_ecoute(s, &cfg->listen[k]);\n\t\tn += nouvelles[k] != nullptr;\n"
      "\t\tok = ok && nouvelles[k] != nullptr;",
      "\t\tnouvelles[k] = ouvrir_ecoute(s, &cfg->listen[k]);\n\t\tn += nouvelles[k] != nullptr;")]),
]


def executer(commande):
    r = subprocess.run(commande, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        print("échec : %s\n%s" % (" ".join(commande), r.stdout.decode("utf-8", "replace")[-3000:]))
        sys.exit(2)


def objet(sortie, source):
    return os.path.join(sortie, "obj", source.replace("/", "_")[:-2] + ".o")


def principal():
    p = argparse.ArgumentParser()
    for o in ("--cc", "--cflags", "--modules", "--objets", "--libs", "--sortie"):
        p.add_argument(o, required=True)
    p.add_argument("--port", default=os.environ.get("CASTER_PREUVES_PORT", "24500"))
    p.add_argument("noms", nargs="*")
    a = p.parse_args()
    cc, cflags, modules = shlex.split(a.cc), shlex.split(a.cflags), a.modules.split()
    inconnus = [n for n in a.noms if n not in [d[0] for d in DEFAUTS]]
    if inconnus:
        print("défaut inconnu : %s" % " ".join(inconnus))
        sys.exit(2)
    choisis = [d for d in DEFAUTS if not a.noms or d[0] in a.noms]
    os.makedirs(os.path.join(a.sortie, "obj"), exist_ok=True)

    # Objets du caster tel qu'il est, une fois ; chaque défaut ne recompile que son fichier.
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 2) as fils:
        list(fils.map(lambda m: executer(cc + cflags + ["-c", m, "-o", objet(a.sortie, m)]), modules))

    env = dict(os.environ, CASTER_PREUVES_PORT=a.port)
    non_vus, non_joues = [], []
    for nom, preuve, critere, retouches in choisis:
        dossier = os.path.join(a.sortie, "defauts", nom)
        os.makedirs(dossier, exist_ok=True)
        textes = {}
        for fichier, origine, defaut in retouches:
            if fichier not in textes:
                with open(fichier, encoding="utf-8") as f:
                    textes[fichier] = f.read()
            if textes[fichier].count(origine) != 1 or fichier not in modules:
                print("%s : la ligne d'origine n'est pas trouvée une seule fois dans %s (outil à mettre à jour)" % (nom, fichier))
                sys.exit(2)
            textes[fichier] = textes[fichier].replace(origine, defaut)
        objets = []
        for k, (fichier, texte) in enumerate(textes.items()):
            copie = os.path.join(dossier, os.path.basename(fichier))
            with open(copie, "w", encoding="utf-8") as f:
                f.write(texte)
            objets.append(os.path.join(dossier, "defaut%d.o" % k))
            executer(cc + cflags + ["-iquote", os.path.dirname(fichier), "-c", copie, "-o", objets[-1]])
        binaire = os.path.join(dossier, "caster")
        executer(cc + cflags + objets + [objet(a.sortie, m) for m in modules if m not in textes]
                 + a.objets.split() + shlex.split(a.libs) + ["-o", binaire])
        r = subprocess.run([sys.executable, "-I", os.path.join(ICI, preuve + ".py"), binaire], env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        sortie = r.stdout.decode("utf-8", "replace")
        with open(os.path.join(dossier, "preuve.txt"), "w", encoding="utf-8") as f:
            f.write(sortie)
        m = re.search(r"^CRITERES_EN_ECHEC: (.*)$", sortie, re.M)
        en_echec = m.group(1).split() if m else []
        if r.returncode == 77:
            non_joues.append(nom)
            print("%s (%s) : NON JOUÉ (la preuve n'a pas pu tourner sur cette machine)" % (nom, preuve), flush=True)
        elif critere is None and r.returncode == 0:
            print("%s (%s) : SANS EFFET, comme attendu (la preuve reste verte : CRITERES.md)" % (nom, preuve), flush=True)
        elif critere is not None and r.returncode == 1 and critere in en_echec and "essai interrompu" not in sortie:
            print("%s (%s) : ROUGE, critère attendu %s en échec (en échec : %s)" % (nom, preuve, critere, " ".join(en_echec)),
                  flush=True)
        else:
            non_vus.append(nom)
            print("%s (%s) : NON VU, critère attendu %s ; code %d, en échec : %s"
                  % (nom, preuve, critere or "aucun (sans effet)", r.returncode, " ".join(en_echec) or "?"), flush=True)
    print("essais rouges : %d défaut(s), %d conforme(s) à l'attendu, %d non vu(s), %d non joué(s)"
          % (len(choisis), len(choisis) - len(non_vus) - len(non_joues), len(non_vus), len(non_joues)))
    if non_joues and os.environ.get("CI"):
        print("essais rouges : une preuve non jouée est un échec en CI")
        sys.exit(1)
    sys.exit(1 if non_vus else 0)


if __name__ == "__main__":
    principal()
