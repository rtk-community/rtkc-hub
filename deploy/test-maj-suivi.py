#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mise à jour du hub : ce qui l'interrompt, ce qui arrive pendant, et le suivi que Vigie en lit.

Les vrais deploy/update.sh, deploy/suivi-maj.*, deploy/restore.sh et deploy/host/rtkc-hub-host.sh
tournent dans un dossier jetable. docker, systemctl, systemd-inhibit, apt-get… sont des doublures :
rien n'est construit, et cette machine n'est jamais redémarrée. Aucun réseau. Environ 6 minutes."""
import datetime
import json
import os
import pathlib
import pty
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

DEPLOY = pathlib.Path(__file__).resolve().parent
T = pathlib.Path(tempfile.mkdtemp(prefix="rtkc-maj-"))
I, B = T / "inst", T / "b"
H, VERROU, SUIVI = I / "data/host", I / "backups/.maj.verrou", I / "data/host/maj-suivi.json"
FAIT = "-- PostgreSQL database dump complete\\n"
DOUBLURES = {
    "docker": r'''#!/usr/bin/env bash
echo "docker $*" >> "$ESSAI/appels"
pause() { sleep "$(cat "$ESSAI/pause")"; }
case "$*" in
  *pg_dump*) pause; printf -- '%s';;
  "compose build")
    for k in 1 2 3; do printf '#%%s [backoffice construction  %%s/12] RUN make mdp=secret\n' $k $k; pause; done
    if [ -e "$ESSAI/detache" ]; then (sleep 12 &); fi
    if [ -e "$ESSAI/fige" ]; then sleep 60; fi ;;
  "compose up -d --remove-orphans") pause; echo nouveau > "$ESSAI/service"; pause;;
  "compose ps -q backoffice") [ -e "$ESSAI/absent" ] || echo id-hub;;
  "compose ps -q caster") echo id-caster;;
  *State.Health*id-hub) pause; if [ -e "$ESSAI/malade" ]; then echo unhealthy; else echo healthy; fi;;
  *State.Health*id-caster) if [ -e "$ESSAI/caster-muet" ]; then echo starting; else echo healthy; fi;;
  "image prune -f") if [ -e "$ESSAI/nettoyage-pris" ]; then echo "a prune operation is already running" >&2; exit 1; fi;;
  "inspect --format {{.Image}} id-caster") echo sha256:ancienne;;
  *Config.Labels*id-caster) echo reglages1;;
  *Config.Image*id-caster) echo caster:local;;
  "image inspect"*caster:local) cat "$ESSAI/image";;
  "compose config --format json") echo '{"services":{"backoffice":{"image":"rtkc-hub/hub:local"}}}' ;;
  "compose config --hash caster") echo "caster $(cat "$ESSAI/reglages")";;
esac
exit 0
''' % FAIT,
    # « git fetch » ralenti : l'étape de récupération dure assez pour y être coupée.
    "git": r'''#!/bin/bash
case " $* " in *" fetch origin "*) sleep "$(cat "$ESSAI/pause")";; esac
exec "$VRAI_GIT" "$@"
''',
    "systemd-inhibit": r'''#!/bin/bash
if [ "$1" = --list ]; then [ -e "$ESSAI/sans-blocage" ] || echo "RTKC Hub 0 root 1 tail shutdown"; exit 0; fi
[ ! -e "$ESSAI/sans-blocage" ] || exit 1
echo "$$" > "$ESSAI/blocage"
while [[ "$1" == --* ]]; do shift; done
exec "$@"
''',
    # Mise en place des fichiers écrits, pas encore dite finie.
    "sync": '#!/bin/sh\nif [ -e "$ESSAI/gele-sync" ]; then : > "$ESSAI/au-milieu"; sleep 30; fi\n',
    "systemctl": '#!/bin/sh\necho "systemctl $*" >> "$ESSAI/appels"\n',
    "apt-get": '#!/bin/sh\necho "apt-get $*" >> "$ESSAI/appels"\n',
    "id": '#!/bin/sh\nif [ "$1" = -u ]; then echo 1000; else exec /usr/bin/id "$@"; fi\n',
    "hostname": "#!/bin/sh\necho 127.0.0.1\n",
    # Place toujours suffisante, quel que soit le disque de cette machine.
    "df": '#!/bin/sh\necho x\necho "/dev/x 1000000000 0 500000000 0% /"\n',
    **{nom: "#!/bin/sh\nexit 0\n" for nom in ("chown", "ip", "journalctl", "vcgencmd", "smartctl")},
}
ENV = {k: v for k, v in os.environ.items() if not k.startswith(("RTKC_", "SUDO_", "GIT_"))}
ENV.update(PATH="%s:%s" % (T / "bin", os.environ["PATH"]), ESSAI=str(T), HOME=str(T), HUB_DIR=str(I),
           VRAI_GIT=shutil.which("git"), RTKC_MAINTENANCE_DIR=str(T / "maintenance"),
           RTKC_MAJ_RUN=str(T / "run"), RTKC_MAJ_BATTEMENT="1", GIT_CONFIG_NOSYSTEM="1",
           **{"GIT_%s_%s" % (a, b): "essai@example.invalid" for a in ("AUTHOR", "COMMITTER") for b in ("NAME", "EMAIL")})
total = echecs = numero = 0


def verifier(vrai, quoi, detail=""):
    global total, echecs
    total += 1
    echecs += not vrai
    print(("ok    " if vrai else "ÉCHEC ") + quoi + ("" if vrai else "\n      %s" % (detail,)), flush=True)


def sh(commande, **k):
    return subprocess.run(["bash", "-c", commande], capture_output=True, text=True, env=ENV, cwd=T, **k)


def exiger(commande):
    r = sh("set -e\n" + commande)
    if r.returncode:
        sys.exit("préparation impossible : " + r.stderr)


def poser(nom, valeur=""):
    (T / nom).write_text(str(valeur))


def oter(nom):
    (T / nom).unlink()


def publier():
    """Un nouveau commit sur le dépôt d'origine ; appels et service remis à zéro."""
    global numero
    numero += 1
    exiger("cd '%s'; echo %d > NUMERO; git add -A; git commit -qm %d; git push -q origin main" % (B, numero, numero))
    poser("appels")
    poser("service", "ancien")


def lire(chemin):
    try:
        return json.loads(chemin.read_text())
    except (OSError, ValueError) as e:
        return {"etat": repr(e)}


def suivi():
    return lire(SUIVI)


def resultat():
    return lire(H / "action-result.json")


def appele(texte):
    return texte in (T / "appels").read_text()


def tete(ou):
    return sh("git -C '%s' rev-parse HEAD" % ou).stdout.strip()


def libre():
    return sh("flock -n '%s' true" % VERROU).returncode == 0


def personne():
    """Plus aucun programme de la mise à jour tuée : « git », qui ne tient pas le verrou, finit seul ce qu'il faisait."""
    for p in pathlib.Path("/proc").glob("[0-9]*/cwd"):
        try:
            if os.readlink(p) == str(I):
                return False
        except OSError:
            pass
    return True


def attendre(condition, delai=30):
    fin = time.monotonic() + delai
    while time.monotonic() < fin:
        if condition():
            return True
        time.sleep(0.05)
    return False


def a_l_etape(nom):
    def en_cours():
        # Entre deux lectures, le relevé terminé peut céder la place au début du suivant.
        s = suivi()
        return s.get("etape") == nom and s["etat"] == "en_cours"
    return en_cours


def lecture_coherente():
    # Deux publications successives, aucune n’est à l’étape attendue en cours.
    publications = iter(({"id": "avant", "etape": "verification", "etat": "reussie"},
                         {"id": "apres", "etape": None, "etat": "en_cours"}))
    with patch.dict(globals(), suivi=lambda: next(publications)):
        verifier(not a_l_etape("verification")(), "étape et état appartiennent au même relevé")
    with patch.dict(globals(), suivi=lambda: {"id": "apres", "etape": "verification", "etat": "en_cours"}):
        verifier(a_l_etape("verification")(), "la vraie étape en cours est reconnue")


def lancer(*args, **env):
    """update.sh, comme à la main en SSH."""
    with open(T / "sortie", "w") as s:
        return subprocess.Popen(["bash", "deploy/update.sh", *args], cwd=I, env={**ENV, **env}, stdout=s,
                                stderr=subprocess.STDOUT, start_new_session=True)


def sortie():
    return (T / "sortie").read_text()


def agent(attente=True):
    """Un passage du minuteur de l'hôte."""
    with open(T / "agent", "w") as s:
        p = subprocess.Popen(["bash", str(I / "deploy/host/rtkc-hub-host.sh")], env=ENV, stdout=s,
                             stderr=subprocess.STDOUT, start_new_session=True)
    if attente:
        p.wait(120)
    return p


def demander(action, ident=None):
    n = datetime.datetime.now(datetime.timezone.utc)
    ident = ident or n.strftime("%Y-%m-%dT%H:%M:%S.%fZ")
    (H / "request.json").write_text(json.dumps({
        "action": action, "id": ident, "requested_at": n.strftime("%Y-%m-%dT%H:%M:%SZ"), "requested_by": "essai",
        "not_after": (n + datetime.timedelta(minutes=10)).strftime("%Y-%m-%dT%H:%M:%SZ")}))
    return ident


def tuer(motif):
    """Seulement des programmes de cet essai : le motif contient toujours son dossier jetable."""
    assert str(T) in motif
    subprocess.run(["pkill", "-9", "-f", "--", motif], check=False)


def preparer():
    (T / "bin").mkdir()
    for nom, corps in DOUBLURES.items():
        (T / "bin" / nom).write_text(corps)
        (T / "bin" / nom).chmod(0o755)
    poser("pause", 0.3)
    poser("image", "sha256:ancienne")
    poser("reglages", "reglages1")
    exiger("""
git init -q -b main a; cp -R '%s' a/deploy; mkdir a/tiers; cp -R '%s/../tiers/vbsd' '%s/../tiers/ginan' a/tiers/; cd a
# Étapes qui écrivent hors du dossier : factices, pour ne jamais toucher à cette machine.
echo 'rtkc_poser_unite() { cat > /dev/null; }' > deploy/host/unites.sh
echo 'poser_wg_apply() { :; }' > deploy/host/wg-apply.sh
sed -i 's/seq 36/seq 1/' deploy/suivi-maj.sh   # attente de Vigie : 5 s au lieu de 3 min
printf 'data/\\nbackups/\\n.env\\n' > .gitignore
git add -A; git commit -qm A; cd ..
git clone -q --bare a origine.git; git clone -q origine.git inst; git clone -q origine.git b
printf 'HUB_LAN_ADDR=127.0.0.1\\nHUB_TLS_SANS=127.0.0.1\\n' > inst/.env
mkdir -p inst/data/antex inst/data/host; echo factice > inst/data/antex/igs20.atx
echo 2020-01-01T00:00:00Z > inst/data/host/agent-installed
printf -- '%s' | gzip > copie.sql.gz""" % (DEPLOY, DEPLOY, DEPLOY, FAIT))


def parcours_normal():
    print("== parcours normal, « déjà à jour »")
    publier()
    poser("pause", 0.8)
    p, vues = lancer("main"), []
    while p.poll() is None:
        s = suivi()
        vues.append(s.get("etape"))
        time.sleep(0.03)
    s = suivi()
    poser("pause", 0.3)
    verifier(p.returncode == 0 and s["etat"] == "reussie" and s["fin"] and s["rev"] == tete(I)[:12], "réussie, avec la révision", (p.returncode, s, sortie()))
    vues = [v for v in dict.fromkeys(vues) if v]
    verifier(vues == ["copie", "recuperation", "preparation", "construction", "redemarrage", "verification"], "toutes les étapes, dans l'ordre", vues)
    verifier(s["images"] == {"backoffice": ["compilation", 3, 12]} and s["caster"] == "reste", "étape de Docker lue ; le caster reste", s)
    verifier("secret" not in SUIVI.read_text() and SUIVI.stat().st_size < 4096 and s["action"] == "hub-update" and s["limite_s"] == 10800, "aucune ligne de construction dans le suivi", s)
    verifier("n'éteignez pas" in sortie() and "devrait être refusé" in sortie() and "RUN make" in sortie(), "à l'écran : l'avertissement et la construction", sortie())
    verifier(attendre(lambda: not pathlib.Path("/proc", (T / "blocage").read_text().strip()).exists(), 5), "le blocage de l'arrêt finit avec la mise à jour")
    copies = len(list((I / "backups").glob("*.sql.gz")))
    poser("appels")
    demander("hub-update")
    agent()
    s = suivi()
    verifier(resultat()["ok"] and s["etat"] == "deja_a_jour" and s["duree_precedente_s"], "rien à récupérer : déjà à jour", (s, resultat()))
    verifier(not appele("compose build") and not appele("compose up") and len(list((I / "backups").glob("*.sql.gz"))) == copies, "... ni construction, ni coupure, ni copie en trop")
    lancer("--reconstruire").wait()
    verifier(appele("compose build") and suivi()["etat"] == "reussie", "--reconstruire : construit quand même", suivi())
    publier()
    exiger("git -C '%s' pull -q" % I)
    lancer().wait()
    verifier(appele("compose build") and suivi()["etat"] == "reussie", "code récupéré à la main (git pull) : construit, jamais dit « déjà à jour »", suivi())
    for image, reglages, attendu in (("sha256:neuve", "reglages1", "remplace"), ("sha256:ancienne", "reglages2", "remplace"), ("sha256:ancienne", "", "inconnu")):
        poser("image", image)
        poser("reglages", reglages)
        publier()
        lancer().wait()
        verifier(suivi()["caster"] == attendu, "caster « %s » dit avant la coupure" % attendu, suivi())
    poser("reglages", "reglages1")


def refus_pendant():
    print("== autres actions pendant une mise à jour")
    publier()
    poser("pause", 8)
    p = lancer("main")
    attendre(a_l_etape("construction"), 60)
    for action in ("reboot", "prune", "upgrade", "hub-update"):
        demander(action)
        agent()
        r = resultat()
        verifier(r["action"] == action and r["ok"] is False and r.get("refus") == "maj_en_cours", "lancée en SSH, « %s » demandé dans Vigie : refusé" % action, r)
    r = subprocess.run(["bash", "deploy/restore.sh", str(T / "copie.sql.gz")], input="oui\n", capture_output=True, text=True, env=ENV, cwd=I)
    verifier(r.returncode == 75 and "refusée" in r.stderr, "restore.sh : refusée", r)
    verifier(not any(map(appele, ("systemctl reboot", "-y -q upgrade", "image prune", "psql"))), "rien de tout cela n'a été exécuté")
    poser("pause", 0.3)
    p.wait()
    verifier(p.returncode == 0 and suivi()["etat"] == "reussie", "la mise à jour va au bout", suivi())
    publier()
    poser("pause", 1)
    demander("hub-update")
    p = agent(False)
    attendre(a_l_etape("construction"))
    ident = demander("reboot")
    p.wait()
    r = resultat()
    verifier(r["ok"] and "« reboot » reçue pendant" in r["output"] and not appele("systemctl reboot"), "lancée depuis Vigie, redémarrage demandé entre-temps : refusé et dit", r)
    demander("reboot", ident)
    agent()
    verifier(not appele("systemctl reboot"), "la même demande réécrite par le conteneur : toujours refusée")
    demander("reboot")
    agent()
    verifier(appele("systemctl reboot") and resultat()["ok"], "redemandé après : exécuté", resultat())
    poser("pause", 0.3)


def verrous_git():
    """Verrous laissés par un git tué net."""
    return [*(I / ".git").glob("*.lock"), *(I / ".git/refs").rglob("*.lock")]


def redemarrer():
    """/run est vide et les verrous de git datent d'avant le démarrage, comme après une panne de courant."""
    shutil.rmtree(T / "run")
    for f in verrous_git():
        os.utime(f, (1e9, 1e9))


def coupures():
    print("== coupures")
    for etape in ("copie", "recuperation", "preparation", "construction", "redemarrage", "verification"):
        publier()
        poser("pause", 1.5)
        p = lancer("main")
        vue = attendre(a_l_etape(etape))
        p.kill()
        p.wait()
        dite = attendre(lambda: suivi()["etat"] == "interrompue", 8)
        s = suivi()
        poser("pause", 0.1)
        attendre(personne)
        attendre(libre)
        demander(s.get("action") or "?")
        agent()
        fin = suivi()
        # Même tuée pendant la vérification : le hub n'a pas encore répondu, tout est refait.
        verifier(vue and dite and s["etape"] == etape and fin["etat"] == "reussie" and tete(I) == tete(B)
                 and (T / "service").read_text().strip() == "nouveau", "kill -9 à « %s » : interrompue, puis reprise jusqu'au bout" % etape, (vue, s, fin, resultat()))
    poser("pause", 0.8)
    publier()
    p = lancer("main")
    attendre(a_l_etape("construction"))
    tuer("suivi-maj.py veiller %s" % H)
    tuer("tail -n .1 -f --pid=%d %s" % (p.pid, T))
    p.wait()
    verifier(p.returncode == 0 and suivi()["etat"] == "reussie", "affichage et témoin tués : la mise à jour finit, le suivi reste juste", suivi())
    publier()
    p = lancer("main")
    attendre(a_l_etape("construction"))
    tuer("suivi-maj.py veiller %s" % H)
    os.killpg(p.pid, signal.SIGKILL)
    p.wait()
    avant = suivi()
    redemarrer()
    attendre(libre)
    agent()
    s = suivi()
    verifier(avant["etat"] == "en_cours" and s["etat"] == "interrompue" and s["cause"] == "redemarrage" and s["etape"] == "construction"
             and s["action"] == "hub-update", "courant coupé (/run vide) : interrompue, étape et action gardées", (avant, s))
    for nom in ("index.lock", "packed-refs.lock", "refs/rtkc/maj-faite.lock"):
        publier()
        (I / ".git" / nom).write_text("")
        os.utime(I / ".git" / nom, (1e9, 1e9))
        p = lancer("main")
        p.wait()
        verifier(p.returncode == 0 and not verrous_git(), ".git/%s d'avant le démarrage : retiré" % nom, sortie())
    publier()
    (I / ".git/index.lock").write_text("")
    p = lancer("main")
    p.wait()
    verifier(p.returncode != 0 and suivi()["etape"] == "recuperation" and (I / ".git/index.lock").exists() and tete(I) != tete(B),
             ".git/index.lock récent (un git travaille peut-être) : gardé, la mise à jour échoue", (suivi(), sortie()))
    (I / ".git/index.lock").unlink()


def etat_git():
    return sh("git -C '%s' status --porcelain" % I).stdout, sh("git -C '%s' for-each-ref refs/rtkc/maj-cible" % I).stdout


def coupures_fichiers():
    print("== coupures pendant que git met en place les fichiers")
    # Un filtre git arrête la vraie récupération au milieu : AJOUT et DEBUT écrits, NUMERO et ZAJOUT pas encore.
    exiger("""cd '%s'; echo 'MILIEU filter=lent' > .gitattributes; echo 0 > DEBUT; echo 0 > MILIEU; echo 0 > PARTI; git add -A; git commit -qm filtre; git push -q origin main
git -C '%s' config filter.lent.smudge 'cat; if [ -e "$ESSAI/gele" ]; then : > "$ESSAI/au-milieu"; sleep 30; fi'""" % (B, I))
    lancer("main").wait()
    (I / "PERSO").write_text("à garder")
    exiger("cd '%s'; echo 1 > DEBUT; echo 1 > MILIEU; echo neuf > AJOUT; echo neuf > ZAJOUT; git rm -q PARTI; echo '# version suivante' >> deploy/update.sh" % B)
    for gel, quoi in (("gele", "au milieu"), ("gele-sync", "fichiers vidés juste après")):
        publier()
        poser(gel)
        p = lancer("main")
        vue = attendre((T / "au-milieu").exists)
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()
        oter(gel)
        oter("au-milieu")
        attendre(libre)
        shutil.rmtree(T / "run")  # redémarrage
        if gel == "gele":
            os.utime(I / ".git/index.lock", (1e9, 1e9))
        else:
            (I / "NUMERO").write_text("")
        sale = etat_git()
        poser("appels")
        agent()
        coupee = suivi()
        demander("hub-update")
        agent()
        verifier(vue and " M " in sale[0] and sale[1] and coupee["etat"] == "interrompue" and coupee["etape"] == "recuperation" and suivi()["etat"] == "reussie"
                 and tete(I) == tete(B) and etat_git() == ("?? PERSO\n", "") and (I / "PERSO").read_text() == "à garder" and appele("compose build"),
                 "coupure %s : reprise jusqu'au bout, fichiers justes" % quoi, (vue, sale, coupee, suivi(), etat_git(), resultat()))
    publier()
    (I / "NUMERO").write_text("changé sur place")
    lancer("main").wait()
    lancer("main").wait()
    verifier(suivi()["etat"] == "echec" and (I / "NUMERO").read_text() == "changé sur place" and not etat_git()[1], "fichier changé par l'exploitant : jamais écrasé", (suivi(), etat_git()))
    exiger("git -C '%s' checkout -q -- NUMERO" % I)
    exiger("cd '%s'; echo version > OCCUPE" % B)
    publier()
    (I / "OCCUPE").write_text("à l'exploitant")
    lancer("main").wait()
    lancer("main").wait()
    verifier(suivi()["etat"] == "echec" and (I / "OCCUPE").read_text() == "à l'exploitant" and not etat_git()[1], "fichier ajouté par l'exploitant : jamais effacé", (suivi(), etat_git()))
    (I / "OCCUPE").unlink()
    (I / "PERSO").unlink()


def terminal(ctrl_c=None):
    """update.sh dans un vrai terminal ; CTRL_C secondes après le début de la construction, ou terminal fermé."""
    publier()
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(I)
        os.execvpe("bash", ["bash", "deploy/update.sh", "main"], ENV)
    fin = time.monotonic() + 30
    while time.monotonic() < fin and not a_l_etape("construction")():
        if select.select([fd], [], [], 0.05)[0]:
            os.read(fd, 65536)
    if ctrl_c is None:
        os.close(fd)
    else:
        time.sleep(ctrl_c)
        os.write(fd, b"\x03")
    attendre(lambda: suivi()["etat"] != "en_cours")
    if ctrl_c is not None:
        os.close(fd)
    os.waitpid(pid, 0)


def arret_au_lancement():
    """La vraie borne(), un signal glissé juste après le lancement, puis juste après « p=$! »."""
    print("== arrêt demandé au moment même du lancement")
    for ligne in ('timeout -k 60 "$duree" "$@" &', "p=$!"):
        for signe in ("INT", "TERM"):
            texte = (DEPLOY / "suivi-maj.sh").read_text()
            assert texte.count("  %s\n" % ligne) == 1, ligne
            poser("borne.sh", texte.replace("  %s\n" % ligne, "  %s\n  kill -%s $$\n" % (ligne, signe)))
            t0 = time.monotonic()
            r = subprocess.run(["bash", "-c", "set -euo pipefail; exec 9> verrou-borne; . ./borne.sh; borne 1h sleep 20; echo suite"],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=ENV, cwd=T, timeout=60)
            rendu = attendre(lambda: sh("flock -n verrou-borne true").returncode == 0, 5)
            verifier(r.returncode == 130 and not r.stdout and rendu and time.monotonic() - t0 < 10,
                     "%s après « %s » : commande arrêtée, verrou rendu" % (signe, ligne), (r.returncode, r.stdout, rendu))


def terminal_et_durees():
    print("== terminal, durées")
    poser("pause", 0.6)
    terminal()
    verifier(suivi()["etat"] == "reussie", "terminal fermé : la mise à jour va au bout", suivi())
    for instant in (0.01, 0.9):
        terminal(instant)
        # Le « sleep » (0,6 s) de la doublure de docker peut rater l'arrêt, entre sa naissance et son lancement par
        # bash, et finir seul avec le verrou hérité : le verrou est attendu, il doit être rendu dans les 5 s.
        verifier(suivi()["etat"] == "echec" and attendre(libre, 5), "Ctrl-C voulu (%s s) : arrêtée, dite en échec, verrou rendu" % instant, suivi())
    publier()
    poser("fige")
    exiger("echo RTKC_MAJ_CONSTRUCTION_MAX=4s >> '%s/.env'" % I)
    demander("hub-update")
    t0 = time.monotonic()
    agent()
    oter("fige")
    exiger("sed -i /RTKC_MAJ_CONSTRUCTION_MAX/d '%s/.env'" % I)
    s = suivi()
    verifier(not resultat()["ok"] and "plus de 4s" in resultat()["output"] and s["etat"] == "echec" and s["etape"] == "construction"
             and s["limite_s"] == 4 and libre() and time.monotonic() - t0 < 25, "construction figée : arrêtée à la durée réglée, verrou rendu", (s, resultat()))
    publier()
    poser("detache")
    demander("hub-update")
    agent()
    oter("detache")
    # Le programme détaché vit 12 s et garde le verrou hérité : l'agent, lui, a déjà rendu la main.
    verifier(resultat()["ok"] and not libre(), "programme détaché : l'agent n'attend pas", resultat())
    attendre(libre)
    for cas, nom in (("malade", "backoffice"), ("absent", "backoffice"), ("caster-muet", "caster")):
        publier()
        poser(cas)
        p = lancer("main")
        p.wait()
        oter(cas)
        s = suivi()
        verifier(p.returncode == 1 and s["etat"] == "echec" and s["etape"] == "verification" and "ne répond pas : %s." % nom in sortie(),
                 "%s après le remplacement : échec à la vérification, service nommé" % cas, (s, sortie()))
    publier()
    poser("nettoyage-pris")
    p = lancer("main")
    p.wait()
    oter("nettoyage-pris")
    verifier(p.returncode == 0 and appele("image prune -f") and suivi()["etat"] == "reussie", "nettoyage final refusé par Docker : la mise à jour reste réussie", (suivi(), sortie()))
    poser("sans-blocage")
    publier()
    lancer("main").wait()
    oter("sans-blocage")
    verifier("ne retient PAS" in sortie() and suivi()["etat"] == "reussie", "arrêt non retenu par la machine : dit, sans gêner", sortie())
    publier()
    poser("fichier")
    p = lancer("main", RTKC_MAJ_RUN=str(T / "fichier/run"))
    p.wait()
    verifier(p.returncode == 0 and "Suivi dans Vigie indisponible" in sortie() and "Traceback" not in sortie() and appele("compose up"), "suivi impossible : dit, la mise à jour va au bout", sortie())


def pieges():
    print("== fichiers piégés")
    cible = T / "cible"
    for nom, poser_piege in (("lien", lambda: SUIVI.symlink_to(cible)), ("tube nommé", lambda: os.mkfifo(SUIVI)),
                             ("valeur démesurée", lambda: SUIVI.write_text(json.dumps({"etat": "reussie", "duree_s": "9" * 5000}))),
                             ("imbrication", lambda: SUIVI.write_text("[" * 4000))):
        cible.write_text("intact")
        SUIVI.unlink()
        poser_piege()
        publier()
        p = lancer("main")
        p.wait(60)
        verifier(p.returncode == 0 and suivi()["etat"] == "reussie" and cible.read_text() == "intact", "suivi piégé (%s) : sans effet" % nom, suivi())
    VERROU.unlink()
    os.mkfifo(VERROU)
    try:
        agent()
        verifier((H / "updates.json").exists(), "verrou remplacé par un tube nommé : l'agent ne reste pas bloqué")
    except subprocess.TimeoutExpired:
        verifier(False, "verrou remplacé par un tube nommé : l'agent ne reste pas bloqué")
    VERROU.unlink()
    shutil.rmtree(T / "run")
    SUIVI.write_text(json.dumps({"v": 1, "etat": "en_cours", "etape": ["x"], "action": "reboot", "debut": "<b>", "duree_precedente_s": True}))
    agent()
    s = suivi()
    verifier(s["etat"] == "interrompue" and not any(s[k] for k in ("etape", "action", "debut", "duree_precedente_s")), "suivi inventé puis redémarrage : aucune valeur reprise", s)
    publier()
    p = lancer("main")
    attendre(a_l_etape("construction"))
    H.rename(T / "host-parti")
    H.write_text("")
    p.wait()
    H.unlink()
    (T / "host-parti").rename(H)
    avant = suivi()
    agent()
    verifier(p.returncode == 0 and avant["etat"] == "en_cours" and suivi()["etat"] == "reussie", "dernier mot impossible à écrire : republié au passage de l'agent", (avant, suivi()))


def depot_detache():
    print("== dépôt détaché")
    exiger("cd '%s'; git checkout -q --detach; git config --unset-all remote.origin.fetch; git remote set-head origin -d" % I)
    poser("appels")
    demander("hub-update")
    agent()
    verifier(suivi()["etat"] == "deja_a_jour" and not appele("compose build"), "rien à récupérer : déjà à jour", suivi())
    verifier(lire(H / "updates.json")["hub_branch"] == "main" and lire(H / "updates.json")["hub_behind"] == 0, "branche dite « main », jamais « HEAD »", lire(H / "updates.json"))
    publier()
    demander("hub-update")
    agent()
    verifier(suivi()["etat"] == "reussie" and tete(I) == tete(B), "le dernier code est pris tout de suite, sans attendre un relevé", (suivi(), resultat()))
    publier()
    lancer("HEAD").wait()
    verifier(suivi()["etat"] == "reussie" and suivi()["action"] == "hub-update" and tete(I) == tete(B), "« HEAD », transmis par un update.sh d'avant : lu comme la branche par défaut", (suivi(), sortie()))


try:
    lecture_coherente()
    preparer()
    for groupe in (parcours_normal, refus_pendant, coupures, coupures_fichiers, arret_au_lancement, terminal_et_durees, pieges, depot_detache):
        groupe()
finally:
    # Restes éventuels (témoin, affichage) : ils s'arrêtent d'eux-mêmes en une à deux secondes.
    tuer(str(T) + "/")
    time.sleep(0.5)
    shutil.rmtree(T, ignore_errors=True)
print("%d vérifications, %d échec(s)" % (total, echecs))
sys.exit(1 if echecs else 0)
