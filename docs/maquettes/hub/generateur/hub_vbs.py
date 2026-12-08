# SPDX-License-Identifier: AGPL-3.0-or-later
# Réseau › VBS à l'échelle du monde : zones, découpage en cellules hexagonales ou carrées
# (10 à 50 km), réglé à la main ou automatiquement selon la couverture des bases. Données inventées.
import math, random
import gen, hub, world, hub_pages as hp, hub_calc as hc
from gen import C, ico, chipc, btn, kv, MONO, DISP, a
from pages import card, page_head
from subpages import tbl
from hub import wrap, kpi
from hub_pages import option, pill, D, rec_badge

def _new():
    return (f'<span style="display:inline-flex;align-items:center;padding:2px 9px;border-radius:999px;font-size:11.5px;font-weight:600;'
            f'color:{C["E"]};border:1px solid {a(C["E"],45)};background:{a(C["E"],10)}">nouveau</span>')

def _in_tri(p, A, B, Cc):
    def s(p1, p2, p3): return (p1[0]-p3[0])*(p2[1]-p3[1]) - (p2[0]-p3[0])*(p1[1]-p3[1])
    d1, d2, d3 = s(p, A, B), s(p, B, Cc), s(p, Cc, A)
    return not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0))

def cells_svg(shape="hex", km=20):
    W = 1000 if D() else 600; lon0, lon1, lat0, lat1 = -5.5, 10, 51.6, 41.2
    kx = W/(lon1-lon0); ky = kx*1.45; H = round((lat0-lat1)*ky)
    X = lambda lon: (lon-lon0)*kx; Y = lambda lat: (lat0-lat)*ky
    pkm = kx/76.0                       # pixels par kilomètre (≈ isotrope à 47° N)
    k = 1 if D() else 1.5
    pts = hp.fr_points(); trust = [p for i, p in enumerate(pts) if i % 3 != 2][:40]
    PP = [(X(x), Y(y)) for x, y in trust]; muette = 7
    lim = 2.4*kx
    tris = [t for t in hc.delaunay(PP) if all(math.dist(PP[t[u]], PP[t[(u+1) % 3]]) < lim for u in range(3))]
    good = [t for n, t in enumerate(tris) if muette not in t and n % 9 != 4]
    slow = [t for n, t in enumerate(tris) if muette not in t and n % 9 == 4]
    o = [f'<svg role="img" aria-label="Zone France découpée en cellules de {km} km ; couleur selon ce que chaque cellule reçoit, positions inventées" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">',
         f'<rect width="{W}" height="{H}" rx="10" fill="{C["p2"]}"/>']
    for poly in (hp.FRANCE, hp.CORSE):
        d = "M" + "L".join(f"{X(x):.1f} {Y(y):.1f}" for x, y in poly) + "Z"
        o.append(f'<path d="{d}" fill="{C["p"]}"/>')
    cnt = {"ok": 0, "warn": 0, "rep": 0, "out": 0}
    step = km*pkm
    if shape == "hex":
        r = step/math.sqrt(3); dx, dy = step, 1.5*r
        hexp = " ".join(f"{r*math.cos(math.radians(60*i-30)):.1f},{r*math.sin(math.radians(60*i-30)):.1f}" for i in range(6))
    else:
        dx = dy = step
    row = 0; y = dy/2
    while y < H:
        x = (dx/2 if (shape == "hex" and row % 2) else 0) + dx/2
        while x < W:
            lon, lat = x/kx + lon0, lat0 - y/ky
            if world._in(hp.FRANCE, lon, lat) or world._in(hp.CORSE, lon, lat):
                if any(_in_tri((x, y), *(PP[v] for v in t)) for t in good): st = "ok"
                elif any(_in_tri((x, y), *(PP[v] for v in t)) for t in slow): st = "warn"
                elif min(math.dist((x, y), p) for p in PP) < 35*pkm: st = "rep"
                else: st = "out"
                cnt[st] += 1
                col, op, cls = {"ok": (C["ok"], .22, ""), "warn": (C["warn"], .30, ' class="hw"'), "rep": (C["ink2"], .16, ""), "out": (C["p2"], 0, "")}[st]
                strk = f'stroke="{C["ink2"]}" stroke-opacity=".22" stroke-width="{.8*k:.1f}"'
                if shape == "hex":
                    o.append(f'<polygon{cls} transform="translate({x:.1f} {y:.1f})" points="{hexp}" fill="{col}" fill-opacity="{op}" {strk}/>')
                else:
                    o.append(f'<rect{cls} x="{x-dx/2:.1f}" y="{y-dy/2:.1f}" width="{dx:.1f}" height="{dy:.1f}" fill="{col}" fill-opacity="{op}" {strk}/>')
            x += dx
        y += dy; row += 1
    for poly in (hp.FRANCE, hp.CORSE):
        d = "M" + "L".join(f"{X(x):.1f} {Y(y):.1f}" for x, y in poly) + "Z"
        o.append(f'<path d="{d}" fill="none" stroke="{C["ink2"]}" stroke-opacity=".6" stroke-width="1.4" stroke-linejoin="round"/>')
    for i, (x, y) in enumerate(PP):
        if i == muette: o.append(f'<rect class="he" x="{x-6*k:.1f}" y="{y-6*k:.1f}" width="{12*k:.1f}" height="{12*k:.1f}" fill="{C["err"]}" stroke="{C["bg"]}" stroke-width="1.5"/>')
        else: o.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{4*k:.1f}" fill="{C["ink"]}" stroke="{C["bg"]}" stroke-width="1.3"/>')
    o.append("</svg>")
    return "".join(o), cnt

def cells_legend():
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="18" height="16" viewBox="-9 -8 18 16">{svg}</svg>{t}</span>'
    hx = " ".join(f"{7*math.cos(math.radians(60*i-30)):.1f},{7*math.sin(math.radians(60*i-30)):.1f}" for i in range(6))
    def h(col, op, cls=""): return f'<polygon{cls} points="{hx}" fill="{col}" fill-opacity="{op}" stroke="{C["ink2"]}" stroke-opacity=".5"/>'
    return ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">'
            + it(h(C["ok"], .45), "Base virtuelle au centre de la cellule")
            + it(h(C["warn"], .5, ' class="hw"'), "Triangle qui ne ferme pas encore")
            + it(h(C["ink2"], .3), "Repli : base réelle la plus proche")
            + it(h(C["p2"], 1), "Hors couverture")
            + it(f'<circle r="4" fill="{C["ink"]}"/>', "Base de confiance")
            + it(f'<rect class="he" x="-5" y="-5" width="10" height="10" fill="{C["err"]}"/>', "Base muette") + '</div>')

def mini(shape):
    o = [f'<svg aria-hidden="true" width="92" height="56" viewBox="0 0 92 56" style="flex:none;border-radius:8px;background:{C["p2"]}">']
    if shape == "hex":
        r = 9; dx = r*math.sqrt(3); dy = 1.5*r
        hp_ = " ".join(f"{r*math.cos(math.radians(60*i-30)):.1f},{r*math.sin(math.radians(60*i-30)):.1f}" for i in range(6))
        for j in range(5):
            for i in range(7):
                x = i*dx + (dx/2 if j % 2 else 0); y = j*dy
                o.append(f'<polygon transform="translate({x:.1f} {y:.1f})" points="{hp_}" fill="{C["ok"]}" fill-opacity="{.28 if (i+j) % 3 else .12}" stroke="{C["ink2"]}" stroke-opacity=".5"/>')
    else:
        for j in range(4):
            for i in range(7):
                o.append(f'<rect x="{i*15-4}" y="{j*15-4}" width="15" height="15" fill="{C["ok"]}" fill-opacity="{.28 if (i+j) % 3 else .12}" stroke="{C["ink2"]}" stroke-opacity=".5"/>')
    return "".join(o) + "</svg>"

def shape_opt(shape, title, desc, rec, on):
    ring = C["ink"] if on else C["line"]
    dot = f'<span aria-hidden="true" style="width:20px;height:20px;border-radius:50%;flex:none;border:2px solid {ring};display:flex;align-items:center;justify-content:center;margin-top:1px">' + (f'<span style="width:10px;height:10px;border-radius:50%;background:{C["ink"]}"></span>' if on else "") + '</span>'
    return (f'<label style="display:flex;gap:12px;padding:12px 14px;border-radius:12px;cursor:pointer;border:1px solid {C["ink2"] if on else C["line"]};background:{C["p2"] if on else "transparent"}">'
            f'<input type="radio" name="forme"{" checked" if on else ""} style="position:absolute;opacity:0;width:1px;height:1px">{dot}'
            f'<span style="flex:1;min-width:0;display:flex;flex-direction:column;gap:3px"><span style="display:flex;align-items:center;gap:8px;flex-wrap:wrap;font-size:14.5px;font-weight:600">{title}{rec_badge() if rec else ""}</span>'
            f'<span style="font-size:13px;line-height:1.5;color:{C["ink2"]}">{desc}</span></span>{mini(shape)}</label>')

def sizes(cur, adv):
    h = "".join(f'<label style="flex:1;min-width:54px;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:2px;min-height:52px;border-radius:10px;cursor:pointer;'
                f'border:1px solid {C["ink"] if v == cur else C["line"]};background:{C["ink"] if v == cur else "transparent"};color:{C["bg"] if v == cur else C["ink"]}">'
                f'<input type="radio" name="taille"{" checked" if v == cur else ""} style="position:absolute;opacity:0;width:1px;height:1px">'
                f'<span style="font:600 15px {MONO}">{v} km</span>' + (f'<span style="font-size:11px;font-weight:600;color:{C["bg"] if v == cur else C["ok"]}">conseillé</span>' if v == adv else "") + '</label>'
                for v in (10, 20, 30, 40, 50))
    return f'<div role="radiogroup" aria-label="Taille des cellules" style="display:flex;gap:8px;flex-wrap:wrap">{h}</div>'

def block(title, why, body):
    return (f'<div style="display:flex;flex-direction:column;gap:10px;padding:18px 0;border-top:1px solid {C["line"]}">'
            f'<span style="font-family:{DISP};font-size:16.5px;font-weight:600">{title}</span>'
            f'<p style="margin:0;font-size:13.5px;line-height:1.55;color:{C["mut"]}">{why}</p>{body}</div>')

ZROWS = [("Europe", "France", "hex", 20, "auto", 61, "88 %", 52, "ok"),
         ("Europe", "Belgique", "carre", 20, "manuel", 12, "94 %", 9, "ok"),
         ("Europe", "Suisse", "hex", 10, "manuel", 9, "71 %", 6, "ok"),
         ("Europe", "Espagne", "hex", 30, "auto", 8, "46 %", 4, "warn"),
         ("Amérique du Nord", "Canada", "carre", 40, "auto", 14, "38 %", 5, "warn"),
         ("Afrique", "Maroc", "hex", 50, "auto", 6, "41 %", 3, "warn"),
         ("Afrique", "Sénégal", "hex", 50, "auto", 5, "35 %", 2, "warn"),
         ("Amérique du Sud", "Brésil", "carre", 50, "manuel", 5, "12 %", 0, "warn"),
         ("Asie", "Viêt Nam", None, None, "auto", 3, "—", 0, "err")]
FORME = {"hex": "Hexagones", "carre": "Carrés", None: "—"}
MODE = {"auto": "Automatique", "manuel": "Manuel"}

def vbs():
    head = page_head("Station virtuelle (VBS)",
        "Chaque zone du réseau est découpée en cellules, en hexagones (nid d’abeille) ou en carrés, de 10 à 50 km. Au centre de chaque cellule, le hub calcule une base « virtuelle » à partir des bases voisines ; tous les rovers de la cellule la reçoivent. Sinon, le rover reçoit la base la plus proche, et la page dit pourquoi.",
        btn("Importer le document de coordonnées", "down") + btn("Poser une sonde", "plus"))
    state = (f'<section class="p c12" style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">{chipc("ok","Service VBS en marche")}'
             + hc.stat_row([("Point de montage", "VBS", None), ("Zones", "9 · 8 en service", None), ("Rovers sur VBS", "86", None), ("Servis en virtuel", "74 · 86 %", C["ok"]), ("En repli", "12", C["warn"])]) + '</section>')
    WORD = {"ok": "bon", "warn": "couverture partielle", "err": "coupé"}
    svg, cnt = cells_svg("hex", 20)
    tot = sum(v for kk, v in cnt.items() if kk != "out"); okp = round(100*cnt["ok"]/max(tot, 1))
    ZR = [r if r[1] != "France" else r[:6] + (f"{okp} %",) + r[7:] for r in ZROWS]
    crumb = f'<p style="margin:0 0 12px;font-size:13.5px;color:{C["mut"]}"><a href="#" style="color:{C["ink2"]};text-decoration:underline">Monde</a> › <a href="#" style="color:{C["ink2"]};text-decoration:underline">Europe</a> › <b style="color:{C["ink"]}">France</b></p>'
    if D():
        rows = [f'<tr{" aria-current=\"true\"" if p == "France" else ""} style="{"background:" + C["p2"] if p == "France" else ""}"><td>{z}</td><td><b>{p}</b></td><td>{FORME[f]}</td><td class="m">{(str(s) + " km") if s else "—"}</td><td>{MODE[m]}</td><td class="m">{b}</td><td class="m">{c}</td><td class="m">{r}</td><td>{pill(k_, WORD[k_])}</td></tr>'
                for z, p, f, s, m, b, c, r, k_ in ZR]
        zt = tbl(["Continent", "Zone", "Forme", "Taille", "Réglage", "Bases de confiance", "Couverte en virtuel", "Rovers", "État"], rows, 900)
    else:
        zt = "".join(f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="display:flex;justify-content:space-between;gap:10px"><b>{p}</b>{pill(k_, WORD[k_])}</span>'
                     f'<span style="font-size:12.5px;color:{C["mut"]}">{z} · {FORME[f]}{(" " + str(s) + " km") if s else ""} · {MODE[m]} · {b} bases · {c}</span></div>' for z, p, f, s, m, b, c, r, k_ in ZR)
    zt += f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Viêt Nam : VBS coupé, il faut au moins 3 bases de confiance qui forment un triangle. Les rovers y reçoivent la base la plus proche.</p>'
    zones = card("pin", "Zones du VBS", "9 zones · 14 pays", zt, "c12")
    mp = card("pin", "France · cellules hexagonales de 20 km", f"{tot} cellules · {okp} % en virtuel", crumb + svg + cells_legend() +
              f'<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Une cellule reçoit une base virtuelle seulement si son centre est dans un triangle de bases de confiance qui « ferme » à zéro.</p>', "c7")
    regl = card("sliders", "Réglage de la zone France", _new(),
        block("Réglage", "Automatique : le hub choisit la taille d’après l’écart entre les bases de la zone, et la revoit chaque nuit. Manuel : vous fixez la forme et la taille.",
              '<div style="display:grid;gap:10px">' + option("mode", "Automatique", "Taille d’après la couverture des bases. Un changement n’est fait que s’il tient 7 jours.", True, True)
              + option("mode", "Manuel", "Forme et taille fixées ici, gardées jusqu’à ce que vous les changiez.") + '</div>')
        + block("Forme des cellules", "Les hexagones ont 6 voisins à égale distance : la base virtuelle n’est jamais loin d’un coin. Les carrés suivent une grille déjà en usage (parcelles, cartes).",
              '<div style="display:grid;gap:10px">' + shape_opt("hex", "Hexagones (nid d’abeille)", "Écart le plus régulier entre rover et base virtuelle.", True, True)
              + shape_opt("carre", "Carrés", "Plus simple à lire sur une carte quadrillée.", False, False) + '</div>')
        + block("Taille des cellules", "En automatique, la taille vaut environ la moitié de l’écart médian entre bases voisines (ici 41 km), arrondie à 10 km. Plus petit : base virtuelle plus proche, calcul plus lourd.",
              sizes(20, 20) + f'<div style="display:flex;justify-content:space-between;gap:10px;font-size:12.5px;color:{C["mut"]}"><span>plus précis</span><span>plus léger</span></div>')
        + f'<div style="display:flex;gap:10px;flex-wrap:wrap;padding-top:16px;border-top:1px solid {C["line"]}">{btn("Enregistrer", "check", "solid", C["ink"])}{btn("Prendre le réglage automatique pour toutes les zones")}</div>', "c5")
    why = card("warn", "Pourquoi 12 rovers sont en repli", "motifs donnés par le service",
        "".join(f'<div style="display:flex;justify-content:space-between;gap:12px;padding:11px 0;border-top:1px solid {C["line"]}"><span style="font-size:14px">{t}</span><span style="font-family:{MONO};font-size:14px">{n}</span></div>'
                for t, n in [("Cellule hors de tout triangle (bord du réseau)", "5"), ("Triangle retiré : base BRSL muette", "3"), ("Triangle qui ne ferme pas encore", "2"), ("Trop peu de satellites corrigés", "1"), ("Récepteurs de familles mélangées", "1")])
        + f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">En repli, le rover n’est pas coupé : le caster lui sert la base réelle la plus proche.</p>', "c6")
    q = card("check", "Qualité du service", "dernière heure",
        kpi("Erreur de correction", "1,8", "cm", "mesurée par les sondes, médiane") + '<div style="height:10px"></div>'
        + kv("Distance rover – centre de cellule", "6 km en moyenne") + kv("Âge des corrections", "1,1 s") + kv("Satellites corrigés", "24 en moyenne") + kv("Résidu de la station témoin", "0,9 cm", C["ok"]), "c6")
    return wrap("reseau", 4, f'{head}<div class="g">{state}{zones}{mp}{regl}{why}{q}</div>')

hc.PAGES[0] = ("Vbs", hc.PAGES[0][1], vbs)
