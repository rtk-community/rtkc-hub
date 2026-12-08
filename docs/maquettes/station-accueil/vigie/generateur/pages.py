#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Pages supplémentaires du style « Vigie » : Réglages, Enregistrements, Flux, Diagnostics, Système.
import math, random, os, json, zlib
import gen
from gen import C, ico, chipc, panel_head, btn, kv, MONO, DISP, a, chrome
from en import to_en, EXACT, MISSING

ROOT = gen.ROOT

gen.CSS += """
.ph{display:flex;align-items:flex-end;justify-content:space-between;gap:14px 24px;flex-wrap:wrap}
.ph h1{margin:0;font-family:'Bricolage Grotesque',sans-serif;font-weight:600;letter-spacing:-.02em;font-size:30px;line-height:1.1}
.ph p{margin:6px 0 0;color:var(--ink2);font-size:15px;max-width:70ch}
.fs{border:0;margin:0;padding:0;min-width:0}
.fg{display:grid;grid-template-columns:minmax(0,1fr);gap:16px}
.fd{display:flex;flex-direction:column;gap:7px;min-width:0}
.fd label{font-size:13px;font-weight:500;color:var(--ink2)}
.fd input,.fd select{height:44px;padding:0 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 14.5px 'IBM Plex Mono',monospace;width:100%;box-sizing:border-box}
.fd select{font-family:'IBM Plex Sans',sans-serif;appearance:none;background-image:linear-gradient(45deg,transparent 50%,var(--mut) 50%),linear-gradient(135deg,var(--mut) 50%,transparent 50%);background-position:calc(100% - 18px) 19px,calc(100% - 13px) 19px;background-size:5px 5px;background-repeat:no-repeat}
.fd .hint{font-size:12px;color:var(--mut)}
.fd.mod input,.fd.mod select{border-color:var(--ink2)}
.fd.mod label::after{content:" · modifié";color:var(--mut);font-weight:400}
.fd.bad input{border-color:var(--err);box-shadow:0 0 0 3px color-mix(in srgb,var(--err) 18%,transparent)}
.fd.bad .hint{color:var(--err);font-weight:500}
.tbl{overflow-x:auto;margin:0 -4px}
.tbl table{width:100%;border-collapse:collapse;font-size:13.5px;min-width:640px}
.tbl th{text-align:left;font-size:12px;font-weight:500;color:var(--mut);padding:10px 12px;border-bottom:1px solid var(--line);white-space:nowrap}
.tbl td{padding:12px;border-bottom:1px solid var(--line);color:var(--ink2);white-space:nowrap;vertical-align:middle}
.tbl td.m{font-family:'IBM Plex Mono',monospace;color:var(--ink)}
.tbl tr:last-child td{border-bottom:0}
.ib{width:44px;height:44px;border-radius:10px;border:1px solid var(--line);background:transparent;color:var(--ink);display:inline-flex;align-items:center;justify-content:center;cursor:pointer}
.save{position:sticky;bottom:12px;z-index:5;display:flex;align-items:center;gap:12px 16px;flex-wrap:wrap;padding:14px 16px;border-radius:14px;background:var(--p);border:1px solid var(--ink2);box-shadow:0 12px 40px rgba(0,0,0,.35)}
.chk{display:flex;gap:14px;padding:14px 0;border-top:1px solid var(--line)}
.chk:first-child{border-top:0}
@container (min-width:900px){.ph h1{font-size:40px}.fg2{grid-template-columns:repeat(2,minmax(0,1fr))}.fg3{grid-template-columns:repeat(3,minmax(0,1fr))}}
"""

def field(label, value, kind="input", hint="", cls="", opts=None, fid=None):
    fid = fid or "f" + str(zlib.crc32((label + value).encode()) % 10**6)
    if kind == "select":
        ctl = f'<select id="{fid}">' + "".join(f'<option{" selected" if o == value else ""}>{o}</option>' for o in (opts or [value])) + "</select>"
    else:
        ctl = f'<input id="{fid}" value="{value}"' + (' aria-invalid="true"' if "bad" in cls else "") + (f' aria-describedby="{fid}h"' if hint else "") + ">"
    h = f'<span class="hint" id="{fid}h">{hint}</span>' if hint else ""
    return f'<div class="fd {cls}"><label for="{fid}">{label}</label>{ctl}{h}</div>'

def card(icon, title, meta, body, cls=""):
    return f'<section class="p {cls}">{panel_head(icon, title, meta)}{body}</section>'

def page_head(title, text, right=""):
    return f'<div class="ph"><div><h1>{title}</h1><p>{text}</p></div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">{right}</div></div>'

def switch(on, label):
    return (f'<span role="img" aria-label="{label} : {"activé" if on else "coupé"}" style="position:relative;display:inline-block;width:38px;height:22px;border-radius:11px;flex:none;'
            f'background:{C["ink"] if on else C["line"]}"><span style="position:absolute;top:3px;left:{19 if on else 3}px;width:16px;height:16px;border-radius:50%;background:{C["bg"] if on else C["mut"]}"></span></span>')

def wrap(active, subs, sub_on, inner, diag=(2, None)):
    import gen as _g
    top = chrome(active, subs, sub_on, 2, C["warn"], diag_nb=(diag[0], C["warn"]))
    return f'''<div class="{{{{appClass}}}}">
{top}
<main class="main wrap">
{inner}
<footer style="font-size:12px;color:{C["mut"]};text-align:center;padding-top:4px">Maquette : toutes les valeurs sont inventées.</footer>
</main></div>'''

RX_SUBS = ["Récepteur 1 · Toit nord", "Récepteur 2 · Mât sud", "Récepteur 3 · Banc d'essai", "Station", "Avancé", "Appairage"]

# ---------------------------------------------------------------- Réglages
RXD = {1: dict(nm="Toit nord", mdl="Septentrio mosaic-X5", port="/dev/ttyACM0", baud="921600", rid="toit-nord", sid="2417", ant="SEPCHOKE_B3E6 SPKE", sn="5427", arp="1,620", pco=("0,6", "-0,3", "88,4"), mp="QVNT", usb="branché en USB"),
       2: dict(nm="Mât sud", mdl="Unicore UM980", port="/dev/ttyUSB0", baud="460800", rid="mat-sud", sid="2418", ant="HXCCGX601A HXCS", sn="A21-0093", arp="2,105", pco=("-0,4", "0,9", "61,2"), mp="QVNS", usb="branché en USB"),
       3: dict(nm="Banc d'essai", mdl="Quectel LC29H", port="/dev/ttyAMA0", baud="115200", rid="banc-essai", sid="2419", ant="TWIVSP6037L NONE", sn="—", arp="0,350", pco=("0,0", "0,0", "42,0"), mp="QVNE", usb="branché sur le port série")}

def reglages(rx=1):
    d = RXD[rx]; dirty = rx == 1
    head = page_head(f"Réglages du récepteur {rx}",
        f"{d['nm']}, {d['mdl']}. Les réglages viennent du hub (révision 214) ; ce que vous changez ici part au hub à l'enregistrement.",
        chipc("warn", "3 changements non enregistrés") if dirty else chipc("ok", "À jour avec le hub"))
    conn = card("chip", "Connexion au récepteur", d["usb"],
        '<div class="fg fg2">' + field("Port série", d["port"], "select", opts=["/dev/ttyACM0", "/dev/ttyUSB0", "/dev/ttyAMA0"]) +
        field("Vitesse (bauds)", d["baud"], "select", opts=["115200", "230400", "460800", "921600"]) +
        field("Ou adresse TCP", "", hint="Laissez vide pour un récepteur branché au boîtier.") +
        field("Identifiant du récepteur", d["rid"]) +
        field("Identifiant de station RTCM", d["sid"], hint="De 0 à 4095, unique sur le réseau.") +
        field("Débit des mesures", "1 Hz", "select", opts=["1 Hz", "2 Hz", "5 Hz", "10 Hz"]) + '</div>', "c12")
    ant = card("antenna", "Antenne", "code IGS",
        '<div class="fg fg3">' + field("Type d'antenne IGS et radôme", d["ant"], hint="Tel qu'écrit dans le fichier ANTEX de l'IGS.") +
        field("Numéro de série", d["sn"]) +
        (field("Hauteur de l'ARP (m)", d["arp"], cls="mod", hint="Mesurée du repère au bas de l'antenne. Avant : 1,605.") if dirty else field("Hauteur de l'ARP (m)", d["arp"], hint="Mesurée du repère au bas de l'antenne.")) +
        field("Centre de phase L1 : nord (mm)", d["pco"][0]) + field("est (mm)", d["pco"][1]) + field("haut (mm)", d["pco"][2]) + '</div>', "c12")
    outs_rows = [("caster.rtkc.example", "2101", d["mp"], "NTRIP 2.0 chiffré", True, {1: "7 rovers", 2: "3 rovers", 3: "1 rover"}[rx]),
                 ("secours.rtkc.example", "2101", d["mp"], "NTRIP 2.0 chiffré", True, "en attente"),
                 ("192.168.1.30", "5018", "—", "TCP, réseau local", False, "coupée")]
    outs = "".join(f'''<div style="display:flex;align-items:center;gap:14px;padding:14px 0;border-top:{"0" if i == 0 else "1px solid " + C["line"]};flex-wrap:wrap">
{switch(on, "Sortie")}<div style="flex:1 1 220px;min-width:0"><div style="font:500 14.5px {MONO};color:{C["ink"]};overflow-wrap:anywhere">{h}:{pt}</div>
<div style="font-size:13px;color:{C["mut"]}">{proto}{" · point de montage " + mp if mp != "—" else ""}</div></div>
<span style="font-size:13px;color:{C["ink2"]}">{st}</span><button type="button" class="ib" aria-label="Modifier la sortie {h}">{ico("sliders",18)}</button></div>''' for i, (h, pt, mp, proto, on, st) in enumerate(outs_rows))
    out = card("cast", "Sorties", "3 sorties, 2 actives", outs + f'<div style="margin-top:12px">{btn("Ajouter une sortie", "plus")}</div>', "c7")
    rec = card("disk", "Enregistrement", "fichiers RINEX",
        '<div class="fg fg2">' + field("Format", "RINEX 4.02", "select", opts=["RINEX 3.04", "RINEX 4.02", "RTCM brut"]) +
        field("Découpage", "toutes les heures", "select", opts=["toutes les heures", "tous les jours"]) +
        field("Pas", "1 s", "select", opts=["1 s", "5 s", "30 s"]) +
        (field("Jours gardés", "400", cls="bad mod", hint="Au plus 365 jours. Avec 96 Go, la place suffit pour 61 jours.") if dirty else field("Jours gardés", "60", hint="Au plus 365 jours.")) + '</div>', "c5")
    ctrl = card("pin", "Contrôle de la position", "",
        '<div class="fg fg2">' + field("Contrôler la position de l'antenne depuis", "le hub", "select", opts=["le hub", "une base voisine", "ne pas contrôler"], cls="mod" if dirty else "") +
        field("Écart qui déclenche une alerte (mm)", "50") + '</div>', "c12")
    save = f'''<div class="save" role="region" aria-label="Enregistrer les changements">{ico("warn",20,C["warn"],2)}
<div style="flex:1 1 220px"><div style="font-weight:600">3 changements non enregistrés</div><div style="font-size:13px;color:{C["ink2"]}">Corrigez « Jours gardés » avant d'enregistrer.</div></div>
{btn("Annuler les changements")}<button type="button" disabled style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;border:1px solid {C["line"]};background:{C["p2"]};color:{C["mut"]};font:600 14px 'IBM Plex Sans',sans-serif;cursor:not-allowed">{ico("check",16,"currentColor",2)}Enregistrer et envoyer au hub</button></div>'''
    if not dirty:
        save = f'<div class="save" role="region" aria-label="Enregistrer les changements" style="border-color:{C["line"]};box-shadow:none">{ico("check",20,C["ok"],2)}<div style="flex:1 1 220px"><div style="font-weight:600">Aucun changement</div><div style="font-size:13px;color:{C["ink2"]}">Dernier envoi au hub hier à 18:40, révision 214.</div></div></div>'
    inner = f'{head}<div class="g">{conn}{ant}{out}{rec}{ctrl}</div>{save}'
    return wrap("reglages", RX_SUBS, rx-1, inner)

# ---------------------------------------------------------- Enregistrements
def enregistrements(rx=0):
    one = rx > 0
    head = page_head("Enregistrements" if not one else f"Enregistrements du récepteur {rx}",
        "Fichiers RINEX des 3 récepteurs, une heure par fichier. Ils partent ensuite vers le dépôt de sauvegarde." if not one else f"{RXD[rx]['nm']}, point de montage {RXD[rx]['mp']}. Une heure par fichier, envoyée ensuite vers le dépôt de sauvegarde.",
        btn("Télécharger la journée", "down"))
    def tile(label, val, unit, c=None, sub=""):
        return (f'<div class="p c3" style="display:flex;flex-direction:column;gap:6px;padding:18px"><span style="font-size:12.5px;color:{C["mut"]}">{label}</span>'
                f'<div><span class="kpi" style="font-family:{MONO};font-weight:500;color:{c or C["ink"]}">{val}</span> <span style="color:{C["ink2"]};font-size:13px">{unit}</span></div>'
                f'<span style="font-size:12px;color:{C["mut"]}">{sub}</span></div>')
    stor = f'''<div class="p c12" style="display:flex;flex-direction:column;gap:10px"><div style="display:flex;justify-content:space-between;gap:12px;flex-wrap:wrap;font-size:13.5px"><span style="font-weight:600">Stockage du boîtier</span><span style="font-family:{MONO};color:{C["ink2"]}">38 Go utilisés sur 96 Go</span></div>
<div role="img" aria-label="38 Go utilisés sur 96 Go" style="display:flex;height:12px;border-radius:6px;overflow:hidden;background:{C["p2"]}"><div style="width:31%;background:{C["G"]}"></div><div style="width:6%;background:{C["E"]}"></div><div style="width:3%;background:{C["B"]}"></div></div>
<div style="display:flex;gap:6px 18px;flex-wrap:wrap;font-size:12.5px;color:{C["ink2"]}"><span><span aria-hidden="true" style="display:inline-block;width:10px;height:10px;border-radius:2px;background:{C["G"]}"></span> RINEX 30 Go</span><span><span aria-hidden="true" style="display:inline-block;width:10px;height:10px;border-radius:2px;background:{C["E"]}"></span> RTCM brut 5,6 Go</span><span><span aria-hidden="true" style="display:inline-block;width:10px;height:10px;border-radius:2px;background:{C["B"]}"></span> journaux 2,4 Go</span><span style="margin-left:auto;color:{C["mut"]}">Place pour 61 jours au rythme actuel</span></div></div>'''
    tiles = tile("Fichiers aujourd'hui", "30", "", None, "10 par récepteur") + tile("Envoyés au dépôt", "28", "", None, "dernier à 10:02") + tile("En attente", "1", "", None, "part à 10:05") + tile("Échec d'envoi", "1", "", C["err"], "à réessayer")
    if one:
        fails = 1 if rx == 2 else 0; wait = 1 if rx == 1 else 0
        tiles = tile("Fichiers aujourd'hui", "10", "", None, "un par heure") + tile("Envoyés au dépôt", str(10 - fails - wait), "", None, "dernier à 10:02") + tile("En attente", str(wait), "", None, "part à 10:05" if wait else "rien en attente") + tile("Échec d'envoi", str(fails), "", C["err"] if fails else None, "à réessayer" if fails else "aucun")
    st = {"ok": ("ok", "Envoyé"), "wait": ("mut", "En attente"), "err": ("err", "Échec")}
    rows = [("QVNT", "Toit nord", "09:00", "17,8 Mo", "wait"), ("QVNS", "Mât sud", "09:00", "16,1 Mo", "err"), ("QVNE", "Banc d'essai", "09:00", "9,4 Mo", "ok"),
            ("QVNT", "Toit nord", "08:00", "17,9 Mo", "ok"), ("QVNS", "Mât sud", "08:00", "16,0 Mo", "ok"), ("QVNE", "Banc d'essai", "08:00", "9,3 Mo", "ok"),
            ("QVNT", "Toit nord", "07:00", "17,6 Mo", "ok"), ("QVNS", "Mât sud", "07:00", "16,2 Mo", "ok"), ("QVNE", "Banc d'essai", "07:00", "9,5 Mo", "ok")]
    if one:
        mp0 = RXD[rx]["mp"]; nm0 = RXD[rx]["nm"]
        k0 = {1: "wait", 2: "err", 3: "ok"}[rx]
        rows = [(mp0, nm0, f"{h:02d}:00", ["17,8 Mo", "16,1 Mo", "9,4 Mo"][rx-1], k0 if h == 9 else "ok") for h in range(9, 0, -1)]
    trs = "".join(f'<tr><td class="m">{mp}00FRA_R_2026340{h[:2]}00_01H_01S_MO.rnx.gz</td><td>{nm}</td><td class="m">6 déc. {h}</td><td class="m">{sz}</td><td>{chipc(*st[k])}</td>'
                  f'<td><button type="button" class="ib" aria-label="Télécharger le fichier de {nm}, {h}">{ico("down",18)}</button></td></tr>' for mp, nm, h, sz, k in rows)
    filt = ('<div class="fg fg3" style="margin-bottom:14px">' + field("Chercher un fichier", "", hint="") .replace('value=""', 'value="" placeholder="nom, point de montage…"') +
            field("Récepteur", "Tous" if not one else ["", "1 · Toit nord", "2 · Mât sud", "3 · Banc d'essai"][rx], "select", opts=["Tous", "1 · Toit nord", "2 · Mât sud", "3 · Banc d'essai"]) +
            field("Période", "Aujourd'hui", "select", opts=["Aujourd'hui", "7 derniers jours", "30 derniers jours"]) + '</div>')
    table = card("disk", "Fichiers", "30 aujourd'hui · 9 affichés" if not one else "10 aujourd'hui · 9 affichés", filt + f'<div class="tbl"><table><thead><tr><th>Fichier</th><th>Récepteur</th><th>Début (1 h)</th><th>Taille</th><th>Envoi</th><th><span style="position:absolute;left:-9999px">Action</span></th></tr></thead><tbody>{trs}</tbody></table></div>', "c8")
    dep = card("cast", "Dépôt de sauvegarde", "", f'''<div style="display:flex;flex-direction:column;gap:12px">{kv("Destination", "sauvegarde-ferme")}{kv("Méthode", "rclone, chiffré")}{kv("Dernier envoi réussi", "10:02")}
<div style="display:flex;gap:12px;padding:14px;border-radius:12px;background:{a(C["err"],8)};border:1px solid {a(C["err"],35)}">{ico("stop",20,C["err"],1.9)}<div style="display:flex;flex-direction:column;gap:8px"><b style="font-size:14px">Un envoi a échoué</b>
<span style="font-size:13.5px;line-height:1.5;color:{C["ink2"]}">Fichier du Mât sud, 09:00. Le dépôt a répondu « quota dépassé ». Le fichier reste sur le boîtier.</span>{btn("Réessayer", "retry")}</div></div></div>''', "c4")
    if one and rx != 2:
        dep = card("cast", "Dépôt de sauvegarde", "", f'<div style="display:flex;flex-direction:column;gap:12px">{kv("Destination", "sauvegarde-ferme")}{kv("Méthode", "rclone, chiffré")}{kv("Dernier envoi réussi", "10:02")}</div>', "c4")
    inner = f'{head}<div class="g">{stor}{tiles}{table}{dep}</div>'
    return wrap("enregistrements", ["Tous les récepteurs", "Récepteur 1", "Récepteur 2", "Récepteur 3"], rx, inner)

# --------------------------------------------------------------------- Flux
def flux():
    head = page_head("Comparaison des récepteurs", "Les 3 récepteurs côte à côte sur les dernières 24 heures. Utile pour voir si un défaut vient d'une antenne ou de tout le site.")
    N = 288; rnd = random.Random(11)
    def ser(base, amp, ph, drop=None):
        out = []
        for i in range(N):
            v = base + amp*math.sin(i/29 + ph) + rnd.uniform(-.35, .35)
            if drop and i >= drop: v -= min(4, (i-drop)/4)
            out.append(v)
        return out
    S = [("1 · Toit nord", ser(43, 1.2, 0, N-20), C["G"], ""), ("2 · Mât sud", ser(42.5, 1.4, 1.3), C["E"], "7 4"), ("3 · Banc d'essai", ser(38.5, 1.1, 2.1), C["B"], "2 4")]
    W, H, lo, hi = 1000, 220, 34, 46
    def X(i): return i/(N-1)*W
    def Y(v): return H-10-(v-lo)/(hi-lo)*(H-20)
    svg = [f'<svg role="img" aria-label="Signal moyen des 3 récepteurs sur 24 heures" viewBox="0 0 {W} {H}" preserveAspectRatio="none" style="width:100%;height:{H}px;display:block">']
    for f in (0, .5, 1): svg.append(f'<path d="M0 {10+f*(H-20):.1f}H{W}" stroke="{C["line"]}" vector-effect="non-scaling-stroke"/>')
    for nm, s, col, dash in S:
        d = " ".join(f'{"M" if i == 0 else "L"}{X(i):.1f} {Y(v):.1f}' for i, v in enumerate(s))
        svg.append(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="2.2" stroke-dasharray="{dash}" vector-effect="non-scaling-stroke"/>')
    svg.append('</svg>')
    leg = "".join(f'<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke="{col}" stroke-width="2.5" stroke-dasharray="{dash}"/></svg>{nm}</span>' for nm, s, col, dash in S)
    chart = card("flux", "Signal moyen", "dB-Hz, un point toutes les 5 min", f'''<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">{leg}</div>
<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:{MONO};font-size:11px;color:{C["mut"]};padding:4px 0"><span>46</span><span>40</span><span>34</span></div><div style="flex:1;min-width:0">{"".join(svg)}</div></div>
<div style="display:flex;justify-content:space-between;font-family:{MONO};font-size:11px;color:{C["mut"]};padding:6px 0 0 26px"><span>hier 10:30</span><span>16:30</span><span>22:30</span><span>04:30</span><span>10:29</span></div>
<p style="margin:12px 0 0;font-size:13px;color:{C["ink2"]}">Seul le récepteur 1 baisse depuis 08:52 : l'antenne du toit nord est en cause, pas le site.</p>''', "c12")
    mt = [("Satellites utilisés", "30 / 35", "31 / 34", "24 / 29"), ("Signal moyen", "41 dB-Hz", "43 dB-Hz", "38 dB-Hz"), ("Débit envoyé", "5,6 kb/s", "5,1 kb/s", "3,3 kb/s"),
          ("Âge des corrections", "0,4 s", "0,5 s", "0,6 s"), ("Disponibilité 24 h", "99,58 %", "99,58 %", "99,51 %"), ("Trames perdues 24 h", "12", "9", "41"), ("Rovers servis", "7", "3", "1")]
    trs = "".join(f'<tr><td>{l}</td>' + "".join(f'<td class="m"{" style=\"color:var(--warn)\"" if (l == "Signal moyen" and j == 0) else ""}>{v}</td>' for j, v in enumerate(vs)) + '</tr>' for l, *vs in mt)
    tbl = card("chip", "Chiffres du moment", "", f'<div class="tbl"><table style="min-width:460px"><thead><tr><th>Mesure</th><th>1 · Toit nord</th><th>2 · Mât sud</th><th>3 · Banc d\'essai</th></tr></thead><tbody>{trs}</tbody></table></div>', "c7")
    msgs = [("1006", "Position de la base", "0,1", "0,1", "0,1"), ("1033", "Antenne et récepteur", "0,1", "0,1", "0,1"), ("1077", "GPS (MSM7)", "1", "1", "1"),
            ("1087", "GLONASS (MSM7)", "1", "1", "—"), ("1097", "Galileo (MSM7)", "1", "1", "1"), ("1127", "BeiDou (MSM7)", "1", "1", "1"), ("1230", "Biais GLONASS", "0,1", "0,1", "—")]
    trs2 = "".join(f'<tr><td class="m">{t}</td><td>{d}</td>' + "".join(f'<td class="m">{v + " Hz" if v != "—" else "non envoyé"}</td>' for v in vs) + '</tr>' for t, d, *vs in msgs)
    rtcm = card("cast", "Messages RTCM envoyés", "fréquence par récepteur", f'<div class="tbl"><table style="min-width:520px"><thead><tr><th>Type</th><th>Contenu</th><th>1</th><th>2</th><th>3</th></tr></thead><tbody>{trs2}</tbody></table></div>', "c5")
    inner = f'{head}<div class="g">{chart}{tbl}{rtcm}</div>'
    return wrap("flux", ["Comparaison", "Qualité du signal", "Disponibilité", "Détail par récepteur"], 0, inner)

# -------------------------------------------------------------- Diagnostics
def diagnostics():
    head = page_head("Bilan de la station", "Le boîtier vérifie lui-même 24 points toutes les 15 minutes. Dernier bilan à 10:15.", btn("Relancer le bilan", "retry"))
    def big(n, label, kind):
        col = {"ok": C["ok"], "warn": C["warn"], "err": C["err"]}[kind]; icn = {"ok": "check", "warn": "warn", "err": "stop"}[kind]
        return (f'<div class="p c4" style="display:flex;align-items:center;gap:16px"><span style="width:52px;height:52px;border-radius:14px;flex:none;display:flex;align-items:center;justify-content:center;background:{a(col,12)};color:{col}">{ico(icn,26,col,1.9)}</span>'
                f'<div><div class="kpi" style="font-family:{MONO};font-weight:500;line-height:1">{n}</div><div style="font-size:13.5px;color:{C["ink2"]}">{label}</div></div></div>')
    tops = big("22", "vérifications bonnes", "ok") + big("2", "à surveiller", "warn") + big("0", "en panne", "err")
    def row(kind, title, finding, advice=None):
        col = {"ok": C["ok"], "warn": C["warn"], "err": C["err"]}[kind]; icn = {"ok": "check", "warn": "warn", "err": "stop"}[kind]
        adv = ""
        if advice:
            adv = (f'<div style="margin-top:10px;padding:12px 14px;border-radius:10px;background:{C["p2"]};font-size:13.5px;line-height:1.55;color:{C["ink2"]}"><b style="color:{C["ink"]}">Que faire</b>'
                   f'<ol style="margin:6px 0 0;padding-left:20px">' + "".join(f"<li>{x}</li>" for x in advice) + '</ol></div>')
        return (f'<div class="chk"><span style="color:{col};display:flex;padding-top:1px">{ico(icn,20,col,1.9)}</span><div style="flex:1;min-width:0">'
                f'<div style="font-size:14.5px;font-weight:600">{title}</div><div style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">{finding}</div>{adv}</div></div>')
    def more(n): return f'<a href="#" style="display:inline-flex;align-items:center;gap:6px;min-height:44px;font-size:13.5px;font-weight:500">{ico("arrow",16)}{n} autres vérifications bonnes</a>'
    g1 = card("antenna", "Récepteurs", "6 vérifications", row("warn", "Signal du récepteur 1", "8 satellites sous 35 dB-Hz au sud-ouest depuis 08:52. Les récepteurs 2 et 3 ne voient pas cette baisse.",
            ["Regardez s'il y a un obstacle nouveau au sud-ouest de l'antenne du toit nord.", "Essuyez l'antenne si elle est mouillée ou couverte de feuilles.", "Si rien ne change en 24 h, vérifiez le câble d'antenne."]) +
            row("ok", "Position des antennes", "Les 3 antennes sont à moins de 12 mm de leur position de référence.") + row("ok", "Horloge des récepteurs", "Écart de moins de 1 µs avec le temps GPS.") + more(3), "c6")
    g2 = card("hub", "Réseau", "6 vérifications", row("warn", "Liaison au hub", "3 coupures brèves en 1 h, réponse en 412 ms au lieu de 40 ms d'habitude.",
            ["Si le boîtier est en Wi-Fi, préférez un câble réseau.", "Redémarrez la box si d'autres appareils du site sont lents.", "Si cela dure plus d'un jour, prévenez l'équipe du hub."]) +
            row("ok", "Liaison aux casters", "2 sorties actives, aucune coupure depuis 03:18.") + row("ok", "Nom de domaine et heure", "Résolution des noms en 8 ms, heure synchronisée à 2 ms près.") + more(3), "c6")
    g3 = card("chip", "Micro-ordinateur", "6 vérifications", row("ok", "Température", "46 °C, loin de la limite de 80 °C.") + row("ok", "Alimentation", "5,1 V stable, aucune baisse sur 24 h.") + row("ok", "Stockage", "58 Go libres, place pour 61 jours.") + more(3), "c6")
    g4 = card("cast", "Hub et logiciel", "6 vérifications", row("ok", "Réglages", "Identiques à ceux du hub, révision 214.") + row("ok", "Version", "2.8.1. La 2.9.0 est disponible.") + row("ok", "Certificats", "Valides jusqu'au 14 mars 2027.") + more(3), "c6")
    inner = f'{head}<div class="g">{tops}{g1}{g2}{g3}{g4}</div>'
    return wrap("diagnostics", ["Bilan", "Récepteurs", "Réseau", "Micro-ordinateur", "Journaux"], 0, inner)

# ------------------------------------------------------------------ Système
def systeme():
    head = page_head("Machine", "Le micro-ordinateur qui fait tourner la Station. Courbes sur les dernières 24 heures.")
    rnd = random.Random(5)
    def spark(vals, lo, hi, col):
        W, H = 300, 56
        pts = " ".join(f'{"M" if i == 0 else "L"}{i/(len(vals)-1)*W:.1f} {H-4-(v-lo)/(hi-lo)*(H-8):.1f}' for i, v in enumerate(vals))
        return (f'<svg aria-hidden="true" viewBox="0 0 {W} {H}" preserveAspectRatio="none" style="width:100%;height:{H}px;display:block">'
                f'<path d="{pts}L{W} {H}L0 {H}z" fill="{col}" fill-opacity=".12"/><path d="{pts}" fill="none" stroke="{col}" stroke-width="2" vector-effect="non-scaling-stroke"/></svg>')
    def tile(label, val, unit, sub, vals, lo, hi, col):
        return (f'<div class="p c4" style="display:flex;flex-direction:column;gap:10px"><div style="display:flex;align-items:baseline;gap:8px;flex-wrap:wrap"><span style="font-size:13px;color:{C["ink2"]}">{label}</span>'
                f'<span style="margin-left:auto" class="kpi"><span style="font-family:{MONO};font-weight:500">{val}</span></span><span style="font-size:13px;color:{C["ink2"]}">{unit}</span></div>'
                f'{spark(vals, lo, hi, col)}<span style="font-size:12.5px;color:{C["mut"]}">{sub}</span></div>')
    cpu = [12 + 6*math.sin(i/9) + rnd.uniform(-3, 3) + (25 if 40 <= i <= 43 else 0) for i in range(96)]
    tmp = [45 + 2*math.sin(i/15) + rnd.uniform(-.5, .5) for i in range(96)]
    ram = [40 + 1.5*math.sin(i/20) + rnd.uniform(-.4, .4) for i in range(96)]
    tiles = (tile("Processeur", "12", "%", "pointe à 41 % à 20:10 (compression des fichiers)", cpu, 0, 60, C["G"]) +
             tile("Température", "46", "°C", "limite 80 °C, ventilateur à 30 %", tmp, 30, 60, C["E"]) +
             tile("Mémoire", "41", "%", "1,6 Go utilisés sur 4 Go", ram, 0, 100, C["B"]))
    nets = [("eth0", "Câble réseau", "192.168.1.57", "1 Gb/s", "ok", "Utilisée"), ("wwan0", "Clé 4G de secours", "10.64.12.9", "-87 dBm", "mut", "Prête"), ("wlan0", "Wi-Fi", "—", "—", "mut", "Coupée")]
    trs = "".join(f'<tr><td class="m">{i}</td><td>{d}</td><td class="m">{ip}</td><td class="m">{sp}</td><td>{chipc(k, s)}</td></tr>' for i, d, ip, sp, k, s in nets)
    net = card("hub", "Réseau", "secours 4G prêt", f'<div class="tbl"><table style="min-width:520px"><thead><tr><th>Interface</th><th>Type</th><th>Adresse</th><th>Vitesse ou signal</th><th>État</th></tr></thead><tbody>{trs}</tbody></table></div>', "c7")
    info = card("box", "Le boîtier", "", kv("Modèle", "Raspberry Pi 5, 4 Go") + kv("Système", "Debian 13") + kv("Allumé depuis", "41 jours") + kv("Alimentation", "5,1 V") + kv("Heure", "synchronisée, écart 2 ms") + kv("Numéro de série", "RTK-0427-QV"), "c5")
    def act(title, text, label, icon, danger=False):
        return (f'<div style="display:flex;align-items:center;gap:14px 18px;padding:14px 0;border-top:1px solid {C["line"]};flex-wrap:wrap"><div style="flex:1 1 260px"><div style="font-weight:600;font-size:14.5px">{title}</div>'
                f'<div style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">{text}</div></div>' +
                (btn(label, icon, "solid", C["err"]) if danger else btn(label, icon)) + '</div>')
    acts = card("retry", "Arrêt et redémarrage", "chaque action demande une confirmation",
        act("Redémarrer le programme", "Environ 20 s sans diffusion. Les réglages et les fichiers sont gardés.", "Redémarrer le programme", "retry") +
        act("Redémarrer la machine", "Environ 1 min 30 sans diffusion.", "Redémarrer la machine", "retry") +
        act("Éteindre", "La station ne diffuse plus jusqu'à ce que quelqu'un la rallume sur place.", "Éteindre la machine", "stop", True), "c12")
    inner = f'{head}<div class="g">{tiles}{net}{info}</div>'
    return wrap("systeme", ["Machine", "Programme", "Récepteurs", "Mises à jour", "Sauvegardes", "Disques et données", "Arrêt et redémarrage"], 0, inner)

PAGES = [("Reglages", "Réglages", reglages), ("Enregistrements", "Enregistrements", enregistrements), ("Flux", "Flux", flux),
         ("Diagnostics", "Diagnostics", diagnostics), ("Systeme", "Système", systeme)]

if __name__ == "__main__":
    import sys
    HT = json.loads(sys.argv[1]) if len(sys.argv) > 1 else {}
    idx = json.load(open(os.path.join(ROOT, "canvas.json")))
    y_phone_top = max(b["y"] + b["h"] for b in idx["boards"].values() if b["w"] < 1000)
    y0 = y_phone_top + 343
    dmax = max(HT.get(stem, [2400, 4000])[0] for stem, _, _ in PAGES)
    y1 = y0 + dmax + 343
    for i, (stem, label, fn) in enumerate(PAGES):
        for dev in ("d", "t"):
            gen.DEV = dev
            fr_html = fn()
            f = f"{stem}.dc.html" if dev == "d" else f"Telephone-{stem.lower()}.dc.html"
            w = 1440 if dev == "d" else 390
            h = HT.get(stem, [2400, 4000])[0 if dev == "d" else 1]
            with open(os.path.join(ROOT, f), "w") as fh:
                fh.write(gen.page(f"Station — {label}", fr_html, w, h, body_en=to_en(fr_html)))
            e = {"x": i*(w+80), "y": y0 if dev == "d" else y1, "w": w, "h": h, "title": f"{'Bureau' if dev == 'd' else 'Téléphone'} · {label}", "is_interactive": True}
            if dev == "d": e["expand"] = "fill"
            idx["boards"][f] = e
            if f not in idx["order"]: idx["order"].append(f)
    idx["notes"]["t3"] = {"x": 0, "y": y0 - 300, "text": "Autres pages — bureau", "kind": "title1", "maxW": 5*1520-80}
    idx["notes"]["t4"] = {"x": 0, "y": y1 - 300, "text": "Autres pages — téléphone", "kind": "title1", "maxW": 5*470-80}
    json.dump(idx, open(os.path.join(ROOT, "canvas.json"), "w"), ensure_ascii=False)
    print("ok", sorted(MISSING))
