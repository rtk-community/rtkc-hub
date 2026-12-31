#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rapport HTML autonome pour les fenêtres locales du banc d’endurance."""
import argparse
import collections
import html
import json
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "endurance"))
from mesure import ROVERS, MINUTES, MIN_QC, MIN_ROVER, AGE_MAX_MS, TROU_MAX_S, RETARD_MAX_S

ETATS = ("conforme", "inconnu", "dégradé")
COULEURS = ("bon", "inconnu", "alerte")


def mesure(x):
    return type(x) in (float, int) and math.isfinite(x) and x >= 0


def nombre(x, unite="", places=0):
    if not mesure(x):
        return "—"
    return f"{x:,.{places}f}".replace(",", " ").replace(".", ",") + unite


def statut(flux, qc=False):
    """Seuils du profil synthétique à 1 Hz, jamais appliqués aux bases réelles."""
    valeurs = [flux.get("crc"), flux.get("epoques")]
    if not qc:
        valeurs += [flux.get("trou_s"), flux.get("p99_ms")]
    limites = (0, MIN_QC) if qc else (0, MIN_ROVER, TROU_MAX_S, AGE_MAX_MS)
    if not qc and "age_max_ms" in flux:
        valeurs.append(flux["age_max_ms"])
        limites += (AGE_MAX_MS,)
    incertain = False
    for i, (valeur, limite) in enumerate(zip(valeurs, limites)):
        if not mesure(valeur) or (i < 2 and type(valeur) is not int):
            incertain = True
        elif (valeur < limite if i == 1 else valeur > limite):
            return 2
    return 1 if incertain else 0


def synthese(lignes, attendues):
    if type(attendues) is not int or not 1 <= attendues <= 44640:
        raise ValueError("nombre de minutes attendu hors limites")
    etats = [1] * attendues
    stats = {nom: dict(controles=0, degradations=0, trous=[], ages=[], crc=[]) for nom in ROVERS}
    ressources = collections.defaultdict(list)
    precedent = 0
    dernier = None
    changements = 0
    for ligne in lignes:
        m = ligne["minute"]
        if type(m) is not int or not precedent < m <= attendues:
            raise ValueError("minute hors plage, en double ou désordonnée")
        verdicts = []
        for nom, releve in stats.items():
            f = ligne.get("rovers", {}).get(nom, {})
            v = statut(f)
            verdicts.append(v)
            releve["controles"] += v != 1
            releve["degradations"] += v == 2
            for champ, cle in (("trou_s", "trous"), ("p99_ms", "ages"), ("crc", "crc")):
                if mesure(f.get(champ)):
                    releve[cle].append(f[champ])
        for nom in ROVERS[:2]:
            verdicts.append(statut(ligne.get("qc", {}).get(nom, {}), True))
        hub = ligne.get("sante")
        verdicts.append(0 if hub is True else 2 if hub is False else 1)
        temps = ligne.get("duree_s")
        verdicts.append(1 if not mesure(temps) else 2 if abs(temps - 60 * m) > RETARD_MAX_S else 0)
        c = ligne.get("services", {}).get("caster", {})
        for cle in ("fd", "rss_octets", "sessions", "file_octets"):
            if mesure(c.get(cle)):
                ressources[cle].append(c[cle])
        pid, cpu = c.get("pid"), c.get("cpu_s")
        if type(pid) is int and pid > 0 and mesure(temps) and mesure(cpu):
            if dernier is not None:
                autre, t0, c0 = dernier
                if pid != autre:
                    changements += 1
                    verdicts.append(2)
                elif temps <= t0 or cpu < c0:
                    verdicts.append(1)
                elif m == precedent + 1:
                    ressources["cpu"].append((cpu - c0) / (temps - t0))
            dernier = (pid, temps, cpu)
        else:
            dernier = None
            verdicts.append(1)
        if not all(mesure(c.get(k)) for k in ("fd", "rss_octets")):
            verdicts.append(1)
        etats[m - 1] = max(verdicts)
        precedent = m
    return etats, stats, ressources, changements


def exemple():
    for m in range(1, 61):
        if m in (13, 14):
            continue
        rovers = {r: dict(crc=0, epoques=60, trou_s=1.1, p99_ms=270 + m % 8) for r in ROVERS}
        if 41 <= m <= 43:
            rovers["NEAR"].update(trou_s=6.4, epoques=53, p99_ms=3200)
        if m == 29:
            rovers["END1"]["p99_ms"] = None
        yield dict(minute=m, duree_s=60 * m, rovers=rovers, sante=True,
                   qc={r: dict(crc=0, epoques=60) for r in ROVERS[:2]},
                   services=dict(caster=dict(pid=123, cpu_s=m * 24, rss_octets=73400320, fd=58)))


def page(lignes, attendues, demo=False):
    etats, stats, res, changements = synthese(lignes, attendues)
    titre = "EXEMPLE SYNTHÉTIQUE" if demo else "BANC LOCAL · PROFIL 1 Hz"
    pas = math.ceil(attendues / 60)
    barres = []
    for i in range(0, attendues, pas):
        v = max(etats[i:i + pas])
        legende = f"{i + 1}–{min(i + pas, attendues)} min · {ETATS[v]}"
        barres.append(f'<i class="{COULEURS[v]}" title="{html.escape(legende)}"></i>')
    cartes = "".join(f'<div><span>{libelle}</span><b>{nombre(etats.count(v))}</b></div>'
                     for v, libelle in enumerate(("Conformes", "Indéterminées", "Dégradées")))
    lignes_rovers = []
    for nom, r in stats.items():
        inconnu = attendues - r["controles"]
        trous = nombre(max(r["trous"], default=None), " s", 1)
        age = nombre(max(r["ages"], default=None), " ms")
        crc = nombre(sum(r["crc"]) if r["crc"] else None)
        lignes_rovers.append(f'<tr><th>{nom}</th><td>{r["degradations"]}</td>'
                            f'<td>{inconnu}</td><td>{trous}</td><td>{age}</td><td>{crc}</td></tr>')
    def pic(cle, unite="", div=1, places=0):
        v = max(res[cle]) / div if res[cle] else None
        return nombre(v, unite, places)

    couleur = "alerte" if 2 in etats else "inconnu" if 1 in etats else "bon"
    etat = "Dégradation observée" if 2 in etats else "Relevé incomplet" if 1 in etats else "Fenêtres conformes"
    return f"""<!doctype html>
<html lang="fr"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Santé du caster · RTKC</title>
<style>
*{{box-sizing:border-box}}body{{margin:0;background:#f3f6f8;color:#132e41;font:16px/1.5 system-ui,sans-serif}}
main{{margin:auto;max-width:1060px;padding:4vw}}header,section{{border-radius:16px;padding:24px;margin-bottom:18px}}
header{{background:#103848;color:white}}small{{font-weight:700;letter-spacing:1.5px}}
h1{{margin:.4em 0;font-size:clamp(28px,5vw,46px)}}h2{{margin:0 0 16px;font-size:20px}}
p{{margin:10px 0 0}}section{{background:white;border:1px solid #dce5eb}}.ligne{{display:flex;gap:14px;flex-wrap:wrap}}
.ligne>div{{flex:1;min-width:125px}}b{{display:block;font-size:26px;font-variant-numeric:tabular-nums}}
span,footer,section p{{color:#485f70;font-size:14px}}.barres{{display:flex;gap:2px;margin:20px 0}}
i{{display:inline-block;width:10px;height:10px;border-radius:3px}}.barres i{{flex:1;height:32px}}
.bon{{background:#008069}}.inconnu{{background:#a9bac6}}.alerte{{background:#ce4c21}}
.defile{{overflow-x:auto}}table{{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}}
th,td{{padding:10px;text-align:right;border-bottom:1px solid #dce5eb;white-space:nowrap}}
th:first-child{{text-align:left}}thead{{font-size:14px;color:#485f70}}
</style><main><header><small>RTKC &nbsp; / &nbsp; {titre}</small><h1>Santé du caster</h1>
<p><i class="{couleur}"></i> {etat} · {nombre(attendues)} minutes attendues</p></header>
<section><h2>Service observé par minute</h2><div class="ligne">{cartes}</div>
<div class="barres" aria-hidden="true">{''.join(barres)}</div>
<span><i class="bon"></i> Conforme &nbsp; <i class="inconnu"></i> Inconnu &nbsp; <i class="alerte"></i> Dégradé</span>
<p>Une barre regroupe jusqu’à {pas} min. L’état le plus défavorable prime. Le bilan inclut le Hub et le contrôle qualité.</p></section>
<section><h2>Corrections reçues par les rovers</h2><div class="defile"><table>
<thead><tr><th>Flux</th><th>Min dégradées</th><th>Min inconnues</th><th>Trou maximal</th><th>Pire p99 d’âge</th><th>Erreurs CRC</th></tr></thead>
<tbody>{''.join(lignes_rovers)}</tbody></table></div>
<p>Extrêmes et totaux observés. L’âge GNSS par minute inclut le délai amont. La latence interne reste à mesurer.</p></section>
<section><h2>Ressources du caster · pics observés</h2><div class="ligne">
<div><span>Processeur, en cœurs</span><b>{pic("cpu", places=2)}</b></div>
<div><span>Mémoire résidente</span><b>{pic("rss_octets", " Mio", 1048576, 1)}</b></div>
<div><span>Descripteurs</span><b>{pic("fd")}</b></div><div><span>Sessions</span><b>{pic("sessions")}</b></div>
<div><span>File de sortie</span><b>{pic("file_octets", " Kio", 1024, 1)}</b></div></div>
<p>Le PID a changé {changements} fois entre relevés exploitables. Un tiret indique une mesure absente.</p></section>
<footer>Lecture locale de fenêtres synthétiques. Aucune conclusion mensuelle de disponibilité.
Ces minutes ne suffisent pas à qualifier la campagne. Consulter bilan.json pour les pertes par rover et les reprises. Les seuils du banc ne s’appliquent pas aux bases à cadence lente.</footer></main></html>"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument("--demo", action="store_true")
    source.add_argument("--minutes", type=Path)
    p.add_argument("--attendues", type=int, default=MINUTES)
    a = p.parse_args()
    try:
        if a.demo:
            rendu = page(exemple(), 60, True)
        else:
            with a.minutes.open(encoding="utf-8") as f:
                rendu = page((json.loads(l) for l in f if l.strip()), a.attendues)
    except (ValueError, KeyError, TypeError, AttributeError, OverflowError, OSError) as exc:
        p.error(f"relevé illisible ({exc})")
    sys.stdout.buffer.write(rendu.encode("utf-8"))


if __name__ == "__main__":
    main()
