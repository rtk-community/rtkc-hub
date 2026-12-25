"""Suivi d'une mise à jour du hub : data/host/maj-suivi.json, lu par Vigie. Raconte, ne décide rien.

  debut DOSSIER action=… limite=3h   nouvelle mise à jour
  noter DOSSIER etape=… etat=… caster=… rev=…
  veiller DOSSIER PID                à côté : signe de vie, étapes de Docker, « interrompue » si PID disparaît
  refermer DOSSIER                   agent de l'hôte, verrou de mise à jour tenu : suivi resté « en cours »

L'état de référence est dans /run (root seul, effacé au démarrage) ; DOSSIER, où un conteneur peut
écrire, n'en reçoit qu'une copie. Aucune ligne de la construction n'y est recopiée.
debut_boot, avance et battement sont en secondes depuis le démarrage de la machine (CLOCK_BOOTTIME)."""
import datetime
import fcntl
import json
import os
import pathlib
import re
import runpy
import sys
import time

RUN = os.environ.get("RTKC_MAJ_RUN") or "/run/rtkc-hub-maj"
BATTEMENT = float(os.environ.get("RTKC_MAJ_BATTEMENT") or 15)
OUTIL = runpy.run_path(str(pathlib.Path(__file__).resolve().parent / "host/write-host-report.py"))
ETAPES = ("copie", "recuperation", "preparation", "construction", "redemarrage", "verification")
VALEURS = {"etape": ETAPES, "etat": ("reussie", "deja_a_jour", "echec"), "caster": ("reste", "remplace", "inconnu")}
ACTION = re.compile(r"hub-update(@v[0-9A-Za-z.-]{1,32})?")
# « #14 [backoffice construction  5/12] RUN … » (docker compose build, sortie sans terminal).
PAS = re.compile(rb"#\d+ \[([a-z0-9][a-z0-9_-]{0,31}) ([A-Za-z0-9_.-]{1,40}) +(\d{1,3})/(\d{1,3})\]")


def utc():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def boot():
    return round(time.clock_gettime(time.CLOCK_BOOTTIME), 1)


def neuf(**valeurs):
    return {"v": 1, "id": None, "etat": "en_cours", "etape": None, "cause": None, "debut": None, "fin": None,
            "duree_s": None, "duree_precedente_s": None, "limite_s": None, "action": None, "rev": None,
            "caster": None, "images": {}, "debut_boot": None, "avance": None, "battement": None, **valeurs}


def publie(dossier):
    """Suivi publié, relu sans suivre de lien ni ouvrir de tube ; {} s'il est douteux."""
    try:
        fd = os.open(dossier, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
        try:
            s = json.loads(OUTIL["_read_small"](fd, "maj-suivi.json", 4096)[0] or b"{}")
        finally:
            os.close(fd)
        return s if isinstance(s, dict) else {}
    except (OSError, ValueError, RecursionError):
        return {}


def texte(v, forme):
    return v if isinstance(v, str) and re.fullmatch(forme, v) else None


def duree(v):
    return v if type(v) is int and 0 < v < 172800 else None


class Etat:
    """État de /run, un seul programme à la fois."""

    def __enter__(self):
        os.makedirs(RUN, 0o700, exist_ok=True)
        self.verrou = os.open(RUN + "/.verrou", os.O_RDWR | os.O_CREAT, 0o600)
        fcntl.flock(self.verrou, fcntl.LOCK_EX)
        try:
            self.s = json.loads(pathlib.Path(RUN, "etat.json").read_bytes())
        except (OSError, ValueError):
            self.s = None
        return self

    def __exit__(self, *_):
        os.close(self.verrou)

    def en_cours(self):
        return self.s is not None and self.s["etat"] == "en_cours"

    def ecrire(self, dossier):
        s = self.s
        fini = s["etat"] != "en_cours"
        if not s["fin"]:
            s["battement"] = boot()
            s["duree_s"] = max(0, round(s["battement"] - s["debut_boot"]))
            s["fin"] = utc() if fini else None
        brut = json.dumps(s, separators=(",", ":")).encode()
        pathlib.Path(RUN, "etat.tmp").write_bytes(brut)
        os.replace(RUN + "/etat.tmp", RUN + "/etat.json")
        # Écriture impossible au dernier mot (disque plein) : réessayée ici, puis à chaque passage de
        # l'agent de l'hôte (refermer).
        for essai in range(5 if fini else 1):
            if essai:
                time.sleep(1)
            try:
                return OUTIL["publish"](dossier, "maj-suivi.json", brut)
            except OSError:
                pass


def debut(dossier, valeurs):
    avant = publie(dossier)
    v = dict(x.split("=", 1) for x in valeurs)
    limite = re.fullmatch(r"(\d{1,5})([smh])", v.get("limite", ""))
    with Etat() as e:
        e.s = neuf(id="%s-%d" % (utc(), os.getpid()), debut=utc(), debut_boot=boot(), avance=boot(),
                   action=texte(v.get("action"), ACTION),
                   limite_s=int(limite[1]) * {"s": 1, "m": 60, "h": 3600}[limite[2]] if limite else None,
                   duree_precedente_s=duree(avant.get("duree_s" if avant.get("etat") == "reussie" else "duree_precedente_s")))
        e.ecrire(dossier)


def noter(dossier, valeurs):
    with Etat() as e:
        if not e.en_cours():
            return
        for cle, _, v in (x.partition("=") for x in valeurs):
            if v in VALEURS.get(cle, ()) or cle == "rev" and texte(v, r"[0-9a-f]{7,40}"):
                e.s[cle] = v
        e.s["avance"] = boot()
        e.ecrire(dossier)


def etapes_docker(lignes):
    images = {}
    for m in filter(None, map(PAS.match, lignes)):
        n, sur = int(m[3]), int(m[4])
        if m[1] != b"internal" and 0 < n <= sur:
            images[m[1].decode()] = ["assemblage" if m[2].startswith(b"stage-") else "compilation", n, sur]
    return images


def veiller(dossier, pid):
    def naissance():
        try:
            return pathlib.Path("/proc/%d/stat" % pid).read_bytes().rpartition(b")")[2].split()[19]
        except (OSError, IndexError):
            return None
    ne = naissance()
    with Etat() as e:
        moi = e.s["id"]
    lu, reste, avance, dernier = 0, b"", False, boot()
    while True:
        time.sleep(1)
        vivant = ne is not None and naissance() == ne
        images = {}
        try:
            with open(RUN + "/journal", "rb") as j:
                j.seek(lu)
                b = j.read(1 << 20)
            lu += len(b)
            avance = avance or bool(b)
            *lignes, reste = (reste + b).split(b"\n")
            reste = reste[-4096:]
            images = etapes_docker(lignes)
        except OSError:
            pass
        if vivant and not images and boot() - dernier < BATTEMENT:
            continue
        with Etat() as e:
            if not e.en_cours() or e.s["id"] != moi:
                return
            # Gardées même si l'étape vient de changer : les dernières lignes se lisent jusqu'à 1 s après.
            if images:
                e.s["images"] = dict(list({**e.s["images"], **images}.items())[:8])
            if avance:
                e.s["avance"] = boot()
            if not vivant:
                e.s["etat"] = "interrompue"
            e.ecrire(dossier)
        avance, dernier = False, boot()


def refermer(dossier):
    with Etat() as e:
        p = publie(dossier)
        if e.s is not None:
            if e.en_cours():
                e.s["etat"] = "interrompue"
            elif p == e.s:
                return
            e.ecrire(dossier)
        elif p.get("v") == 1 and p.get("etat") == "en_cours":
            # Machine redémarrée (/run vide) : seule la copie publiée reste, relue valeur par valeur.
            OUTIL["publish"](dossier, "maj-suivi.json", json.dumps(neuf(
                id="redemarrage", etat="interrompue", cause="redemarrage",
                etape=p.get("etape") if p.get("etape") in ETAPES else None,
                debut=texte(p.get("debut"), r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ"),
                action=texte(p.get("action"), ACTION),
                duree_precedente_s=duree(p.get("duree_precedente_s")))).encode())


if __name__ == "__main__":
    mot, dossier, *suite = sys.argv[1:]
    if mot == "veiller":
        veiller(dossier, int(suite[0]))
    elif mot == "refermer":
        refermer(dossier)
    else:
        {"debut": debut, "noter": noter}[mot](dossier, suite)
