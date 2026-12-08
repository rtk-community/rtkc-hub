# SPDX-License-Identifier: AGPL-3.0-or-later
# Carte du monde en points (contours grossiers dessinés ici, à la main) et regroupement des bases par zone.
# Les nombres de bases sont inventés ; aucune position de base n'est montrée à cette échelle.
import math
from gen import C, MONO, a, ico

LANDS = [
 # Amérique du Nord
 [(-168,66),(-160,71),(-140,70),(-125,72),(-95,73),(-80,73),(-65,62),(-55,52),(-66,45),(-76,38),(-81,31),(-80,25),(-82,29),(-90,30),(-97,26),(-97,21),(-88,21),(-87,15),(-83,9),(-79,8),(-86,12),(-92,15),(-105,20),(-110,24),(-115,31),(-118,34),(-124,40),(-124,48),(-130,55),(-140,60),(-152,59),(-165,60)],
 [(-55,60),(-44,60),(-20,70),(-18,80),(-40,83),(-65,79),(-60,70)],
 # Amérique du Sud
 [(-80,9),(-72,12),(-60,10),(-50,0),(-35,-6),(-39,-15),(-48,-26),(-58,-38),(-65,-42),(-68,-52),(-74,-52),(-73,-40),(-71,-18),(-76,-14),(-81,-5),(-79,2)],
 # Eurasie
 [(-10,36),(-9,43),(-2,44),(-5,48),(2,51),(8,54),(8,57),(5,62),(15,69),(28,71),(40,67),(60,69),(70,73),(80,73),(100,77),(115,74),(140,72),(160,70),(180,68),(180,65),(170,60),(162,58),(156,51),(142,54),(140,47),(130,42),(122,40),(121,31),(118,24),(110,20),(108,11),(104,9),(100,13),(98,8),(103,1),(100,6),(97,17),(92,21),(88,22),(80,15),(77,8),(72,20),(67,25),(58,25),(59,22),(52,16),(44,13),(39,21),(35,28),(34,31),(36,36),(28,37),(26,40),(23,36),(20,40),(19,42),(13,45),(12,44),(16,40),(16,38),(10,44),(3,43),(0,39),(-6,36)],
 [(-5,50),(1,51),(2,53),(-2,56),(-3,58.5),(-6,58),(-5,55),(-3,54),(-5,52)], [(-10,52),(-6,52),(-6,55),(-8,55)],
 # Afrique
 [(-17,21),(-13,28),(-6,36),(10,37),(11,33),(20,31),(32,31),(35,28),(39,20),(43,12),(51,12),(41,-2),(40,-15),(35,-24),(32,-29),(20,-35),(18,-30),(12,-17),(13,-6),(9,-1),(9,4),(5,6),(-8,4),(-13,8),(-17,14)],
 [(44,-25),(49,-15),(50,-16),(47,-25)],
 # Océanie, Japon, îles d'Asie
 [(114,-22),(122,-18),(130,-12),(137,-12),(142,-11),(146,-19),(153,-26),(150,-37),(141,-38),(135,-35),(130,-32),(115,-34)],
 [(172,-34),(178,-38),(174,-41),(167,-46),(170,-46),(174,-41)],
 [(130,31),(140,35),(142,40),(141,45),(140,41),(132,34)],
 [(95,5),(106,-6),(104,-6),(95,2)], [(109,1),(117,7),(119,1),(116,-4),(110,-3)], [(131,-1),(141,-3),(150,-10),(141,-9)],
]
LAT0, LAT1 = 76, -56

def _in(poly, x, y):
    c = False; n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]; x2, y2 = poly[(i+1) % n]
        if (y1 > y) != (y2 > y) and x < (x2-x1)*(y-y1)/(y2-y1)+x1: c = not c
    return c

def land(lon, lat): return any(_in(p, lon, lat) for p in LANDS)

# Zones : continent -> [(pays, bases, muettes, en validation)] ; tout est inventé
ZONES = [
 ("Europe", (10, 50), [("France", 61, 3, 2), ("Belgique", 12, 0, 0), ("Suisse", 9, 0, 0), ("Espagne", 8, 0, 0), ("Allemagne", 6, 0, 0)]),
 ("Amérique du Nord", (-85, 44), [("Canada", 14, 1, 0), ("États-Unis", 8, 0, 0)]),
 ("Afrique", (-6, 16), [("Maroc", 6, 0, 1), ("Sénégal", 5, 1, 0), ("Côte d'Ivoire", 3, 0, 0)]),
 ("Amérique du Sud", (-55, -20), [("Brésil", 5, 1, 0), ("Argentine", 4, 0, 0)]),
 ("Asie", (106, 18), [("Viêt Nam", 3, 0, 0)]),
 ("Océanie", (160, -24), [("Nouvelle-Calédonie", 4, 0, 0)]),
]
def tot(z): return sum(c[1] for c in z[2]), sum(c[2] for c in z[2]), sum(c[3] for c in z[2])

def world_svg(dev="d"):
    W = 1000; s = W/360; H = round((LAT0-LAT1)*s)
    st = 3.0 if dev == "d" else 4.0; r = .75 if dev == "d" else 1.15
    X = lambda lon: (lon+180)*s; Y = lambda lat: (LAT0-lat)*s
    o = [f'<svg role="img" aria-label="Carte du monde : bases regroupées par continent" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">',
         f'<rect width="{W}" height="{H}" rx="10" fill="{C["p2"]}"/>']
    dots = []
    lat = LAT0 - st/2
    while lat > LAT1:
        lon = -180 + st/2
        while lon < 180:
            if land(lon, lat): dots.append(f'<circle cx="{X(lon):.1f}" cy="{Y(lat):.1f}" r="{r*st:.2f}"/>')
            lon += st
        lat -= st
    o.append(f'<g fill="{C["ink2"]}" opacity=".28">{"".join(dots)}</g>')
    k = 1 if dev == "d" else 1.6
    for z in ZONES:
        pos = (20, -2) if (dev != "d" and z[0] == "Afrique") else z[1]  # téléphone : cercles plus grands, l'Afrique s'écarte de l'Europe
        n, mu, va = tot(z); cx, cy = X(pos[0]), Y(pos[1]); R = (12 + 3.2*math.sqrt(n))*k
        frac = mu/n
        o.append(f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="{R:.1f}" fill="{C["p"]}" stroke="{C["ok"]}" stroke-width="{3*k:.1f}"/>')
        if mu:
            a0 = -math.pi/2; a1 = a0 + max(frac, .08)*2*math.pi
            x0, y0 = cx+R*math.cos(a0), cy+R*math.sin(a0); x1, y1 = cx+R*math.cos(a1), cy+R*math.sin(a1)
            o.append(f'<path d="M{x0:.1f} {y0:.1f}A{R:.1f} {R:.1f} 0 0 1 {x1:.1f} {y1:.1f}" fill="none" stroke="{C["err"]}" stroke-width="{5*k:.1f}"/>')
            o.append(f'<rect x="{cx+R*.62:.1f}" y="{cy-R*.95:.1f}" width="{11*k:.1f}" height="{11*k:.1f}" fill="{C["err"]}" stroke="{C["bg"]}" stroke-width="1.5"/>')
        fs = (15 if n < 50 else 22)*k
        o.append(f'<text x="{cx:.1f}" y="{cy+fs*.36:.1f}" text-anchor="middle" font-family="IBM Plex Mono" font-weight="600" font-size="{fs:.0f}" fill="{C["ink"]}">{n}</text>')
        if dev == "d":
            lab = z[0] + (f" · {mu} muette{'s' if mu > 1 else ''}" if mu else "")
            # Au moins 8 points entre le trait du cercle et le haut des lettres ; l'Europe à droite, l'Afrique étant juste en dessous.
            tx, ty, anc = (cx+R+12, cy+5, "start") if z[0] == "Europe" else (cx, cy+R+21, "middle")
            o.append(f'<text x="{tx:.1f}" y="{ty:.1f}" text-anchor="{anc}" font-family="IBM Plex Sans" font-size="13" font-weight="500" fill="{C["ink2"]}">{lab}</text>')
    o.append("</svg>")
    return "".join(o)

def crumbs():
    it = [("Monde", True), ("Europe", False), ("France", False), ("Bases une à une", False)]
    h = []
    for i, (t, on) in enumerate(it):
        if i: h.append(f'<span aria-hidden="true" style="color:{C["mut"]}">›</span>')
        st = f'background:{C["ink"]};color:{C["bg"]};border-color:{C["ink"]}' if on else f'color:{C["ink2"]};border-color:{C["line"]}'
        h.append(f'<a href="#"{" aria-current=\"true\"" if on else ""} style="display:inline-flex;align-items:center;min-height:36px;padding:0 12px;border-radius:999px;border:1px solid;font-size:13px;font-weight:500;{st}">{t}</a>')
    return f'<nav aria-label="Niveau de la carte" style="display:flex;align-items:center;gap:6px;flex-wrap:wrap;margin-bottom:14px">{"".join(h)}</nav>'

def map_legend():
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="16" height="16" viewBox="-8 -8 16 16">{svg}</svg>{t}</span>'
    return ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">'
            + it(f'<circle r="6" fill="none" stroke="{C["ok"]}" stroke-width="2.5"/>', "Groupe de bases (nombre au centre)")
            + it(f'<rect x="-5" y="-5" width="10" height="10" class="he" fill="{C["err"]}"/>', "Le groupe contient des bases muettes (part en rouge sur le cercle)") + '</div>'
            + f'<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">Vue d’ensemble : les bases sont regroupées par continent. Un clic sur un groupe zoome sur le continent, puis sur le pays ; les bases n’apparaissent une à une qu’à l’échelle d’un pays ou d’une région, avec la recherche par nom.</p>')

def zones_list():
    rows = []
    for z in ZONES:
        n, mu, va = tot(z); open_ = z[0] == "Europe"
        flags = (f'<span style="display:inline-flex;align-items:center;gap:5px;font-family:{MONO};font-size:12px;color:{C["err"]}"><span class="he" style="width:9px;height:9px;background:{C["err"]}"></span>{mu}</span>' if mu else "") + \
                (f'<span style="display:inline-flex;align-items:center;gap:5px;font-family:{MONO};font-size:12px;color:{C["warn"]}">▲ {va}</span>' if va else "")
        rows.append(f'<a href="#" aria-expanded="{"true" if open_ else "false"}" style="display:flex;align-items:center;gap:10px;min-height:42px;padding:0 4px;border-top:1px solid {C["line"]};color:{C["ink"]}">'
                    f'<span aria-hidden="true" style="color:{C["mut"]};width:12px;display:inline-block;transform:rotate({90 if open_ else 0}deg)">›</span>'
                    f'<span style="flex:1;font-size:14.5px;font-weight:600">{z[0]}</span>{flags}<span style="font-family:{MONO};font-size:14px;min-width:30px;text-align:right">{n}</span></a>')
        if open_:
            for c, cn, cm, cv in z[2]:
                fl = (f'<span style="font-family:{MONO};font-size:12px;color:{C["err"]}">■ {cm}</span>' if cm else "") + (f'<span style="font-family:{MONO};font-size:12px;color:{C["warn"]}">▲ {cv}</span>' if cv else "")
                rows.append(f'<a href="#" style="display:flex;align-items:center;gap:10px;min-height:36px;padding:0 4px 0 26px;border-top:1px solid {a(C["line"],60)};color:{C["ink2"]}">'
                            f'<span style="flex:1;font-size:14px">{c}</span>{fl}<span style="font-family:{MONO};font-size:13.5px;min-width:30px;text-align:right">{cn}</span></a>')
    total = sum(tot(z)[0] for z in ZONES)
    head = (f'<label for="zq" style="display:block;font-size:12.5px;color:{C["mut"]};margin-bottom:6px">Chercher une base, une ville, un pays</label>'
            f'<div style="display:flex;align-items:center;gap:8px;min-height:44px;padding:0 12px;border-radius:10px;border:1px solid {C["line"]};background:{C["p2"]};margin-bottom:14px">{ico("search",16,C["mut"])}<input id="zq" placeholder="QVNT, Rennes, Dakar…" style="flex:1;min-width:0;border:0;background:transparent;color:{C["ink"]};font:14px \'IBM Plex Sans\',sans-serif;outline:none"></div>')
    foot = f'<div style="display:flex;justify-content:space-between;padding:12px 4px 0;border-top:1px solid {C["line"]};font-size:13px;color:{C["mut"]}"><span>Total, 6 continents, 14 pays</span><span style="font-family:{MONO};color:{C["ink"]}">{total}</span></div>'
    leg = f'<div style="display:flex;gap:14px;font-size:12px;color:{C["mut"]};margin-top:10px"><span><span style="color:{C["err"]}">■</span> muettes</span><span><span style="color:{C["warn"]}">▲</span> à valider</span></div>'
    return head + "".join(rows) + foot + leg

ROVERS = [("Europe", 287), ("Amérique du Nord", 61), ("Afrique", 29), ("Amérique du Sud", 18), ("Asie", 7), ("Océanie", 10)]
def rovers_by_zone():
    mx = max(n for _, n in ROVERS)
    cells = "".join(f'<div style="display:flex;flex-direction:column;gap:6px;min-width:0"><span style="font-size:12.5px;color:{C["mut"]};white-space:nowrap;overflow:hidden;text-overflow:ellipsis">{z}</span>'
                    f'<span style="font-family:{MONO};font-size:17px;font-weight:500">{n}</span><span aria-hidden="true" style="height:4px;border-radius:2px;background:{C["line"]}"><span class="grow" style="display:block;height:4px;border-radius:2px;width:{n/mx*100:.0f}%;background:{C["E"]}"></span></span></div>' for z, n in ROVERS)
    return (f'<div style="margin-top:18px;padding-top:16px;border-top:1px solid {C["line"]}"><div style="font-size:13px;font-weight:600;margin-bottom:12px">Rovers connectés par zone <span style="font-weight:400;color:{C["mut"]}">· 412 en tout</span></div>'
            f'<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(110px,1fr));gap:14px 18px">{cells}</div></div>')
