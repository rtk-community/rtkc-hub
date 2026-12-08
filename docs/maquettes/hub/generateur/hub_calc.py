# SPDX-License-Identifier: AGPL-3.0-or-later
# Pages du hub, style « Vigie » : Réseau › VBS, Réseau › Calculs GNSS (sources SSR, Ginan).
# Comportement tiré du manuel du hub (§ 9 et § 10) ; toutes les données sont inventées.
import math, random
import gen, hub, world, hub_pages as hp
from gen import C, ico, chipc, panel_head, btn, kv, MONO, DISP, a
from pages import field, card, page_head
from subpages import tbl, line_chart, walk, evrow, check
from hub import wrap, kpi
from hub_pages import ptabs, option, pill, D, rec_badge

hub.FILES.update({("reseau", 4): "Vbs", ("reseau", 5): "Ssr"})

def link_btn(text, href, icon="arrow", solid=False):
    st = f'background:{C["ink"]};color:{C["bg"]}' if solid else f'border:1px solid {C["line"]};color:{C["ink"]}'
    return f'<a href="{href}" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font-weight:600;font-size:14px;{st}">{ico(icon,16,"currentColor",2)}{text}</a>'

def calc_tabs(on):
    items = [("Sources SSR", hub.fname("Ssr")), ("Ginan, SSR régional", hub.fname("Ginan")), ("PPP des bases", "#"), ("Contrôle par les voisines", "#")]
    h = "".join(f'<a href="{href}"{" aria-current=\"page\"" if i == on else ""} style="flex:none;display:flex;align-items:center;min-height:44px;padding:0 14px;font-size:14px;font-weight:{600 if i == on else 500};'
                f'color:{C["ink"] if i == on else C["mut"]};border-bottom:2px solid {C["ink"] if i == on else "transparent"}">{t}</a>' for i, (t, href) in enumerate(items))
    return f'<nav aria-label="Parties des calculs GNSS" style="display:flex;gap:4px;overflow-x:auto;scrollbar-width:none;border-bottom:1px solid {C["line"]}">{h}</nav>'

def stat_row(items):
    return ('<div style="display:flex;gap:14px 28px;flex-wrap:wrap">' + "".join(
        f'<span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:12px;color:{C["mut"]}">{k}</span><span style="font-family:{MONO};font-size:14.5px;color:{col or C["ink"]}">{v}</span></span>'
        for k, v, col in items) + '</div>')

# ------------------------------------------------------------------ VBS : maillage en triangles (Delaunay simple)
def delaunay(P):
    n = len(P); tris = []
    for i in range(n):
        for j in range(i+1, n):
            for k in range(j+1, n):
                (ax, ay), (bx, by), (cx, cy) = P[i], P[j], P[k]
                d = 2*(ax*(by-cy) + bx*(cy-ay) + cx*(ay-by))
                if abs(d) < 1e-12: continue
                ux = ((ax*ax+ay*ay)*(by-cy) + (bx*bx+by*by)*(cy-ay) + (cx*cx+cy*cy)*(ay-by))/d
                uy = ((ax*ax+ay*ay)*(cx-bx) + (bx*bx+by*by)*(ax-cx) + (cx*cx+cy*cy)*(bx-ax))/d
                r2 = (ax-ux)**2 + (ay-uy)**2
                if all((P[m][0]-ux)**2 + (P[m][1]-uy)**2 >= r2 - 1e-9 for m in range(n) if m not in (i, j, k)):
                    tris.append((i, j, k))
    return tris

def vbs_svg():
    W = 1000 if D() else 600; lon0, lon1, lat0, lat1 = -5.5, 10, 51.6, 41.2
    kx = W/(lon1-lon0); ky = kx*1.45; H = round((lat0-lat1)*ky)
    X = lambda lon: (lon-lon0)*kx; Y = lambda lat: (lat0-lat)*ky
    k = 1 if D() else 1.5
    pts = hp.fr_points()
    trust = [p for i, p in enumerate(pts) if i % 3 != 2][:40]   # bases de confiance (document de coordonnées)
    PP = [(X(x), Y(y)) for x, y in trust]
    lim = 2.4*kx   # arête trop longue : écartée (≈ 120 km dans la maquette)
    tris = [t for t in delaunay(PP) if all(math.dist(PP[t[u]], PP[t[(u+1) % 3]]) < lim for u in range(3))]
    muette = 7
    o = [f'<svg role="img" aria-label="Maillage VBS : triangles entre bases de confiance, positions inventées" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">',
         f'<rect width="{W}" height="{H}" rx="10" fill="{C["p2"]}"/>']
    for poly in (hp.FRANCE, hp.CORSE):
        d = "M" + "L".join(f"{X(x):.1f} {Y(y):.1f}" for x, y in poly) + "Z"
        o.append(f'<path d="{d}" fill="{C["p"]}" stroke="{C["ink2"]}" stroke-opacity=".5" stroke-width="1.4" stroke-linejoin="round"/>')
    for n, t in enumerate(tris):
        d = "M" + "L".join(f"{PP[v][0]:.1f} {PP[v][1]:.1f}" for v in t) + "Z"
        if muette in t:   # triangle touché par une base muette : plus validé
            o.append(f'<path d="{d}" fill="{C["err"]}" fill-opacity=".10" stroke="{C["err"]}" stroke-width="{1.6*k:.1f}" stroke-dasharray="2 4"/>')
        elif n % 9 == 4:  # ne ferme pas (entier en cours de fixation)
            o.append(f'<path d="{d}" fill="{C["warn"]}" fill-opacity=".12" stroke="{C["warn"]}" stroke-width="{1.6*k:.1f}" stroke-dasharray="7 4"/>')
        else:
            o.append(f'<path d="{d}" fill="{C["ok"]}" fill-opacity=".08" stroke="{C["ok"]}" stroke-opacity=".7" stroke-width="{1.1*k:.1f}"/>')
    for i, (x, y) in enumerate(PP):
        if i == muette: o.append(f'<rect class="he" x="{x-6*k:.1f}" y="{y-6*k:.1f}" width="{12*k:.1f}" height="{12*k:.1f}" fill="{C["err"]}" stroke="{C["bg"]}" stroke-width="1.5"/>')
        else: o.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{4.5*k:.1f}" fill="{C["ink"]}" stroke="{C["bg"]}" stroke-width="1.3"/>')
    r = random.Random(8); m = 0
    while m < 34:
        lon, lat = r.uniform(-4.5, 8), r.uniform(42.6, 51)
        if not world._in(hp.FRANCE, lon, lat): continue
        x, y = X(lon), Y(lat); m += 1
        if m % 7 == 0: o.append(f'<path d="M{x:.1f} {y-5*k:.1f}l{5*k:.1f} {5*k:.1f}l{-5*k:.1f} {5*k:.1f}l{-5*k:.1f} {-5*k:.1f}z" fill="none" stroke="{C["E"]}" stroke-width="{1.8*k:.1f}"/>')
        else: o.append(f'<path d="M{x:.1f} {y-5*k:.1f}l{5*k:.1f} {5*k:.1f}l{-5*k:.1f} {5*k:.1f}l{-5*k:.1f} {-5*k:.1f}z" fill="{C["E"]}"/>')
    o.append("</svg>")
    return "".join(o), len(tris)

def vbs_legend():
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="18" height="14" viewBox="-9 -7 18 14">{svg}</svg>{t}</span>'
    return ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">'
            + it(f'<path d="M-8 6L0 -6L8 6Z" fill="{C["ok"]}" fill-opacity=".15" stroke="{C["ok"]}" stroke-width="1.5"/>', "Triangle validé (ferme à zéro)")
            + it(f'<path d="M-8 6L0 -6L8 6Z" fill="none" stroke="{C["warn"]}" stroke-width="1.5" stroke-dasharray="4 2"/>', "Ne ferme pas encore")
            + it(f'<path d="M-8 6L0 -6L8 6Z" fill="none" stroke="{C["err"]}" stroke-width="1.5" stroke-dasharray="1.5 2"/>', "Retiré : base muette")
            + it(f'<circle r="4" fill="{C["ink"]}"/>', "Base de confiance")
            + it(f'<path d="M0 -5l5 5l-5 5l-5 -5z" fill="{C["E"]}"/>', "Rover servi en virtuel")
            + it(f'<path d="M0 -5l5 5l-5 5l-5 -5z" fill="none" stroke="{C["E"]}" stroke-width="1.8"/>', "Rover en repli (base la plus proche)") + '</div>')

def vbs():
    head = page_head("Station virtuelle (VBS)", "Sur le point de montage VBS, chaque rover reçoit une base « virtuelle » calculée près de lui à partir des bases voisines. Quand ce n’est pas possible, il reçoit la base la plus proche, et la page dit pourquoi.",
                     btn("Importer le document de coordonnées", "down") + btn("Poser une sonde", "plus"))
    state = (f'<section class="p c12" style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">{chipc("ok","Service VBS en marche")}'
             + stat_row([("Point de montage", "VBS", None), ("Rovers sur VBS", "86", None), ("Servis en virtuel", "74 · 86 %", C["ok"]), ("En repli", "12", C["warn"]),
                         ("Document de coordonnées", "40 bases de confiance · 2 déc.", None)]) + '</section>')
    svg, ntri = vbs_svg()
    mp = card("pin", "Couverture · France", f"{ntri} triangles", svg + vbs_legend() +
              f'<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Seules les bases du document de coordonnées entrent dans le maillage ; une arête trop longue est écartée. Un triangle ne sert que si ses trois côtés sont fixés et « ferment » à zéro.</p>', "c7")
    why = card("warn", "Pourquoi 12 rovers sont en repli", "motifs donnés par le service",
        "".join(f'<div style="display:flex;justify-content:space-between;gap:12px;padding:11px 0;border-top:1px solid {C["line"]}"><span style="font-size:14px">{t}</span><span style="font-family:{MONO};font-size:14px">{n}</span></div>'
                for t, n in [("Hors de tout triangle (bord du réseau)", "5"), ("Triangle retiré : base BRSL muette", "3"), ("Triangle qui ne ferme pas encore", "2"), ("Trop peu de satellites corrigés", "1"), ("Récepteurs de familles mélangées", "1")])
        + f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">En repli, le rover n’est pas coupé : le caster lui sert la base réelle la plus proche.</p>', "c5")
    q = card("check", "Qualité du service", "dernière heure",
        kpi("Erreur de correction", "1,8", "cm", "mesurée par les sondes, médiane") + '<div style="height:10px"></div>'
        + kv("Âge des corrections", "1,1 s") + kv("Satellites corrigés", "24 en moyenne") + kv("Incertitude d’interpolation", "± 1,2 cm") + kv("Résidu de la station témoin", "0,9 cm", C["ok"]), "c5")
    rv = [("rover-0412", "virtuel", "ok", "14 km", "26", "0,8 s", "± 0,9 cm", "—"), ("tracteur-07", "virtuel", "ok", "22 km", "24", "1,0 s", "± 1,3 cm", "—"),
          ("drone-mapa", "virtuel", "warn", "41 km", "19", "1,2 s", "± 2,6 cm", "incertitude élevée"), ("rover-0388", "base directe", "warn", "9 km", "25", "0,7 s", "—", "triangle retiré (BRSL)"),
          ("semoir-12", "base directe", "warn", "63 km", "23", "0,9 s", "—", "hors de tout triangle"), ("rover-0291", "virtuel", "ok", "18 km", "27", "0,9 s", "± 1,0 cm", "—")]
    WORD = {"ok": "bon", "warn": "à surveiller", "err": "mauvais"}
    if D():
        rows = [f'<tr><td class="m">{n}</td><td>{m}</td><td>{pill(k_, WORD[k_])}</td><td class="m">{d_}</td><td class="m">{s}</td><td class="m">{ag}</td><td class="m">{u}</td><td style="white-space:normal">{w}</td></tr>' for n, m, k_, d_, s, ag, u, w in rv]
        rl = tbl(["Rover", "Servi par", "Résumé", "Distance à la base", "Sat. corrigés", "Âge", "Incertitude", "Motif"], rows, 820)
    else:
        rl = "".join(f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="display:flex;justify-content:space-between;gap:10px"><b style="font-family:{MONO};font-weight:600">{n}</b>{pill(k_, WORD[k_])}</span>'
                     f'<span style="font-size:12.5px;color:{C["mut"]}">{m} · {d_} · {s} sat. · {u}{(" · " + w) if w != "—" else ""}</span></div>' for n, m, k_, d_, s, ag, u, w in rv)
    rovers = card("user", "Rovers sur VBS", "6 sur 86", rl, "c7")
    sondes = card("eye", "Sondes", "3 en place",
        "".join(f'<div style="display:flex;justify-content:space-between;gap:12px;padding:11px 0;border-top:1px solid {C["line"]}"><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">{n}</span><span style="font-size:12.5px;color:{C["mut"]}">{w}</span></span>{pill(k_, v)}</span></div>'
                for n, w, k_, v in [("Sonde Moulin-Neuf", "au centre d’un triangle · servi en virtuel", "ok", "1,4 cm"), ("Sonde Côte-Rouge", "près d’une base muette · repli", "warn", "repli"), ("Sonde Pré-du-Val", "au bord du réseau", "ok", "2,1 cm")])
        + f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Une sonde est un rover fictif placé par le hub : elle compare ce qui serait servi en virtuel et en repli, sans rover réel.</p>', "c5")
    return wrap("reseau", 4, f'{head}<div class="g">{state}{mp}<div class="c5" style="display:flex;flex-direction:column;gap:20px;min-width:0">{why.replace(" c5\"", "\"")}{q.replace(" c5\"", "\"")}</div>{rovers}{sondes}</div>')

# ------------------------------------------------------------------ Calculs GNSS › Sources SSR
def ssr():
    head = page_head("Calculs GNSS", "Le hub reçoit des corrections satellites (SSR : orbites, horloges, biais) de plusieurs fournisseurs, les compare, les combine et publie le résultat pour les rovers et pour le contrôle des bases.",
                     btn("Lire une sourcetable", "search") + btn("Ajouter une source", "plus", "solid", C["ink"]))
    out = (f'<section class="p c12" style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">{chipc("ok","Combinaison publiée")}'
           + stat_row([("Flux publié", "SSRA00RTK0", None), ("Sources mêlées", "3 sur 5", None), ("Observateur", "1 (Ginan)", None), ("Âge", "4 s", None), ("Utilisé par", "41 bases en PPP · 23 rovers", None)]) + '</section>')
    src = [("Fournisseur A (IGS)", "ssr-a.example:443", "SSRA00IGS1", "1 · 1", "1", "ok", "mêlée", "1,2", "2,0", "1,6", "0,9"),
           ("Fournisseur B (CNES)", "ssr-b.example:443", "SSRA00CNE1", "1 · 2", "1", "ok", "mêlée", "1,5", "2,4", "1,9", "1,1"),
           ("Fournisseur C", "ssr-c.example:2101", "SSRC00XYZ0", "2 · 1", "1", "warn", "mêlée · âge 41 s", "2,8", "6,3", "4,0", "3,7"),
           ("Ginan (régional)", "hub local", "GINAN0", "—", "0", "ok", "observateur · 2 j d’écarts faibles", "2,1", "4,6", "3,3", "2,8"),
           ("Fournisseur D", "ssr-d.example:443", "SSRD00ABC0", "2 · 2", "0", "err", "coupée · compte occupé", "—", "—", "—", "—")]
    if D():
        rows = [f'<tr><td style="color:{C["ink"]}">{n}</td><td class="m">{h}</td><td class="m">{mpn}</td><td class="m">{g}</td><td class="m">{w}</td><td>{pill(k_, s)}</td><td class="m">{r_}</td><td class="m">{t_}</td><td class="m">{nn}</td><td class="m">{c_}</td></tr>'
                for n, h, mpn, g, w, k_, s, r_, t_, nn, c_ in src]
        sl = tbl(["Source", "Caster", "Point de montage", "Groupe · priorité", "Poids", "État", "Radial", "Tangentiel", "Normal", "Horloge"], rows, 1040)
        sl += f'<p style="margin:10px 0 0;font-size:12.5px;color:{C["mut"]}">Écarts au combiné en cm, moyenne de la dernière heure. Une source de poids 0 est un observateur : comparée, jamais mêlée.</p>'
    else:
        sl = "".join(f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="display:flex;justify-content:space-between;gap:10px"><b style="font-weight:600">{n}</b><span style="font-family:{MONO};font-size:12.5px">poids {w}</span></span>'
                     f'{pill(k_, s)}<span style="font-size:12.5px;color:{C["mut"]}">{mpn} · écarts R {r_} · T {t_} · N {nn} · H {c_} cm</span></div>' for n, h, mpn, g, w, k_, s, r_, t_, nn, c_ in src)
    srcs = card("cast", "Sources SSR", "5", sl, "c12")
    n = 288
    ch = line_chart([("Fournisseur A", walk(11, n, 1.6, .3, .2), C["G"], ""), ("Fournisseur C", [v + (2.5 if 200 < i < 250 else 0) for i, v in enumerate(walk(12, n, 3.2, .6, .4))], C["warn"], "6 4"),
                     ("Ginan", walk(13, n, 2.9, .5, .3), C["E"], "2 4")], 0, 8, 180, ylab=("8", "4", "0"), aria="Écart tangentiel au combiné sur 24 heures, en centimètres")
    chart = card("flux", "Écart tangentiel au combiné", "cm, 24 heures", ch + f'<p style="margin:10px 0 0;font-size:13px;color:{C["ink2"]}">Le fournisseur C s’écarte de 04:30 à 08:40 (corrections en retard). Son poids reste à 1, mais la combinaison écarte ses valeurs aberrantes.</p>', "c7")
    acc = card("warn", "Compte occupé : Fournisseur D", "depuis 09:12",
        f'<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:{C["ink2"]}">Ce compte n’accepte qu’une connexion à la fois. Une autre connexion l’utilise déjà ; le hub ne la coupe jamais.</p>'
        + check("ok", "Ce que fait le hub", "Il cesse de se connecter avec ce compte et continue avec les autres sources.")
        + check("warn", "Ce qu’il faut faire", "Demander au fournisseur un compte propre au hub, puis le saisir ici. Les identifiants sont gardés côté serveur et jamais réaffichés.")
        + f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">{btn("Saisir un autre compte")}{btn("Désactiver la source")}</div>', "c5")
    return wrap("reseau", 5, f'{head}{calc_tabs(0)}<div class="g">{out}{srcs}{chart}{acc}</div>')

# ------------------------------------------------------------------ Calculs GNSS › Ginan
def ginan():
    head = page_head("Calculs GNSS", "Ginan, l’outil libre de Geoscience Australia, tourne sur le serveur du hub : à partir de nos bases, il calcule ses propres horloges et biais de satellites et publie un flux SSR régional.",
                     btn("Notes de mise en route", "box"))
    st = (f'<section class="p c12" style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">{chipc("ok","Ginan en marche")}'
          + stat_row([("Flux publié", "GINAN0", None), ("Bases données à Ginan", "41 sur 61", None), ("Rôle", "observateur (poids 0)", None), ("Mémoire", "9,4 Go sur 32", None), ("Dernier calcul", "il y a 6 s", None)]) + '</section>')
    days = [("1 déc.", "élevés", "warn"), ("2 déc.", "élevés", "warn"), ("3 déc.", "trop peu de relevés", "mut"), ("4 déc.", "faibles", "ok"), ("5 déc.", "faibles", "ok"), ("6 déc.", "en cours · faibles", "ok")]
    dcells = "".join(f'<div style="display:flex;flex-direction:column;gap:6px;min-width:0;flex:1 1 0"><span class="{ {"warn":"hw"}.get(k_,"") }" style="height:34px;border-radius:6px;background:{C[k_] if k_ != "mut" else C["line"]};opacity:{.75 if k_ == "ok" else 1}"></span>'
                     f'<span style="font-family:{MONO};font-size:11.5px;color:{C["mut"]}">{d}</span><span style="font-size:12px;color:{C["ink2"]}">{t}</span></div>' for d, t, k_ in days)
    mix = card("check", "Prête à mêler ?", "2 jours sur 3",
        f'<p style="margin:0 0 14px;font-size:14px;line-height:1.55;color:{C["ink2"]}">Ginan est d’abord <b>comparé</b> au combiné sans y entrer. Il devient « prêt à mêler » après <b>3 jours d’affilée</b> d’écarts faibles : moins de 5 cm en radial, 10 cm en tangentiel, normal et horloge, sur au moins 6 h de relevés et 90 % des minutes.</p>'
        f'<div role="img" aria-label="Écarts par jour : 2 jours faibles d’affilée" style="display:flex;gap:8px">{dcells}</div>'
        f'<div style="display:flex;gap:12px;flex-wrap:wrap;align-items:center;margin-top:16px"><button type="button" disabled style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;border:1px dashed {C["line"]};background:transparent;color:{C["mut"]};font:600 14px \'IBM Plex Sans\',sans-serif">{ico("plus",16,"currentColor",2)}Mêler au combiné (poids 1)</button>'
        f'<span style="font-size:13px;color:{C["mut"]}">Possible demain si l’écart reste faible ; une confirmation sera demandée.</span></div>', "c7")
    orb = (f'<p style="margin:0 0 14px;font-size:13.5px;line-height:1.55;color:{C["ink2"]}">Ginan a besoin d’orbites de départ. Le choix décide s’il pourra ensuite être mêlé au combiné.</p><div style="display:flex;flex-direction:column;gap:10px">'
           + option("orb", "Éphémérides seules", "Indépendant du combiné : Ginan peut ensuite y être mêlé.", True, True)
           + option("orb", "Sortie combinée du hub", "Plus précis au départ, mais Ginan ne pourra jamais être mêlé : ses orbites reviendraient en écho. GINAN0 servirait alors directement aux rovers.")
           + option("orb", "Un autre flux SSR", "Par exemple un fournisseur public, choisi dans la liste des sources.") + '</div>')
    orbc = card("sliders", "Orbites de départ", "", orb, "c5")
    out = [("Bases sans position de référence", "11", "la fiche de chaque base propose de la valider"), ("Antenne inconnue ou « NONE »", "6", "l’antenne réelle est indispensable au calcul"), ("Interrupteur Ginan coupé", "3", "choix du propriétaire ou de l’opérateur")]
    excl = card("antenna", "Bases écartées", "20 sur 61",
        f'<p style="margin:0 0 6px;font-size:13.5px;line-height:1.55;color:{C["ink2"]}">Une base n’est donnée à Ginan qu’avec son antenne réelle et une position de référence (le hub en tire la position de l’antenne dans le repère ITRF2020).</p>'
        + "".join(f'<div style="display:flex;gap:12px;padding:11px 0;border-top:1px solid {C["line"]}"><span style="font-family:{MONO};font-size:15px;min-width:26px">{nb}</span><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">{t}</span><span style="font-size:12.5px;color:{C["mut"]}">{w}</span></span></div>' for t, nb, w in out)
        + f'<div style="margin-top:12px">{btn("Voir les 20 bases","arrow")}</div>', "c5")
    prod = card("cast", "Ce que Ginan publie sur GINAN0", "RTCM SSR",
        kv("Orbites et horloges", "toutes les 5 s") + kv("Biais de code", "toutes les 30 s") + kv("Biais de phase", "toutes les 30 s") + kv("Ionosphère (VTEC)", "non publiée : nos rovers ne la lisent pas encore") +
        f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Les biais de phase, cohérents avec les horloges, permettent au rover de fixer ses ambiguïtés en PPP.</p>', "c7")
    pride = card("eye", "Et PRIDE PPP-AR ?", "en complément, pas à la place",
        f'<p style="margin:0;font-size:14px;line-height:1.6;color:{C["ink2"]}"><b style="color:{C["ink"]}">Ginan fabrique</b> les corrections du réseau (horloges, biais, flux GINAN0). '
        f'<b style="color:{C["ink"]}">PRIDE PPP-AR ne fabrique pas de flux</b> : c’est un calcul de position, prévu seulement comme <b style="color:{C["ink"]}">contrôle indépendant</b> des positions des bases, si Ginan ne suffit pas. Il n’est pas installé.</p>', "c12")
    return wrap("reseau", 5, f'{head}{calc_tabs(1)}<div class="g">{st}{mix}{orbc}{prod}{excl}{pride}</div>')

PAGES = [("Vbs", "Réseau › VBS (station virtuelle)", vbs), ("Ssr", "Réseau › Calculs GNSS › Sources SSR", ssr), ("Ginan", "Réseau › Calculs GNSS › Ginan", ginan)]
