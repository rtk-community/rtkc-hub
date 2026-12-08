# SPDX-License-Identifier: AGPL-3.0-or-later
# Pages du hub, style « Vigie » : bases (liste et carte), fiche d'une base, réglages du caster,
# assistant du secours, textes légaux, comptes et droits. Toutes les données sont inventées.
import math, random
import gen, hub, world
from gen import C, ico, chipc, panel_head, btn, kv, MONO, DISP, a
from pages import field, card, page_head, switch
from subpages import tbl, line_chart, walk, evrow, check
from hub import wrap, kpi, stat

hub.FILES.update({("bases", 0): "Bases", ("reseau", 0): "Caster", ("systeme", 1): "Secours", ("systeme", 6): "Textes-legaux", ("systeme", 7): "Comptes"})
def D(): return hub.DEV == "d"

# ------------------------------------------------------------------ petites briques communes
def ptabs(items, on, label="Parties de la page"):
    h = "".join(f'<a href="#"{" aria-current=\"page\"" if i == on else ""} style="flex:none;display:flex;align-items:center;gap:8px;min-height:44px;padding:0 14px;font-size:14px;font-weight:{600 if i == on else 500};'
                f'color:{C["ink"] if i == on else C["mut"]};border-bottom:2px solid {C["ink"] if i == on else "transparent"}">{t}'
                + (f'<span style="font:600 11.5px {MONO};padding:1px 7px;border-radius:9px;background:{C["warn"]};color:{C["onacc"]}">{n}</span>' if n else "") + '</a>'
                for i, (t, n) in enumerate(items))
    return f'<nav aria-label="{label}" style="display:flex;gap:4px;overflow-x:auto;scrollbar-width:none;border-bottom:1px solid {C["line"]}">{h}</nav>'

def rec_badge():
    return (f'<span style="display:inline-flex;align-items:center;gap:5px;padding:2px 9px 2px 6px;border-radius:999px;font-size:11.5px;font-weight:600;'
            f'color:{C["ok"]};border:1px solid {a(C["ok"],40)};background:{a(C["ok"],10)}">{ico("check",12,C["ok"],2.4)}Recommandé</span>')

def option(name, title, desc, rec=False, on=False):
    ring = C["ink"] if on else C["line"]
    dot = f'<span aria-hidden="true" style="width:20px;height:20px;border-radius:50%;flex:none;border:2px solid {ring};display:flex;align-items:center;justify-content:center;margin-top:1px">' + (f'<span style="width:10px;height:10px;border-radius:50%;background:{C["ink"]}"></span>' if on else "") + '</span>'
    return (f'<label style="display:flex;gap:12px;padding:12px 14px;border-radius:12px;cursor:pointer;border:1px solid {C["ink2"] if on else C["line"]};background:{C["p2"] if on else "transparent"}">'
            f'<input type="radio" name="{name}"{" checked" if on else ""} style="position:absolute;opacity:0;width:1px;height:1px">{dot}'
            f'<span style="flex:1;min-width:0;display:flex;flex-direction:column;gap:3px"><span style="display:flex;align-items:center;gap:8px;flex-wrap:wrap;font-size:14.5px;font-weight:600;color:{C["ink"]}">{title}{rec_badge() if rec else ""}</span>'
            f'<span style="font-size:13px;line-height:1.5;color:{C["ink2"]}">{desc}</span></span></label>')

def setting(title, why, opts, differs=False, name=None):
    name = "s" + "".join(ch for ch in title if ch.isalnum())[:16]
    flag = (f'<span class="hw" style="display:inline-flex;align-items:center;gap:6px;padding:3px 10px;border-radius:999px;font-size:12px;font-weight:600;color:{C["warn"]};border:1px solid {a(C["warn"],45)};background:{a(C["warn"],10)}">{ico("warn",13,C["warn"],2.2)}Différent du choix recommandé</span>' if differs else "")
    return (f'<fieldset class="fs" style="display:flex;flex-direction:column;gap:10px;padding:20px 0;border-top:1px solid {C["line"]}">'
            f'<legend style="display:contents"></legend><div style="display:flex;align-items:center;justify-content:space-between;gap:8px 14px;flex-wrap:wrap"><span style="font-family:{DISP};font-size:17px;font-weight:600">{title}</span>{flag}</div>'
            f'<p style="margin:0;font-size:13.5px;line-height:1.55;color:{C["mut"]};max-width:72ch">{why}</p>'
            f'<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:10px">{"".join(option(name, *o) for o in opts)}</div></fieldset>')

def stepper(items, cur, label="Étapes"):
    o = []
    for k, (t, sub) in enumerate(items):
        if k < cur: col, icn, st = C["ok"], "check", "fait"
        elif k == cur: col, icn, st = C["warn"], None, "en cours"
        else: col, icn, st = C["mut"], None, "à venir"
        dot = (f'<span style="width:30px;height:30px;border-radius:50%;flex:none;display:flex;align-items:center;justify-content:center;border:1.5px solid {col};'
               f'background:{a(col,14) if k <= cur else "transparent"};color:{col}">' + (ico(icn, 15, col, 2.3) if icn else f'<span style="font:600 12.5px {MONO}">{k+1}</span>') + '</span>')
        o.append(f'<li{" aria-current=\"step\"" if k == cur else ""} style="display:flex;gap:12px;align-items:flex-start;padding:10px 0"><span style="position:absolute;left:-9999px">{st} :</span>{dot}'
                 f'<span style="display:flex;flex-direction:column;gap:2px;min-width:0"><span style="font-size:14.5px;font-weight:{600 if k == cur else 500};color:{C["ink"] if k <= cur else C["ink2"]}">{t}</span>'
                 f'<span style="font-size:12.5px;color:{C["mut"]}">{sub}</span></span></li>')
    return f'<ol aria-label="{label}" style="list-style:none;margin:0;padding:0;position:relative">{"".join(o)}</ol>'

def crumb(parts):
    h = f' <span aria-hidden="true" style="color:{C["mut"]}">›</span> '.join(f'<a href="{href}" style="color:{C["ink2"]}">{t}</a>' if href else f'<span aria-current="page" style="color:{C["ink"]}">{t}</span>' for t, href in parts)
    return f'<nav aria-label="Fil d’Ariane" style="font-size:13.5px;display:flex;gap:6px;flex-wrap:wrap;align-items:center">{h}</nav>'

def pill(kind, text, wrap=False):  # mot d'état avec hachures pour daltoniens ; wrap : phrase longue, peut passer à la ligne
    col = C[kind]; cls = {"warn": "hw", "err": "he"}.get(kind, "")
    flow = "display:flex;align-items:flex-start;line-height:1.4" if wrap else "display:inline-flex;align-items:center;white-space:nowrap"
    return (f'<span style="{flow};gap:7px;font-size:13px;color:{C["ink"]}"><span class="{cls}" aria-hidden="true" '
            f'style="flex:none;{"margin-top:4px;" if wrap else ""}width:10px;height:10px;border-radius:{"50%" if kind == "ok" else "2px"};background:{col}"></span>{text}</span>')

# ------------------------------------------------------------------ données des bases (France, positions inventées)
FRANCE = [(2.5,51.1),(4.2,49.9),(5.9,49.5),(8.2,49),(7.6,47.6),(6.8,47.3),(6,46.2),(7,45.9),(6.6,45.1),(7.5,43.8),(6.2,43.1),(4.6,43.4),(3.1,43.1),(3.1,42.4),(-1.8,43.4),(-1.2,46),(-2.2,47.1),(-4.7,48),(-4.5,48.6),(-1.6,48.7),(-1.3,49.7),(0.2,49.7),(1.5,50.2)]
CORSE = [(8.6,42.9),(9.5,42.9),(9.3,41.4),(8.7,41.7)]
BASES = [  # code, lieu, propriétaire, récepteurs, état, rovers, signal, dernier message
 ("QVNT", "Ferme des Quatre-Vents", "J. Morel", 3, "ok", 11, 43, "10:29"), ("BRSL", "Les Bruyères", "GAEC des Bruyères", 1, "err", 0, None, "03:12"),
 ("CTRG", "Côte-Rouge", "Lycée agricole (démo)", 2, "err", 0, None, "hier 22:40"), ("MRSH", "Le Marais", "A. Benali", 1, "err", 0, None, "08:55"),
 ("SABL", "Les Sablons", "Coop. des Sablons", 1, "warn", 0, None, "à valider"), ("GRNG", "La Grange-Basse", "P. Lefort", 1, "warn", 0, None, "à valider"),
 ("MOUL", "Moulin-Neuf", "Mairie (démo)", 2, "ok", 9, 44, "10:29"), ("CHPL", "La Chapelle-Haute", "S. Garnier", 1, "ok", 4, 41, "10:29"),
 ("ETNG", "L'Étang-Vieux", "EARL de l'Étang", 1, "ok", 6, 42, "10:29"), ("PRDV", "Pré-du-Val", "M. Roussel", 2, "ok", 7, 44, "10:29"),
 ("RCHG", "La Roche-Grise", "C. Vidal", 1, "ok", 2, 39, "10:29"), ("BSFR", "Boisfranc", "Domaine de Boisfranc", 4, "ok", 14, 45, "10:29"),
]
def fr_points(n=61, seed=4):
    r = random.Random(seed); pts = []
    while len(pts) < n:
        lon, lat = r.uniform(-4.6, 8.1), r.uniform(42.5, 51)
        if world._in(FRANCE, lon, lat): pts.append((lon, lat))
    return pts

def france_svg():
    W = 1000 if D() else 600; lon0, lon1, lat0, lat1 = -5.5, 10, 51.6, 41.2
    kx = W/(lon1-lon0); ky = kx*1.45; H = round((lat0-lat1)*ky)
    X = lambda lon: (lon-lon0)*kx; Y = lambda lat: (lat0-lat)*ky
    k = 1 if D() else 1.5
    o = [f'<svg role="img" aria-label="Carte de la France : 61 bases, positions inventées" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">',
         f'<rect width="{W}" height="{H}" rx="10" fill="{C["p2"]}"/>']
    for poly in (FRANCE, CORSE):
        d = "M" + "L".join(f"{X(x):.1f} {Y(y):.1f}" for x, y in poly) + "Z"
        o.append(f'<path d="{d}" fill="{C["p"]}" stroke="{C["ink2"]}" stroke-opacity=".5" stroke-width="1.4" stroke-linejoin="round"/>')
    pts = fr_points(); special = {3: "err", 17: "err", 40: "err", 9: "warn", 28: "warn"}
    for i, (lon, lat) in enumerate(pts):
        x, y = X(lon), Y(lat); s = special.get(i)
        if s == "err": o.append(f'<rect class="he" x="{x-6*k:.1f}" y="{y-6*k:.1f}" width="{12*k:.1f}" height="{12*k:.1f}" fill="{C["err"]}" stroke="{C["bg"]}" stroke-width="1.5"/>')
        elif s == "warn": o.append(f'<path d="M{x:.1f} {y-7*k:.1f}l{6.5*k:.1f} {11.5*k:.1f}h{-13*k:.1f}z" fill="{C["warn"]}" stroke="{C["bg"]}" stroke-width="1.3"/>')
        else: o.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{5*k:.1f}" fill="{C["ok"]}" stroke="{C["bg"]}" stroke-width="1.3"/>')
    x, y = X(pts[12][0]), Y(pts[12][1])
    o.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{14*k:.1f}" fill="none" stroke="{C["ink"]}" stroke-width="2.2"/>'
             f'<text x="{x+19*k:.1f}" y="{y+5*k:.1f}" font-family="IBM Plex Mono" font-size="{15*k:.0f}" font-weight="600" fill="{C["ink"]}">QVNT</text>')
    o.append("</svg>")
    return "".join(o)

def legend_fr():
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">{svg}</svg>{t}</span>'
    return ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">' + it(f'<circle r="5" fill="{C["ok"]}"/>', "Diffuse (56)")
            + it(f'<rect x="-5.5" y="-5.5" width="11" height="11" class="he" fill="{C["err"]}"/>', "Muette (3)") + it(f'<path d="M0 -6l6 10.5h-12z" fill="{C["warn"]}"/>', "À valider (2)") + '</div>')

def filters():
    f = [("Toutes", "61", True), ("Diffusent", "56", False), ("Muettes", "3", False), ("À valider", "2", False)]
    chips = "".join(f'<a href="#"{" aria-current=\"true\"" if on else ""} style="display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;'
                    f'border:1px solid {C["ink"] if on else C["line"]};background:{C["ink"] if on else "transparent"};color:{C["bg"] if on else C["ink2"]}">{t}<span style="font-family:{MONO};font-size:12px;opacity:.8">{n}</span></a>' for t, n, on in f)
    search = (f'<div style="display:flex;align-items:center;gap:8px;min-height:44px;padding:0 12px;border-radius:10px;border:1px solid {C["line"]};background:{C["p2"]};flex:1 1 220px;max-width:360px">'
              f'{ico("search",16,C["mut"])}<label for="bq" style="position:absolute;left:-9999px">Chercher une base</label><input id="bq" placeholder="QVNT, Moulin-Neuf, Morel…" style="flex:1;min-width:0;border:0;background:transparent;color:{C["ink"]};font:14px \'IBM Plex Sans\',sans-serif;outline:none"></div>')
    return f'<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">{chips}{search}</div>'

STATE_W = {"ok": "Diffuse", "warn": "À valider", "err": "Muette"}
def bases():
    head = page_head("Bases", "61 bases en France, sur 148 dans tout le réseau. Choisissez une zone sur la carte, ou cherchez une base par son code, son lieu ou son propriétaire.",
                     btn("Exporter la liste", "down") + btn("Relier une base", "plus", "solid", C["ink"]))
    zone = f'<div style="display:flex;align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap">{crumb([("Monde","#"),("Europe","#"),("France",None)])}<span style="font-size:13px;color:{C["mut"]}">Niveau pays : les bases sont montrées une à une</span></div>'
    mp = card("pin", "Carte · France", "positions inventées", france_svg() + legend_fr(), "c7")
    sel = card("antenna", "Base choisie sur la carte", "QVNT",
        f'<div style="display:flex;flex-direction:column;gap:6px;margin-bottom:14px"><span style="font-family:{DISP};font-size:22px;font-weight:600">Ferme des Quatre-Vents</span>'
        f'<div style="display:flex;gap:8px;flex-wrap:wrap">{chipc("ok","Diffuse")}<span style="font-size:13px;color:{C["mut"]};align-self:center">propriétaire : J. Morel</span></div></div>'
        + kv("Récepteurs", "3 sur 4 places") + kv("Rovers servis", "11") + kv("Signal moyen", "43 dB-Hz") + kv("Disponibilité, 30 jours", "99,58 %") + kv("Logiciel de la Station", "2.8.3 · 2.9.0 proposée", C["warn"])
        + f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:16px"><a href="{hub.fname("Base-qvnt")}" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;background:{C["ink"]};color:{C["bg"]};font-weight:600;font-size:14px">{ico("arrow",16,"currentColor",2)}Ouvrir la fiche</a>{btn("Prévenir le propriétaire")}</div>'
        + f'<div style="margin-top:22px;font-size:13px;font-weight:600;margin-bottom:4px">À regarder en France</div>'
        + "".join(f'<div style="display:flex;justify-content:space-between;gap:10px;padding:10px 0;border-top:1px solid {C["line"]}"><span><b style="font-family:{MONO}">{c}</b> <span style="color:{C["ink2"]}">{l}</span></span>{pill(s, w)}</div>'
                  for c, l, s, w in [("BRSL", "Les Bruyères", "err", "muette 7 h"), ("CTRG", "Côte-Rouge", "err", "muette 11 h"), ("MRSH", "Le Marais", "err", "muette 1 h"), ("SABL", "Les Sablons", "warn", "à valider"), ("GRNG", "La Grange-Basse", "warn", "à valider")]), "c5")
    if D():
        rows = [f'<tr><td class="m"><a href="{hub.fname("Base-qvnt") if c == "QVNT" else "#"}" style="color:{C["ink"]};text-decoration:underline;text-underline-offset:3px">{c}</a></td><td>{l}</td><td>{o}</td><td class="m">{n}</td><td>{pill(s, STATE_W[s])}</td>'
                f'<td class="m">{r}</td><td class="m">{(str(sg) + " dB-Hz") if sg else "—"}</td><td class="m">{t}</td></tr>' for c, l, o, n, s, r, sg, t in BASES]
        lst = tbl(["Base", "Lieu", "Propriétaire", "Récepteurs", "État", "Rovers", "Signal moyen", "Dernier message"], rows, 860)
    else:
        lst = "".join(f'<a href="{hub.fname("Base-qvnt") if c == "QVNT" else "#"}" style="display:flex;flex-direction:column;gap:5px;padding:12px 0;border-top:1px solid {C["line"]};color:{C["ink"]}">'
                      f'<span style="display:flex;justify-content:space-between;gap:10px"><span><b style="font-family:{MONO}">{c}</b> <span style="color:{C["ink2"]}">{l}</span></span>{pill(s, STATE_W[s])}</span>'
                      f'<span style="font-size:12.5px;color:{C["mut"]}">{o} · {n} réc. · {r} rovers · {t}</span></a>' for c, l, o, n, s, r, sg, t in BASES)
    pager = f'<div style="display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap;margin-top:14px;font-size:13px;color:{C["mut"]}"><span>1 à 12 sur 61, triées par état puis par code</span><div style="display:flex;gap:8px">{btn("Précédentes")}{btn("Suivantes","arrow")}</div></div>'
    table = card("antenna", "Liste des bases · France", "61", lst + pager, "c12")
    return wrap("bases", 0, f'{head}{zone}{filters()}<div class="g">{mp}{sel}{table}</div>')

# ------------------------------------------------------------------ fiche d'une base
def fiche():
    head = (crumb([("Bases", hub.fname("Bases")), ("France", hub.fname("Bases")), ("QVNT", None)]) +
            page_head("Ferme des Quatre-Vents", "Base QVNT, 3 récepteurs, propriétaire J. Morel. Reliée au hub depuis le 3 décembre 2026.",
                      chipc("ok", "Diffuse depuis 7 h 11 min") + btn("Écrire au propriétaire") + btn("Mettre en pause", "pause")))
    tabs = ptabs([("Qualité", ""), ("Historique", ""), ("Mises à jour", "1"), ("Récepteurs", ""), ("Accès et droits", "")], 0, "Parties de la fiche")
    k = (f'<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:10px">'
         + kpi("Disponibilité", "99,58", "%", "30 jours · 3 coupures") + kpi("Signal moyen", "43", "dB-Hz", "33 satellites suivis") + kpi("Rovers servis", "11", "en ce moment", "pic : 19 hier à 09:40")
         + kpi("Rovers en RTK fixé", "94,1", "%", "rovers à moins de 20 km") + kpi("Âge des corrections", "0,9", "s", "médiane, côté rover") + '</div></section>')
    days = []
    r = random.Random(3)
    for i in range(30):
        v = 100 if r.random() > .12 else round(r.uniform(97.5, 99.8), 1)
        if i == 27: v = 95.8
        kind = "ok" if v >= 99.5 else ("warn" if v >= 97 else "err")
        h = 20 + (v-95)/5*60
        days.append(f'<div title="{v} %" class="{ {"warn":"hw","err":"he"}.get(kind,"") }" style="flex:1 1 0;height:{h:.0f}px;border-radius:3px;background:{C[kind]};opacity:{.6 if kind == "ok" else 1}"></div>')
    avail = card("clock", "Disponibilité, 30 derniers jours", "un bâton par jour",
                 f'<div role="img" aria-label="Disponibilité par jour sur 30 jours, une journée à 95,8 %" style="display:flex;align-items:flex-end;gap:4px;height:84px">{"".join(days)}</div>'
                 f'<div style="display:flex;justify-content:space-between;font-family:{MONO};font-size:11.5px;color:{C["mut"]};margin-top:8px"><span>7 nov.</span><span>6 déc.</span></div>'
                 f'<p style="margin:10px 0 0;font-size:13px;color:{C["ink2"]}">Le 3 décembre : 1 h 01 sans diffusion, coupure Internet du site.</p>', "c6")
    n = 288
    sig = line_chart([("Récepteur 1 · Toit nord", walk(1, n, 43, 1.6, .6), C["G"], ""), ("Récepteur 2 · Mât sud", walk(2, n, 44, 1.2, .5), C["E"], "6 4"), ("Récepteur 3 · Banc d'essai", walk(3, n, 38, 2, .8), C["B"], "2 4")],
                     30, 50, 170, ylab=("50", "40", "30"), aria="Signal moyen des trois récepteurs sur 24 heures")
    sigc = card("flux", "Signal moyen par récepteur", "dB-Hz, 24 heures", sig, "c6")
    rx = [("1", "Toit nord", "Septentrio mosaic-X5", "QVNT", "33/38", "43", "4.14.0", "ok"), ("2", "Mât sud", "Unicore UM980", "QVNS", "31/34", "44", "R4.10", "ok"), ("3", "Banc d'essai", "Quectel LC29H", "QVNE", "24/29", "38", "AA 2.0 → AB 1.1", "ok")]
    if D():
        rows = [f'<tr><td class="m">{i}</td><td>{nm}</td><td>{m}</td><td class="m">{mp}</td><td>{pill(k_, "Diffuse")}</td><td class="m">{s}</td><td class="m">{c}</td><td class="m">{fw}</td></tr>' for i, nm, m, mp, s, c, fw, k_ in rx]
        rxt = tbl(["N°", "Nom", "Modèle", "Montage", "État", "Satellites", "Signal", "Micrologiciel"], rows, 760)
    else:
        rxt = "".join(f'<div style="padding:12px 0;border-top:1px solid {C["line"]};display:flex;flex-direction:column;gap:4px"><span><b style="font-family:{MONO}">{mp}</b> · {nm}</span><span style="font-size:12.5px;color:{C["mut"]}">{m} · {s} sat. · {c} dB-Hz · {fw}</span></div>' for i, nm, m, mp, s, c, fw, k_ in rx)
    rxc = card("antenna", "Récepteurs", "3 sur 4 places", rxt, "c7")
    upd = card("down", "Mises à jour", "1 proposée",
        f'<div style="display:flex;flex-direction:column;gap:4px;padding-bottom:12px"><span style="font-size:14.5px;font-weight:600">Station RTK Community 2.9.0</span>'
        f'<span style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">Installée : 2.8.3. Reprise plus rapide après une coupure Internet, correctif de sécurité.</span></div>'
        + kv("Micrologiciel du récepteur 3", "AB 1.1 disponible", C["warn"]) + kv("Récepteurs 1 et 2", "à jour") +
        f'<p style="margin:12px 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Le hub propose, le propriétaire décide : rien n’est installé d’office sur la station ni sur ses récepteurs.</p>'
        f'<div style="display:flex;gap:10px;flex-wrap:wrap">{btn("Proposer au propriétaire","arrow","solid",C["ink"])}{btn("Voir les notes de version")}</div>', "c5")
    jr = card("clock", "Historique", "derniers évènements", evrow("10:21", "Demande d’appairage du récepteur 3 (QVNE), code K7Q2-9XMP.", "warn", "station") + evrow("03:18", "Diffusion rétablie d’elle-même après 6 min.", "ok", "hub")
              + evrow("03:12", "Plus aucune correction reçue : Internet absent sur le site.", "warn", "hub") + evrow("hier", "Réglages envoyés à la station, révision 214.", "mut", "Camille")
              + evrow("3 déc.", "Position de référence validée (écart 4 mm).", "mut", "Malik") + evrow("3 déc.", "Base reliée au hub.", "mut", "J. Morel"), "c7")
    pos = card("pin", "Position de référence", "validée",
        kv("Validée le", "3 déc. 2026, par Malik") + kv("Écart depuis", "4 mm") + kv("Précision", "± 8 mm · ± 14 mm") + kv("Coordonnées", "masquées dans la maquette") +
        f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Si la base bouge de plus de 2 cm, une alerte est levée et la diffusion peut être suspendue.</p>', "c5")
    return wrap("bases", 0, f'{head}{tabs}<div class="g">{k}{avail}{sigc}{rxc}{upd}{jr}{pos}</div>')

# ------------------------------------------------------------------ réglages du caster
def caster():
    head = page_head("Réglages du caster", "Le caster distribue les corrections aux rovers. Chaque réglage a un choix recommandé, marqué ; vous pouvez tous les prendre d’un coup.",
                     f'<a href="#" style="display:inline-flex;align-items:center;gap:8px;min-height:48px;padding:0 20px;border-radius:12px;background:{C["ok"]};color:{C["onacc"]};font-weight:600;font-size:15px">{ico("check",18,"currentColor",2.2)}Prendre les choix recommandés</a>')
    state = (f'<section class="p c12" style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">{chipc("ok","Caster en service")}'
             + "".join(f'<span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:12px;color:{C["mut"]}">{k_}</span><span style="font-family:{MONO};font-size:14.5px">{v}</span></span>' for k_, v in
                       [("Sessions", "412 rovers · 139 sources"), ("Débit sortant", "3,1 Mo/s"), ("Sourcetable", "régénérée à 10:21"), ("Dernier rechargement", "hier 18:40")])
             + f'<span style="margin-left:auto;display:flex;gap:10px;flex-wrap:wrap">{btn("Régénérer la sourcetable","retry")}{btn("Recharger sans couper","retry")}</span></section>')
    tabs = ptabs([("Accès et sécurité", "2"), ("Ports et chiffrement", "1"), ("Sourcetable", ""), ("Limites", "1"), ("Journal", "")], 1, "Onglets des réglages du caster")
    body = (setting("Ports d’écoute", "Les rovers se connectent par ces ports. Le port 443 chiffré passe presque partout, même sur les réseaux mobiles qui bloquent 2101.",
                    [("Port 2101 seulement", "Le port habituel du NTRIP, non chiffré."), ("Port 443 chiffré seulement", "Tout est chiffré ; les rovers anciens ne pourront plus se connecter."),
                     ("2101 et 443 chiffré", "Les deux en même temps : les anciens rovers continuent, les nouveaux sont protégés.", True, True)])
            + setting("Certificat du port chiffré", "Il prouve aux rovers qu’ils parlent bien à votre caster.",
                      [("Automatique, renouvelé seul", "Un certificat gratuit, renouvelé tous les 60 jours sans rien faire.", True), ("Fichier fourni par vous", "Expire le 14 février 2027 : il faudra penser à le remplacer.", False, True)], differs=True)
            + setting("Versions NTRIP acceptées", "NTRIP 2.0 est la version actuelle. Beaucoup de rovers ne parlent encore que la 1.0.",
                      [("1.0 et 2.0", "Tous les rovers peuvent se connecter.", True, True), ("2.0 seulement", "Plus strict ; refuse une partie des rovers en service.")]))
    preview = card("sliders", "Ce que changera « Prendre les choix recommandés »", "4 réglages",
        "".join(f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="font-size:12.5px;color:{C["mut"]}">{t} · {tab}</span>'
                f'<span style="font-size:14px;display:flex;gap:8px;flex-wrap:wrap;align-items:center"><s style="color:{C["mut"]}">{o}</s><span aria-hidden="true">→</span><b style="font-weight:600">{n_}</b></span></div>'
                for t, tab, o, n_ in [("Certificat", "Ports et chiffrement", "fichier fourni", "automatique"), ("Mots de passe faux", "Accès et sécurité", "jamais bloquer", "bloquer 15 min après 10 essais"),
                                      ("Comptes sans 2e facteur", "Accès et sécurité", "permis", "demandé aux opérateurs"), ("Source muette", "Limites", "coupée après 60 s", "coupée après 30 s")])
        + f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Les rovers connectés ne sont pas coupés : les changements s’appliquent au prochain rechargement, sans interruption.</p>', "c4")
    main = f'<section class="p c8">{panel_head("cast","Ports et chiffrement","3 réglages")}{body}</section>'
    return wrap("reseau", 0, f'{head}<div class="g">{state}</div>{tabs}<div class="g">{main}{preview}</div>')

# ------------------------------------------------------------------ assistant du secours
def secours():
    head = page_head("Machine de secours", "Si le hub tombe en panne, une seconde machine reprend le service. L’assistant pose ses questions une à une ; rien ne change tant que vous n’avez pas tout relu.",
                     chipc("warn", "Bascule automatique coupée") )
    steps = card("chip", "Les étapes", "3 sur 6", stepper([("Machine de secours", "secours.rtkc.example"), ("Copie des données", "copie synchrone, retard 0,4 s"),
        ("Isolement de l’ancienne machine", "à choisir"), ("Règle de bascule", ""), ("Essai de bascule", ""), ("Relecture et mise en route", "")], 2), "c4")
    q = (f'<span style="font:600 12px {MONO};color:{C["mut"]};letter-spacing:.08em">QUESTION 3 SUR 6</span>'
         f'<h2 style="margin:8px 0 10px;font-family:{DISP};font-size:26px;font-weight:600;letter-spacing:-.01em;line-height:1.2">Comment empêcher l’ancienne machine de répondre encore, une fois la machine de secours en service ?</h2>'
         f'<p style="margin:0 0 18px;font-size:14.5px;line-height:1.6;color:{C["ink2"]};max-width:64ch">Si les deux machines se croient en service en même temps, elles écrivent chacune de leur côté et les données se contredisent. '
         f'Avant de prendre la main, la machine de secours doit donc pouvoir <b>isoler</b> l’ancienne : la couper, ou lui retirer son adresse.</p>'
         f'<div role="radiogroup" aria-label="Moyen d’isolement" style="display:flex;flex-direction:column;gap:10px">'
         + option("iso", "Un boîtier d’isolement indépendant", "Une prise ou un interrupteur pilotable, branché sur l’alimentation de l’ancienne machine, joignable par un autre chemin qu’Internet. C’est le plus sûr.", True, True)
         + option("iso", "La coupure par l’hébergeur", "La machine de secours demande à l’hébergeur d’arrêter l’ancienne. Marche si l’hébergeur répond, ce qui n’est pas garanti pendant une panne.")
         + option("iso", "Je n’ai pas encore de moyen", "La bascule restera manuelle : vous serez prévenu, et c’est vous qui la lancerez après avoir vérifié que l’ancienne machine est arrêtée.")
         + '</div>'
         + f'<div style="margin-top:18px;padding:14px 16px;border-radius:12px;border:1px dashed {C["line"]};display:flex;flex-direction:column;gap:12px">'
           f'<span style="font-size:13.5px;font-weight:600">Boîtier d’isolement</span><div class="fg fg2">{field("Adresse du boîtier", "isolement.rtkc.example")}{field("Sortie à couper", "Prise 2 · hub principal", "select", opts=["Prise 1 · routeur", "Prise 2 · hub principal"])}</div>'
           f'<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">{btn("Tester sans couper","retry")}<span style="font-size:13px;color:{C["mut"]}">Le test vérifie que le boîtier répond, sans rien éteindre.</span></div></div>'
         + f'<div style="display:flex;justify-content:space-between;gap:10px;flex-wrap:wrap;margin-top:22px">{btn("Question précédente")}{btn("Question suivante","arrow","solid",C["ink"])}</div>')
    qc = f'<section class="p c8">{q}</section>'
    rule = card("clock", "Ce qui se passera en cas de panne", "quand tout sera en place",
        check("ok", "Détection", "La machine de secours interroge le hub toutes les 7,5 s au plus. Après 30 s d’échecs sans interruption, elle décide de prendre la main.")
        + check("ok", "Isolement, puis bascule", "Elle isole l’ancienne machine, puis reprend le service. Durée mesurée lors du dernier essai : 35,59 s.")
        + check("warn", "Retour à la normale", "Jamais automatique : vous relancez l’ancienne machine en secours, après une remise à niveau de ses données.")
        + check("err", "Aujourd’hui", "Sans moyen d’isolement choisi, la bascule automatique reste coupée. Vous serez prévenu en cas de panne."), "c4")
    done = card("check", "Déjà réglé", "",
        kv("Machine de secours", "secours.rtkc.example") + kv("Lieu", "autre hébergeur, autre pays") + kv("Copie des données", "synchrone · retard 0,4 s", C["ok"]) + kv("Dernier essai de bascule", "28 nov. · 35,59 s"), "c4")
    return wrap("systeme", 1, f'{head}<div class="g">{qc}<div class="c4" style="display:flex;flex-direction:column;gap:20px;min-width:0">{steps.replace(" c4\"", "\"")}{rule.replace(" c4\"", "\"")}{done.replace(" c4\"", "\"")}</div></div>')

# ------------------------------------------------------------------ textes légaux
def legaux():
    head = page_head("Textes légaux", "Les textes que voient les utilisateurs du réseau. Les modèles sont prêts : il reste à remplir les cases propres à votre organisation.",
                     btn("Voir comme un utilisateur", "eye") + btn("Publier", "check", "solid", C["ink"]))
    docs = [("Mentions légales", "4 cases à remplir", "warn", True), ("Conditions d’utilisation", "2 cases à remplir", "warn", False), ("Politique de confidentialité", "1 case à remplir", "warn", False),
            ("Licence des corrections", "complet · publié le 3 déc.", "ok", False), ("Cookies et traceurs", "complet · aucun traceur", "ok", False)]
    dl = "".join(f'<a href="#"{" aria-current=\"page\"" if on else ""} style="display:flex;flex-direction:column;gap:4px;padding:12px 14px;border-radius:12px;border:1px solid {C["ink2"] if on else "transparent"};background:{C["p2"] if on else "transparent"};color:{C["ink"]}">'
                 f'<span style="font-size:14.5px;font-weight:600">{t}</span>{pill(k_, s)}</a>' for t, s, k_, on in docs)
    side = card("box", "Documents", "5", dl + f'<div style="margin-top:12px;padding-top:12px;border-top:1px solid {C["line"]};font-size:13px;color:{C["mut"]}">Langues : français, anglais. Chaque case remplie sert aux deux langues.</div>', "c3")
    fields = (f'<div class="fg fg2">' + field("Nom de l’organisation", "Association Réseau Bocage (démo)", hint="Tel qu’il apparaît dans les statuts.")
              + field("Forme juridique", "Association loi 1901", "select", opts=["Association loi 1901", "Entreprise", "Collectivité", "Particulier"])
              + field("Adresse du siège", "", hint="À remplir", cls="bad") + field("Responsable de la publication", "", hint="À remplir : une personne, avec son rôle", cls="bad")
              + field("Adresse de contact", "contact@reseau-bocage.example") + field("Numéro d’identification (SIREN, RNA…)", "", hint="À remplir, si vous en avez un", cls="bad")
              + field("Hébergeur du hub", "", hint="À remplir : nom et adresse de l’hébergeur", cls="bad") + field("Délégué à la protection des données", "Non désigné", "select", opts=["Non désigné", "Désigné"]) + '</div>')
    mk = lambda t: f'<mark style="background:{a(C["warn"],22)};color:{C["ink"]};padding:0 4px;border-radius:4px;border-bottom:2px dashed {C["warn"]}">{t}</mark>'
    preview = (f'<div style="margin-top:20px;padding:20px 22px;border-radius:12px;background:{C["p2"]};border:1px solid {C["line"]};font-size:14px;line-height:1.7;color:{C["ink2"]}">'
               f'<div style="font:600 12px {MONO};letter-spacing:.08em;color:{C["mut"]};margin-bottom:10px">APERÇU DU TEXTE</div>'
               f'<p style="margin:0 0 10px">Le site et le service de corrections sont édités par <b style="color:{C["ink"]}">Association Réseau Bocage (démo)</b>, association loi 1901, dont le siège est situé {mk("[adresse du siège]")}, '
               f'identifiée sous le numéro {mk("[numéro]")}.</p><p style="margin:0 0 10px">Responsable de la publication : {mk("[nom et rôle]")}. Contact : contact@reseau-bocage.example.</p>'
               f'<p style="margin:0">Le service est hébergé par {mk("[hébergeur et adresse]")}.</p></div>')
    note = f'<p style="margin:16px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Ces modèles aident à ne rien oublier ; ils ne remplacent pas l’avis d’un juriste.</p>'
    save = f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:18px">{btn("Enregistrer le brouillon")}<span style="align-self:center;font-size:13px;color:{C["mut"]}">Publication possible quand les 4 cases seront remplies.</span></div>'
    ed = f'<section class="p c9" style="grid-column:span 9">{panel_head("sliders","Mentions légales","4 cases à remplir")}{fields}{preview}{note}{save}</section>' if D() else card("sliders", "Mentions légales", "4 cases à remplir", fields + preview + note + save)
    return wrap("systeme", 6, f'{head}<div class="g">{side}{ed}</div>')

# ------------------------------------------------------------------ comptes et droits
def comptes():
    head = page_head("Comptes et droits", "Qui peut entrer dans le hub, et ce que chacun a le droit de faire. Un propriétaire ne voit que ses bases.",
                     btn("Inviter une personne", "plus", "solid", C["ink"]))
    tabs = ptabs([("Personnes", ""), ("Rôles et droits", ""), ("Comptes IA", "2"), ("Appareils connectés", "")], 0, "Parties des comptes")
    people = [("Camille Durand", "camille@reseau-bocage.example", "Administratrice", "toutes", True, "maintenant"), ("Malik Haddad", "malik@reseau-bocage.example", "Opérateur", "toutes", True, "il y a 2 h"),
              ("Jeanne Morel", "jeanne.morel@example.org", "Propriétaire", "QVNT, QVNS, QVNE", True, "hier"), ("Inès Faure", "ines.faure@example.org", "Propriétaire", "MOUL", False, "3 déc."),
              ("Lucas Bernard", "lucas@example.net", "Lecteur", "toutes, sans positions", True, "28 nov."), ("Awa Sarr", "awa.sarr@example.org", "Propriétaire · invitation", "BAOB", None, "envoyée hier")]
    def fa(x): return pill("ok", "activée") if x else (pill("warn", "non activée") if x is False else f'<span style="font-size:13px;color:{C["mut"]}">—</span>')
    if D():
        rows = [f'<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:{C["ink"]};font-weight:500">{n}</span><span style="font-size:12.5px;color:{C["mut"]}">{m}</span></div></td><td>{r}</td><td>{b}</td><td>{fa(f2)}</td><td class="m">{t}</td>'
                f'<td><button type="button" class="ib" aria-label="Modifier {n}">{ico("sliders",16)}</button></td></tr>' for n, m, r, b, f2, t in people]
        pl = tbl(["Personne", "Rôle", "Bases", "Double vérification", "Dernière venue", ""], rows, 820)
    else:
        pl = "".join(f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="font-weight:600">{n}</span><span style="font-size:13px;color:{C["ink2"]}">{r} · {b}</span>'
                     f'<span style="display:flex;gap:10px;align-items:center;font-size:12.5px;color:{C["mut"]}">{fa(f2)} · {t}</span></div>' for n, m, r, b, f2, t in people)
    pc = card("user", "Personnes", "5 comptes, 1 invitation", pl + f'<div style="margin-top:14px;padding:12px 14px;border-radius:12px;border:1px solid {a(C["warn"],45)};background:{a(C["warn"],8)};font-size:13.5px;line-height:1.5;color:{C["ink2"]}" class="hw">'
                                          f'<div style="display:flex;align-items:center;gap:10px 16px;flex-wrap:wrap"><span style="flex:1 1 300px"><b style="color:{C["ink"]}">Inès Faure</b> n’a pas activé la double vérification, alors qu’elle peut régler la base MOUL.</span>{btn("Lui rappeler")}</div></div>', "c8")
    R = ["Administrateur", "Opérateur", "Propriétaire", "Lecteur"]
    rights = [("Voir l’état du réseau", "oui", "oui", "ses bases", "oui"), ("Voir les positions exactes", "oui", "oui", "ses bases", "non"),
              ("Valider un appairage", "oui", "oui", "non", "non"), ("Régler une base", "oui", "oui", "ses bases", "non"), ("Proposer une mise à jour", "oui", "oui", "non", "non"),
              ("Régler le caster", "oui", "non", "non", "non"), ("Gérer les comptes", "oui", "non", "non", "non")]
    def cell(v):
        if v == "oui": return f'<span role="img" aria-label="oui" style="color:{C["ok"]};display:inline-flex">{ico("check",16,C["ok"],2.4)}</span>'
        if v == "non": return f'<span role="img" aria-label="non" style="color:{C["mut"]};display:inline-flex">{ico("close",15,C["mut"],2)}</span>'
        return f'<span style="font-size:12px;color:{C["ink2"]}">{v}</span>'
    mx = "".join(f'<tr><td style="white-space:normal">{t}</td>' + "".join(f'<td style="text-align:center">{cell(v)}</td>' for v in vs) + '</tr>' for t, *vs in rights)
    matrix = card("sliders", "Ce que permet chaque rôle", "",
                  f'<div class="tbl"><table style="min-width:420px"><thead><tr><th>Droit</th>' + "".join(f'<th style="text-align:center;white-space:normal">{r}</th>' for r in R) + f'</tr></thead><tbody>{mx}</tbody></table></div>', "c5")
    ia = card("chip", "Comptes IA", "2 propositions à relire",
        f'<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:{C["ink2"]}">Un compte IA <b>propose</b> ; une personne opérateur ou administrateur <b>accepte ou refuse</b>. Il n’agit jamais seul.</p>'
        + kv("Agent de veille", "clé ai1.••••••••7Q2") + kv("Droits", "voir le réseau, proposer") +
        "".join(f'<div style="display:flex;gap:10px 12px;align-items:center;flex-wrap:wrap;padding:12px 0;border-top:1px solid {C["line"]}"><div style="flex:1 1 220px;min-width:0;display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">{t}</span><span style="font-size:12.5px;color:{C["mut"]}">{s}</span></div>'
                f'<div style="display:flex;gap:8px">{btn("Refuser")}{btn("Accepter","check")}</div></div>' for t, s in [("Prévenir le propriétaire de BRSL", "base muette depuis 7 h · proposé à 10:20"), ("Mettre CTRG en pause dans la sourcetable", "évite d’envoyer des rovers vers une base muette · 10:22")]), "c7")
    dev = card("eye", "Votre compte", "Camille Durand",
        kv("Double vérification", "activée", C["ok"]) + kv("Codes de secours", "8 sur 10 restants") + kv("Appareils connectés", "2 · ordinateur, téléphone") +
        f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">{btn("Changer le mot de passe")}{btn("Déconnecter les autres appareils")}</div>', "c4")
    return wrap("systeme", 7, f'{head}{tabs}<div class="g">{pc}{dev}{matrix}{ia}</div>')

PAGES = [("Bases", "Bases › Liste et carte", bases), ("Base-qvnt", "Bases › Fiche de la base QVNT", fiche), ("Caster", "Réseau › Réglages du caster", caster),
         ("Secours", "Système › Assistant du secours", secours), ("Textes-legaux", "Système › Textes légaux", legaux), ("Comptes", "Système › Comptes et droits", comptes)]

# ------------------------------------------------------------------ anglais
import en as _en
_T = {
 ", association loi 1901, dont le siège est situé": ", a non-profit association (1901 law), with its registered office at", ", identifiée sous le numéro": ", registered under number",
 ". Contact : contact@reseau-bocage.example.": ". Contact: contact@reseau-bocage.example.", ". Il n’agit jamais seul.": ". It never acts alone.",
 "1 proposée": "1 offered", "1 à 12 sur 61, triées par état puis par code": "1 to 12 of 61, sorted by state then code", "2 propositions à relire": "2 proposals to review",
 "2.8.3 · 2.9.0 proposée": "2.8.3 · 2.9.0 offered", "2101 et 443 chiffré": "2101 and encrypted 443", "3 réglages": "3 settings", "3 sur 4 places": "3 of 4 slots", "3 sur 6": "3 of 6",
 "30 jours · 3 coupures": "30 days · 3 outages", "33 satellites suivis": "33 satellites tracked", "4 réglages": "4 settings",
 "61 bases en France, sur 148 dans tout le réseau. Choisissez une zone sur la carte, ou cherchez une base par son code, son lieu ou son propriétaire.": "61 bases in France, out of 148 in the whole network. Pick an area on the map, or search for a base by code, place or owner.",
 "8 sur 10 restants": "8 of 10 left", "; une personne opérateur ou administrateur": "; an operator or administrator", "AB 1.1 disponible": "AB 1.1 available", "APERÇU DU TEXTE": "TEXT PREVIEW",
 "Accès et droits": "Access and rights", "Accès et sécurité": "Access and security", "Administratrice · toutes": "Administrator · all", "Adresse de contact": "Contact address",
 "Adresse du boîtier": "Device address", "Adresse du siège": "Registered office address", "Agent de veille": "Watch agent", "Appareils connectés": "Signed-in devices",
 "Association loi 1901": "Non-profit association (1901 law)", "Aujourd’hui": "Today", "Automatique, renouvelé seul": "Automatic, renews itself", "Bascule automatique coupée": "Automatic failover off",
 "Base choisie sur la carte": "Base picked on the map", "Base reliée au hub.": "Base linked to the hub.", "Boîtier d’isolement": "Isolation device", "Calculs GNSS": "GNSS processing",
 "Carte de la France : 61 bases, positions inventées": "Map of France: 61 bases, made-up positions", "Carte · France": "Map · France", "Caster en service": "Caster running",
 "Ce que changera « Prendre les choix recommandés »": "What “Use the recommended choices” will change", "Ce que permet chaque rôle": "What each role allows",
 "Ce qui se passera en cas de panne": "What will happen if the hub fails", "Certificat du port chiffré": "Certificate for the encrypted port", "Certificat · Ports et chiffrement": "Certificate · Ports and encryption",
 "Ces modèles aident à ne rien oublier ; ils ne remplacent pas l’avis d’un juriste.": "These templates help you forget nothing; they do not replace advice from a lawyer.",
 "Chercher une base": "Search for a base", "Codes de secours": "Recovery codes",
 "Comment empêcher l’ancienne machine de répondre encore, une fois la machine de secours en service ?": "How do we stop the old machine from still answering once the standby machine has taken over?",
 "Comptes IA": "AI accounts", "Comptes et droits": "Accounts and rights", "Comptes sans 2e facteur · Accès et sécurité": "Accounts without a second factor · Access and security",
 "Conditions d’utilisation": "Terms of use", "Cookies et traceurs": "Cookies and trackers", "Copie des données": "Data copy",
 "Demande d’appairage du récepteur 3 (QVNE), code K7Q2-9XMP.": "Pairing request from receiver 3 (QVNE), code K7Q2-9XMP.", "Dernier essai de bascule": "Last failover test",
 "Dernier rechargement": "Last reload", "Dernière venue": "Last seen", "Diffuse (56)": "Broadcasting (56)", "Différent du choix recommandé": "Differs from the recommended choice",
 "Disponibilité par jour sur 30 jours, une journée à 95,8 %": "Availability per day over 30 days, one day at 95.8 %", "Disponibilité, 30 derniers jours": "Availability, last 30 days",
 "Disponibilité, 30 jours": "Availability, 30 days", "Double vérification": "Two-step verification", "Déconnecter les autres appareils": "Sign out other devices", "Déjà réglé": "Already set",
 "Délégué à la protection des données": "Data protection officer",
 "Elle isole l’ancienne machine, puis reprend le service. Durée mesurée lors du dernier essai : 35,59 s.": "It isolates the old machine, then takes over. Time measured at the last test: 35.59 s.",
 "Enregistrer le brouillon": "Save draft", "Essai de bascule": "Failover test", "Exporter la liste": "Export the list", "Fichier fourni par vous": "File you provide", "Fil d’Ariane": "Breadcrumb",
 "Forme juridique": "Legal form", "Gérer les comptes": "Manage accounts", "Hébergeur du hub": "Hub host", "Il prouve aux rovers qu’ils parlent bien à votre caster.": "It proves to rovers that they are talking to your caster.",
 "Installée : 2.8.3. Reprise plus rapide après une coupure Internet, correctif de sécurité.": "Installed: 2.8.3. Faster recovery after an Internet outage, security fix.",
 "Inviter une personne": "Invite someone", "Isolement de l’ancienne machine": "Isolating the old machine", "Isolement, puis bascule": "Isolation, then failover",
 "Jamais automatique : vous relancez l’ancienne machine en secours, après une remise à niveau de ses données.": "Never automatic: you restart the old machine as standby, after bringing its data up to date.",
 "Je n’ai pas encore de moyen": "I have no means yet",
 "La bascule restera manuelle : vous serez prévenu, et c’est vous qui la lancerez après avoir vérifié que l’ancienne machine est arrêtée.": "Failover stays manual: you will be notified, and you start it yourself after checking the old machine is off.",
 "La coupure par l’hébergeur": "Shutdown by the host",
 "La machine de secours demande à l’hébergeur d’arrêter l’ancienne. Marche si l’hébergeur répond, ce qui n’est pas garanti pendant une panne.": "The standby machine asks the host to stop the old one. Works if the host answers, which is not guaranteed during an outage.",
 "Langues : français, anglais. Chaque case remplie sert aux deux langues.": "Languages: French, English. Each filled field serves both languages.",
 "Le caster distribue les corrections aux rovers. Chaque réglage a un choix recommandé, marqué ; vous pouvez tous les prendre d’un coup.": "The caster delivers corrections to rovers. Each setting has a marked recommended choice; you can take them all at once.",
 "Le hub propose, le propriétaire décide : rien n’est installé d’office sur la station ni sur ses récepteurs.": "The hub offers, the owner decides: nothing is installed automatically on the station or its receivers.",
 "Le port habituel du NTRIP, non chiffré.": "The usual NTRIP port, not encrypted.", "Le service est hébergé par": "The service is hosted by",
 "Le site et le service de corrections sont édités par": "The site and the correction service are published by", "Le test vérifie que le boîtier répond, sans rien éteindre.": "The test checks that the device answers, without switching anything off.",
 "Lecteur · toutes, sans positions": "Reader · all, without positions", "Les deux en même temps : les anciens rovers continuent, les nouveaux sont protégés.": "Both at once: older rovers keep working, newer ones are protected.",
 "Les rovers connectés ne sont pas coupés : les changements s’appliquent au prochain rechargement, sans interruption.": "Connected rovers are not cut off: changes apply at the next reload, without interruption.",
 "Les textes que voient les utilisateurs du réseau. Les modèles sont prêts : il reste à remplir les cases propres à votre organisation.": "The texts the network's users see. The templates are ready: only the fields specific to your organisation remain to fill.",
 "Les étapes": "Steps", "Licence des corrections": "Corrections licence", "Liste des bases · France": "Base list · France", "Logiciel de la Station": "Station software", "Lui rappeler": "Send a reminder",
 "Mentions légales": "Legal notice", "Mettre CTRG en pause dans la sourcetable": "Pause CTRG in the sourcetable", "Mettre en pause": "Pause", "Micrologiciel du récepteur 3": "Receiver 3 firmware",
 "Mots de passe faux · Accès et sécurité": "Wrong passwords · Access and security", "Moyen d’isolement": "Isolation method", "Muette (3)": "Silent (3)",
 "NTRIP 2.0 est la version actuelle. Beaucoup de rovers ne parlent encore que la 1.0.": "NTRIP 2.0 is the current version. Many rovers still only speak 1.0.",
 "Niveau pays : les bases sont montrées une à une": "Country level: bases are shown one by one", "Nom de l’organisation": "Organisation name", "Non désigné": "Not appointed",
 "Numéro d’identification (SIREN, RNA…)": "Registration number (SIREN, RNA…)", "Onglets des réglages du caster": "Caster settings tabs", "Opérateur · toutes": "Operator · all", "Ouvrir la fiche": "Open the record",
 "Parties de la fiche": "Record sections", "Parties des comptes": "Account sections", "Plus aucune correction reçue : Internet absent sur le site.": "No more corrections received: no Internet on site.",
 "Plus strict ; refuse une partie des rovers en service.": "Stricter; refuses some of the rovers in use.", "Politique de confidentialité": "Privacy policy", "Ports d’écoute": "Listening ports",
 "Ports et chiffrement": "Ports and encryption", "Prendre les choix recommandés": "Use the recommended choices", "Prise 1 · routeur": "Outlet 1 · router", "Prise 2 · hub principal": "Outlet 2 · main hub",
 "Proposer au propriétaire": "Offer to the owner", "Proposer une mise à jour": "Offer an update", "Propriétaire · MOUL": "Owner · MOUL", "Propriétaire · QVNT, QVNS, QVNE": "Owner · QVNT, QVNS, QVNE",
 "Propriétaire · invitation": "Owner · invitation", "Propriétaire · invitation · BAOB": "Owner · invitation · BAOB", "Prévenir le propriétaire": "Notify the owner", "Prévenir le propriétaire de BRSL": "Notify the owner of BRSL",
 "QUESTION 3 SUR 6": "QUESTION 3 OF 6", "Question précédente": "Previous question", "Question suivante": "Next question",
 "Qui peut entrer dans le hub, et ce que chacun a le droit de faire. Un propriétaire ne voit que ses bases.": "Who can enter the hub, and what each person may do. An owner only sees their own bases.",
 "Recharger sans couper": "Reload without cutting", "Relecture et mise en route": "Review and start", "Relier une base": "Link a base", "Responsable de la publication": "Publication director",
 "Responsable de la publication :": "Publication director:", "Retour à la normale": "Back to normal", "Rovers en RTK fixé": "Rovers in RTK fix", "Règle de bascule": "Failover rule", "Récepteurs 1 et 2": "Receivers 1 and 2",
 "Réglages du caster": "Caster settings", "Réglages envoyés à la station, révision 214.": "Settings sent to the station, revision 214.", "Régler le caster": "Configure the caster", "Régler une base": "Configure a base",
 "Régénérer la sourcetable": "Regenerate the sourcetable", "Rôles et droits": "Roles and rights",
 "Sans moyen d’isolement choisi, la bascule automatique reste coupée. Vous serez prévenu en cas de panne.": "With no isolation method chosen, automatic failover stays off. You will be notified if the hub fails.",
 "Si le hub tombe en panne, une seconde machine reprend le service. L’assistant pose ses questions une à une ; rien ne change tant que vous n’avez pas tout relu.": "If the hub fails, a second machine takes over. The assistant asks its questions one at a time; nothing changes until you have reviewed everything.",
 "Si les deux machines se croient en service en même temps, elles écrivent chacune de leur côté et les données se contredisent. Avant de prendre la main, la machine de secours doit donc pouvoir": "If both machines believe they are in service at the same time, each writes on its own side and the data contradict each other. Before taking over, the standby machine must therefore be able to",
 "Signal moyen des trois récepteurs sur 24 heures": "Mean signal of the three receivers over 24 hours", "Signal moyen par récepteur": "Mean signal per receiver", "Sortie à couper": "Outlet to cut",
 "Source muette · Limites": "Silent source · Limits", "Tel qu’il apparaît dans les statuts.": "As it appears in the articles of association.", "Tester sans couper": "Test without cutting", "Textes légaux": "Legal texts",
 "Tous les rovers peuvent se connecter.": "All rovers can connect.", "Tout est chiffré ; les rovers anciens ne pourront plus se connecter.": "Everything is encrypted; older rovers can no longer connect.",
 "Un boîtier d’isolement indépendant": "An independent isolation device", "Un certificat gratuit, renouvelé tous les 60 jours sans rien faire.": "A free certificate, renewed every 60 days with nothing to do.", "Un compte IA": "An AI account",
 "Une prise ou un interrupteur pilotable, branché sur l’alimentation de l’ancienne machine, joignable par un autre chemin qu’Internet. C’est le plus sûr.": "A remotely controlled outlet or switch on the old machine's power, reachable by a path other than the Internet. The safest choice.",
 "Valider un appairage": "Approve a pairing", "Validée le": "Validated on", "Versions NTRIP acceptées": "Accepted NTRIP versions", "Voir comme un utilisateur": "View as a user", "Voir les notes de version": "See release notes",
 "Voir les positions exactes": "See exact positions", "Voir l’état du réseau": "See network status", "Votre compte": "Your account", "[adresse du siège]": "[registered office address]", "[hébergeur et adresse]": "[host and address]",
 "[nom et rôle]": "[name and role]", "[numéro]": "[number]", "accepte ou refuse": "accepts or refuses", "autre hébergeur, autre pays": "other host, other country",
 "base muette depuis 7 h · proposé à 10:20": "base silent for 7 h · proposed at 10:20", "clé ai1.••••••••7Q2": "key ai1.••••••••7Q2", "complet · aucun traceur": "complete · no trackers", "complet · publié le 3 déc.": "complete · published Dec 3",
 "copie synchrone, retard 0,4 s": "synchronous copy, 0.4 s behind", "coupée après 30 s": "cut after 30 s", "coupée après 60 s": "cut after 60 s", "demandé aux opérateurs": "required for operators",
 "derniers évènements": "latest events", "envoyée hier": "sent yesterday", "fichier fourni": "file provided", "jamais bloquer": "never block", "l’ancienne : la couper, ou lui retirer son adresse.": "the old one: switch it off, or take its address away.",
 "masquées dans la maquette": "hidden in the mock-up", "muette 1 h": "silent 1 h", "muette 11 h": "silent 11 h", "muette 7 h": "silent 7 h", "médiane, côté rover": "median, rover side", "non activée": "not enabled",
 "n’a pas activé la double vérification, alors qu’elle peut régler la base MOUL.": "has not enabled two-step verification, although she can configure base MOUL.", "pic : 19 hier à 09:40": "peak: 19 yesterday at 09:40",
 "positions inventées": "made-up positions", "propriétaire : J. Morel": "owner: J. Morel", "quand tout sera en place": "once everything is set", "ses bases": "own bases", "synchrone · retard 0,4 s": "synchronous · 0.4 s behind",
 "toutes, sans positions": "all, without positions", "un bâton par jour": "one bar per day", "voir le réseau, proposer": "see the network, propose", "· 28 nov.": "· Nov 28", "· 3 déc.": "· Dec 3",
 "· Banc d'essai": "· Test bench", "· Mât sud": "· South mast", "· Toit nord": "· North roof", "· envoyée hier": "· sent yesterday", "· hier": "· yesterday", "· maintenant": "· now",
 "À regarder en France": "To check in France", "À remplir": "To fill in", "À remplir : nom et adresse de l’hébergeur": "To fill in: host name and address", "À remplir : une personne, avec son rôle": "To fill in: a person, with their role",
 "À remplir, si vous en avez un": "To fill in, if you have one", "À valider": "To approve", "À valider (2)": "To approve (2)", "Écart depuis": "Drift since", "Écrire au propriétaire": "Write to the owner",
 "à choisir": "to choose", "à jour": "up to date", "évite d’envoyer des rovers vers une base muette · 10:22": "avoids sending rovers to a silent base · 10:22",
 "Diffuse": "Broadcasting", "Muette": "Silent", "toutes": "all", "Administratrice": "Administrator", "Opérateur": "Operator", "Propriétaire": "Owner", "Lecteur": "Reader", "Administrateur": "Administrator",
 "Personnes": "People", "Personne": "Person", "Rôle": "Role", "Droit": "Right", "Récepteurs": "Receivers", "Historique": "History", "Qualité": "Quality", "Mises à jour": "Updates", "Limites": "Limits", "Journal": "Log",
 "Documents": "Documents", "Publier": "Publish", "Refuser": "Refuse", "Accepter": "Accept", "Droits": "Rights", "Précédentes": "Previous", "Suivantes": "Next", "Toutes": "All", "Diffusent": "Broadcasting", "Muettes": "Silent",
 "Changer le mot de passe": "Change password", "Machine de secours": "Standby machine", "Lieu": "Place", "Base": "Base", "État": "State", "Rovers": "Rovers", "Dernier message": "Last message",
 "Récepteur 1 · Toit nord": "Receiver 1 · North roof", "Récepteur 2 · Mât sud": "Receiver 2 · South mast", "Récepteur 3 · Banc d'essai": "Receiver 3 · Test bench", "Bases": "Bases", "Monde": "World",
 "Détection": "Detection", "Ports d’écoute": "Listening ports", "Port 2101 seulement": "Port 2101 only", "Port 443 chiffré seulement": "Encrypted port 443 only", "2.0 seulement": "2.0 only", "1.0 et 2.0": "1.0 and 2.0",
 "Recommandé": "Recommended", "Nom": "Name", "Modèle": "Model", "Montage": "Mount", "Satellites": "Satellites", "Micrologiciel": "Firmware", "Propriétaire ": "Owner",
}
for _b in BASES:
    _fr = f"{_b[2]} · {_b[3]} réc. · {_b[5]} rovers · {_b[7]}"; _t = _b[7].replace("hier", "yesterday").replace("à valider", "to approve")
    _T[_fr] = f"{_b[2]} · {_b[3]} rec. · {_b[5]} rovers · {_t}"
for _m, _s, _c, _fw in [("Septentrio mosaic-X5", "33/38", "43", "4.14.0"), ("Unicore UM980", "31/34", "44", "R4.10"), ("Quectel LC29H", "24/29", "38", "AA 2.0 → AB 1.1")]:
    _T[f"{_m} · {_s} sat. · {_c} dB-Hz · {_fw}"] = f"{_m} · {_s} sats · {_c} dB-Hz · {_fw}"
for _n in ["Awa Sarr", "Camille Durand", "Inès Faure", "Jeanne Morel", "Lucas Bernard", "Malik Haddad"]: _T[f"Modifier {_n}"] = f"Edit {_n}"
for _k, _v in _T.items():
    if _k not in _en.EXACT or _k in ("Diffuse", "Muette", "Muettes", "Toutes"): _en.EXACT[_k] = _v
_en.EXACT.update({"Collectivité": "Local authority", "Coordonnées": "Coordinates", "Désigné": "Appointed", "Entreprise": "Company", "Particulier": "Individual", "Secours": "Standby",
 "Serveur": "Server", "activée": "enabled", "hier": "yesterday", "isoler": "isolate", "permis": "allowed", "validée": "validated", "il y a 2 h": "2 h ago",
 "2 · ordinateur, téléphone": "2 · computer, phone", "5 comptes, 1 invitation": "5 accounts, 1 invitation", "3 déc. 2026, par Malik": "Dec 3 2026, by Malik", "3 déc.": "Dec 3", "28 nov.": "Nov 28",
 "28 nov. · 35,59 s": "Nov 28 · 35.59 s", "7 nov.": "Nov 7", "6 déc.": "Dec 6", "± 8 mm · ± 14 mm": "± 8 mm · ± 14 mm", "4 mm": "4 mm", "Diffuse depuis 7 h 11 min": "Broadcasting for 7 h 11 min",
 "Le 3 décembre : 1 h 01 sans diffusion, coupure Internet du site.": "On December 3: 1 h 01 without broadcasting, site Internet outage.",
 "Base QVNT, 3 récepteurs, propriétaire J. Morel. Reliée au hub depuis le 3 décembre 2026.": "Base QVNT, 3 receivers, owner J. Morel. Linked to the hub since December 3, 2026.",
 "Expire le 14 février 2027 : il faudra penser à le remplacer.": "Expires on February 14, 2027: remember to replace it.", "Si la base bouge de plus de 2 cm, une alerte est levée et la diffusion peut être suspendue.": "If the base moves by more than 2 cm, an alert is raised and broadcasting may be suspended.",
 "La machine de secours interroge le hub toutes les 7,5 s au plus. Après 30 s d’échecs sans interruption, elle décide de prendre la main.": "The standby machine checks the hub at least every 7.5 s. After 30 s of continuous failures, it decides to take over.",
 "Publication possible quand les 4 cases seront remplies.": "Publishing becomes possible once the 4 fields are filled.", "4 cases à remplir": "4 fields to fill in", "2 cases à remplir": "2 fields to fill in", "1 case à remplir": "1 field to fill in",
 "Diffuse depuis 7 h 11 min": "Broadcasting for 7 h 11 min", "secours.rtkc.example": "secours.rtkc.example"})
_en.EXACT.update({"468 à 09:10": "468 at 09:10", "Diffusion rétablie d’elle-même après 6 min.": "Broadcasting came back on its own after 6 min.",
 "Les rovers se connectent par ces ports. Le port 443 chiffré passe presque partout, même sur les réseaux mobiles qui bloquent 2101.": "Rovers connect through these ports. Encrypted port 443 gets through almost everywhere, even on mobile networks that block 2101.",
 "Position de référence validée (écart 4 mm).": "Reference position validated (4 mm drift).", "bloquer 15 min après 10 essais": "block for 15 min after 10 tries", "rovers à moins de 20 km": "rovers within 20 km",
 "Comptes sans 2e facteur": "Accounts without second factor", "Mots de passe faux": "Wrong passwords", "Source muette": "Silent source", "Certificat": "Certificate"})
