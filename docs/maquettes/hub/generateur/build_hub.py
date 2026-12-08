#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Fabrique les planches du hub (bureau 1440 px, téléphone 390 px) dans hub/project/, rangées par rubrique.
import os, sys, json, datetime
here = os.path.dirname(os.path.abspath(__file__))
# Le hub reprend le générateur de la Station (style, en-tête, traduction) : même famille d'écrans.
sys.path.insert(0, os.path.join(here, "..", "..", "station-accueil", "vigie", "generateur"))
import gen, pages, hub, hub_pages, hub_calc, hub_more, hub_vbs, hub_geo, hub_en2, hub_details
from en import to_en, MISSING
ROOT = os.path.join(here, "hub", "project"); os.makedirs(ROOT, exist_ok=True)
HFILE = os.path.join(here, "heights_hub.json")
H = json.load(open(HFILE)) if os.path.exists(HFILE) else {}
TABS = [("accueil", "Accueil"), ("bases", "Bases"), ("rovers", "Rovers"), ("alertes", "Alertes"), ("stats", "Statistiques"), ("reseau", "Réseau"), ("systeme", "Système")]
PREFIX = {"Accueil": "accueil", "Bases": "bases", "Rovers": "rovers", "Alertes": "alertes", "Statistiques": "stats", "Réseau": "reseau", "Système": "systeme"}
ALL = hub.PAGES + hub_pages.PAGES + hub_calc.PAGES + hub_more.PAGES + hub_details.PAGES
def tab_of(label): return PREFIX[label.split(" ›")[0].strip()]
def sub_of(stem):
    for (t, i), s in hub.FILES.items():
        if s == stem: return i
    return 0.5   # fiche d'une base : rangée après la liste
ALL.sort(key=lambda p: ([t for t, _ in TABS].index(tab_of(p[1])), sub_of(p[0]), p[0] == "Ginan"))
written = []
for stem, label, fn in ALL:
    for dev in ("d", "t"):
        hub.DEV = dev; w = 1440 if dev == "d" else 390
        f = hub.fname(stem, dev); fr = fn()
        h = H.get(f, 2400 if dev == "d" else 5200)
        open(os.path.join(ROOT, f), "w").write(gen.page(f"Hub — {label}", fr, w, h, body_en=to_en(fr)))
        written.append((tab_of(label), stem, label, f, w, h, dev))
cj = os.path.join(ROOT, "canvas.json")
idx = json.load(open(cj)) if os.path.exists(cj) else {"v": 3, "createdOnFiles": {"v": 1, "at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")}, "designSystems": []}
idx.update(title="Hub RTK Community — maquettes, style Vigie", launch={"view": "canvas", "page": "accueil"}, pages=[{"id": t, "name": n} for t, n in TABS], boards={}, order=[], notes={})
for t, name in TABS:
    rows = [x for x in written if x[0] == t]
    dmax = max(x[5] for x in rows if x[6] == "d"); yt = dmax + 343
    d = [x for x in rows if x[6] == "d"]; ph = [x for x in rows if x[6] == "t"]
    for i, x in enumerate(d):
        idx["boards"][x[3]] = {"x": i*1520, "y": 0, "w": 1440, "h": x[5], "title": f"Bureau · {x[2]}", "is_interactive": True, "expand": "fill", "page": t}; idx["order"].append(x[3])
    for i, x in enumerate(ph):
        idx["boards"][x[3]] = {"x": i*470, "y": yt, "w": 390, "h": x[5], "title": f"Téléphone · {x[2]}", "is_interactive": True, "page": t}; idx["order"].append(x[3])
    idx["notes"][f"{t}_d"] = {"x": 0, "y": -300, "text": f"{name} — bureau", "kind": "title1", "maxW": max(len(d)*1520-80, 1440), "page": t}
    idx["notes"][f"{t}_t"] = {"x": 0, "y": yt - 300, "text": f"{name} — téléphone", "kind": "title1", "maxW": max(len(ph)*470-80, 1440), "page": t}
json.dump(idx, open(cj, "w"), ensure_ascii=False)
json.dump([[x[3], x[4]] for x in written], open(os.path.join(here, "written_hub.json"), "w"))
print("ok", len(written), "écrans ; à traduire :", len(MISSING)); open(os.path.join(here, "missing_hub.txt"), "w").write("\n".join(sorted(MISSING)))
