#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Sous-onglets du style « Vigie » (données inventées).
import math, random
import gen
from gen import C, ico, chipc, panel_head, btn, kv, MONO, DISP, a
from pages import field, card, page_head, switch, wrap, RXD, RX_SUBS, reglages, enregistrements

ETAT_SUBS = ["Vue d'ensemble", "Ciel et signal", "Position", "Liaisons", "Journal"]
FLUX_SUBS = ["Comparaison", "Qualité du signal", "Disponibilité", "Détail par récepteur"]
DIAG_SUBS = ["Bilan", "Récepteurs", "Réseau", "Micro-ordinateur", "Journaux"]
SYS_SUBS = ["Machine", "Programme", "Récepteurs", "Mises à jour", "Sauvegardes", "Disques et données", "Arrêt et redémarrage"]

def tbl(head, rows, minw=560):
    th = "".join(f"<th>{h}</th>" for h in head)
    return f'<div class="tbl"><table style="min-width:{minw}px"><thead><tr>{th}</tr></thead><tbody>{"".join(rows)}</tbody></table></div>'

def rxpick(on=1):
    b = "".join(f'<a href="#" style="display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:10px;font-size:13.5px;font-weight:500;'
                f'border:1px solid {C["ink2"] if i == on else C["line"]};background:{C["p2"] if i == on else "transparent"};color:{C["ink"] if i == on else C["ink2"]}"'
                f'{" aria-current=\"true\"" if i == on else ""}><span style="font-family:{MONO}">{i}</span>{RXD[i]["nm"]}</a>' for i in (1, 2, 3))
    return f'<div role="group" aria-label="Récepteur affiché" style="display:flex;gap:8px;flex-wrap:wrap;align-items:center"><span style="font-size:13px;color:{C["mut"]};margin-right:4px">Récepteur affiché</span>{b}</div>'

def line_chart(series, lo, hi, H=200, labels=("hier 10:30", "16:30", "22:30", "04:30", "10:29"), ylab=None, aria="Courbes sur 24 heures"):
    W = 1000; n = len(series[0][1])
    def X(i): return i/(n-1)*W
    def Y(v): return H-10-(v-lo)/(hi-lo)*(H-20)
    o = [f'<svg role="img" aria-label="{aria}" viewBox="0 0 {W} {H}" preserveAspectRatio="none" class="draw" style="width:100%;height:{H}px;display:block">']
    for f in (0, .5, 1): o.append(f'<path d="M0 {10+f*(H-20):.1f}H{W}" stroke="{C["line"]}" vector-effect="non-scaling-stroke"/>')
    for nm, s, col, dash in series:
        d = " ".join(f'{"M" if i == 0 else "L"}{X(i):.1f} {Y(v):.1f}' for i, v in enumerate(s))
        o.append(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="2.2" stroke-dasharray="{dash}" vector-effect="non-scaling-stroke"/>')
    o.append('</svg>')
    leg = "".join(f'<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke="{col}" stroke-width="2.5" stroke-dasharray="{dash}"/></svg>{nm}</span>' for nm, s, col, dash in series)
    yl = ylab or (str(hi), str((hi+lo)//2 if isinstance(hi, int) else ""), str(lo))
    return (f'<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">{leg}</div>'
            f'<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:{MONO};font-size:11px;color:{C["mut"]};padding:4px 0;min-width:22px;text-align:right">{"".join(f"<span>{y}</span>" for y in yl)}</div><div style="flex:1;min-width:0">{"".join(o)}</div></div>'
            f'<div style="display:flex;justify-content:space-between;font-family:{MONO};font-size:11px;color:{C["mut"]};padding:6px 0 0 30px">{"".join(f"<span>{l}</span>" for l in labels)}</div>')

def walk(seed, n, base, amp, noise):
    r = random.Random(seed)
    return [base + amp*math.sin(i/23 + seed) + r.uniform(-noise, noise) for i in range(n)]

def evrow(t, txt, kind, who=""):
    col = {"ok": C["ok"], "warn": C["warn"], "err": C["err"], "mut": C["mut"]}[kind]
    icn = {"ok": "check", "warn": "warn", "err": "stop", "mut": "clock"}[kind]
    w = f'<span style="font-size:12px;color:{C["mut"]}">{who}</span>' if who else ""
    return (f'<div style="display:flex;gap:14px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="font-family:{MONO};font-size:12.5px;color:{C["mut"]};flex:0 0 52px;padding-top:2px">{t}</span>'
            f'<span style="color:{col};display:flex;padding-top:1px">{ico(icn,18,col,1.9)}</span><div style="flex:1;min-width:0;display:flex;flex-direction:column;gap:2px"><span style="font-size:14px;line-height:1.5;color:{C["ink"]}">{txt}</span>{w}</div></div>')

def check(kind, title, finding):
    col = {"ok": C["ok"], "warn": C["warn"], "err": C["err"]}[kind]; icn = {"ok": "check", "warn": "warn", "err": "stop"}[kind]
    return (f'<div class="chk"><span style="color:{col};display:flex;padding-top:1px">{ico(icn,20,col,1.9)}</span><div style="flex:1;min-width:0">'
            f'<div style="font-size:14.5px;font-weight:600">{title}</div><div style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">{finding}</div></div></div>')

# ======================================================================= État
def etat_ciel():
    sats = gen.sats_for("alerte")
    head = page_head("Ciel et signal", "Ce que voit l'antenne en ce moment : chaque satellite, sa direction, sa hauteur et la force de son signal.", rxpick(1))
    used = sum(d["used"] for d in sats)
    sky = card("antenna", "Carte du ciel", f"{used} utilisés · {len(sats)} vus", gen.skyplot("alerte", sats) +
               f'<div style="display:flex;gap:8px 18px;flex-wrap:wrap;justify-content:center;margin-top:14px">' + "".join(f'<span style="display:inline-flex;align-items:center;gap:6px;font-size:13px;color:{C["ink2"]}">{gen.legend_shape(s)}{gen.NAME[s]}</span>' for s in "GERB") + '</div>', "c5")
    bars = card("flux", "Force du signal", "seuil 35 dB-Hz", f'<div style="display:flex;flex-direction:column;gap:18px">{gen.bars(sats)}</div>', "c7")
    rows = []
    for d in sorted(sats, key=lambda d: (-d["cn"])):
        st = chipc("ok", "Utilisé") if d["used"] and d["cn"] >= 35 else (chipc("warn", "Faible") if d["used"] else chipc("mut", "Pas utilisé"))
        rows.append(f'<tr><td class="m">{gen.LET[d["s"]]}{d["prn"]}</td><td><span style="display:inline-flex;align-items:center;gap:6px">{gen.legend_shape(d["s"])}{gen.NAME[d["s"]]}</span></td>'
                    f'<td class="m">{d["az"]}°</td><td class="m">{d["el"]}°</td><td class="m">{d["cn"]} dB-Hz</td><td>{st}</td></tr>')
    table = card("chip", "Tous les satellites", f"{len(sats)} vus, triés par signal", tbl(["Satellite", "Constellation", "Azimut", "Hauteur", "Signal", "État"], rows[:14], 600) +
                 f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]}">14 premiers sur {len(sats)}.</p>', "c12")
    return wrap("etat", ETAT_SUBS, 1, f'{head}<div class="g">{sky}{bars}{table}</div>')

def etat_position():
    head = page_head("Position", "Position de référence de l'antenne et écart mesuré en direct. La référence est une moyenne validée par le hub.", rxpick(1))
    coords = card("pin", "Position de référence", "", f'<div style="display:flex;flex-direction:column;gap:6px">{chipc("ok", "Référence figée")}</div>' +
        f'<div style="font-size:12.5px;color:{C["mut"]};margin:16px 0 4px">ETRF2000, époque 2026,9</div>' +
        kv("Latitude", "45,500 000 00° N") + kv("Longitude", "1,500 000 00° O") + kv("Hauteur sur l'ellipsoïde", "87,412 m") +
        f'<div style="font-size:12.5px;color:{C["mut"]};margin:16px 0 4px">RGF93 v2b, Lambert-93</div>' + kv("Est", "441 207,318 m") + kv("Nord", "6 683 512,904 m") + kv("Altitude NGF-IGN69", "38,961 m") +
        f'<div style="font-size:12.5px;color:{C["mut"]};margin:16px 0 4px">Cartésiennes (ECEF)</div>' + kv("X", "4 338 412,227 m") + kv("Y", "-46 409,881 m") + kv("Z", "4 657 336,140 m"), "c5")
    n = 96
    ser = [("Nord", walk(1, n, 2, 2.5, .8), C["G"], ""), ("Est", walk(2, n, -1, 2, .8), C["E"], "7 4"), ("Haut", walk(3, n, 4, 4, 1.4), C["B"], "2 4")]
    drift = card("clock", "Écart à la référence", "mm, 24 heures", line_chart(ser, -15, 15, 220, ylab=("+15", "0", "-15"), aria="Écart nord, est et haut sur 24 heures") +
        f'<div style="display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:10px;margin-top:16px">' +
        "".join(f'<div style="padding:12px 14px;border-radius:12px;background:{C["p2"]}"><div style="font-size:12.5px;color:{C["mut"]}">{l}</div><div style="font-family:{MONO};font-size:22px;font-weight:500">{v}</div></div>' for l, v in (("Horizontal", "11 mm"), ("Vertical", "+6 mm"), ("Alerte à", "50 mm"))) + '</div>', "c7")
    hist = [("3 déc. 2026", "Moyenne de 24 h", "± 4 mm", "Validée par le hub"), ("14 sept. 2026", "Moyenne de 24 h", "± 5 mm", "Remplacée (antenne déplacée)"), ("2 mai 2026", "Saisie à la main", "—", "Remplacée")]
    rows = [f'<tr><td class="m">{d}</td><td>{m}</td><td class="m">{p}</td><td>{s}</td></tr>' for d, m, p, s in hist]
    h = card("retry", "Historique de la référence", "", tbl(["Date", "Méthode", "Précision", "Statut"], rows, 520) + f'<div style="margin-top:14px">{btn("Demander une nouvelle moyenne au hub", "retry")}</div>', "c12")
    return wrap("etat", ETAT_SUBS, 2, f'{head}<div class="g">{coords}{drift}{h}</div>')

def etat_liaisons():
    head = page_head("Liaisons", "Le chemin des corrections, de l'antenne jusqu'aux rovers, et l'état de chaque étape.")
    steps = [("antenna", "Antennes", "3 récepteurs", "ok"), ("box", "Ce boîtier", "192.168.1.57", "ok"), ("hub", "Hub", "38 ms", "ok"), ("cast", "Casters", "2 sorties", "ok"), ("user", "Rovers", "11 servis", "ok")]
    chain = "".join(f'''<div style="display:flex;flex-direction:column;align-items:center;gap:8px;text-align:center;flex:1 1 0;min-width:96px"><div style="width:56px;height:56px;border-radius:16px;display:flex;align-items:center;justify-content:center;background:{C["p2"]};border:1px solid {a(C["ok"],40)};color:{C["ok"]}">{ico(i,26)}</div>
<div style="font-weight:600;font-size:14.5px">{t}</div><div style="font-family:{MONO};font-size:12px;color:{C["mut"]}">{s}</div></div>''' + (f'<div aria-hidden="true" style="flex:0 1 60px;height:2px;margin-top:28px;background:{C["line"]}"></div>' if j < 4 else "") for j, (i, t, s, k) in enumerate(steps))
    path = card("hub", "Chemin des corrections", "tout fonctionne", f'<div style="display:flex;align-items:flex-start;overflow-x:auto;padding-bottom:6px">{chain}</div>', "c12")
    outs = [("1 · Toit nord", "caster.rtkc.example", "QVNT", "0,4 s", "7"), ("1 · Toit nord", "secours.rtkc.example", "QVNT", "0,5 s", "0"),
            ("2 · Mât sud", "caster.rtkc.example", "QVNS", "0,5 s", "3"), ("3 · Banc d'essai", "caster.rtkc.example", "QVNE", "0,6 s", "1")]
    rows = [f'<tr><td>{r}</td><td class="m">{c}</td><td class="m">{m}</td><td class="m">{l}</td><td class="m">{n}</td><td>{chipc("ok", "Diffuse")}</td></tr>' for r, c, m, l, n in outs]
    t1 = card("cast", "Sorties", "4 sorties actives", tbl(["Récepteur", "Caster", "Point de montage", "Âge des corrections", "Rovers", "État"], rows, 680), "c7")
    rov = [("Rover 4F2A", "QVNT", "2,1 km", "fixe RTK", "3 h 12"), ("Rover 91C0", "QVNT", "6,8 km", "fixe RTK", "1 h 05"), ("Rover 0B77", "QVNS", "11,4 km", "flottant", "0 h 09"), ("Rover D3E1", "QVNT", "4,0 km", "fixe RTK", "5 h 40")]
    rows2 = [f'<tr><td class="m">{n}</td><td class="m">{m}</td><td class="m">{d}</td><td>{chipc("ok" if s == "fixe RTK" else "warn", s)}</td><td class="m">{t}</td></tr>' for n, m, d, s, t in rov]
    t2 = card("user", "Rovers connectés", "4 sur 11 affichés", tbl(["Rover", "Point de montage", "Distance", "Solution", "Connecté depuis"], rows2, 520) +
              f'<p style="margin:12px 0 0;font-size:12.5px;color:{C["mut"]}">Les noms des rovers sont masqués : seul le caster les connaît.</p>', "c5")
    n = 96
    lat = card("clock", "Temps de réponse du hub", "ms, 24 heures", line_chart([("Hub", walk(4, n, 40, 6, 5), C["G"], "")], 0, 100, 160, ylab=("100", "50", "0"), aria="Temps de réponse du hub sur 24 heures"), "c12")
    return wrap("etat", ETAT_SUBS, 3, f'{head}<div class="g">{path}{t1}{t2}{lat}</div>')

def etat_journal():
    head = page_head("Journal", "Tout ce qui s'est passé sur la station, du plus récent au plus ancien.", btn("Télécharger le journal", "down"))
    filt = ('<div class="fg fg3">' + field("Niveau", "Tout", "select", opts=["Tout", "Alertes seulement", "Informations"]) +
            field("Récepteur", "Tous", "select", opts=["Tous", "1 · Toit nord", "2 · Mât sud", "3 · Banc d'essai"]) +
            field("Période", "7 derniers jours", "select", opts=["Aujourd'hui", "7 derniers jours", "30 derniers jours"]) + '</div>')
    f = f'<section class="p c12">{filt}</section>'
    day1 = (evrow("09:31", "Première coupure de la liaison au hub (18 s).", "warn", "Station") + evrow("08:52", "Signal en baisse au sud-ouest.", "warn", "Récepteur 1 · Toit nord") +
            evrow("06:00", "Bilan quotidien : 24 vérifications, toutes bonnes.", "ok", "Station") + evrow("03:18", "Diffusion rétablie d'elle-même après 6 min d'arrêt.", "ok", "Station") +
            evrow("03:12", "Liaison au caster coupée : Internet absent sur le site.", "err", "Station"))
    day2 = (evrow("18:40", "Nouveaux réglages reçus du hub, révision 214.", "mut", "Hub") + evrow("14:02", "Fichier RINEX envoyé en retard (quota du dépôt).", "warn", "Récepteur 2 · Mât sud") +
            evrow("09:15", "Connexion à cette page depuis 192.168.1.20.", "mut", "Accès"))
    def day(t, body): return f'<section class="p c12"><h2 style="margin:0 0 6px;font-family:{DISP};font-size:18px;font-weight:600">{t}</h2>{body}</section>'
    return wrap("etat", ETAT_SUBS, 4, f'{head}<div class="g">{f}{day("Aujourd’hui, dimanche 6 décembre", day1)}{day("Hier, samedi 5 décembre", day2)}</div>')

# =================================================================== Réglages
def reglages_station():
    head = page_head("Réglages de la station", "Ce qui vaut pour toute la station, quel que soit le récepteur.", chipc("ok", "À jour avec le hub"))
    ident = card("home", "Identité", "", '<div class="fg fg2">' + field("Nom de la station", "Ferme des Quatre-Vents") + field("Code court", "QVNT") +
                 field("Commune", "Saint-Mars-du-Désert") + field("Pays", "France", "select", opts=["France", "Belgique", "Suisse"]) + '</div>', "c6")
    hub = card("hub", "Hub", "relié", '<div class="fg">' + field("Adresse du hub", "hub.rtkc.example") + field("Identifiant de la station", "st-0427") +
               field("Clé de la station", "••••••••••••••••", hint="Donnée par le hub à l'inscription. Jamais affichée en clair.") + '</div>' +
               f'<div style="margin-top:14px"><a href="{gen.sub_file("reglages", 5)}" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px \'IBM Plex Sans\',sans-serif;color:{C["ink"]};border:1px solid {C["line"]}">{ico("hub",16,"currentColor",2)}Appairage des récepteurs</a></div>', "c6")
    notif = card("bell", "Alertes envoyées", "", '<div class="fg fg2">' + field("ntfy : URL du sujet", "https://ntfy.example/qvnt") + field("Courriel : destinataire(s)", "station@exemple.fr") +
                 field("Niveau envoyé", "Alertes et pannes", "select", opts=["Tout", "Alertes et pannes", "Pannes seulement"]) + field("Silence entre deux envois d'une même alerte (s)", "1800") + '</div>' +
                 f'<div style="margin-top:14px">{btn("Envoyer une alerte d’essai", "bell")}</div>', "c6")
    acc = card("user", "Accès à cette page", "", '<div class="fg">' + field("Mot de passe actuel", "") + field("Nouveau mot de passe (8 caractères au moins)", "") + field("Nouveau mot de passe, encore", "") + '</div>' +
               f'<div style="margin-top:14px">{btn("Changer le mot de passe", "check")}</div>', "c6")
    return wrap("reglages", RX_SUBS, 3, f'{head}<div class="g">{ident}{hub}{notif}{acc}</div>')

def reglages_avance():
    head = page_head("Réglages avancés", "À ne changer qu'en connaissance de cause. Chaque changement est noté dans le journal.")
    def opt(on, title, text):
        return (f'<div style="display:flex;align-items:center;gap:14px;padding:14px 0;border-top:1px solid {C["line"]}"><div style="flex:1;min-width:0"><div style="font-weight:600;font-size:14.5px">{title}</div>'
                f'<div style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">{text}</div></div>{switch(on, title)}</div>')
    modes = card("sliders", "Fonctions", "", opt(True, "Mode pro", "Jusqu'à 4 récepteurs, enregistrement horaire, contrôle croisé. Activé tout seul : 3 récepteurs sont branchés.") +
                 opt(True, "Contrôle croisé des récepteurs", "Compare les positions des 3 antennes entre elles toutes les heures.") +
                 opt(False, "Entrée de secours", "Reprend les corrections d'une base voisine si tous les récepteurs tombent.") +
                 opt(True, "Secours et complément des constellations", "Le récepteur 2 complète GLONASS pour le récepteur 3, qui ne le reçoit pas."), "c7")
    tech = card("chip", "Technique", "", '<div class="fg">' + field("Niveau du journal", "normal", "select", opts=["discret", "normal", "détaillé"]) +
                field("Fuseau horaire", "Europe/Paris", "select", opts=["Europe/Paris", "UTC"]) + field("Serveur de temps", "pool.ntp.org") + '</div>', "c5")
    io = card("down", "Réglages en fichier", "", f'<p style="margin:0 0 14px;font-size:14px;color:{C["ink2"]};line-height:1.55">Pour copier les réglages sur une autre station ou les garder à part. Les mots de passe ne sont jamais dans le fichier.</p>'
              f'<div style="display:flex;gap:10px;flex-wrap:wrap">{btn("Exporter les réglages", "down")}{btn("Importer un fichier", "arrow")}</div>', "c6")
    reset = card("stop", "Remise à zéro", "", f'<p style="margin:0 0 14px;font-size:14px;color:{C["ink2"]};line-height:1.55">Efface tous les réglages de ce boîtier. Les fichiers enregistrés sont gardés. La station devra être réinscrite auprès du hub.</p>'
                 + btn("Remettre les réglages d'usine", "stop", "solid", C["err"]), "c6")
    return wrap("reglages", RX_SUBS, 4, f'{head}<div class="g">{modes}{tech}{io}{reset}</div>')

# ======================================================================= Flux
def flux_qualite():
    head = page_head("Qualité du signal", "Où et comment le signal se dégrade autour de l'antenne. Les zones claires sont les meilleures.", rxpick(1))
    # carte polaire en secteurs
    o = ['<svg role="img" aria-label="Signal moyen par direction et par hauteur, sur 24 heures" viewBox="-124 -124 248 248" style="width:100%;max-width:420px;display:block;margin:0 auto">']
    rings = [(100, 66.7, 15), (66.7, 33.3, 45), (33.3, 0, 75)]
    for r0, r1, el in rings:
        for k in range(12):
            az0, az1 = k*30, (k+1)*30
            sw = 180 <= az0 < 270 and el < 60
            v = (33 + el/15) if sw else (40 + el/12 + (k % 3)*.6)
            t = max(0, min(1, (v - 30)/16))
            op = .10 + .85*t*t
            def pt(az, r): ang = math.radians(az); return r*math.sin(ang), -r*math.cos(ang)
            x0, y0 = pt(az0, r0); x1, y1 = pt(az1, r0); x2, y2 = pt(az1, r1); x3, y3 = pt(az0, r1)
            d = f"M{x0:.1f} {y0:.1f}A{r0} {r0} 0 0 1 {x1:.1f} {y1:.1f}L{x2:.1f} {y2:.1f}" + (f"A{r1} {r1} 0 0 0 {x3:.1f} {y3:.1f}z" if r1 > 0 else "z")
            o.append(f'<path d="{d}" fill="{C["G"]}" fill-opacity="{op:.2f}" stroke="{C["bg"]}" stroke-width="1"/>')
    for t, x, y in (("N", 0, -108), ("E", 112, 3.5), ("S", 0, 116), ("O", -112, 3.5)):
        o.append(f'<text x="{x}" y="{y}" text-anchor="middle" font-family="{MONO}" font-size="9" font-weight="600" fill="{C["ink2"]}">{t}</text>')
    o.append('</svg>')
    scale = (f'<div style="display:flex;align-items:center;gap:10px;justify-content:center;margin-top:12px;font-size:12.5px;color:{C["ink2"]}"><span>30 dB-Hz</span>'
             f'<span aria-hidden="true" style="width:160px;height:10px;border-radius:5px;background:linear-gradient(90deg,{a(C["G"],18)},{C["G"]})"></span><span>46 dB-Hz</span></div>')
    polar = card("antenna", "Signal par direction", "récepteur 1, 24 heures", "".join(o) + scale +
                 f'<p style="margin:12px 0 0;font-size:13px;color:{C["ink2"]}">Le quart sud-ouest est plus sombre, surtout près de l’horizon : c’est là que le signal faiblit depuis ce matin.</p>', "c5")
    n = 96
    ser = [("GPS", walk(5, n, 44, 1.2, .5), C["G"], ""), ("Galileo", walk(6, n, 43.5, 1.1, .5), C["E"], "7 4"), ("GLONASS", walk(7, n, 41, 1.3, .6), C["R"], "2 4"), ("BeiDou", walk(8, n, 42, 1.2, .5), C["B"], "10 3 2 3")]
    cn = card("flux", "Signal par constellation", "dB-Hz, 24 heures", line_chart(ser, 34, 48, 200, ylab=("48", "41", "34"), aria="Signal moyen par constellation sur 24 heures"), "c7")
    q = [("Sauts de cycle par heure", "4", "3", "11"), ("Multitrajets L1 (MP1)", "0,31 m", "0,28 m", "0,52 m"), ("Multitrajets L2 (MP2)", "0,36 m", "0,33 m", "—"),
         ("Mesures complètes", "98,7 %", "99,1 %", "94,2 %"), ("Masque de hauteur", "10°", "10°", "15°")]
    rows = [f'<tr><td>{l}</td>' + "".join(f'<td class="m">{v}</td>' for v in vs) + '</tr>' for l, *vs in q]
    t = card("chip", "Indicateurs de qualité", "24 heures", tbl(["Indicateur", "1 · Toit nord", "2 · Mât sud", "3 · Banc d'essai"], rows, 520) +
             f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]}">Le récepteur 3 est un modèle d’entrée de gamme : plus de sauts de cycle, c’est attendu.</p>', "c12")
    return wrap("flux", FLUX_SUBS, 1, f'{head}<div class="g">{polar}{cn}{t}</div>')

def flux_dispo():
    head = page_head("Disponibilité", "Part du temps où chaque récepteur a diffusé, jour par jour, sur 30 jours.")
    rnd = random.Random(9)
    days = [f"{d}" for d in range(7, 31)] + [f"{d}" for d in range(1, 7)]
    def cell(v):
        if v >= 99.5: c, cls = C["ok"], ""
        elif v >= 97: c, cls = C["warn"], "hw"
        else: c, cls = C["err"], "he"
        return f'<div class="{cls}" title="{str(v).replace(".", ",")} %" style="height:30px;border-radius:4px;background:{c};opacity:{1 if v < 99.5 else .6}"></div>'
    grid = ""
    for i in (1, 2, 3):
        vals = [round(100 - (rnd.random()**30)*3, 2) for _ in days]
        if i == 1: vals[-1] = 99.58; vals[12] = 96.1
        if i == 2: vals[20] = 98.2
        grid += (f'<div style="display:flex;align-items:center;gap:10px"><span style="flex:0 0 120px;font-size:13.5px;color:{C["ink2"]}">{i} · {RXD[i]["nm"]}</span>'
                 f'<div style="flex:1;display:grid;grid-template-columns:repeat(30,minmax(0,1fr));gap:3px;min-width:420px">{"".join(cell(v) for v in vals)}</div></div>')
    axis = f'<div style="display:flex;gap:10px"><span style="flex:0 0 120px"></span><div style="flex:1;display:flex;justify-content:space-between;font-family:{MONO};font-size:11px;color:{C["mut"]};min-width:420px"><span>7 nov.</span><span>15 nov.</span><span>23 nov.</span><span>1 déc.</span><span>6 déc.</span></div></div>'
    leg = (f'<div style="display:flex;gap:8px 18px;flex-wrap:wrap;font-size:12.5px;color:{C["ink2"]};margin-top:12px">'
           f'<span style="display:inline-flex;gap:6px;align-items:center"><span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:{C["ok"]};opacity:.6"></span>99,5 % et plus</span>'
           f'<span style="display:inline-flex;gap:6px;align-items:center"><span aria-hidden="true" class="hw" style="width:12px;height:12px;border-radius:3px;background:{C["warn"]}"></span>de 97 à 99,5 %</span>'
           f'<span style="display:inline-flex;gap:6px;align-items:center"><span aria-hidden="true" class="he" style="width:12px;height:12px;border-radius:3px;background:{C["err"]}"></span>moins de 97 %</span></div>')
    cal = card("clock", "30 derniers jours", "une case par jour", f'<div style="overflow-x:auto;display:flex;flex-direction:column;gap:8px">{grid}{axis}</div>{leg}', "c12")
    def big(l, v, s): return f'<div class="p c4"><div style="font-size:13px;color:{C["mut"]}">{l}</div><div class="kpi" style="font-family:{MONO};font-weight:500;margin:6px 0">{v}</div><div style="font-size:12.5px;color:{C["ink2"]}">{s}</div></div>'
    kp = big("Disponibilité sur 30 jours", "99,71 %", "objectif 99,5 %") + big("Coupures", "6", "durée totale 2 h 04") + big("Plus longue coupure", "56 min", "19 nov., panne de courant")
    out = [("6 déc. 03:12", "6 min", "Tous", "Internet absent sur le site"), ("26 nov. 14:40", "18 min", "2 · Mât sud", "Câble d'antenne débranché"), ("19 nov. 22:05", "56 min", "Tous", "Panne de courant"), ("12 nov. 09:30", "2 min", "Tous", "Mise à jour 2.8.1")]
    rows = [f'<tr><td class="m">{d}</td><td class="m">{du}</td><td>{r}</td><td>{c}</td></tr>' for d, du, r, c in out]
    lst = card("warn", "Coupures", "30 jours", tbl(["Début", "Durée", "Récepteur", "Cause"], rows, 560), "c12")
    return wrap("flux", FLUX_SUBS, 2, f'{head}<div class="g">{kp}{cal}{lst}</div>')

def flux_detail():
    head = page_head("Détail par récepteur", "Les chiffres bruts de chaque flux RTCM, pour comparer avec ce que reçoit le caster.")
    def spark(seed, col):
        v = walk(seed, 60, 5, .4, .25)
        pts = " ".join(f'{"M" if i == 0 else "L"}{i/59*300:.1f} {44-(x-4)/2.5*40:.1f}' for i, x in enumerate(v))
        return f'<svg aria-hidden="true" viewBox="0 0 300 48" preserveAspectRatio="none" style="width:100%;height:48px;display:block"><path d="{pts}" fill="none" stroke="{col}" stroke-width="2" vector-effect="non-scaling-stroke"/></svg>'
    cards = ""
    data = {1: ("5,6", "2 416", "1 207 k", "0,4 s", C["G"]), 2: ("5,1", "2 198", "1 101 k", "0,5 s", C["E"]), 3: ("3,3", "1 422", "713 k", "0,6 s", C["B"])}
    for i in (1, 2, 3):
        kb, msgs, byt, age, col = data[i]
        cards += card("cast", f"{i} · {RXD[i]['nm']}", RXD[i]["mp"], f'<div style="font-size:12.5px;color:{C["mut"]}">Débit, dernière heure</div>{spark(i, col)}' +
                      kv("Débit envoyé", f"{kb} kb/s") + kv("Trames par minute", msgs) + kv("Octets aujourd'hui", byt) + kv("Âge des corrections", age) + kv("Modèle", RXD[i]["mdl"]), "c4")
    return wrap("flux", FLUX_SUBS, 3, f'{head}<div class="g">{cards}</div>')

# ================================================================ Diagnostics
def diag_recepteurs():
    head = page_head("Diagnostics des récepteurs", "Les vérifications faites sur chaque récepteur, toutes les 15 minutes.", btn("Relancer le bilan", "retry"))
    cols = ""
    for i in (1, 2, 3):
        items = [("ok", "Communication", "Trames reçues sans erreur."), ("ok", "Horloge", "Écart de moins de 1 µs avec le temps GPS."), ("ok", "Position de l'antenne", "À moins de 12 mm de la référence.")]
        if i == 1: items.insert(0, ("warn", "Signal", "8 satellites faibles au sud-ouest depuis 08:52."))
        else: items.insert(0, ("ok", "Signal", "Moyenne de 43 dB-Hz." if i == 2 else "Moyenne de 38 dB-Hz, normal pour ce modèle."))
        if i == 3: items.append(("ok", "Constellations", "GLONASS complété par le récepteur 2."))
        else: items.append(("ok", "Micrologiciel", "4.14.4, à jour." if i == 1 else "1.1.4. La 1.1.6 est disponible."))
        cols += card("antenna", f"{i} · {RXD[i]['nm']}", RXD[i]["mdl"], "".join(check(*x) for x in items), "c4")
    return wrap("diagnostics", DIAG_SUBS, 1, f'{head}<div class="g">{cols}</div>')

def diag_reseau():
    head = page_head("Diagnostics du réseau", "Les vérifications de la connexion Internet, du hub et des casters.", btn("Lancer un test complet", "retry"))
    tests = [("Passerelle du site", "192.168.1.1", "2 ms", "ok"), ("Serveur de noms", "192.168.1.1", "8 ms", "ok"), ("Heure (NTP)", "pool.ntp.org", "écart 2 ms", "ok"),
             ("Hub", "hub.rtkc.example", "412 ms", "warn"), ("Caster principal", "caster.rtkc.example:2101", "31 ms", "ok"), ("Caster de secours", "secours.rtkc.example:2101", "44 ms", "ok"),
             ("Débit montant", "mesuré à 06:00", "8,4 Mb/s", "ok"), ("Clé 4G de secours", "wwan0", "-87 dBm, prête", "ok")]
    rows = [f'<tr><td>{n}</td><td class="m">{h}</td><td class="m">{r}</td><td>{chipc(k, "Bon" if k == "ok" else "Lent")}</td></tr>' for n, h, r, k in tests]
    t = card("hub", "Tests", "dernier passage à 10:15", tbl(["Test", "Cible", "Résultat", "État"], rows, 600), "c7")
    n = 96
    s = walk(4, n, 40, 6, 5); s[-12:] = [300 + 120*math.sin(i) for i in range(12)]
    ch = card("clock", "Réponse du hub", "ms, 24 heures", line_chart([("Hub", s, C["warn"], "")], 0, 500, 180, ylab=("500", "250", "0"), aria="Temps de réponse du hub sur 24 heures") +
              f'<p style="margin:12px 0 0;font-size:13px;color:{C["ink2"]}">Le temps de réponse monte depuis 09:30. Le caster, lui, répond normalement : le souci est entre le site et le hub.</p>', "c5")
    return wrap("diagnostics", DIAG_SUBS, 2, f'{head}<div class="g">{t}{ch}</div>')

def diag_machine():
    head = page_head("Diagnostics du micro-ordinateur", "Santé du boîtier lui-même : chaleur, alimentation, carte mémoire.", btn("Relancer le bilan", "retry"))
    g1 = card("chip", "Matériel", "6 vérifications", check("ok", "Température", "46 °C, loin de la limite de 80 °C.") + check("ok", "Alimentation", "5,1 V stable, aucune baisse de tension depuis 41 jours.") +
              check("ok", "Ventilateur", "Tourne à 30 %.") + check("ok", "Horloge", "Synchronisée, écart 2 ms."), "c6")
    g2 = card("disk", "Stockage", "4 vérifications", check("ok", "Place libre", "58 Go libres, place pour 61 jours.") + check("ok", "Usure de la carte mémoire", "7 % d’usure estimée, environ 6 ans de marge.") +
              check("ok", "Erreurs de lecture", "Aucune depuis 41 jours.") + check("ok", "Système de fichiers", "Vérifié au dernier démarrage."), "c6")
    return wrap("diagnostics", DIAG_SUBS, 3, f'{head}<div class="g">{g1}{g2}</div>')

def diag_journaux():
    head = page_head("Journaux techniques", "Les messages bruts du programme, pour l'assistance. Le journal de tous les jours est dans État › Journal.", btn("Télécharger (7 jours)", "down"))
    lines = [("10:29:14", "INFO", "rtcm", "r1: 1077 1097 1127 sent, 412 B"), ("10:29:13", "INFO", "rtcm", "r2: 1077 1087 1097 1127 sent, 388 B"),
             ("10:29:02", "WARN", "hub", "heartbeat rtt 418 ms (threshold 200 ms)"), ("10:28:51", "INFO", "upload", "QVNT00FRA_R_20263400900 pending (quota)"),
             ("10:15:00", "INFO", "agents", "check-up: 22 ok, 2 warn, 0 err"), ("09:31:07", "WARN", "hub", "connection lost, retry in 2 s"),
             ("09:31:09", "INFO", "hub", "connection restored (18 s)"), ("08:52:40", "WARN", "sky", "r1: 8 sats &lt; 35 dB-Hz, sector 185-265°"),
             ("06:00:00", "INFO", "agents", "daily check-up: 24 ok"), ("03:18:22", "INFO", "caster", "QVNT: broadcast restored"), ("03:12:05", "ERROR", "net", "gateway 192.168.1.1 unreachable")]
    lc = {"INFO": C["mut"], "WARN": C["warn"], "ERROR": C["err"]}
    body = "".join(f'<div style="display:flex;gap:14px;padding:7px 0;border-top:1px solid {C["line"]};font-family:{MONO};font-size:12.5px;white-space:nowrap"><span style="color:{C["mut"]}">{t}</span>'
                   f'<span style="color:{lc[l]};font-weight:600;flex:0 0 46px">{l}</span><span style="color:{C["ink2"]};flex:0 0 54px">{m}</span><span style="color:{C["ink"]}">{x}</span></div>' for t, l, m, x in lines)
    filt = '<div class="fg fg3" style="margin-bottom:12px">' + field("Niveau", "Tout", "select", opts=["Tout", "WARN et ERROR", "ERROR"]) + field("Module", "Tous", "select", opts=["Tous", "rtcm", "hub", "caster", "upload", "net"]) + field("Chercher", "") + '</div>'
    j = card("search", "Messages", "aujourd'hui, 11 sur 2 418", filt + f'<div style="overflow-x:auto">{body}</div>', "c12")
    return wrap("diagnostics", DIAG_SUBS, 4, f'{head}<div class="g">{j}</div>')

# ==================================================================== Système
def sys_programme():
    head = page_head("Programme", "Les morceaux du logiciel de la Station et leur état.", btn("Redémarrer le programme", "retry"))
    comp = [("station-core", "2.8.1", "En marche", "41 j", "92 Mo"), ("rtcm-encodeur", "2.8.1", "En marche", "41 j", "18 Mo"), ("enregistreur", "2.8.1", "En marche", "41 j", "24 Mo"),
            ("envoi-dépôt", "2.8.1", "En marche", "2 h 10", "11 Mo"), ("agents-bilan", "2.8.1", "En marche", "41 j", "15 Mo"), ("page-web", "2.8.1", "En marche", "41 j", "9 Mo")]
    rows = [f'<tr><td class="m">{n}</td><td class="m">{v}</td><td>{chipc("ok", s)}</td><td class="m">{u}</td><td class="m">{m}</td></tr>' for n, v, s, u, m in comp]
    t = card("chip", "Composants", "6 en marche", tbl(["Composant", "Version", "État", "Depuis", "Mémoire"], rows, 560), "c8")
    i = card("box", "Version", "", kv("Version", "2.8.1") + kv("Canal", "stable") + kv("Installée le", "12 nov. 2026") + kv("Licence", "AGPL-3.0"), "c4")
    return wrap("systeme", SYS_SUBS, 1, f'{head}<div class="g">{t}{i}</div>')

def sys_recepteurs():
    head = page_head("Récepteurs branchés", "Le matériel vu par le boîtier. Pour régler un récepteur, passez par Réglages.", f'<span style="font-size:13px;color:{C["mut"]}">3 sur 4 au maximum</span>')
    fw = {1: ("4.14.4", None), 2: ("1.1.4", "1.1.6"), 3: ("LC29HEANR11A03S", None)}
    cards = ""
    for i in (1, 2, 3):
        d = RXD[i]; cur, new = fw[i]
        up = (f'<div style="display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-top:14px;padding:12px;border-radius:12px;background:{a(C["G"],8)};border:1px solid {a(C["G"],35)}">{ico("down",18,C["G"],2)}'
              f'<span style="flex:1 1 160px;font-size:13.5px">Micrologiciel {new} disponible</span>{btn("Mettre à jour", "down")}</div>') if new else ""
        cards += card("antenna", f"{i} · {d['nm']}", chipc("ok", "Branché"), kv("Modèle", d["mdl"]) + kv("Port", d["port"]) + kv("Micrologiciel", cur) + kv("Antenne", d["ant"]) + up +
                      f'<div style="margin-top:14px">{btn("Ouvrir l’interface du récepteur", "arrow")}</div>', "c4")
    return wrap("systeme", SYS_SUBS, 2, f'{head}<div class="g">{cards}</div>')

def sys_maj():
    head = page_head("Mises à jour", "Le boîtier cherche une nouvelle version chaque nuit. Rien ne s'installe sans votre accord.")
    new = card("down", "Version 2.9.0 disponible", "publiée le 2 déc. 2026", f'''<ul style="margin:0 0 16px;padding-left:20px;font-size:14px;line-height:1.7;color:{C["ink2"]}">
<li>Reprise plus rapide après une coupure Internet.</li><li>Suivi de BeiDou B2b.</li><li>Correctif de sécurité sur l’accès à cette page.</li><li>Traduction anglaise complète.</li></ul>
<div style="display:flex;gap:10px;flex-wrap:wrap">{btn("Installer la 2.9.0", "down", "solid", C["G"])}{btn("Programmer cette nuit à 03:00", "clock")}</div>
<p style="margin:12px 0 0;font-size:12.5px;color:{C["mut"]}">Environ 2 min, dont 40 s sans diffusion. Retour à la 2.8.1 possible pendant 30 jours.</p>''', "c7")
    chan = card("sliders", "Réglages des mises à jour", "", f'<div class="mrow"><span class="ml">Canal</span><div class="seg" role="group" aria-label="Canal"><button type="button" aria-pressed="true">Stable</button><button type="button" aria-pressed="false">Essai</button></div></div>' +
                '<div class="fg" style="margin-top:16px">' + field("Installer automatiquement", "jamais", "select", opts=["jamais", "les correctifs de sécurité", "toutes les versions"]) + field("Créneau de nuit", "03:00", "select", opts=["01:00", "03:00", "05:00"]) + '</div>', "c5")
    hist = [("12 nov. 2026", "2.8.1", "Installée à la main", "ok"), ("21 oct. 2026", "2.8.0", "Installée à la main", "ok"), ("2 oct. 2026", "2.7.3", "Retour en arrière après 1 h", "warn")]
    rows = [f'<tr><td class="m">{d}</td><td class="m">{v}</td><td>{c}</td><td>{chipc(k, "Réussie" if k == "ok" else "Annulée")}</td></tr>' for d, v, c, k in hist]
    h = card("clock", "Historique", "", tbl(["Date", "Version", "Comment", "Résultat"], rows, 520), "c12")
    return wrap("systeme", SYS_SUBS, 3, f'{head}<div class="g">{new}{chan}{h}</div>')

def sys_sauvegardes():
    head = page_head("Sauvegardes", "Copies des réglages de la station. Une copie part aussi au hub chaque nuit.", btn("Créer une sauvegarde", "plus"))
    bk = [("6 déc. 2026 03:00", "automatique", "48 Ko", "boîtier et hub"), ("5 déc. 2026 18:41", "avant les réglages de la révision 214", "48 Ko", "boîtier"),
          ("5 déc. 2026 03:00", "automatique", "47 Ko", "boîtier et hub"), ("12 nov. 2026 09:28", "avant la mise à jour 2.8.1", "46 Ko", "boîtier et hub")]
    rows = [f'<tr><td class="m">{d}</td><td>{w}</td><td class="m">{s}</td><td>{o}</td><td><button type="button" class="ib" aria-label="Restaurer la sauvegarde du {d}">{ico("retry",18)}</button></td></tr>' for d, w, s, o in bk]
    t = card("disk", "Sauvegardes des réglages", "gardées 90 jours", tbl(["Date", "Pourquoi", "Taille", "Où", "Restaurer"], rows, 620), "c8")
    i = card("hub", "Ce qui est sauvegardé", "", f'<ul style="margin:0;padding-left:20px;font-size:14px;line-height:1.75;color:{C["ink2"]}"><li>Réglages des récepteurs et de la station</li><li>Sorties vers les casters</li><li>Position de référence</li><li>Alertes et accès</li></ul>'
             f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]}">Pas les fichiers RINEX : eux vont au dépôt de sauvegarde.</p>', "c4")
    return wrap("systeme", SYS_SUBS, 4, f'{head}<div class="g">{t}{i}</div>')

def sys_disques():
    head = page_head("Disques et données", "Où sont rangées les données et combien de temps elles restent.")
    disks = [("Carte mémoire", "mmcblk0", "32 Go", "système", "7 % d'usure", "ok"), ("Disque USB", "sda1", "96 Go", "données", "bon état", "ok")]
    rows = [f'<tr><td>{n}</td><td class="m">{d}</td><td class="m">{s}</td><td>{r}</td><td>{h}</td><td>{chipc(k, "Bon")}</td></tr>' for n, d, s, r, h, k in disks]
    t = card("disk", "Disques", "", tbl(["Disque", "Nom", "Taille", "Rôle", "Santé", "État"], rows, 600), "c7")
    use = [("Fichiers RINEX", "30 Go", 31, C["G"]), ("RTCM brut", "5,6 Go", 6, C["E"]), ("Journaux", "2,4 Go", 3, C["B"]), ("Libre", "58 Go", 60, C["line"])]
    bar = "".join(f'<div style="width:{p}%;background:{c}"></div>' for _, _, p, c in use)
    lst = "".join(kv(n, s) for n, s, _, _ in use)
    u = card("chip", "Disque USB, 96 Go", "", f'<div role="img" aria-label="38 Go utilisés sur 96 Go" class="draw" style="display:flex;height:14px;border-radius:7px;overflow:hidden;background:{C["p2"]};margin-bottom:12px">{bar}</div>{lst}', "c5")
    keep = card("clock", "Durée de conservation", "", '<div class="fg fg3">' + field("Fichiers RINEX (jours)", "60") + field("RTCM brut (jours)", "14") + field("Journaux (jours)", "30") + '</div>' +
                f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">{btn("Enregistrer", "check")}{btn("Faire de la place maintenant", "stop")}</div>', "c12")
    return wrap("systeme", SYS_SUBS, 5, f'{head}<div class="g">{t}{u}{keep}</div>')

def sys_arret():
    head = page_head("Arrêt et redémarrage", "Chaque action demande une confirmation. Elles sont notées dans le journal.")
    def act(title, text, label, icon, danger=False):
        return (f'<div style="display:flex;align-items:center;gap:14px 18px;padding:16px 0;border-top:1px solid {C["line"]};flex-wrap:wrap"><div style="flex:1 1 260px"><div style="font-weight:600;font-size:15px">{title}</div>'
                f'<div style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">{text}</div></div>' + (btn(label, icon, "solid", C["err"]) if danger else btn(label, icon)) + '</div>')
    acts = card("retry", "Actions", "",
        act("Redémarrer le programme", "Environ 20 s sans diffusion. Les réglages et les fichiers sont gardés.", "Redémarrer le programme", "retry") +
        act("Redémarrer la machine", "Environ 1 min 30 sans diffusion.", "Redémarrer la machine", "retry") +
        act("Éteindre", "La station ne diffuse plus jusqu'à ce que quelqu'un la rallume sur place.", "Éteindre la machine", "stop", True), "c8")
    last = card("clock", "Derniers démarrages", "", kv("19 nov. 2026 23:01", "retour du courant") + kv("12 nov. 2026 09:30", "mise à jour 2.8.1") + kv("26 oct. 2026 08:12", "retour du courant"), "c4")
    return wrap("systeme", SYS_SUBS, 6, f'{head}<div class="g">{acts}{last}</div>')

# tab, index, label, function
SUBPAGES = [
    ("etat", 1, "État › Ciel et signal", etat_ciel), ("etat", 2, "État › Position", etat_position), ("etat", 3, "État › Liaisons", etat_liaisons), ("etat", 4, "État › Journal", etat_journal),
    ("reglages", 1, "Réglages › Récepteur 2", lambda: reglages(2)), ("reglages", 2, "Réglages › Récepteur 3", lambda: reglages(3)),
    ("reglages", 3, "Réglages › Station", reglages_station), ("reglages", 4, "Réglages › Avancé", reglages_avance),
    ("enregistrements", 1, "Enregistrements › Récepteur 1", lambda: enregistrements(1)), ("enregistrements", 2, "Enregistrements › Récepteur 2", lambda: enregistrements(2)),
    ("enregistrements", 3, "Enregistrements › Récepteur 3", lambda: enregistrements(3)),
    ("flux", 1, "Flux › Qualité du signal", flux_qualite), ("flux", 2, "Flux › Disponibilité", flux_dispo), ("flux", 3, "Flux › Détail par récepteur", flux_detail),
    ("diagnostics", 1, "Diagnostics › Récepteurs", diag_recepteurs), ("diagnostics", 2, "Diagnostics › Réseau", diag_reseau),
    ("diagnostics", 3, "Diagnostics › Micro-ordinateur", diag_machine), ("diagnostics", 4, "Diagnostics › Journaux", diag_journaux),
    ("systeme", 1, "Système › Programme", sys_programme), ("systeme", 2, "Système › Récepteurs", sys_recepteurs), ("systeme", 3, "Système › Mises à jour", sys_maj),
    ("systeme", 4, "Système › Sauvegardes", sys_sauvegardes), ("systeme", 5, "Système › Disques et données", sys_disques), ("systeme", 6, "Système › Arrêt et redémarrage", sys_arret),
]
