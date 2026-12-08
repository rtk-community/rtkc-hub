# SPDX-License-Identifier: AGPL-3.0-or-later
# Maquettes du hub (back-office), famille « Vigie ». Données fictives, carte schématique sans vraie position.
import math, random
import gen
from gen import C, ico, chipc, panel_head, btn, kv, MONO, DISP, a
from pages import field, card, page_head, switch
from subpages import tbl, line_chart, walk, evrow

HUB_TABS = [("accueil", "Accueil", "home"), ("bases", "Bases", "antenna"), ("rovers", "Rovers", "user"), ("alertes", "Alertes", "bell"),
            ("stats", "Statistiques", "flux"), ("reseau", "Réseau", "cast"), ("systeme", "Système", "chip")]
HUB_SUBS = {
    "accueil": ["Vue d'ensemble"],
    "bases": ["Liste et carte", "Signal des bases", "Modération", "Appairages", "Banc", "Decipede"],
    "rovers": ["Connectés", "Carte", "Modération", "Appareils et applications"],
    "alertes": ["Alertes", "Rapports", "Agents IA"],
    "stats": ["Statistiques"],
    "reseau": ["Caster", "Flux de corrections", "Sessions", "Transformations", "VBS", "Calculs GNSS"],
    "systeme": ["Serveur", "Secours", "Mises à jour", "Casters publics", "Ressources", "Déplacement SSD", "Textes légaux", "Comptes et droits"],
}
# fichier de chaque page qui existe dans les maquettes : (onglet, sous-onglet) -> radical
FILES = {("accueil", 0): "Main", ("bases", 0): "Bases", ("reseau", 0): "Caster", ("systeme", 1): "Secours",
         ("systeme", 3): "Textes-legaux", ("systeme", 4): "Comptes"}
DEV = "d"

def fname(stem, dev=None):
    dev = dev or DEV
    if dev == "d": return f"{stem}.dc.html"
    return "Telephone-accueil.dc.html" if stem == "Main" else f"Telephone-{stem.lower()}.dc.html"

def link(tab, i):
    st = FILES.get((tab, i))
    if st is None and i == 0:
        st = None
    return fname(st) if st else "#"

def chrome(active, sub_on, nb=3):
    """En-tête du hub : on réutilise celui de la Station (même famille) avec les onglets du hub."""
    saved = (gen.TABS, gen.target_file, gen.sub_file)
    gen.TABS = HUB_TABS
    gen.target_file = lambda tab, dev=None: link(tab, 0) if link(tab, 0) != "#" else next((fname(FILES[k]) for k in FILES if k[0] == tab), "#")
    gen.sub_file = lambda tab, i, dev=None: link(tab, i)
    try:
        h = gen.chrome(active, HUB_SUBS[active], sub_on, nb, C["warn"], diag_nb=None)
    finally:
        gen.TABS, gen.target_file, gen.sub_file = saved
    h = h.replace(">Station RTK Community</div>", ">Hub RTK Community</div>", 1)
    h = h.replace(">Ferme des Quatre-Vents</span>", ">Réseau Bocage</span>", 1)
    h = h.replace(">QVNT</span></div></div>", ">148 bases</span></div></div>", 1)
    h = h.replace('aria-label="Compte"', 'aria-label="Compte : Camille (administratrice)"', 1)
    return h

def wrap(active, sub_on, inner, nb=3):
    return f'''<div class="{{{{appClass}}}}">
{chrome(active, sub_on, nb)}
<main class="main wrap">
{inner}
<footer style="font-size:12px;color:{C["mut"]};text-align:center;padding-top:4px">Maquette : toutes les valeurs sont fictives (bases, nombres, noms de lieux).</footer>
</main></div>'''

# ------------------------------------------------------------------ données fictives
PLACES = [("QVNT", "Ferme des Quatre-Vents"), ("QVNS", "Quatre-Vents, mât sud"), ("BRSL", "Les Bruyères"), ("MOUL", "Moulin-Neuf"), ("CHPL", "La Chapelle-Haute"),
          ("ETNG", "L'Étang-Vieux"), ("PRDV", "Pré-du-Val"), ("RCHG", "La Roche-Grise"), ("BSFR", "Boisfranc"), ("SABL", "Les Sablons"),
          ("VRGH", "Vergers-Hauts"), ("CTRG", "Côte-Rouge"), ("PTSL", "Pont-aux-Saules"), ("GRNG", "La Grange-Basse"), ("FNTN", "Fontaine-Claire"),
          ("LNDS", "Les Landes"), ("MRSH", "Le Marais"), ("CLOS", "Clos-Fleuri"), ("BRCH", "La Brèche"), ("HTPL", "Haut-Plateau")]
MUTES = [("BRSL", "Les Bruyères · France", "03:12", "7 h 17", "Courant coupé sur le site (dernier message : tension basse)"),
         ("CTRG", "Côte-Rouge · France", "hier 22:40", "11 h 49", "Internet du site : la box ne répond plus"),
         ("MRSH", "Le Marais · France", "08:55", "1 h 34", "Récepteur muet, boîtier joignable"),
         ("HTPL", "Haut-Plateau · Canada", "4 déc.", "2 j", "Propriétaire prévenu, intervention prévue lundi"),
         ("BAOB", "Ferme du Baobab · Sénégal", "09:58", "31 min", "La base n’annonce plus sa position (message 1005)"),
         ("FZBV", "Fazenda Boa Vista · Brésil", "10:11", "18 min", "Liaison au hub coupée, caster atteint")]

def bases_layout(n=148, seed=11):
    """Points dans une terre imaginaire (coordonnées 0..1, aucune géographie réelle)."""
    r = random.Random(seed); pts = []
    while len(pts) < n:
        x, y = r.random(), r.random()
        if inside(x, y): pts.append((x, y))
    return pts

LAND = [(.08,.34),(.16,.18),(.31,.12),(.45,.06),(.58,.11),(.70,.08),(.83,.17),(.92,.30),(.95,.47),(.88,.60),(.91,.74),(.80,.88),(.63,.93),(.50,.86),(.37,.94),(.22,.88),(.12,.74),(.05,.58)]

def inside(x, y):
    c = False; n = len(LAND)
    for i in range(n):
        x1, y1 = LAND[i]; x2, y2 = LAND[(i+1) % n]
        if (y1 > y) != (y2 > y) and x < (x2-x1)*(y-y1)/(y2-y1)+x1: c = not c
    return c

def smooth_path(P, W, H):
    pts = [(x*W, y*H) for x, y in P]; n = len(pts); d = f"M{(pts[0][0]+pts[1][0])/2:.1f} {(pts[0][1]+pts[1][1])/2:.1f}"
    for i in range(1, n+1):
        p, q = pts[i % n], pts[(i+1) % n]
        d += f"Q{p[0]:.1f} {p[1]:.1f} {(p[0]+q[0])/2:.1f} {(p[1]+q[1])/2:.1f}"
    return d + "Z"

def map_svg(H=None, highlight=None, rovers=True, aria="Carte schématique du réseau : bases et rovers"):
    W, H0 = (1000, 420) if DEV == "d" else (520, 460)
    H = H or H0; k = 1 if DEV == "d" else 1.25; pts = bases_layout()
    o = [f'<svg role="img" aria-label="{aria}" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block">']
    o.append(f'<defs><pattern id="mg" width="40" height="40" patternUnits="userSpaceOnUse"><path d="M40 0H0V40" fill="none" stroke="{C["line"]}" stroke-width=".6"/></pattern></defs>')
    o.append(f'<rect width="{W}" height="{H}" fill="{C["p2"]}"/><rect width="{W}" height="{H}" fill="url(#mg)" opacity=".6"/>')
    o.append(f'<path d="{smooth_path(LAND, W, H)}" fill="{C["p"]}" stroke="{C["ink2"]}" stroke-opacity=".45" stroke-width="1.2"/>')
    # rivière et relief imaginaires
    o.append(f'<path d="M{.30*W} {.14*H}C{.36*W} {.38*H} {.52*W} {.42*H} {.56*W} {.62*H}S{.70*W} {.86*H} {.66*W} {.93*H}" fill="none" stroke="{C["G"]}" stroke-opacity=".35" stroke-width="2"/>')
    if rovers:
        rr = random.Random(5)
        for _ in range(70):
            x, y = rr.random(), rr.random()
            if inside(x, y): o.append(f'<circle cx="{x*W:.1f}" cy="{y*H:.1f}" r="{2*k:.1f}" fill="{C["E"]}" opacity=".55"/>')
    mute_idx = {7, 23, 41, 77, 102, 131}; val_idx = {15, 58, 120}
    for i, (x, y) in enumerate(pts):
        X, Y = x*W, y*H
        if i in mute_idx:
            o.append(f'<rect x="{X-5*k:.1f}" y="{Y-5*k:.1f}" width="{10*k:.1f}" height="{10*k:.1f}" class="he" fill="{C["err"]}" stroke="{C["bg"]}" stroke-width="1.5"/>'
                     f'<circle class="ping" aria-hidden="true" cx="{X:.1f}" cy="{Y:.1f}" r="{9*k:.1f}" fill="none" stroke="{C["err"]}" stroke-width="1.5"/>')
        elif i in val_idx:
            o.append(f'<path d="M{X:.1f} {Y-6.5*k:.1f}l{6*k:.1f} {10.5*k:.1f}h{-12*k:.1f}z" fill="{C["warn"]}" stroke="{C["bg"]}" stroke-width="1.2"/>')
        else:
            o.append(f'<circle cx="{X:.1f}" cy="{Y:.1f}" r="{4.2*k:.1f}" fill="{C["ok"]}" stroke="{C["bg"]}" stroke-width="1.2"/>')
    if highlight is not None:
        X, Y = pts[highlight][0]*W, pts[highlight][1]*H
        o.append(f'<circle cx="{X:.1f}" cy="{Y:.1f}" r="13" fill="none" stroke="{C["ink"]}" stroke-width="2"/><text x="{X+18:.1f}" y="{Y+5:.1f}" font-family="IBM Plex Mono" font-size="15" font-weight="600" fill="{C["ink"]}">QVNT</text>')
    o.append(f'<g font-family="IBM Plex Mono" font-size="12" fill="{C["mut"]}"><path d="M{W-130} {H-20}h{100 if DEV == "d" else 52}" stroke="{C["mut"]}" stroke-width="2"/><text x="{W-130}" y="{H-28}">{"20 km (fictif)" if DEV == "d" else "20 km"}</text></g>')
    o.append("</svg>")
    return "".join(o)

def map_legend():
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">{svg}</svg>{t}</span>'
    return ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">'
            + it(f'<circle r="4.5" fill="{C["ok"]}"/>', "Base active (139)") + it(f'<rect x="-5" y="-5" width="10" height="10" class="he" fill="{C["err"]}"/>', "Base muette (6)")
            + it(f'<path d="M0 -6l6 10.5h-12z" fill="{C["warn"]}"/>', "En validation (3)") + it(f'<circle r="2.5" fill="{C["E"]}"/>', "Rover connecté") + '</div>')

def kpi(label, val, unit, sub="", col=None):
    return (f'<div style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:{C["p2"]};min-width:0">'
            f'<span style="font-size:12.5px;color:{C["mut"]}">{label}</span><div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap">'
            f'<span class="kpi" style="font-family:{MONO};font-weight:500;letter-spacing:-.02em;color:{col or C["ink"]};line-height:1">{val}</span>'
            f'<span style="font-size:13px;color:{C["ink2"]}">{unit}</span></div><span style="font-size:12px;color:{C["mut"]}">{sub}</span></div>')

def strip96():
    seg = []
    for i in range(96):
        k = "ok"
        if i in (12, 13): k = "warn"
        if i >= 93: k = "warn"
        c = C[k]; cls = {"warn": "hw", "err": "he"}.get(k, "") + (" now" if i == 95 else "")
        seg.append(f'<div class="{cls}" style="flex:1 1 0;height:{26 if k != "ok" else 18}px;border-radius:2px;background:{c};opacity:{1 if k != "ok" else .55}"></div>')
    return f'<div role="img" aria-label="Bases actives par quart d\'heure sur 24 heures" style="display:flex;align-items:flex-end;gap:2px;height:28px">{"".join(seg)}</div>'

def stat(k, v):
    return f'<div style="display:flex;flex-direction:column;gap:4px"><span style="font-size:12.5px;color:{C["mut"]}">{k}</span><span style="font-family:{MONO};font-size:17px;font-weight:500">{v}</span></div>'

# ------------------------------------------------------------------ 1. Tableau de bord
def tableau():
    hero = f'''<section class="p c12" style="border-color:{a(C["warn"],40)}">
<div class="g" style="align-items:center">
<div class="c7" style="display:flex;flex-direction:column;gap:14px;min-width:0">
<div style="display:flex;align-items:center;gap:10px;flex-wrap:wrap">{chipc("warn","3 points à surveiller")}<span style="display:inline-flex;align-items:center;gap:8px;font-family:{MONO};font-size:12px;color:{C["mut"]}"><span class="live" aria-hidden="true" style="width:8px;height:8px;border-radius:50%;background:{C["ink2"]}"></span>en direct · 10:29:14</span></div>
<h1 class="h1" style="margin:0;font-family:{DISP};font-weight:600;letter-spacing:-.02em;line-height:1.05">Le réseau diffuse : 139 bases sur 148.</h1>
<p style="margin:0;font-size:16px;line-height:1.6;color:{C["ink2"]};max-width:46em">412 rovers reçoivent leurs corrections. 6 bases sont muettes, dont 2 depuis plus de 7 heures ; 3 attendent votre validation.</p>
<div style="display:flex;gap:10px;flex-wrap:wrap">{btn("Voir les 6 bases muettes","arrow","solid",C["warn"])}{btn("3 bases à valider")}</div>
</div>
<div class="c5" style="display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px;min-width:0">
{kpi("Bases actives","139","sur 148","6 muettes · 3 en validation")}{kpi("Rovers connectés","412","en ce moment","pic du jour : 468 à 09:10")}
{kpi("Sessions fixées","93,8","%","rovers en RTK fixé, 1 h")}{kpi("Disponibilité","99,71","%","réseau, 24 heures")}
</div></div>
<div style="margin-top:20px">{strip96()}<div style="display:flex;justify-content:space-between;gap:10px;font-family:{MONO};font-size:11.5px;color:{C["mut"]};margin-top:8px"><span>hier 10:30</span><span>maintenant</span></div><p style="margin:6px 0 0;font-size:13px;color:{C["ink2"]}">Bases actives par quart d'heure. Creux à 13:30 hier (maintenance prévue).</p></div>
</section>'''
    import world
    mp = card("pin", "Carte du réseau", "vue Monde", world.crumbs() + world.world_svg(DEV) + world.map_legend() + world.rovers_by_zone(), "c8")
    zones = card("antenna", "Bases par zone", "148", world.zones_list(), "c4")
    al = [("warn", "6 bases muettes", "BRSL et CTRG depuis plus de 7 h. Les rovers proches sont servis par les voisines (VBS).", "depuis 03:12"),
          ("warn", "3 bases en validation", "Demandes d'appairage reçues ce matin, dont QVNE (Ferme des Quatre-Vents). Code à comparer avec la station.", "depuis 10:21"),
          ("warn", "Disque du serveur à 81 %", "Les enregistrements bruts, gardés selon le réglage de conservation (182 jours par défaut), prennent 1,4 To et grossissent de 12 Go par jour. Rien ne presse : environ 30 jours de marge.", "depuis hier")]
    alh = "".join(f'<div style="display:flex;gap:12px;padding:14px 0;border-top:1px solid {C["line"]}"><span style="color:{C[k]};display:flex;padding-top:2px">{ico("warn",18,C[k],1.9)}</span>'
                  f'<div style="flex:1;min-width:0"><div style="display:flex;justify-content:space-between;gap:10px;flex-wrap:wrap"><span style="font-weight:600;font-size:14.5px">{t}</span><span style="font-family:{MONO};font-size:12px;color:{C["mut"]}">{s}</span></div>'
                  f'<div style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">{x}</div></div></div>' for k, t, x, s in al)
    alerts = card("bell", "Alertes", "3 en cours", alh + f'<div style="margin-top:12px">{btn("Toutes les alertes","arrow")}</div>', "c4")
    rows = [f'<tr><td class="m">{mp_}</td><td>{nm}</td><td class="m">{since}</td><td class="m">{dur}</td><td style="white-space:normal;min-width:240px">{why}</td></tr>' for mp_, nm, since, dur, why in MUTES]
    if DEV == "d":
        body = tbl(["Base", "Lieu et pays", "Dernier message", "Muette depuis", "Cause probable"], rows, 720)
    else:
        body = "".join(f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><div style="display:flex;justify-content:space-between;gap:10px"><span><span style="font-family:{MONO};font-weight:600">{mp_}</span> <span style="color:{C["ink2"]}">{nm}</span></span><span style="font-family:{MONO};font-size:13px;color:{C["err"]}">{dur}</span></div>'
                       f'<span style="font-size:13.5px;color:{C["ink2"]};line-height:1.45">{why}</span><span style="font-size:12px;color:{C["mut"]}">Dernier message : <span style="font-family:{MONO}">{since}</span></span></div>' for mp_, nm, since, dur, why in MUTES)
    mutes = card("stop", "Bases muettes", "6", body, "c8")
    n = 288
    rv = walk(9, n, 380, 70, 4); rv = [max(120, v + 60*math.sin(i/45)) for i, v in enumerate(rv)]; rv[-1] = 412
    rov = card("user", "Rovers connectés", "24 heures", line_chart([("Rovers", rv, C["E"], "")], 0, 500, 170, ylab=("500", "250", "0"), aria="Rovers connectés sur 24 heures") +
               f'<div style="display:flex;gap:28px;flex-wrap:wrap;margin-top:14px">{stat("Maintenant", "412")}{stat("Pic", "468 à 09:10")}{stat("Sessions ouvertes aujourd’hui", "1 906")}</div>', "c6")
    pair = card("hub", "Appairages en attente", "3", "".join(
        f'<div style="display:flex;align-items:center;gap:12px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="font-family:{MONO};font-weight:600;font-size:14px;min-width:52px">{mpn}</span>'
        f'<div style="flex:1;min-width:0"><div style="font-size:14px">{who}</div><div style="font-size:12.5px;color:{C["mut"]}">{rx} · reçue {t}</div></div><span style="font-family:{MONO};font-size:14px;letter-spacing:.06em;padding:4px 8px;border-radius:6px;background:{C["p2"]};border:1px solid {C["line"]}">{code}</span></div>'
        for mpn, who, rx, t, code in [("QVNE", "Ferme des Quatre-Vents", "Quectel LC29H", "10:21", "K7Q2-9XMP"), ("SABL", "Les Sablons", "Unicore UM980", "09:48", "3HWD-T81C"), ("GRNG", "La Grange-Basse", "u-blox ZED-F9P", "08:02", "P0QZ-6MKA")]) +
        f'<div style="margin-top:12px">{btn("Comparer et valider","check")}</div>', "c6")
    caster = card("cast", "Caster", "en service", kv("Sessions ouvertes", "412 rovers · 139 sources") + kv("Débit sortant", "3,1 Mo/s") + kv("Ports", "2101 · 443 (TLS)") +
                  kv("Sourcetable", "régénérée à 10:21") + kv("Refus depuis 1 h", "14 (mot de passe)"), "c6")
    srv = card("chip", "Serveur et secours", "", kv("Processeur", "23 %") + kv("Mémoire", "41 %") + kv("Disque", "81 %", C["warn"]) +
               kv("Machine de secours", "prête, retard 0,4 s", C["ok"]) + kv("Dernière sauvegarde", "cette nuit 03:00"), "c6")
    return wrap("accueil", 0, f'<div class="g">{hero}{mp}{zones}{alerts}{mutes}{rov}{pair}{caster}{srv}</div>')

PAGES = [("Main", "Accueil › Vue d'ensemble (tableau de bord)", tableau)]

# ------------------------------------------------------------------ anglais
import en as _en
_HUB_EN = {
 "148 bases": "148 bases", "3 bases en validation": "3 bases awaiting approval", "3 bases à valider": "3 bases to approve", "3 points à surveiller": "3 things to watch",
 "412 rovers · 139 sources": "412 rovers · 139 sources", "Appairages en attente": "Pending pairings",
 "BRSL et CTRG depuis plus de 7 h. Les rovers proches sont servis par les voisines (VBS).": "BRSL and CTRG for more than 7 h. Nearby rovers are served by neighbouring bases (VBS).",
 "Base active (139)": "Active base (139)", "Base muette (6)": "Silent base (6)", "Bases actives": "Active bases",
 "Bases actives par quart d'heure sur 24 heures": "Active bases per quarter hour over 24 hours",
 "Bases actives par quart d'heure. Creux à 13:30 hier (maintenance prévue).": "Active bases per quarter hour. Dip at 13:30 yesterday (planned maintenance).",
 "Bases muettes": "Silent bases", "Carte du réseau": "Network map", "Carte schématique du réseau : bases et rovers": "Schematic network map: bases and rovers",
 "Cause probable": "Likely cause", "Comparer et valider": "Compare and approve", "Compte : Camille (administratrice)": "Account: Camille (administrator)",
 "Courant coupé sur le site (dernier message : tension basse)": "Power cut on site (last message: low voltage)",
 "Demandes d'appairage reçues ce matin, dont QVNE (Ferme des Quatre-Vents). Code à comparer avec la station.": "Pairing requests received this morning, including QVNE (Ferme des Quatre-Vents). Code to compare with the station.",
 "Dernier message": "Last message", "Dernier message :": "Last message:", "Dernière sauvegarde": "Last backup", "Disque du serveur à 81 %": "Server disk at 81 %",
 "Débit sortant": "Outgoing rate", "En validation (3)": "Awaiting approval (3)", "Hub RTK Community": "Hub de RTK Community",
 "Internet du site : la box ne répond plus": "Site Internet: the router no longer answers", "La base n’annonce plus sa position (message 1005)": "The base no longer announces its position (message 1005)",
 "Le réseau diffuse : 139 bases sur 148.": "The network is broadcasting: 139 bases out of 148.",
 "Liaison au hub coupée, caster atteint": "Link to the hub down, caster reached", "Machine de secours": "Standby machine",
 "Maquette : toutes les valeurs sont fictives (bases, nombres, noms de lieux).": "Mock-up: all values are fictitious; schematic map, no real position.",
 "Muette depuis": "Silent for", "Propriétaire prévenu, intervention prévue lundi": "Owner notified, visit planned Monday",
 "Refus depuis 1 h": "Refusals in the last hour", "Rover connecté": "Connected rover", "Rovers connectés sur 24 heures": "Connected rovers over 24 hours",
 "Récepteur muet, boîtier joignable": "Receiver silent, box reachable", "Réseau Bocage": "Bocage network", "Serveur et secours": "Server and standby",
 "Sessions fixées": "Fixed sessions", "Sessions ouvertes": "Open sessions", "Sessions ouvertes aujourd’hui": "Sessions opened today", "Toutes les alertes": "All alerts",
 "Quectel LC29H · reçue 10:21": "Quectel LC29H · received 10:21", "Unicore UM980 · reçue 09:48": "Unicore UM980 · received 09:48", "u-blox ZED-F9P · reçue 08:02": "u-blox ZED-F9P · received 08:02",
 "cette nuit 03:00": "last night 03:00", "depuis 03:12": "since 03:12", "depuis 10:21": "since 10:21", "depuis hier": "since yesterday",
 "en direct · 10:29:14": "live · 10:29:14", "en service": "running", "hier 22:40": "yesterday 22:40", "pic du jour : 468 à 09:10": "today's peak: 468 at 09:10",
 "prête, retard 0,4 s": "ready, 0.4 s behind", "rovers en RTK fixé, 1 h": "rovers in RTK fix, 1 h", "régénérée à 10:21": "regenerated at 10:21",
 "réseau, 24 heures": "network, 24 hours", "positions fictives": "fictitious positions", "sur 148": "out of 148", "14 (mot de passe)": "14 (password)",
 "412 rovers reçoivent leurs corrections. 6 bases sont muettes, dont 2 depuis plus de 7 heures ; 3 attendent votre validation.": "412 rovers are receiving their corrections. 6 bases are silent, 2 of them for more than 7 hours; 3 are waiting for your approval.",
 "Voir les 6 bases muettes": "See the 6 silent bases", "Rovers connectés": "Connected rovers", "Rovers": "Rovers", "Alertes": "Alerts", "Caster": "Caster",
 "Les enregistrements bruts, gardés selon le réglage de conservation (182 jours par défaut), prennent 1,4 To et grossissent de 12 Go par jour. Rien ne presse : environ 30 jours de marge.": "Raw recordings, kept according to the retention setting (182 days by default), take 1.4 TB and grow by 12 GB a day. No rush: about 30 days of headroom.",
 "Ports": "Ports", "Sourcetable": "Sourcetable", "Maintenant": "Now", "Pic": "Peak", "6 muettes · 3 en validation": "6 silent · 3 awaiting approval",
 "en ce moment": "right now", "Disponibilité": "Availability", "6 bases muettes": "6 silent bases", "Statistiques": "Statistics", "Réseau": "Network",
 "Liste et carte": "List and map", "Accueil": "Home", "Signal des bases": "Base signal", "Modération": "Moderation", "Appairages": "Pairings", "Banc": "Bench",
 "3 en cours": "3 open", "Processeur": "Processor", "Mémoire": "Memory", "Disque": "Disk", "Lieu et pays": "Place", "4 déc.": "Dec 4", "maintenant": "now", "hier 10:30": "yesterday 10:30",
}
for _k, _v in _HUB_EN.items(): _en.EXACT.setdefault(_k, _v)
_HUB_EN.update({
 "Amérique du Nord": "North America", "Amérique du Sud": "South America", "Afrique": "Africa", "Asie": "Asia", "Océanie": "Oceania",
 "Belgique": "Belgium", "Suisse": "Switzerland", "Espagne": "Spain", "Allemagne": "Germany", "États-Unis": "United States", "Maroc": "Morocco",
 "Sénégal": "Senegal", "Côte d'Ivoire": "Côte d'Ivoire", "Brésil": "Brazil", "Argentine": "Argentina", "Viêt Nam": "Vietnam", "Nouvelle-Calédonie": "New Caledonia",
 "Bases par zone": "Bases by area", "Rovers connectés par zone": "Connected rovers by area", "· 412 en tout": "· 412 in all", "Bases une à une": "Single bases", "Monde": "World", "vue Monde": "World view", "Niveau de la carte": "Map level",
 "Carte du monde : bases regroupées par continent": "World map: bases grouped by continent", "Chercher une base, une ville, un pays": "Search for a base, a town, a country",
 "Côte-Rouge · France": "Côte-Rouge · France", "Le Marais · France": "Le Marais · France", "Les Bruyères · France": "Les Bruyères · France",
 "Fazenda Boa Vista · Brésil": "Fazenda Boa Vista · Brazil", "Ferme du Baobab · Sénégal": "Ferme du Baobab · Senegal", "Haut-Plateau · Canada": "Haut-Plateau · Canada",
 "Groupe de bases (nombre au centre)": "Group of bases (count in the middle)", "Le groupe contient des bases muettes (part en rouge sur le cercle)": "The group has silent bases (red share of the ring)",
 "Total, 6 continents, 14 pays": "Total, 6 continents, 14 countries", "à valider": "to approve", "muettes": "silent", "Lieu et pays": "Place and country",
 "Europe · 3 muettes": "Europe · 3 silent", "Amérique du Nord · 1 muette": "North America · 1 silent", "Afrique · 1 muette": "Africa · 1 silent", "Amérique du Sud · 1 muette": "South America · 1 silent",
 "Vue d’ensemble : les bases sont regroupées par continent. Un clic sur un groupe zoome sur le continent, puis sur le pays ; les bases n’apparaissent une à une qu’à l’échelle d’un pays ou d’une région, avec la recherche par nom.":
 "Overview: bases are grouped by continent. Clicking a group zooms to the continent, then to the country; single bases only appear at country or region scale, along with search by name.",
 "Maquette : toutes les valeurs sont fictives (bases, nombres, noms de lieux).": "Mock-up: all values are fictitious (bases, numbers, place names).",
})
for _k, _v in _HUB_EN.items(): _en.EXACT[_k] = _v if _k not in _en.EXACT or _k in ("Monde","Afrique","Asie") else _en.EXACT[_k]
