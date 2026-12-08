# SPDX-License-Identifier: AGPL-3.0-or-later
# Bases et rovers vus par lieu, milieu (terre, mer, air), type d'usage, altitude et vitesse ;
# pages Bases › Liste et carte, Rovers › Connectés et Carte, et les deux pages de modération.
# Toutes les données sont inventées (noms, positions, vitesses).
import math, random, re
import gen, hub, world, hub_pages as hp, hub_more as hm
from gen import C, ico, chipc, btn, kv, MONO, DISP, a
from pages import card, page_head, switch
from subpages import tbl, evrow
from hub import wrap
from hub_pages import pill, D, crumb
from hub_more import band, table, prow, note, bars, small_btns

# ------------------------------------------------------------------ types d'usage : la forme dit le type, la couleur dit le milieu
MIL = {"terre": ("Terre", C["G"]), "mer": ("Mer", C["B"]), "air": ("Air", C["R"]), "—": ("Inconnu", C["ink2"])}
TYPES = {  # clé : (libellé, milieu, forme, nombre connecté)
 "geometre": ("Géomètre", "terre", "plus", 48), "agri": ("Engin agricole", "terre", "square", 156), "tp": ("Travaux publics", "terre", "hex", 17),
 "voiture": ("Voiture, camion", "terre", "circle", 39), "pied": ("À pied", "terre", "tri", 41), "fixe": ("Position fixe", "terre", "ring", 29),
 "bateau": ("Bateau", "mer", "boat", 23), "drone": ("Drone", "air", "x", 38), "avion": ("Aviation (avion, ULM, hélicoptère)", "air", "plane", 10),
 "inconnu": ("Inconnu (sans position)", "—", "dash", 11)}

def glyph(t, x, y, s, rot=0, op=1):
    lab, mil, sh, _ = TYPES[t]; col = MIL[mil][1]; f = f'fill="{col}" fill-opacity="{op}"'; st = f'stroke="{C["bg"]}" stroke-width="{max(s*.18,.8):.1f}"'
    if sh == "plus":   return f'<path d="M{x-s*.32:.1f} {y-s:.1f}h{s*.64:.1f}v{s*.68:.1f}h{s*.68:.1f}v{s*.64:.1f}h{-s*.68:.1f}v{s*.68:.1f}h{-s*.64:.1f}v{-s*.68:.1f}h{-s*.68:.1f}v{-s*.64:.1f}h{s*.68:.1f}z" {f} {st}/>'
    if sh == "square": return f'<rect x="{x-s*.8:.1f}" y="{y-s*.8:.1f}" width="{s*1.6:.1f}" height="{s*1.6:.1f}" {f} {st}/>'
    if sh == "hex":    return f'<path d="M{x:.1f} {y-s*1.1:.1f}l{s*1.1:.1f} {s*1.1:.1f}l{-s*1.1:.1f} {s*1.1:.1f}l{-s*1.1:.1f} {-s*1.1:.1f}z" {f} {st}/>'
    if sh == "circle": return f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{s*.85:.1f}" {f} {st}/>'
    if sh == "tri":    return f'<path d="M{x:.1f} {y-s:.1f}l{s*.95:.1f} {s*1.7:.1f}h{-s*1.9:.1f}z" {f} {st}/>'
    if sh == "ring":   return f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{s*.7:.1f}" fill="none" stroke="{col}" stroke-width="{s*.35:.1f}" stroke-opacity="{op}"/>'
    if sh == "boat":   return f'<path d="M{x-s:.1f} {y-s*.3:.1f}h{s*2:.1f}l{-s*.55:.1f} {s:.1f}h{-s*.9:.1f}z" {f} {st}/>'
    if sh == "x":      return f'<path d="M{x-s*.8:.1f} {y-s*.8:.1f}L{x+s*.8:.1f} {y+s*.8:.1f}M{x+s*.8:.1f} {y-s*.8:.1f}L{x-s*.8:.1f} {y+s*.8:.1f}" stroke="{col}" stroke-opacity="{op}" stroke-width="{s*.42:.1f}" stroke-linecap="round"/>'
    if sh == "plane":  return f'<path transform="rotate({rot} {x:.1f} {y:.1f})" d="M{x:.1f} {y-s*1.15:.1f}l{s*.9:.1f} {s*2:.1f}l{-s*.9:.1f} {-s*.55:.1f}l{-s*.9:.1f} {s*.55:.1f}z" {f} {st}/>'
    return f'<path d="M{x-s*.8:.1f} {y:.1f}h{s*1.6:.1f}" stroke="{col}" stroke-opacity="{op}" stroke-width="{s*.4:.1f}" stroke-linecap="round"/>'

def gicon(t, sz=18):
    return f'<svg aria-hidden="true" width="{sz}" height="{sz}" viewBox="-9 -9 18 18" style="flex:none">{glyph(t, 0, 0, 6.5)}</svg>'

def tword(t, how=None):
    h = f'<span style="font-size:11.5px;color:{C["mut"]}">{how}</span>' if how else ""
    return f'<span style="display:inline-flex;align-items:center;gap:7px;white-space:nowrap">{gicon(t)}{TYPES[t][0].split(" (")[0]}{h}</span>'

def chiprow(items, label):
    wrapcss = "flex-wrap:wrap" if D() else "flex-wrap:nowrap;overflow-x:auto;scrollbar-width:none"
    return (f'<div role="group" aria-label="{label}" style="display:flex;gap:8px;{wrapcss}">' + "".join(
        f'<a href="#"{" aria-current=\"true\"" if on else ""} style="flex:none;display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;'
        f'border:1px solid {C["ink"] if on else C["line"]};background:{C["ink"] if on else "transparent"};color:{C["bg"] if on else C["ink2"]}">{g}{t}<span style="font-family:{MONO};font-size:12px;opacity:.8">{n}</span></a>'
        for g, t, n, on in items) + '</div>')

def frow(label, body):
    return (f'<div style="display:flex;gap:8px 16px;align-items:{"center" if D() else "stretch"};flex-direction:{"row" if D() else "column"};padding:10px 0;border-top:1px solid {C["line"]}">'
            f'<span style="flex:{"0 0 120px" if D() else "none"};font-size:13px;font-weight:600;color:{C["ink2"]}">{label}</span><div style="flex:1;min-width:0">{body}</div></div>')

def rng(idn, label, lo, hi, a_, b_, unit):
    p0, p1 = (a_-lo)/(hi-lo)*100, (b_-lo)/(hi-lo)*100
    inp = lambda i, v, t: (f'<label for="{idn}{i}" style="position:absolute;left:-9999px">{label} {t}</label><input id="{idn}{i}" inputmode="numeric" value="{v}" style="width:76px;height:40px;border-radius:10px;border:1px solid {C["line"]};'
                           f'background:{C["p2"]};color:{C["ink"]};font:14px {MONO};text-align:center">')
    return (f'<div style="display:flex;align-items:center;gap:12px;flex-wrap:wrap"><span style="font-size:13px;color:{C["mut"]}">de</span>{inp("a", a_, "minimum")}<span style="font-size:13px;color:{C["mut"]}">à</span>{inp("b", b_, "maximum")}'
            f'<span style="font-size:13px;color:{C["mut"]}">{unit}</span><span aria-hidden="true" style="position:relative;flex:1 1 160px;min-width:120px;height:6px;border-radius:3px;background:{C["line"]}">'
            f'<span style="position:absolute;left:{p0:.0f}%;width:{p1-p0:.0f}%;top:0;height:6px;border-radius:3px;background:{C["ink2"]}"></span>'
            + "".join(f'<span style="position:absolute;left:calc({p}% - 9px);top:-6px;width:18px;height:18px;border-radius:50%;background:{C["ink"]};border:3px solid {C["bg"]}"></span>' for p in (p0, p1)) + '</span></div>')

def sel(idn, label, opts):
    return (f'<label for="{idn}" style="position:absolute;left:-9999px">{label}</label><select id="{idn}" style="height:44px;min-width:220px;border-radius:10px;border:1px solid {C["line"]};background:{C["p2"]};color:{C["ink"]};padding:0 12px;font:14px \'IBM Plex Sans\',sans-serif">'
            + "".join(f"<option>{o}</option>" for o in opts) + '</select>')

def new_badge():
    return f'<span style="display:inline-flex;align-items:center;padding:2px 9px;border-radius:999px;font-size:11.5px;font-weight:600;color:{C["E"]};border:1px solid {a(C["E"],45)};background:{a(C["E"],10)}">nouveau</span>'

def rover_filters(compact=False):
    zone = crumb([("Monde", "#"), ("Europe", "#"), ("France", None)])
    mil = chiprow([("", "Tous", "412", True), ("", "Terre", "330", False), ("", "Mer", "23", False), ("", "Air", "48", False), ("", "Inconnu", "11", False)], "Milieu")
    typ = chiprow([(gicon(k), v[0].split(" (")[0], str(v[3]), False) for k, v in TYPES.items()], "Type d’usage")
    body = (frow("Zone", zone) + frow("Milieu", mil) + frow("Type", typ) + frow("Altitude", rng("alt", "Altitude", -50, 3000, -50, 3000, "m"))
            + frow("Vitesse", rng("vit", "Vitesse", 0, 300, 0, 300, "km/h")))
    if not compact: body += frow("Trier par", sel("tri", "Trier par", ["Vitesse, la plus rapide d’abord", "Altitude, la plus haute d’abord", "Hauteur au-dessus du sol", "Distance à la base", "Solution, la moins bonne d’abord", "Durée de session"]))
    return body

# ------------------------------------------------------------------ Rovers › Connectés
ROVS = [("avion-fgxk", "avion", "déclaré", "France · Centre-Val de Loire", "612", "480", "182", "245°", "flottant", "warn", "VBS (virtuel)", "—"),
        ("helico-sam", "avion", "deviné", "France · Bretagne", "350", "310", "140", "80°", "fixé", "ok", "QVNT", "18 km"),
        ("voiture-14", "voiture", "deviné", "France · Hauts-de-France", "71", "1", "92", "190°", "fixé", "ok", "MOUL", "12 km"),
        ("drone-mapa", "drone", "déclaré", "France · Normandie", "168", "120", "36", "10°", "fixé", "ok", "VBS (virtuel)", "—"),
        ("bateau-02", "bateau", "déclaré", "Mer · Atlantique", "0", "—", "18", "300°", "flottant", "warn", "CTRG → repli PRDV", "34 km"),
        ("tracteur-07", "agri", "déclaré", "France · Pays de la Loire", "48", "2", "9,4", "92°", "fixé", "ok", "VBS (virtuel)", "—"),
        ("niveleuse-3", "tp", "deviné", "Belgique · Wallonie", "210", "2", "6,1", "—", "fixé", "ok", "BXLW", "5 km"),
        ("rover-0412", "pied", "deviné", "France · Bretagne", "37", "1", "4,2", "—", "fixé", "ok", "QVNT", "4 km"),
        ("geometre-21", "geometre", "déclaré", "France · Occitanie", "1 240", "2", "0", "—", "fixé", "ok", "RCHG", "3 km"),
        ("piquet-03", "fixe", "deviné", "France · Grand Est", "312", "1", "0", "—", "fixé", "ok", "CHPL", "2 km"),
        ("rover-0791", "inconnu", None, "sans position", "—", "—", "—", "—", "autonome", "err", "SABL", "—")]

def scatter():
    W, H = (1000, 420) if D() else (600, 420); L, B, T, R = 56, 44, 16, 14
    X = lambda v: L + math.sqrt(max(v, 0)/300)*(W-L-R); Y = lambda h: H-B - math.log10(1+max(h, 0))/math.log10(1601)*(H-B-T)
    o = [f'<svg role="img" aria-label="Rovers selon leur vitesse et leur hauteur au-dessus du sol : chaque type forme un groupe" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">']
    zones = [("au sol, lents", 0, 20, 0, 6, C["G"]), ("routes", 30, 140, 0, 6, C["G"]), ("drones", 5, 70, 20, 160, C["R"]), ("aviation", 80, 300, 150, 1600, C["R"])]
    fs = 13 if D() else 15
    for t, v0, v1, h0, h1, col in zones:
        o.append(f'<rect x="{X(v0):.1f}" y="{Y(h1):.1f}" width="{X(v1)-X(v0):.1f}" height="{Y(h0)-Y(h1)+6:.1f}" rx="8" fill="{col}" fill-opacity=".06" stroke="{col}" stroke-opacity=".35" stroke-dasharray="4 4"/>'
                 f'<text x="{X(v0)+8:.1f}" y="{Y(h1)+fs+5:.1f}" font-size="{fs}" fill="{C["ink2"]}" font-family="IBM Plex Sans">{t}</text>')
    for v in (0, 5, 20, 50, 100, 200, 300):
        o.append(f'<line x1="{X(v):.1f}" x2="{X(v):.1f}" y1="{T}" y2="{H-B}" stroke="{C["line"]}"/><text x="{X(v):.1f}" y="{H-B+20}" text-anchor="middle" font-size="{fs}" fill="{C["mut"]}" font-family="IBM Plex Mono">{v}</text>')
    for h in (0, 2, 10, 50, 200, 1000):
        o.append(f'<line x1="{L}" x2="{W-R}" y1="{Y(h):.1f}" y2="{Y(h):.1f}" stroke="{C["line"]}"/><text x="{L-8}" y="{Y(h)+4:.1f}" text-anchor="end" font-size="{fs}" fill="{C["mut"]}" font-family="IBM Plex Mono">{h}</text>')
    o.append(f'<text x="{W-R}" y="{H-6}" text-anchor="end" font-size="{fs}" fill="{C["mut"]}" font-family="IBM Plex Sans">vitesse, km/h</text>'
             f'<text x="{L+6}" y="{T+fs}" font-size="{fs}" fill="{C["mut"]}" font-family="IBM Plex Sans">hauteur au-dessus du sol, m</text>')
    r = random.Random(5); s = 6.5 if D() else 8.5
    groups = [("geometre", 0, .4, 0, 3, 18), ("pied", 1, 6, 0, 3, 16), ("agri", 3, 18, 0, 4, 40), ("tp", 1, 12, 0, 4, 9), ("voiture", 25, 130, 0, 3, 18),
              ("bateau", 5, 40, 0, 0, 0), ("drone", 3, 60, 25, 140, 16), ("avion", 90, 260, 200, 1400, 10), ("fixe", 0, .05, 0, 2, 8)]
    for t, v0, v1, h0, h1, n in groups:
        for _ in range(n): o.append(glyph(t, X(r.uniform(v0, v1)), Y(r.uniform(h0, h1)), s*(1.5 if t == 'avion' else 1), rot=r.choice([60, 80, 100]), op=.9))
    o.append("</svg>"); return "".join(o)

def type_legend(keys=None):
    def it(k): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}">{gicon(k, 14)}{TYPES[k][0].split(" (")[0]}</span>'
    mil = "".join(f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:{c}"></span>{n}</span>' for n, c in (MIL[m] for m in ("terre", "mer", "air")))
    return (f'<div style="display:flex;gap:6px 16px;flex-wrap:wrap;margin-top:12px">{"".join(it(k) for k in (keys or TYPES))}</div>'
            f'<div style="display:flex;gap:6px 16px;flex-wrap:wrap;margin-top:8px;font-size:13px;color:{C["mut"]}"><span>Couleur du milieu :</span>{mil}</div>')

def rovers():
    head = page_head("Rovers connectés", "Chaque rover est situé (zone, terre, mer ou air) et rangé par type d’usage, d’après ce que son application déclare ou ce que le hub devine de sa vitesse, de son altitude et du lieu.", btn("Exporter en CSV", "down"))
    b = band(chipc("ok", "412 rovers connectés"), [("Terre", "330", None), ("Mer", "23", None), ("Air", "48", None), ("En RTK fixé", "386 · 93,7 %", C["ok"]), ("Temps médian pour fixer", "42 s", None)])
    f = card("search", "Filtrer et trier", new_badge(), rover_filters(), "c12")
    rows = [f'<tr><td class="m">{n}</td><td>{tword(t, how)}</td><td>{z}</td><td class="m" style="text-align:right">{al}</td><td class="m" style="text-align:right">{hs}</td><td class="m" style="text-align:right">{v}</td><td class="m">{cap}</td><td>{pill(k, sol)}</td><td class="m">{bs}</td><td class="m">{d}</td></tr>'
            for n, t, how, z, al, hs, v, cap, sol, k, bs, d in ROVS]
    def ph(n, t, how, z, al, hs, v, cap, sol, k, bs, d):
        return prow(f'<span style="display:flex;align-items:center;gap:8px">{gicon(t)}<span style="font-family:{MONO}">{n}</span></span>', pill(k, sol),
                    f'{TYPES[t][0].split(" (")[0]}{(" (" + how + ")") if how else ""} · {z} · {al} m · {v} km/h · {bs}')
    t = card("user", "Rovers", "11 sur 412 · par vitesse", table(["Rover", "Type", "Zone", "Altitude (m)", "Sol + (m)", "Vitesse (km/h)", "Cap", "Solution", "Base servie", "Distance"], rows, 1100, ph, ROVS)
             + note("Altitude au-dessus du niveau de la mer, donnée par le rover. « Sol + » : hauteur au-dessus du terrain, tirée d’un modèle de terrain (± 10 m). Positions arrondies à 100 m dans les listes et la carte."), "c12")
    sc = card("flux", "Vitesse et hauteur au-dessus du sol", "412 rovers", scatter() + type_legend(), "c8")
    rules = card("check", "Comment le type est choisi", "",
        f'<p style="margin:0 0 10px;font-size:13.5px;line-height:1.55;color:{C["ink2"]}">D’abord ce que l’application déclare. Sinon, le hub devine, dans cet ordre :</p>'
        + "".join(kv(k_, v_) for k_, v_ in [("Position en mer", "Bateau"), ("Sol + 150 m et plus de 80 km/h", "Aviation"), ("Sol + 20 m et plus", "Drone"), ("30 à 140 km/h, sur route", "Voiture, camion"),
                                             ("3 à 20 km/h, passages parallèles", "Engin agricole"), ("Moins de 6 km/h, arrêts courts", "À pied"), ("Arrêts de plusieurs minutes, point par point", "Géomètre"), ("Immobile des heures", "Position fixe")])
        + note("La vitesse vient de deux positions successives, ou de la phrase RMC si le rover l’envoie. Un type deviné peut être corrigé à la main ; il est alors gardé pour cet appareil."), "c4")
    return wrap("rovers", 0, f'{head}<div class="g">{b}{f}{t}{sc}{rules}</div>')

# ------------------------------------------------------------------ Rovers › Carte
def rovers_map():
    W = 1000 if D() else 600; lon0, lon1, lat0, lat1 = -5.5, 10, 51.6, 41.2
    kx = W/(lon1-lon0); ky = kx*1.45; H = round((lat0-lat1)*ky); X = lambda lon: (lon-lon0)*kx; Y = lambda lat: (lat0-lat)*ky; k = 1 if D() else 1.5
    o = [f'<svg role="img" aria-label="Carte des rovers par type et par milieu, terre, mer et air ; positions inventées et arrondies" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">',
         f'<rect width="{W}" height="{H}" rx="10" fill="{a(C["B"],8)}"/>']
    for poly in (hp.FRANCE, hp.CORSE):
        o.append(f'<path d="M{"L".join(f"{X(x):.1f} {Y(y):.1f}" for x, y in poly)}Z" fill="{C["p"]}" stroke="{C["ink2"]}" stroke-opacity=".5" stroke-width="1.4"/>')
    for x, y in hp.fr_points():
        o.append(f'<circle cx="{X(x):.1f}" cy="{Y(y):.1f}" r="{2.6*k:.1f}" fill="none" stroke="{C["ink2"]}" stroke-opacity=".7" stroke-width="1.1"/>')
    for t, lon, lat in [("Manche", -2.6, 50.1), ("Atlantique", -4.6, 45.6), ("Méditerranée", 5.2, 42.2)]:
        o.append(f'<text x="{X(lon):.1f}" y="{Y(lat):.1f}" font-size="{13*k:.0f}" font-style="italic" fill="{C["B"]}" fill-opacity=".8" font-family="IBM Plex Sans">{t}</text>')
    r = random.Random(23); s = 6.4*k
    land = [("agri", 52), ("geometre", 16), ("voiture", 13), ("pied", 14), ("tp", 6), ("fixe", 9), ("drone", 12)]
    for t, n in land:
        m = 0
        while m < n:
            lon, lat = r.uniform(-4.5, 8), r.uniform(42.6, 51)
            if not world._in(hp.FRANCE, lon, lat): continue
            m += 1; o.append(glyph(t, X(lon), Y(lat), s))
    for lon, lat in [(-5.0, 48.9), (-3.4, 49.6), (-1.9, 46.3), (-2.6, 47.1), (-1.6, 44.4), (4.3, 42.9), (6.6, 42.6), (-0.6, 49.9), (1.0, 50.4), (3.6, 42.7), (-4.2, 47.3)]:
        o.append(glyph("bateau", X(lon), Y(lat), s))
    for lon, lat, cap in [(1.6, 47.4, 245), (-2.4, 48.2, 80), (4.6, 45.6, 20), (2.4, 49.2, 160)]:
        x, y = X(lon), Y(lat); dx, dy = math.sin(math.radians(cap)), -math.cos(math.radians(cap))
        o.append(f'<path d="M{x-dx*40*k:.1f} {y-dy*40*k:.1f}L{x:.1f} {y:.1f}" stroke="{C["R"]}" stroke-opacity=".6" stroke-width="{1.6*k:.1f}" stroke-dasharray="3 4"/>')
        o.append(glyph("avion", x, y, s*1.7, rot=cap))
    o.append("</svg>"); return "".join(o)

def checklist(items):
    return "".join(f'<label style="display:flex;align-items:center;gap:10px;min-height:40px;font-size:14px;cursor:pointer"><input type="checkbox"{" checked" if on else ""} style="width:18px;height:18px;accent-color:var(--ink)">'
                   f'{g}<span style="flex:1">{t}</span><span style="font-family:{MONO};font-size:13px;color:{C["mut"]}">{n}</span></label>' for g, t, n, on in items)

def rovers_carte():
    head = page_head("Carte des rovers", "Où travaillent les rovers en ce moment, sur terre, en mer et dans les airs. La forme dit le type, la couleur dit le milieu. Positions arrondies à 100 m.", "")
    zone = crumb([("Monde", "#"), ("Europe", "#"), ("France", None)])
    mp = card("pin", "Rovers · France et ses côtes", "283 en France · 11 en mer", rovers_map() + type_legend() + note("Les traits pointillés montrent la route des 5 dernières minutes pour l’aviation."), "c8")
    side = card("sliders", "Afficher", new_badge(),
        f'<div style="font-size:13px;font-weight:600;color:{C["ink2"]};margin-bottom:4px">Milieu</div>'
        + checklist([(f'<span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:{MIL[m][1]}"></span>', MIL[m][0], n, True) for m, n in (("terre", "330"), ("mer", "23"), ("air", "48"))])
        + f'<div style="font-size:13px;font-weight:600;color:{C["ink2"]};margin:14px 0 4px">Type</div>'
        + checklist([(gicon(k), v[0].split(" (")[0], str(v[3]), k != "inconnu") for k, v in TYPES.items()])
        + f'<div style="font-size:13px;font-weight:600;color:{C["ink2"]};margin:14px 0 8px">Altitude</div>' + rng("calt", "Altitude", -50, 3000, -50, 3000, "m")
        + f'<div style="font-size:13px;font-weight:600;color:{C["ink2"]};margin:14px 0 8px">Vitesse</div>' + rng("cvit", "Vitesse", 0, 300, 0, 300, "km/h")
        + f'<div style="font-size:13px;font-weight:600;color:{C["ink2"]};margin:14px 0 8px">Couleur</div>' + sel("ccol", "Couleur des symboles", ["Selon le milieu", "Selon la solution (fixé, flottant…)", "Selon l’altitude"]), "c4")
    st = card("flux", "Par zone", "412 en tout", bars([("France", 283, C["E"]), ("Canada", 44, C["E"]), ("Belgique", 31, C["E"]), ("Maroc", 21, C["E"]), ("Suisse", 15, C["E"]), ("Mer (au large)", 11, C["B"]), ("Autres", 7, C["E"])])
              + note("Sans Internet côté navigateur, le fond de carte disparaît mais les bases et les rovers restent affichés."), "c12")
    return wrap("rovers", 1, f'{head}{zone}<div class="g">{mp}{side}{st}</div>')

# ------------------------------------------------------------------ Bases › Liste et carte
SIT = [("Toit", "24"), ("Mât au sol", "17"), ("Pylône", "6"), ("Littoral ou port", "6"), ("Montagne", "4"), ("En mer, plateforme", "3"), ("Mobile, navire", "1")]
BASES2 = [  # code, lieu, situation, altitude, mouvement (texte, état), état, rovers
 ("QVNT", "Ferme des Quatre-Vents", "Toit", "112", ("normal", "ok"), "ok", 11), ("BSFR", "Boisfranc", "Toit", "270", ("normal", "ok"), "ok", 14),
 ("RCHG", "La Roche-Grise", "Montagne", "1 840", ("0,9 cm/an hors plaque", "warn"), "ok", 2), ("CHPL", "La Chapelle-Haute", "Toit", "405", ("normal", "ok"), "ok", 4),
 ("MOUL", "Moulin-Neuf", "Pylône", "220", ("normal", "ok"), "ok", 9), ("PRDV", "Pré-du-Val", "Toit", "98", ("normal", "ok"), "ok", 7),
 ("ETNG", "L'Étang-Vieux", "Mât au sol", "31", ("normal", "ok"), "ok", 6), ("PLTF", "Plateforme Ouessant-Large", "En mer, plateforme", "22", ("normal", "ok"), "ok", 3),
 ("NAVR", "Navire Aber-Clair", "Mobile, navire", "8", ("mobile · 14 km/h", "mut"), "ok", 1), ("CTRG", "Côte-Rouge", "Littoral ou port", "6", ("—", "mut"), "err", 0),
 ("MRSH", "Le Marais", "Littoral ou port", "3", ("—", "mut"), "err", 0), ("BRSL", "Les Bruyères", "Mât au sol", "87", ("—", "mut"), "err", 0),
 ("SABL", "Les Sablons", "Mât au sol", "45", ("à mesurer", "mut"), "warn", 0), ("GRNG", "La Grange-Basse", "Toit", "156", ("à mesurer", "mut"), "warn", 0)]
STATE_W = {"ok": "Diffuse", "warn": "À valider", "err": "Muette"}

def bases_map():
    svg = hp.france_svg()
    W = 1000 if D() else 600; lon0 = -5.5; kx = W/15.5; ky = kx*1.45; X = lambda lon: (lon-lon0)*kx; Y = lambda lat: (51.6-lat)*ky; k = 1 if D() else 1.5
    extra = []
    for lon, lat in [(-5.0, 48.2), (-2.2, 46.4), (5.6, 42.7)]:  # plateformes en mer
        x, y = X(lon), Y(lat); extra.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{5*k:.1f}" fill="{C["ok"]}" stroke="{C["B"]}" stroke-width="{2.4*k:.1f}"/>')
    x, y = X(-4.0), Y(49.3)
    extra.append(f'<path d="M{x-30*k:.1f} {y+14*k:.1f}L{x:.1f} {y:.1f}" stroke="{C["B"]}" stroke-width="{1.6*k:.1f}" stroke-dasharray="3 4"/><circle cx="{x:.1f}" cy="{y:.1f}" r="{5*k:.1f}" fill="{C["ok"]}" stroke="{C["B"]}" stroke-width="{2.4*k:.1f}" stroke-dasharray="3 2"/>')
    return svg.replace('<svg role="img" aria-label="Carte de la France : 61 bases, positions inventées"', '<svg role="img" aria-label="Carte des bases en France et en mer, positions inventées"').replace("</svg>", "".join(extra) + "</svg>")

def bases():
    head = page_head("Bases", "61 bases en France, sur 148 dans tout le réseau. Choisissez une zone, puis triez ou filtrez par état, situation, altitude ou mouvement.",
                     btn("Exporter la liste", "down") + btn("Relier une base", "plus", "solid", C["ink"]))
    f = card("search", "Filtrer et trier", new_badge(),
        frow("Zone", crumb([("Monde", "#"), ("Europe", "#"), ("France", None)]))
        + frow("État", chiprow([("", "Toutes", "61", True), ("", "Diffusent", "56", False), ("", "Muettes", "3", False), ("", "À valider", "2", False)], "État"))
        + frow("Situation", chiprow([("", t, n, False) for t, n in SIT], "Situation"))
        + frow("Altitude", rng("balt", "Altitude", -10, 3000, -10, 3000, "m"))
        + frow("Trier par", sel("btri", "Trier par", ["État, les muettes d’abord", "Altitude, la plus haute d’abord", "Mouvement, le plus fort d’abord", "Rovers servis", "Code"])), "c12")
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="16" height="16" viewBox="-8 -8 16 16">{svg}</svg>{t}</span>'
    leg = hp.legend_fr() + ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:8px">' + it(f'<circle r="5" fill="{C["ok"]}" stroke="{C["B"]}" stroke-width="2.4"/>', "En mer, plateforme (3)")
                            + it(f'<circle r="5" fill="{C["ok"]}" stroke="{C["B"]}" stroke-width="2.4" stroke-dasharray="3 2"/>', "Mobile, navire (1)") + '</div>')
    mp = card("pin", "Carte · France et ses côtes", "positions inventées", bases_map() + leg, "c7")
    side = card("antenna", "Base choisie sur la carte", "QVNT",
        f'<div style="display:flex;flex-direction:column;gap:6px;margin-bottom:14px"><span style="font-family:{DISP};font-size:22px;font-weight:600">Ferme des Quatre-Vents</span>'
        f'<div style="display:flex;gap:8px;flex-wrap:wrap">{chipc("ok","Diffuse")}<span style="font-size:13px;color:{C["mut"]};align-self:center">propriétaire : J. Morel</span></div></div>'
        + kv("Zone", "France · Pays de la Loire") + kv("Situation", "Toit") + kv("Altitude", "112 m") + kv("Mouvement mesuré", "2,4 cm/an, comme la plaque", C["ok"]) + kv("Rovers servis", "11") + kv("Signal moyen", "43 dB-Hz")
        + f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:16px"><a href="{hub.fname("Base-qvnt")}" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;background:{C["ink"]};color:{C["bg"]};font-weight:600;font-size:14px">{ico("arrow",16,"currentColor",2)}Ouvrir la fiche</a>{btn("Prévenir le propriétaire")}</div>'
        + f'<div style="margin-top:22px;font-size:13px;font-weight:600;margin-bottom:4px">À regarder en France</div>'
        + "".join(f'<div style="display:flex;justify-content:space-between;gap:10px;padding:10px 0;border-top:1px solid {C["line"]}"><span><b style="font-family:{MONO}">{c}</b> <span style="color:{C["ink2"]}">{l}</span></span>{pill(s_, w)}</div>'
                  for c, l, s_, w in [("BRSL", "Les Bruyères", "err", "muette 7 h"), ("CTRG", "Côte-Rouge", "err", "muette 11 h"), ("RCHG", "La Roche-Grise", "warn", "bouge hors plaque"), ("SABL", "Les Sablons", "warn", "à valider"), ("GRNG", "La Grange-Basse", "warn", "altitude à vérifier")]), "c5")
    rows = [f'<tr><td class="m"><a href="{hub.fname("Base-qvnt") if c == "QVNT" else "#"}" style="color:{C["ink"]};text-decoration:underline;text-underline-offset:3px">{c}</a></td><td>{l}</td><td>{s_}</td><td class="m" style="text-align:right">{al}</td>'
            f'<td>{pill(mk, mv) if mk != "mut" else mv}</td><td>{pill(st, STATE_W[st])}</td><td class="m">{r}</td></tr>' for c, l, s_, al, (mv, mk), st, r in BASES2]
    def ph(c, l, s_, al, m_, st, r):
        return prow(f'<span><b style="font-family:{MONO}">{c}</b> <span style="color:{C["ink2"]};font-weight:400">{l}</span></span>', pill(st, STATE_W[st]), f"{s_} · {al} m · {m_[0]} · {r} rovers")
    lst = table(["Base", "Lieu", "Situation", "Altitude (m)", "Mouvement mesuré", "État", "Rovers"], rows, 900, ph, BASES2)
    pager = f'<div style="display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap;margin-top:14px;font-size:13px;color:{C["mut"]}"><span>1 à 14 sur 61</span><div style="display:flex;gap:8px">{btn("Précédentes")}{btn("Suivantes","arrow")}</div></div>'
    tb = card("antenna", "Liste des bases · France", "61", lst + pager, "c12")
    alt = card("flux", "Altitude des bases", "France", bars([("Sous 50 m", 12), ("50 à 200 m", 21), ("200 à 500 m", 17), ("500 à 1 000 m", 6), ("1 000 à 2 000 m", 4), ("Plus de 2 000 m", 1)], C["G"]), "c6")
    mv = card("eye", "Mouvement des bases", "mesuré chaque jour",
        f'<p style="margin:0 0 10px;font-size:13.5px;line-height:1.55;color:{C["ink2"]}">Toutes les bases bougent avec la plaque (environ 2,5 cm/an en Europe). Le hub signale une base qui bouge autrement : toit qui travaille, terrain qui glisse, mât penché.</p>'
        + kv("Comme la plaque", "53", C["ok"]) + kv("Bouge autrement", "1 · RCHG", C["warn"]) + kv("Mobiles (navire)", "1 · hors VBS et Ginan") + kv("Pas assez de mesures", "6"), "c6")
    return wrap("bases", 0, f'{head}<div class="g">{f}{mp}{side}{tb}{alt}{mv}</div>')

# ------------------------------------------------------------------ Bases › Modération
def bases_mod():
    head = page_head("Modération des bases", "Les bases à traiter et l’historique des changements d’état. Une base en quarantaine est retirée de la sourcetable et sa source est coupée.", "")
    life = [("En validation", "3", "warn"), ("Active", "139", "ok"), ("Dégradée", "4", "warn"), ("Quarantaine", "2", "err"), ("Archivée", "17", "mut")]
    steps = '<div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center">' + f'<span aria-hidden="true" style="color:{C["mut"]}">→</span>'.join(
        f'<span style="display:flex;flex-direction:column;gap:2px;padding:10px 14px;border-radius:12px;background:{C["p2"]};min-width:110px"><span style="font-size:12.5px;color:{C["mut"]}">{t}</span><span style="font-family:{MONO};font-size:20px;color:{C[k] if k != "mut" else C["ink2"]}">{n}</span></span>' for t, n, k in life) + '</div>'
    lc = card("sliders", "Cycle de vie", "148 bases en service", steps, "c12")
    f = card("search", "Filtrer", "", frow("Zone", crumb([("Monde", None)])) + frow("Motif", chiprow([("", "Tous", "7", True), ("", "Muette", "2", False), ("", "Position déplacée", "1", False),
             ("", "Bouge autrement", "1", False), ("", "Altitude incohérente", "1", False), ("", "En mer", "1", False), ("", "Réseau", "1", False)], "Motif"))
             + frow("Situation", chiprow([("", t, n, False) for t, n in SIT[:5]], "Situation")), "c12")
    todo = [("HTPL", "Haut-Plateau · Canada", "Montagne", "err", "quarantaine", "position déplacée de 41 cm", "Malik, il y a 2 j"),
            ("RCHG", "La Roche-Grise · France", "Montagne", "warn", "à regarder", "bouge de 0,9 cm/an hors plaque depuis 30 jours (glissement ?)", "automatique, 1er déc."),
            ("GRNG", "La Grange-Basse · France", "Toit", "warn", "en validation", "altitude annoncée 1 560 m, mesurée 156 m (erreur de saisie ?)", "automatique, hier"),
            ("PLTF2", "Large de Sète · Mer", "En mer", "warn", "en validation", "en mer : dire si la base est fixe (plateforme) ou mobile (navire)", "appairage, hier"),
            ("BRSL", "Les Bruyères · France", "Mât au sol", "warn", "dégradée", "muette depuis 7 h", "automatique, 03:42"),
            ("CTRG", "Côte-Rouge · France", "Littoral", "warn", "dégradée", "muette depuis 11 h", "automatique, hier"),
            ("XNRD", "Nord-Ouest · Maroc", "Toit", "err", "quarantaine", "flux hors tunnel VPN obligatoire", "automatique, 4 déc.")]
    rows = [f'<tr><td class="m">{b}</td><td>{l}</td><td>{si}</td><td>{pill(k, s)}</td><td style="white-space:normal">{w}</td><td>{who}</td><td>{small_btns(btn("Rétablir"), btn("Archiver"))}</td></tr>' for b, l, si, k, s, w, who in todo]
    tl = table(["Base", "Lieu", "Situation", "État", "Motif", "Décidé par", ""], rows, 1040, lambda b, l, si, k, s, w, who: prow(f'<span style="font-family:{MONO}">{b}</span> {l}', pill(k, s), f"{si} · {w} · {who}"), todo)
    tc = card("warn", "À traiter", "7", tl, "c12")
    def rule(t, d, on):
        return (f'<div style="display:flex;justify-content:space-between;gap:14px;align-items:center;padding:11px 0;border-top:1px solid {C["line"]}"><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">{t}</span>'
                f'<span style="font-size:12.5px;color:{C["mut"]}">{d}</span></span>{switch(on, t)}</div>')
    rl = card("check", "Règles automatiques", new_badge(),
        rule("Muette 30 min", "active → dégradée ; rétablie seule quand elle revient", True) + rule("Position déplacée de plus de 10 cm", "→ quarantaine, en attente d’un administrateur", True)
        + rule("Bouge hors plaque plus de 5 mm/an pendant 30 jours", "→ à regarder ; la base continue de diffuser", True) + rule("Altitude annoncée et mesurée à plus de 50 m d’écart", "→ à regarder", True)
        + rule("Base mobile (navire)", "→ jamais dans le VBS ni dans Ginan", True) + rule("Base en mer non déclarée", "→ reste en validation", True), "c6")
    hist = card("clock", "Historique", "derniers changements", evrow("03:42", "BRSL : active → dégradée (muette 30 min).", "warn", "automatique") + evrow("1er déc.", "RCHG : signalée, bouge hors plaque.", "warn", "automatique")
                + evrow("hier", "SABL : créée en validation par appairage.", "mut", "Camille") + evrow("4 déc.", "XNRD : active → quarantaine (flux hors tunnel).", "err", "automatique") + evrow("3 déc.", "QVNT : en validation → active.", "ok", "Malik"), "c6")
    return wrap("bases", 2, f'{head}<div class="g">{lc}{f}{tc}{rl}{hist}</div>')

# ------------------------------------------------------------------ Rovers › Modération
def rovers_mod():
    head = page_head("Modération des rovers", "Les sessions qui posent problème, par zone et par type. Vous pouvez couper une session, ou bloquer ou limiter un groupe d’adresses ; tout est inscrit au journal.", "")
    f = card("search", "Filtrer", "", frow("Zone", crumb([("Monde", None)])) + frow("Milieu", chiprow([("", "Tous", "8", True), ("", "Terre", "5", False), ("", "Mer", "1", False), ("", "Air", "1", False), ("", "Inconnu", "1", False)], "Milieu"))
             + frow("Type", chiprow([(gicon(k), TYPES[k][0].split(" (")[0], n, False) for k, n in (("agri", "1"), ("geometre", "1"), ("voiture", "1"), ("bateau", "1"), ("drone", "1"), ("inconnu", "3"))], "Type")), "c12")
    sig = [("Vitesse impossible : 2 400 km/h entre deux positions (position fausse ou brouillée)", "rover-0802", "voiture", "France · Occitanie", "198.51.100.0/24", "err"),
           ("Drone à 210 m au-dessus du sol", "drone-cad4", "drone", "France · Grand Est", "203.0.113.0/24", "warn"),
           ("Déclaré « engin agricole », roule à 118 km/h", "tracteur-19", "agri", "France · Bretagne", "198.51.100.0/24", "warn"),
           ("Compte « géomètre » en mer depuis 3 h", "geometre-08", "geometre", "Mer · Manche", "203.0.113.0/24", "warn"),
           ("Hors couverture (Atlantique, 140 km des côtes)", "bateau-02", "bateau", "Mer · Atlantique", "198.51.100.0/24", "warn"),
           ("GGA figée depuis 2 h", "rover-0577", "inconnu", "France · Normandie", "198.51.100.0/24", "warn"),
           ("Sessions multiples (14) avec le même identifiant", "compte demo-flotte", "inconnu", "Belgique", "203.0.113.0/24", "warn"),
           ("Reconnexions répétées (220 en 1 h)", "inconnu", "inconnu", "—", "192.0.2.0/24", "err")]
    rows = [f'<tr><td style="white-space:normal">{pill(k, t)}</td><td class="m">{w}</td><td>{tword(ty)}</td><td>{z}</td><td class="m">{ip}</td><td><span style="display:flex;gap:8px;flex-wrap:nowrap">{btn("Couper")}{btn("Limiter")}{btn("Bloquer")}</span></td></tr>' for t, w, ty, z, ip, k in sig]
    s = card("warn", "Signalements", "8", table(["Signalement", "Rover ou compte", "Type", "Zone", "Adresses", ""], rows, 1240,
             lambda t, w, ty, z, ip, k: prow(pill(k, t, True), "", f'{w} · {TYPES[ty][0].split(" (")[0]} · {z} · {ip}'), sig), "c12")
    def rule(t, d, on):
        return (f'<div style="display:flex;justify-content:space-between;gap:14px;align-items:center;padding:11px 0;border-top:1px solid {C["line"]}"><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">{t}</span>'
                f'<span style="font-size:12.5px;color:{C["mut"]}">{d}</span></span>{switch(on, t)}</div>')
    rl = card("check", "Règles automatiques", new_badge(),
        rule("Vitesse de plus de 1 000 km/h", "position ignorée pour le VBS, rover signalé", True) + rule("Rover dans les airs", "signalé seulement, jamais coupé", True)
        + rule("Bateau hors couverture", "servi par la base côtière la plus proche", True) + rule("Type déclaré différent du type deviné", "simple remarque, rien n’est coupé", True)
        + rule("Même identifiant sur plus de 3 sessions", "limiter à 3 sessions", False), "c6")
    bl = card("stop", "Adresses bloquées ou limitées", "écrit dans la liste de blocage du caster",
              kv("192.0.2.0/24", "bloqué · 4 déc. · Malik") + kv("203.0.113.64/26", "limité à 2 sessions · 1er déc.") + note("Le blocage le plus large possible est /16 en IPv4 et /32 en IPv6."), "c6")
    j = card("clock", "Journal", "", evrow("10:02", "Session de rover-0577 coupée (GGA figée).", "mut", "Malik") + evrow("09:40", "rover-0802 : positions ignorées (vitesse impossible).", "warn", "automatique")
             + evrow("4 déc.", "192.0.2.0/24 bloqué (reconnexions en boucle).", "warn", "Malik"), "c12")
    return wrap("rovers", 2, f'{head}<div class="g">{f}{s}{rl}{bl}{j}</div>')

# ------------------------------------------------------------------ branchement
NEW = {"Bases": bases, "Rovers": rovers, "Rovers-carte": rovers_carte, "Bases-moderation": bases_mod, "Rovers-moderation": rovers_mod}
for L in (hp.PAGES, hm.PAGES):
    for i, p in enumerate(L):
        if p[0] in NEW: L[i] = (p[0], p[1], NEW[p[0]])
