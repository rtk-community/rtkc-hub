#!/usr/bin/env python3
"""Outil de mutation pour le code C de vbs-plus (écrit ici, aucun outil extérieur).

  python3 outils/mutation.py FICHIER.c ESSAI [ESSAI…] [--nombre N] [--graine G] [--taches T] [--memoire MO]
                             [--journal FICHIER] [--rejouer JOURNAL] [--asan]

Il change une chose à la fois dans FICHIER.c (un opérateur de comparaison, un « et » en « ou », un plus en moins,
un vrai en faux…), recompile ce seul fichier, relie les essais nommés (tests/t_….c) et les rejoue. Un mutant
est **tué** si un essai échoue ou ne finit pas ; il **survit** si tous passent : les essais ne voient alors pas
cette ligne. Les mutants qui ne compilent pas ne comptent pas. Il faut avoir fait « make » avant (gcc-14).

Sortie : le nombre de mutants tués, survivants et non compilables, puis la liste des survivants (ligne, avant,
après). Le tirage des mutants est fixé par la graine : le même appel rend la même liste.

Un mutant peut faire écrire ou allouer sans fin l'essai qu'il dérègle. Les essais mutés tournent donc sans que
leur sortie soit gardée, et sous une limite de mémoire (--memoire, 3 000 Mo par défaut) : un essai qui la dépasse
échoue, le mutant est tué. Avec --journal, chaque mutant jugé est écrit aussitôt dans FICHIER ; relancée avec le
même fichier, la passe ne rejoue pas les mutants déjà jugés (reprise après une interruption).

--rejouer JOURNAL : au lieu de tirer des mutants, rejoue les seuls survivants notés dans JOURNAL (après avoir
ajouté des essais, par exemple). --asan : compile et relie avec clang-18, ASan et UBSan, sur les objets de
build/asan (« make asan » d'abord) : un mutant qui ne fait que lire ou écrire hors d'un tableau y est tué. Sous
ASan, pas de limite de mémoire (ASan réserve un très grand espace d'adresses) : garder une garde extérieure.
"""
import concurrent.futures, os, random, re, resource, shutil, subprocess, sys, tempfile, threading, time

CC = "gcc-14"
DRAPEAUX = "-std=c23 -O1 -ffp-contract=off -w -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include".split()
BUILD = "build/gcc-14"
REMPLACEMENTS = [(" <= ", " < "), (" < ", " <= "), (" >= ", " > "), (" > ", " >= "), (" == ", " != "), (" != ", " == "), (" && ", " || "), (" || ", " && "),
                 (" + ", " - "), (" - ", " + "), (" * ", " / "), (" / ", " * "), ("true", "false"), ("false", "true"), (" += ", " -= "), (" -= ", " += ")]


def sites(texte):
    """(position, avant, après) pour chaque endroit mutable, hors commentaires, chaînes et lignes de préprocesseur."""
    masque = list(texte)
    i, n = 0, len(texte)
    while i < n:
        if texte.startswith("/*", i):
            j = texte.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if masque[k] != "\n":
                    masque[k] = "\0"
            i = j
        elif texte.startswith("//", i):
            j = texte.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                masque[k] = "\0"
            i = j
        elif texte[i] == '"' or texte[i] == "'":
            q = texte[i]
            j = i + 1
            while j < n and texte[j] != q:
                j += 2 if texte[j] == "\\" else 1
            for k in range(i, min(j + 1, n)):
                masque[k] = "\0"
            i = j + 1
        else:
            i += 1
    masque = "".join(masque)
    lignes_pp = set()
    pos = 0
    for ligne in masque.split("\n"):
        if ligne.lstrip().startswith("#"):
            lignes_pp.add(pos)
        pos += len(ligne) + 1
    debut_ligne = [0]
    for m in re.finditer("\n", texte):
        debut_ligne.append(m.end())
    res = []
    for avant, apres in REMPLACEMENTS:
        motif = re.escape(avant) if avant.startswith(" ") else r"\b" + avant + r"\b"
        for m in re.finditer(motif, masque):
            d = max(x for x in debut_ligne if x <= m.start())
            if d in lignes_pp:
                continue
            res.append((m.start(), avant, apres))
    res.sort()
    return res


MEMOIRE_MO = 3000
ASAN = False
JOURNAL = None
VERROU = threading.Lock()


def limiter():
    if ASAN:
        return
    octets = MEMOIRE_MO * 1024 * 1024
    resource.setrlimit(resource.RLIMIT_AS, (octets, octets))


def noter(etat, pos, ligne, avant, apres):
    if JOURNAL:
        with VERROU, open(JOURNAL, "a", encoding="utf-8") as f:
            f.write("%s;%d;%d;%s;%s\n" % (etat, pos, ligne, avant.strip(), apres.strip()))


def essayer(args):
    r = essayer_un(args)
    noter(r[0], args[2][0], r[1], r[2], r[3])
    return r


def essayer_un(args):
    fichier, texte, site, essais, objets, delai, objets_essais = args
    pos, avant, apres = site
    mutant = texte[:pos] + apres + texte[pos + len(avant):]
    ligne = texte.count("\n", 0, pos) + 1
    with tempfile.TemporaryDirectory(prefix="mutant-") as d:
        src = os.path.join(d, os.path.basename(fichier))
        open(src, "w", encoding="utf-8").write(mutant)
        obj = os.path.join(d, "m.o")
        if subprocess.run([CC] + DRAPEAUX + ["-c", src, "-o", obj], capture_output=True).returncode != 0:
            return ("non compilable", ligne, avant, apres)
        for e in essais:
            exe = os.path.join(d, e)
            lien = [CC] + (["-fsanitize=address,undefined"] if ASAN else []) + [objets_essais[e], obj] + objets + [os.path.join(BUILD, "base", x) for x in ("libgnss_vrs.a", "libgnss_engine.a", "libgnss_codec.a")] + ["-lm", "-o", exe]
            if subprocess.run(lien, capture_output=True).returncode != 0:
                return ("non compilable", ligne, avant, apres)
            try:
                if subprocess.run([exe], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=delai, preexec_fn=limiter).returncode != 0:
                    return ("tué", ligne, avant, apres)
            except subprocess.TimeoutExpired:
                return ("tué", ligne, avant, apres)
    return ("survivant", ligne, avant, apres)


def main():
    a = sys.argv[1:]
    global MEMOIRE_MO, JOURNAL, ASAN, CC, DRAPEAUX, BUILD
    nombre, graine, taches = 100, 1, 4
    rejouer = None
    if "--asan" in a:
        a.remove("--asan")
        ASAN = True
        CC = "clang-18"
        DRAPEAUX = [d for d in DRAPEAUX if d != "-O1"] + ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        BUILD = "build/asan"
    if "--rejouer" in a:
        i = a.index("--rejouer")
        rejouer = a[i + 1]
        del a[i:i + 2]
    if "--journal" in a:
        i = a.index("--journal")
        JOURNAL = a[i + 1]
        del a[i:i + 2]
    for opt in ("--nombre", "--graine", "--taches", "--memoire"):
        if opt in a:
            i = a.index(opt)
            v = int(a[i + 1])
            del a[i:i + 2]
            if opt == "--nombre":
                nombre = v
            elif opt == "--graine":
                graine = v
            elif opt == "--memoire":
                MEMOIRE_MO = v
            else:
                taches = v
    if len(a) < 2:
        print(__doc__)
        return 2
    fichier, essais = a[0], a[1:]
    texte = open(fichier, encoding="utf-8").read()
    base = os.path.splitext(os.path.basename(fichier))[0]
    objets = sorted(os.path.join(BUILD, "obj", o) for o in os.listdir(os.path.join(BUILD, "obj")) if o.endswith(".o") and not o.startswith("t_") and o not in (base + ".o", "vp_banc.o"))
    # Les essais sont compilés une fois (make ne garde pas leurs objets).
    dossier_essais = tempfile.mkdtemp(prefix="mutation-essais-")
    objets_essais = {}
    for e in essais:
        objets_essais[e] = os.path.join(dossier_essais, e + ".o")
        c = subprocess.run([CC] + DRAPEAUX + ["-c", os.path.join("tests", e + ".c"), "-o", objets_essais[e]], capture_output=True, text=True)
        if c.returncode != 0:
            print("l'essai %s ne compile pas :\n%s" % (e, c.stderr[-800:]))
            return 1
    # Durée de référence des essais (non mutés) : un mutant qui dure trois fois plus est tenu pour tué.
    t0 = time.time()
    for e in essais:
        if subprocess.run([os.path.join(BUILD, e)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, preexec_fn=limiter).returncode != 0:
            print("l'essai %s échoue sans mutation (limite de mémoire : %d Mo) : rien à mesurer" % (e, MEMOIRE_MO))
            return 1
    delai = max(30.0, 3.0 * (time.time() - t0))
    tous = sites(texte)
    random.Random(graine).shuffle(tous)
    choisis = sorted(tous[:nombre])
    if rejouer:
        positions = set()
        for l in open(rejouer, encoding="utf-8"):
            c = l.rstrip("\n").split(";")
            if len(c) == 5 and c[0] == "survivant":
                positions.add(int(c[1]))
        choisis = sorted(x for x in tous if x[0] in positions)
        if len(choisis) != len(positions):
            print("%s ne correspond plus au fichier : %d survivants notés, %d retrouvés" % (rejouer, len(positions), len(choisis)))
            return 1
    # Reprise : les mutants déjà jugés dans le journal ne sont pas rejoués.
    deja = {}
    if JOURNAL and os.path.exists(JOURNAL):
        for l in open(JOURNAL, encoding="utf-8"):
            c = l.rstrip("\n").split(";")
            if len(c) == 5:
                deja[int(c[1])] = (c[0], int(c[2]), c[3], c[4])
    a_faire = [s for s in choisis if s[0] not in deja]
    with concurrent.futures.ThreadPoolExecutor(max_workers=taches) as ex:
        faits = list(ex.map(essayer, [(fichier, texte, s, essais, objets, delai, objets_essais) for s in a_faire]))
    res = [deja[s[0]] for s in choisis if s[0] in deja] + faits
    if deja:
        print("reprise : %d mutants déjà jugés dans %s, %d joués maintenant" % (len(choisis) - len(a_faire), JOURNAL, len(a_faire)))
    shutil.rmtree(dossier_essais, ignore_errors=True)
    tues = sum(1 for r in res if r[0] == "tué")
    surv = [r for r in res if r[0] == "survivant"]
    nc = sum(1 for r in res if r[0] == "non compilable")
    utiles = tues + len(surv)
    print("%s : %d endroits mutables, %d tirés (graine %d) ; %d tués, %d survivants, %d non compilables ; score %.0f %%" % (
        fichier, len(tous), len(choisis), graine, tues, len(surv), nc, 100.0 * tues / utiles if utiles else 0.0))
    for _, ligne, avant, apres in surv:
        print("  survivant, ligne %d : « %s » devenu « %s »" % (ligne, avant.strip(), apres.strip()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
