#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Fabrique tous les écrans Vigie et range le canevas : une page par onglet.
import os, json, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))
subprocess.run([sys.executable, os.path.join(here, "gen.py")], check=True, cwd=here, stdout=subprocess.DEVNULL)
import gen, pages, subpages, appairage
from en import to_en, MISSING
ROOT = gen.ROOT
HFILE = os.path.join(here, "heights.json")
H = json.load(open(HFILE)) if os.path.exists(HFILE) else {}
def h_of(f, w): return H.get(f, 2400 if w > 1000 else 4200)

screens = {}   # tab -> list of (file_d, file_t, label, fn)
main_fn = {"reglages": pages.reglages, "enregistrements": pages.enregistrements, "flux": pages.flux, "diagnostics": pages.diagnostics, "systeme": pages.systeme}
lab0 = {"reglages": "Réglages › Récepteur 1", "enregistrements": "Enregistrements › Tous", "flux": "Flux › Comparaison", "diagnostics": "Diagnostics › Bilan", "systeme": "Système › Machine"}
for tab in gen.SUB_KEYS:
    screens[tab] = []
    if tab in main_fn: screens[tab].append((0, lab0[tab], main_fn[tab]))
for tab, i, label, fn in subpages.SUBPAGES + appairage.PAGES:
    screens[tab].append((i, label, fn))

written = []
for tab, lst in screens.items():
    for i, label, fn in lst:
        for dev in ("d", "t"):
            gen.DEV = dev
            f = gen.sub_file(tab, i, dev); w = 1440 if dev == "d" else 390
            fr = fn()
            with open(os.path.join(ROOT, f), "w") as fh:
                fh.write(gen.page(f"Station — {label}", fr, w, h_of(f, w), body_en=to_en(fr)))
            written.append((tab, i, label, f, w, dev))

idx = json.load(open(os.path.join(ROOT, "canvas.json")))
TABN = {"etat": "État", "reglages": "Réglages", "enregistrements": "Enregistrements", "flux": "Flux", "diagnostics": "Diagnostics", "systeme": "Système"}
idx["pages"] = [{"id": k, "name": v} for k, v in TABN.items()]
idx["launch"] = {"view": "canvas", "page": "etat"}
for b in idx["boards"].values(): b["page"] = "etat"
for n in idx["notes"].values(): n["page"] = "etat"
for k in ("t3", "t4"): idx["notes"].pop(k, None)
# État : sous-onglets sous la rangée téléphone
y_et = max(b["y"] + b["h"] for b in idx["boards"].values()) + 343
for tab in TABN:
    rows = [x for x in written if x[0] == tab]
    if not rows: continue
    y0 = y_et if tab == "etat" else 0
    dmax = max(h_of(x[3], x[4]) for x in rows if x[5] == "d")
    y1 = y0 + dmax + 343
    for tb, i, label, f, w, dev in rows:
        col = [x for x in rows if x[5] == dev].index((tb, i, label, f, w, dev))
        e = {"x": col*(w+80), "y": y0 if dev == "d" else y1, "w": w, "h": h_of(f, w), "title": f"{'Bureau' if dev == 'd' else 'Téléphone'} · {label}", "is_interactive": True, "page": tab}
        if dev == "d": e["expand"] = "fill"
        idx["boards"][f] = e
        if f not in idx["order"]: idx["order"].append(f)
    nd = len([x for x in rows if x[5] == "d"])
    idx["notes"][f"{tab}_d"] = {"x": 0, "y": y0 - 300, "text": ("Sous-onglets de l'état" if tab == "etat" else TABN[tab]) + " — bureau", "kind": "title1", "maxW": nd*1520-80, "page": tab}
    idx["notes"][f"{tab}_t"] = {"x": 0, "y": y1 - 300, "text": ("Sous-onglets de l'état" if tab == "etat" else TABN[tab]) + " — téléphone", "kind": "title1", "maxW": max(nd*470-80, 1400), "page": tab}
json.dump(idx, open(os.path.join(ROOT, "canvas.json"), "w"), ensure_ascii=False)
json.dump([[f, w] for _, _, _, f, w, _ in written], open(os.path.join(here, "written.json"), "w"))
print("ok", len(written), "écrans ;", sorted(MISSING)[:400])
