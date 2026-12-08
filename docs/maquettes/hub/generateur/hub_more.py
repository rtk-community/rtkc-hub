# SPDX-License-Identifier: AGPL-3.0-or-later
# Toutes les autres pages du hub, style « Vigie », d'après le menu réel du back-office et son manuel.
# Toutes les données sont inventées ; adresses en .example, positions de la carte inventées.
import math, random
import gen, hub, world, hub_pages as hp
from gen import C, ico, chipc, panel_head, btn, kv, MONO, DISP, a
from pages import field, card, page_head, switch
from subpages import tbl, line_chart, walk, evrow, check
from hub import wrap, kpi
from hub_pages import ptabs, option, pill, D, crumb
from hub_calc import stat_row

hub.FILES.update({("bases", 1): "Signal", ("bases", 2): "Bases-moderation", ("bases", 3): "Appairages", ("bases", 4): "Banc", ("bases", 5): "Decipede",
                  ("rovers", 0): "Rovers", ("rovers", 1): "Rovers-carte", ("rovers", 2): "Rovers-moderation", ("rovers", 3): "Appareils",
                  ("alertes", 0): "Alertes", ("alertes", 1): "Rapports", ("alertes", 2): "Agents", ("stats", 0): "Statistiques",
                  ("reseau", 1): "Flux", ("reseau", 2): "Sessions", ("reseau", 3): "Transformations",
                  ("systeme", 0): "Serveur", ("systeme", 2): "Mises-a-jour", ("systeme", 3): "Casters-publics", ("systeme", 4): "Ressources", ("systeme", 5): "Disques"})

def band(chip, items, right=""):
    return f'<section class="p c12" style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">{chip}{stat_row(items)}' + (f'<span style="margin-left:auto;display:flex;gap:10px;flex-wrap:wrap">{right}</span>' if right else "") + '</section>'

def table(head, rows, minw, phone_fn, data):
    if D(): return tbl(head, rows, minw)
    return "".join(phone_fn(*r) for r in data)

def prow(title, right, sub):
    return (f'<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid {C["line"]}"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center">'
            f'<span style="font-weight:600;min-width:0">{title}</span>{right}</span><span style="font-size:12.5px;color:{C["mut"]};line-height:1.45">{sub}</span></div>')

def note(t): return f'<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:{C["mut"]}">{t}</p>'
def para(t): return f'<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:{C["ink2"]}">{t}</p>'
def chips(items):
    return '<div style="display:flex;gap:8px;flex-wrap:wrap">' + "".join(
        f'<a href="#"{" aria-current=\"true\"" if on else ""} style="display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;'
        f'border:1px solid {C["ink"] if on else C["line"]};background:{C["ink"] if on else "transparent"};color:{C["bg"] if on else C["ink2"]}">{t}<span style="font-family:{MONO};font-size:12px;opacity:.8">{n}</span></a>' for t, n, on in items) + '</div>'
def bars(rows, col=None, unit=""):
    mx = max(v for _, v, *_ in rows)
    return "".join(f'<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:{C["ink2"]};min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">{k}</span>'
                   f'<span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:{C["line"]}"><span class="grow" style="display:block;height:8px;border-radius:4px;width:{v/mx*100:.0f}%;background:{(r[0] if r else None) or col or C["G"]}"></span></span>'
                   f'<span style="font-family:{MONO};font-size:13px;min-width:56px;text-align:right">{str(v).replace(".", ",")}{unit}</span></div>' for k, v, *r in rows)
def acts(*b): return '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + "".join(b) + '</div>'
def small_btns(*b): return '<span style="display:flex;gap:8px;flex-wrap:wrap">' + "".join(b) + '</span>'

# =================================================================== Bases
def signal():
    head = page_head("Signal des bases", "La dernière minute de chaque base suivie : satellites, signal, cadence des messages, score santé. Un clic sur une base ouvre son ciel et ses courbes.",
                     btn("Suivre une base", "plus"))
    f = chips([("Toutes", "148", False), ("Suivies", "132", False), ("Non suivies", "16", False), ("À regarder", "7", True)])
    rows_d = [("BRSL", "muette", "err", "—", "—", "—", "—", "—", "12"), ("CTRG", "muette", "err", "—", "—", "—", "—", "—", "9"),
              ("RCHG", "pertes de verrouillage", "warn", "28 · 11 · 7 · 9", "39", "14 / min", "1 s · gigue 40 ms", "97 %", "71"),
              ("PRDV", "cadence irrégulière", "warn", "31 · 12 · 8 · 10", "44", "0", "1 s · gigue 380 ms", "88 %", "74"),
              ("FZBV", "sans géométrie", "warn", "0 · 0 · 0 · 0", "—", "—", "1 s · gigue 20 ms", "99 %", "40"),
              ("QVNT", "bon", "ok", "33 · 12 · 9 · 11", "43", "0", "1 s · gigue 15 ms", "100 %", "96"), ("MOUL", "bon", "ok", "30 · 11 · 8 · 10", "44", "1 / min", "1 s · gigue 18 ms", "100 %", "94")]
    rows = [f'<tr><td class="m">{b}</td><td>{pill(k, s)}</td><td class="m">{sat}</td><td class="m">{cn}</td><td class="m">{lk}</td><td class="m">{cad}</td><td class="m">{msg}</td><td class="m">{sc}</td></tr>' for b, s, k, sat, cn, lk, cad, msg, sc in rows_d]
    lst = table(["Base", "Verdict", "Sat. G · E · R · C", "C/N0", "Pertes", "Cadence", "Salves conformes", "Score"], rows, 900,
                lambda b, s, k, sat, cn, lk, cad, msg, sc: prow(f'<span style="font-family:{MONO}">{b}</span>', pill(k, s), f"sat. {sat} · C/N0 {cn} · score {sc}"), rows_d)
    l = card("antenna", "À regarder", "7 bases", lst, "c12")
    sky = gen.skyplot("normal", gen.sats_for("normal"))
    sk = card("eye", "Ciel de RCHG", "La Roche-Grise", f'<div style="max-width:340px;margin:0 auto">{sky}</div>' + note("Couleur selon le C/N0. Les pertes viennent surtout des satellites bas à l’ouest : masque possible (arbre, bâtiment)."), "c5")
    n = 288
    cn = line_chart([("C/N0 moyen", walk(21, n, 40, 1.5, .8), C["G"], ""), ("Pertes par minute ÷ 2", [max(0, v) for v in walk(22, n, 4, 3, 2)], C["warn"], "6 4")], 0, 50, 190,
                    ylab=("50", "25", "0"), aria="C/N0 et pertes de verrouillage de RCHG sur 24 heures")
    cc = card("flux", "RCHG sur 24 heures", "", cn, "c7")
    net = card("cast", "Flux du réseau", "dernière heure", kv("Bases suivies", "132 sur 148") + kv("Messages RTCM reçus", "2,9 millions") + kv("Salves conformes", "98,7 %") + kv("Débit entrant", "1,4 Mo/s") + kv("Bases sans éphémérides", "9 · placées grâce aux autres"), "c12")
    return wrap("bases", 1, f'{head}{f}<div class="g">{l}{sk}{cc}{net}</div>')

def bases_mod():
    head = page_head("Modération des bases", "Les bases à traiter et l’historique des changements d’état. Une base en quarantaine est retirée de la sourcetable et sa source est coupée.", "")
    life = [("En validation", "3", "warn"), ("Active", "139", "ok"), ("Dégradée", "4", "warn"), ("Quarantaine", "2", "err"), ("Archivée", "17", "mut")]
    steps = '<div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center">' + f'<span aria-hidden="true" style="color:{C["mut"]}">→</span>'.join(
        f'<span style="display:flex;flex-direction:column;gap:2px;padding:10px 14px;border-radius:12px;background:{C["p2"]};min-width:110px"><span style="font-size:12.5px;color:{C["mut"]}">{t}</span><span style="font-family:{MONO};font-size:20px;color:{C[k] if k != "mut" else C["ink2"]}">{n}</span></span>' for t, n, k in life) + '</div>'
    lc = card("sliders", "Cycle de vie", "148 bases en service", steps, "c12")
    todo = [("HTPL", "Haut-Plateau · Canada", "err", "quarantaine", "position déplacée de 41 cm", "Malik, il y a 2 j"), ("BRSL", "Les Bruyères · France", "warn", "dégradée", "muette depuis 7 h", "automatique, 03:42"),
            ("CTRG", "Côte-Rouge · France", "warn", "dégradée", "muette depuis 11 h", "automatique, hier"), ("XNRD", "Nord-Ouest · Maroc", "err", "quarantaine", "flux hors tunnel VPN obligatoire", "automatique, 4 déc.")]
    rows = [f'<tr><td class="m">{b}</td><td>{l}</td><td>{pill(k, s)}</td><td style="white-space:normal">{w}</td><td>{who}</td><td>{small_btns(btn("Rétablir"), btn("Archiver"))}</td></tr>' for b, l, k, s, w, who in todo]
    tl = table(["Base", "Lieu", "État", "Motif", "Décidé par", ""], rows, 900, lambda b, l, k, s, w, who: prow(f'<span style="font-family:{MONO}">{b}</span> {l}', pill(k, s), f"{w} · {who}"), todo)
    tc = card("warn", "À traiter", "4", tl, "c12")
    hist = card("clock", "Historique", "derniers changements", evrow("03:42", "BRSL : active → dégradée (muette 30 min).", "warn", "automatique") + evrow("hier", "SABL : créée en validation par appairage.", "mut", "Camille")
                + evrow("4 déc.", "XNRD : active → quarantaine (flux hors tunnel).", "err", "automatique") + evrow("3 déc.", "QVNT : en validation → active.", "ok", "Malik"), "c12")
    return wrap("bases", 2, f'{head}<div class="g">{lc}{tc}{hist}</div>')

def appairages():
    head = page_head("Appairages", "Les Stations qui demandent à être reliées au hub. Comparez le code affiché par la Station avec celui de la demande, puis acceptez.", "")
    tabs = ptabs([("Demandes", "3"), ("Validation automatique", ""), ("Décisions des dernières 24 h", "")], 0, "Parties des appairages")
    def req(mp, who, rx, pos, ip, sw, code, kind):
        return (f'<section class="p c4"><div style="display:flex;justify-content:space-between;gap:10px;align-items:center;margin-bottom:12px"><span style="font-family:{DISP};font-size:19px;font-weight:600">{who}</span>{chipc("warn","en attente")}</div>'
                + kv("Base proposée", f"{mp} · {kind}") + kv("Récepteur", rx) + kv("Position approchée", pos) + kv("Adresse", ip) + kv("Logiciel", sw)
                + f'<div style="margin:16px 0 6px;font-size:12.5px;color:{C["mut"]}">Code de la demande</div><div style="font:600 28px {MONO};letter-spacing:.08em">{code}</div>'
                + field("Code lu sur la Station", "", hint="Tapez le code affiché par la Station : il doit être le même.")
                + f'<label style="display:flex;gap:10px;align-items:center;margin-top:10px;font-size:13.5px;color:{C["ink2"]}"><input type="checkbox" checked style="width:18px;height:18px">Créer la base si elle n’existe pas</label>'
                + acts(btn("Accepter", "check", "solid", C["ink"]), btn("Refuser")) + '</section>')
    r = (req("QVNE", "Ferme des Quatre-Vents", "Quectel LC29H", "≈ 1 km · voir la carte", "203.0.113.24", "Station 2.8.3", "K7Q2-9XMP", "base existante")
         + req("SABL", "Les Sablons", "Unicore UM980", "≈ 1 km · voir la carte", "198.51.100.7", "Station 2.8.3", "3HWD-T81C", "nouvelle base")
         + req("GRNG", "La Grange-Basse", "u-blox ZED-F9P", "≈ 1 km · voir la carte", "198.51.100.41", "Station 2.8.1", "P0QZ-6MKA", "nouvelle base"))
    auto = card("sliders", "Validation automatique", "désactivée",
        para("Un « robot » peut accepter sans attendre une <b>nouvelle</b> base qui remplit tous les critères : nom libre, aucune exclusion, position dans la zone autorisée, au plus N bases par jour. Une base existante attend toujours un administrateur.")
        + f'<div style="display:flex;align-items:center;gap:12px">{switch(False, "Validation automatique")}<span style="font-size:14px">Désactivée (réglage conseillé tant que le réseau est petit)</span></div>', "c12")
    return wrap("bases", 3, f'{head}{tabs}<div class="g">{r}{auto}</div>')

def banc():
    head = page_head("Banc", "Plusieurs récepteurs sur une même antenne, comparés côte à côte : flux, satellites, signal, sauts de cycle, latence et écart de position.", "")
    rx = [("QVNT", "Septentrio mosaic-X5", "33/38", "43", "0", "0,31 s", "0,4 cm", "96", "ok"), ("QVNS", "Unicore UM980", "31/34", "44", "2", "0,28 s", "0,9 cm", "93", "ok"), ("QVNE", "Quectel LC29H", "24/29", "38", "17", "0,44 s", "2,7 cm", "78", "warn")]
    rows = [f'<tr><td class="m">{b}</td><td>{m}</td><td class="m">{s}</td><td class="m">{c}</td><td class="m">{sl}</td><td class="m">{lat}</td><td class="m">{e}</td><td>{pill(k, sc)}</td></tr>' for b, m, s, c, sl, lat, e, sc, k in rx]
    t = card("antenna", "Banc de la Ferme des Quatre-Vents", "3 récepteurs, une antenne",
             table(["Base", "Récepteur", "Satellites", "C/N0", "Sauts / h", "Latence", "Écart de position", "Score"], rows, 820, lambda b, m, s, c, sl, lat, e, sc, k: prow(f'<span style="font-family:{MONO}">{b}</span> {m}', pill(k, sc), f"{s} sat. · {c} dB-Hz · écart {e}"), rx), "c12")
    W = 300; o = [f'<svg role="img" aria-label="Positions des trois récepteurs, cercle de 5 cm" viewBox="0 0 {W} {W}" style="width:100%;max-width:320px;display:block;margin:0 auto">',
                  f'<circle cx="150" cy="150" r="140" fill="none" stroke="{C["line"]}" stroke-dasharray="4 4"/><circle cx="150" cy="150" r="70" fill="none" stroke="{C["line"]}"/><path d="M150 4V296M4 150H296" stroke="{C["line"]}"/>']
    for (x, y, col, s) in [(155, 146, C["G"], "c"), (138, 160, C["E"], "d"), (196, 112, C["B"], "s")]:
        o.append(gen.shape({"c": "G", "d": "E", "s": "B"}[s], x, y, 9, col, C["bg"], 1.5))
    o.append(f'<text x="222" y="146" font-family="IBM Plex Mono" font-size="12" fill="{C["mut"]}">2,5 cm</text><text x="222" y="76" font-family="IBM Plex Mono" font-size="12" fill="{C["mut"]}">5 cm</text></svg>')
    tg = card("pin", "Positions en cible", "cercle de 5 cm", "".join(o) + '<div style="display:flex;gap:14px;flex-wrap:wrap;justify-content:center;margin-top:10px;font-size:13px">'
              + "".join(f'<span style="display:inline-flex;gap:6px;align-items:center"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">{gen.shape(s, 0, 0, 5, c_)}</svg>{t_}</span>' for s, c_, t_ in [("G", C["G"], "QVNT"), ("E", C["E"], "QVNS"), ("B", C["B"], "QVNE")]) + '</div>', "c5")
    bc = card("flux", "Satellites suivis par constellation", "", bars([("QVNT · GPS", 12, C["G"]), ("QVNS · GPS", 11, C["G"]), ("QVNE · GPS", 9, C["G"]), ("QVNT · Galileo", 9, C["E"]), ("QVNS · Galileo", 9, C["E"]), ("QVNE · Galileo", 7, C["E"]), ("QVNT · BeiDou", 11, C["B"]), ("QVNS · BeiDou", 10, C["B"]), ("QVNE · BeiDou", 8, C["B"])]), "c7")
    return wrap("bases", 4, f'{head}<div class="g">{t}{tg}{bc}</div>')

def decipede():
    head = page_head("Decipede", "Les stations Decipede (petite carte RP2350 avec un récepteur UM980) : le hub leur sert leur configuration, reçoit leur télémétrie et publie leurs mises à jour.",
                     btn("Créer ou renouveler le jeton de réseau", "retry"))
    net = card("hub", "Réseau Decipede", "", kv("Jeton de réseau", "créé le 20 nov., renouvelé le 1er déc.") + kv("Caster annoncé", "caster.reseau-bocage.example:2101") + kv("Ancien jeton", "valable encore 0 h")
               + note("Au renouvellement, l’ancien jeton reste valable 48 h ; la nouvelle adresse de configuration n’est affichée qu’une fois."), "c5")
    seen = [("dcp-4f21a0", "aujourd’hui 09:12", "il y a 2 min", "198.51.100.88", "14")]
    rows = [f'<tr><td class="m">{i}</td><td>{f}</td><td>{l}</td><td class="m">{ip}</td><td class="m">{h}</td><td><div style="display:flex;gap:8px;align-items:center"><select aria-label="Base à associer" style="height:40px;border-radius:10px;border:1px solid {C["line"]};background:{C["p2"]};color:{C["ink"]};padding:0 10px"><option>MOUL</option></select>{btn("Associer")}</div></td></tr>' for i, f, l, ip, h in seen]
    sc = card("eye", "Stations vues, non associées", "1", table(["Identifiant matériel", "Première vue", "Dernière vue", "Adresse", "Tentatives", "Associer à"], rows, 800, lambda i, f, l, ip, h: prow(f'<span style="font-family:{MONO}">{i}</span>', btn("Associer"), f"vue {l} · {ip} · {h} tentatives"), seen), "c7")
    bs = [("CHPL", "dcp-19be02", "active", "ok", "aujourd’hui 06:00 · référence n° 3"), ("ETNG", "dcp-77c3d9", "active", "ok", "hier 06:00 · référence n° 2")]
    rows = [f'<tr><td class="m">{b}</td><td class="m">{i}</td><td>{pill(k, s)}</td><td>{c}</td><td>{btn("Dissocier")}</td></tr>' for b, i, s, k, c in bs]
    bc = card("antenna", "Bases Decipede", "2", table(["Base", "Identifiant", "État", "Dernière configuration servie", ""], rows, 760, lambda b, i, s, k, c: prow(f'<span style="font-family:{MONO}">{b}</span>', pill(k, s), f"{i} · {c}"), bs), "c12")
    return wrap("bases", 5, f'{head}<div class="g">{net}{sc}{bc}</div>')

# =================================================================== Rovers
ROV = [("rover-0412", "à pied", "SW Maps 2.9", "fixé", "ok", "QVNT", "4 km", "41 s", "1 h 12"), ("tracteur-07", "engin agricole", "AgOpenGPS 6.4", "fixé", "ok", "VBS (virtuel)", "—", "38 s", "3 h 40"),
       ("drone-mapa", "drone", "Emlid Flow 9", "flottant", "warn", "VBS (virtuel)", "—", "2 min 05", "0 h 22"), ("semoir-12", "engin agricole", "Lefebure 3.1", "fixé", "ok", "MOUL", "11 km", "44 s", "5 h 02"),
       ("rover-0388", "véhicule", "Lefebure 3.1", "autonome", "err", "BRSL → repli PRDV", "23 km", "—", "0 h 09"), ("piquet-03", "position fixe", "RTKLIB 2.5", "fixé", "ok", "CHPL", "2 km", "35 s", "11 j")]
FIX = {"ok": "fixé", "warn": "flottant", "err": "autonome"}
def rovers():
    head = page_head("Rovers connectés", "Chaque session est jugée d’après la position que le rover envoie (GGA) : usage, logiciel, qualité de la solution, temps pour fixer, base servie et distance.", "")
    b = band(chipc("ok", "412 rovers connectés"), [("En RTK fixé", "386 · 93,7 %", C["ok"]), ("Flottant", "19", C["warn"]), ("Autonome ou sans GGA", "7", C["err"]), ("Temps médian pour fixer", "42 s", None)])
    rows = [f'<tr><td class="m">{n}</td><td>{u}</td><td>{lg}</td><td>{pill(k, f)}</td><td class="m">{bs}</td><td class="m">{d}</td><td class="m">{tt}</td><td class="m">{du}</td></tr>' for n, u, lg, f, k, bs, d, tt, du in ROV]
    t = card("user", "Sessions de rovers", "6 sur 412", table(["Rover", "Usage", "Logiciel", "Solution", "Base servie", "Distance", "Temps pour fixer", "Durée"], rows, 920,
             lambda n, u, lg, f, k, bs, d, tt, du: prow(f'<span style="font-family:{MONO}">{n}</span>', pill(k, f), f"{u} · {lg} · {bs} · {d}"), ROV) + note("Positions arrondies à 100 m dans les listes et la carte ; 10 m dans le détail, pour l’équipe seulement."), "c12")
    us = card("flux", "Usages", "", bars([("Engin agricole", 188, C["G"]), ("À pied", 96, C["G"]), ("Véhicule", 61, C["G"]), ("Drone", 38, C["G"]), ("Position fixe", 29, C["G"])]), "c6")
    lg = card("chip", "Logiciels les plus vus", "", bars([("AgOpenGPS", 142, C["E"]), ("SW Maps", 77, C["E"]), ("Lefebure NTRIP", 64, C["E"]), ("Emlid Flow", 51, C["E"]), ("Autres", 78, C["E"])]), "c6")
    return wrap("rovers", 0, f'{head}<div class="g">{b}{t}{us}{lg}</div>')

def rovers_svg():
    W = 1000 if D() else 600; lon0, lon1, lat0, lat1 = -5.5, 10, 51.6, 41.2
    kx = W/(lon1-lon0); ky = kx*1.45; H = round((lat0-lat1)*ky); X = lambda lon: (lon-lon0)*kx; Y = lambda lat: (lat0-lat)*ky; k = 1 if D() else 1.5
    o = [f'<svg role="img" aria-label="Carte des rovers en France, positions inventées et arrondies" viewBox="0 0 {W} {H}" style="width:100%;height:auto;display:block"><rect width="{W}" height="{H}" rx="10" fill="{C["p2"]}"/>']
    for poly in (hp.FRANCE, hp.CORSE):
        o.append(f'<path d="M{"L".join(f"{X(x):.1f} {Y(y):.1f}" for x, y in poly)}Z" fill="{C["p"]}" stroke="{C["ink2"]}" stroke-opacity=".5" stroke-width="1.4"/>')
    for x, y in hp.fr_points():
        o.append(f'<circle cx="{X(x):.1f}" cy="{Y(y):.1f}" r="{3*k:.1f}" fill="none" stroke="{C["ink2"]}" stroke-width="1.2"/>')
    r = random.Random(17); m = 0
    while m < 140:
        lon, lat = r.uniform(-4.5, 8), r.uniform(42.6, 51)
        if not world._in(hp.FRANCE, lon, lat): continue
        m += 1; x, y = X(lon), Y(lat); s = 4.2*k
        if m % 23 == 0: o.append(f'<rect class="he" x="{x-s:.1f}" y="{y-s:.1f}" width="{2*s:.1f}" height="{2*s:.1f}" fill="{C["err"]}"/>')
        elif m % 9 == 0: o.append(f'<path d="M{x:.1f} {y-s*1.2:.1f}l{s:.1f} {s*1.9:.1f}h{-2*s:.1f}z" fill="{C["warn"]}"/>')
        else: o.append(f'<path d="M{x:.1f} {y-s:.1f}l{s:.1f} {s:.1f}l{-s:.1f} {s:.1f}l{-s:.1f} {-s:.1f}z" fill="{C["E"]}"/>')
    o.append("</svg>"); return "".join(o)

def rovers_carte():
    head = page_head("Carte des rovers", "Où travaillent les rovers en ce moment. Les positions sont arrondies à 100 m.", "")
    zone = crumb([("Monde", "#"), ("Europe", "#"), ("France", None)])
    def it(svg, t): return f'<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:{C["ink2"]}"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">{svg}</svg>{t}</span>'
    leg = ('<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">' + it(f'<path d="M0 -5l5 5l-5 5l-5 -5z" fill="{C["E"]}"/>', "RTK fixé") + it(f'<path d="M0 -6l5 9h-10z" fill="{C["warn"]}"/>', "Flottant")
           + it(f'<rect x="-5" y="-5" width="10" height="10" class="he" fill="{C["err"]}"/>', "Autonome ou sans GGA") + it(f'<circle r="3.5" fill="none" stroke="{C["ink2"]}" stroke-width="1.3"/>', "Base") + '</div>')
    mp = card("pin", "Rovers · France", "283 en France", rovers_svg() + leg, "c8")
    st = card("flux", "Par zone", "412 en tout", bars([("France", 283, C["E"]), ("Canada", 44, C["E"]), ("Belgique", 31, C["E"]), ("Maroc", 21, C["E"]), ("Suisse", 15, C["E"]), ("Autres", 18, C["E"])])
              + note("Sans Internet côté navigateur, le fond de carte disparaît mais les bases et les rovers restent affichés."), "c4")
    return wrap("rovers", 1, f'{head}{zone}<div class="g">{mp}{st}</div>')

def rovers_mod():
    head = page_head("Modération des rovers", "Les sessions qui posent problème. Vous pouvez couper une session, ou bloquer ou limiter un groupe d’adresses ; tout est inscrit au journal.", "")
    sig = [("GGA figée depuis 2 h", "rover-0577", "198.51.100.0/24", "warn"), ("Sessions multiples (14) avec le même identifiant", "compte demo-flotte", "203.0.113.0/24", "warn"),
           ("Reconnexions répétées (220 en 1 h)", "inconnu", "192.0.2.0/24", "err"), ("Hors couverture (Atlantique)", "bateau-02", "198.51.100.0/24", "warn")]
    rows = [f'<tr><td style="white-space:normal">{pill(k, t)}</td><td class="m">{w}</td><td class="m">{ip}</td><td>{small_btns(btn("Couper"), btn("Limiter"), btn("Bloquer"))}</td></tr>' for t, w, ip, k in sig]
    s = card("warn", "Signalements", "4", table(["Signalement", "Rover ou compte", "Adresses", ""], rows, 880, lambda t, w, ip, k: prow(pill(k, t), "", f"{w} · {ip}"), sig), "c12")
    bl = card("stop", "Adresses bloquées ou limitées", "écrit dans la liste de blocage du caster",
              kv("192.0.2.0/24", "bloqué · 4 déc. · Malik") + kv("203.0.113.64/26", "limité à 2 sessions · 1er déc.") + note("Le blocage le plus large possible est /16 en IPv4 et /32 en IPv6."), "c6")
    j = card("clock", "Journal", "", evrow("10:02", "Session de rover-0577 coupée (GGA figée).", "mut", "Malik") + evrow("4 déc.", "192.0.2.0/24 bloqué (reconnexions en boucle).", "warn", "Malik"), "c6")
    return wrap("rovers", 2, f'{head}<div class="g">{s}{bl}{j}</div>')

def appareils():
    head = page_head("Appareils et applications", "Les rovers reconnus par le hub et les applications de flotte. Chaque appareil a son propre identifiant NTRIP, révocable à tout moment.", btn("Ajouter un appareil", "plus", "solid", C["ink"]))
    dv = [("Tracteur 7 (GAEC des Bruyères)", "rv1.••••a81", "J. Morel", "il y a 3 min", "ok", "actif"), ("Drone de cartographie", "rv1.••••e02", "Lycée agricole (démo)", "hier", "ok", "actif"),
          ("Ancien rover de démo", "rv1.••••77c", "Camille", "2 oct.", "mut", "révoqué")]
    rows = [f'<tr><td>{n}</td><td class="m">{t}</td><td>{o}</td><td class="m">{l}</td><td>{pill(k, s) if k != "mut" else s}</td><td>{btn("Révoquer") if k == "ok" else ""}</td></tr>' for n, t, o, l, k, s in dv]
    d = card("user", "Appareils reconnus", "38", table(["Appareil", "Jeton", "Propriétaire", "Dernière venue", "État", ""], rows, 820, lambda n, t, o, l, k, s: prow(n, pill(k, s) if k != "mut" else s, f"{t} · {o} · {l}"), dv), "c12")
    ap = card("chip", "Applications de flotte", "2", kv("Coopérative des Sablons · suivi de flotte", "ra1.••••3f0 · 24 engins") + kv("Lycée agricole (démo) · travaux pratiques", "ra1.••••b19 · 8 rovers") + note("Une application de flotte voit seulement ses propres rovers."), "c6")
    msg = card("bell", "Message aux rovers", "affiché dans les applications compatibles",
               f'<div class="fd"><label for="msgr">Message</label><input id="msgr" value="Maintenance du caster dimanche 13 déc. de 06:00 à 06:15."></div>' + acts(btn("Publier le message", "check", "solid", C["ink"]), btn("Retirer")), "c6")
    return wrap("rovers", 3, f'{head}<div class="g">{d}{ap}{msg}</div>')

# =================================================================== Alertes
def alertes():
    head = page_head("Alertes", "Une alerte par problème ; elle se ferme seule quand la condition disparaît. Vous pouvez l’acquitter pour dire qu’elle est prise en main.", btn("Réglages des notifications", "sliders"))
    f = chips([("En cours", "5", True), ("Acquittées", "2", False), ("Résolues, 7 jours", "31", False)])
    al = [("err", "Base muette", "base:silent:BRSL", "Les Bruyères · depuis 03:12", "courriel, Telegram"), ("err", "Base muette", "base:silent:CTRG", "Côte-Rouge · depuis hier 22:40", "courriel"),
          ("warn", "Position décalée", "qc:position:HTPL", "Haut-Plateau · 41 cm", "courriel"), ("warn", "Latence élevée", "qc:latency:PRDV", "Pré-du-Val · 1,9 s", "—"), ("warn", "Disque à 81 %", "server:disk", "serveur du hub", "courriel")]
    body = "".join(f'<div style="display:flex;gap:12px;align-items:flex-start;padding:14px 0;border-top:1px solid {C["line"]};flex-wrap:wrap"><span style="color:{C[k]};display:flex;padding-top:2px">{ico("stop" if k == "err" else "warn", 18, C[k], 2)}</span>'
                   f'<div style="flex:1 1 260px;min-width:0;display:flex;flex-direction:column;gap:3px"><span style="font-weight:600;font-size:14.5px">{t} <span style="font-family:{MONO};font-size:12px;font-weight:400;color:{C["mut"]}">{key}</span></span>'
                   f'<span style="font-size:13.5px;color:{C["ink2"]}">{w}</span><span style="font-size:12px;color:{C["mut"]}">Prévenu par : {n}</span></div>{btn("Acquitter")}</div>' for k, t, key, w, n in al)
    a_ = card("bell", "En cours", "5", body, "c8")
    ch = card("sliders", "Canaux de notification", "", kv("Courriel", "alertes@reseau-bocage.example", C["ok"]) + kv("Telegram", "groupe « Opérateurs »", C["ok"]) + kv("Webhook", "non réglé")
              + note("Les messages des alertes restent en français, quelle que soit la langue de la page."), "c4")
    return wrap("alertes", 0, f'{head}{f}<div class="g">{a_}{ch}</div>')

def rapports():
    head = page_head("Rapports d’erreur", "Les rapports envoyés par les Stations, les rovers, les applications et le hub lui-même. Ils arrivent expurgés (sans mots de passe ni positions exactes) et regroupés.", "")
    rp = [("Station 2.8.1 : récepteur muet après mise à jour", "Stations", "6", "4 déc.", "warn"), ("Application de flotte : jeton refusé", "Applications", "3", "hier", "warn"),
          ("Hub : délai dépassé en lisant une sourcetable", "Hub", "1", "10:04", "mut"), ("Rover : GGA mal formée (logiciel ancien)", "Rovers", "27", "aujourd’hui", "mut")]
    rows = [f'<tr><td style="white-space:normal;color:{C["ink"]}">{t}</td><td>{s}</td><td class="m">{n}</td><td class="m">{d}</td><td>{btn("Ouvrir")}</td></tr>' for t, s, n, d, k in rp]
    r = card("box", "Groupes de rapports", "4", table(["Rapport", "Origine", "Nombre", "Dernier", ""], rows, 760, lambda t, s, n, d, k: prow(t, f'<span style="font-family:{MONO}">{n}</span>', f"{s} · {d}"), rp), "c12")
    return wrap("alertes", 1, f'{head}<div class="g">{r}</div>')

def agents():
    head = page_head("Agents IA", "Les agents qui surveillent le réseau. Ils proposent ; une personne décide. L’agent réseau interne n’utilise aucune IA extérieure.", "")
    fl = card("cast", "Agent réseau interne", "à chaque passage",
              para("Il rapproche les verdicts des bases et les diagnostics des Stations. Quand un même problème touche au moins 2 bases et 30 % des bases suivies, c’est un <b>mode commun</b> : cause extérieure (constellation, ionosphère, caster central…). Alors aucune action automatique.")
              + check("ok", "Aujourd’hui", "Aucun mode commun. Les 2 bases muettes ont des causes locales différentes.") + check("warn", "Hier 14:10", "Mode commun « signal faible » sur 41 bases pendant 18 min : orage géomagnétique, aucune base rétrogradée."), "c7")
    ia = card("chip", "Comptes IA", "1",
              kv("Agent de veille", "propose · ne décide pas") + kv("Propositions en attente", "2", C["warn"]) + kv("Acceptées cette semaine", "5") + kv("Refusées cette semaine", "1")
              + acts(f'<a href="{hub.fname("Comptes")}" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;border:1px solid {C["line"]};color:{C["ink"]};font-weight:600;font-size:14px">{ico("arrow",16,"currentColor",2)}Relire les propositions</a>'), "c5")
    return wrap("alertes", 2, f'{head}<div class="g">{fl}{ia}</div>')

# =================================================================== Statistiques
def stats():
    head = page_head("Statistiques", "Trafic, disponibilité, rovers et flux du réseau, sur la période choisie.", btn("Exporter en CSV", "down"))
    per = chips([("24 heures", "", False), ("7 jours", "", False), ("30 jours", "", True), ("12 mois", "", False)])
    k = (f'<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px">' + kpi("Disponibilité du réseau", "99,71", "%", "30 jours") + kpi("Rovers différents", "1 284", "", "30 jours")
         + kpi("Heures de corrections servies", "61 200", "h", "30 jours") + kpi("Données sorties", "2,4", "To", "30 jours") + '</div></section>')
    n = 30
    rv = line_chart([("Rovers par jour, au plus fort", [300 + 120*math.sin(i/4.5) + (60 if i % 7 in (1, 2, 3) else 0) for i in range(n)], C["E"], "")], 0, 600, 190, labels=("7 nov.", "14 nov.", "21 nov.", "28 nov.", "6 déc."), ylab=("600", "300", "0"), aria="Rovers au plus fort de chaque jour sur 30 jours")
    c1 = card("user", "Rovers", "pic de chaque jour", rv, "c7")
    dp = card("check", "Disponibilité par pays", "30 jours", bars([("France", 99.78, C["ok"]), ("Belgique", 99.91, C["ok"]), ("Canada", 99.12, C["ok"]), ("Sénégal", 97.4, C["warn"]), ("Brésil", 98.6, C["ok"])], unit=" %"), "c5")
    msg = card("cast", "Messages RTCM du réseau", "part du débit", bars([("MSM7 GPS (1077)", 27, C["G"]), ("MSM7 Galileo (1097)", 22, C["E"]), ("MSM7 BeiDou (1127)", 24, C["B"]), ("MSM7 GLONASS (1087)", 18, C["R"]), ("Position et antenne (1005, 1033)", 2, C["ink2"]), ("Éphémérides", 7, C["ink2"])], unit=" %"), "c12")
    return wrap("stats", 0, f'{head}{per}<div class="g">{k}{c1}{dp}{msg}</div>')

# =================================================================== Réseau
def flux():
    head = page_head("Flux de corrections", "Tous les flux que le réseau sert aux rovers, d’où ils viennent et qui les utilise : bases réelles, station virtuelle, corrections satellites combinées et régionales.", "")
    def tile(icon, title, mpn, what, n, k, state, href):
        return (f'<a href="{href}" class="p c3" style="display:flex;flex-direction:column;gap:10px;color:{C["ink"]}"><span style="display:flex;align-items:center;gap:10px;color:{C["mut"]}">{ico(icon,18)}<span style="font-family:{DISP};font-size:17px;font-weight:600;color:{C["ink"]}">{title}</span></span>'
                f'<span style="font-family:{MONO};font-size:14px">{mpn}</span><span style="font-size:13.5px;line-height:1.5;color:{C["ink2"]};flex:1">{what}</span>'
                f'<span style="display:flex;justify-content:space-between;gap:10px;align-items:center">{pill(k, state)}<span style="font-family:{MONO};font-size:13px">{n}</span></span></a>')
    tiles = (tile("antenna", "Bases réelles", "139 points de montage", "Le rover choisit une base et reçoit ses mesures (RTK classique). Le plus simple, jusqu’à 20–30 km.", "303 rovers", "ok", "139 diffusent", hub.fname("Bases"))
             + tile("hub", "Station virtuelle", "VBS", "Une base calculée près du rover à partir des voisines. Repli sur la base la plus proche si besoin.", "86 rovers", "ok", "74 en virtuel", hub.fname("Vbs"))
             + tile("cast", "SSR combiné", "SSRA00RTK0", "Orbites, horloges et biais de plusieurs fournisseurs, combinés. Pour le PPP des rovers et le contrôle des bases.", "23 rovers · 41 bases", "ok", "publié", hub.fname("Ssr"))
             + tile("chip", "SSR régional (Ginan)", "GINAN0", "Horloges et biais calculés à partir de nos bases. Observateur : comparé au combiné, pas encore mêlé.", "0 rover", "warn", "en essai", hub.fname("Ginan")))
    W = 1000; H = 300
    nodes = [("Bases", 90, 70), ("Fournisseurs SSR", 90, 230), ("Caster", 500, 70), ("Service VBS", 500, 150), ("Combinaison SSR", 500, 230), ("Ginan", 300, 290), ("Rovers", 900, 150)]
    P = {n: (x, y) for n, x, y in nodes}
    edges = [("Bases", "Caster"), ("Bases", "Service VBS"), ("Bases", "Ginan"), ("Fournisseurs SSR", "Combinaison SSR"), ("Ginan", "Combinaison SSR"), ("Caster", "Rovers"), ("Service VBS", "Rovers"), ("Combinaison SSR", "Rovers")]
    o = [f'<svg role="img" aria-label="Schéma : les bases et les fournisseurs SSR alimentent le caster, le service VBS, Ginan et la combinaison, qui servent les rovers" viewBox="0 0 {W} {H+20}" style="width:100%;height:auto;display:block">']
    for s, e in edges:
        (x1, y1), (x2, y2) = P[s], P[e]; dash = ' stroke-dasharray="6 5"' if s == "Ginan" else ""
        o.append(f'<path d="M{x1+70} {y1}C{(x1+x2)/2+30} {y1} {(x1+x2)/2-30} {y2} {x2-70} {y2}" fill="none" stroke="{C["ink2"]}" stroke-opacity=".6" stroke-width="2"{dash}/>')
    for n, x, y in nodes:
        o.append(f'<rect x="{x-70}" y="{y-20}" width="140" height="40" rx="10" fill="{C["p2"]}" stroke="{C["line"]}"/><text x="{x}" y="{y+5}" text-anchor="middle" font-family="IBM Plex Sans" font-size="14" font-weight="600" fill="{C["ink"]}">{n}</text>')
    o.append("</svg>")
    sch = card("flux", "D’où viennent les corrections", "le trait pointillé : en essai", "".join(o) if D() else "".join(f'<div style="padding:8px 0;border-top:1px solid {C["line"]};font-size:13.5px">{s} → {e}</div>' for s, e in edges), "c12")
    return wrap("reseau", 1, f'{head}<div class="g">{tiles}{sch}</div>')

def sessions():
    head = page_head("Sessions", "Les connexions ouvertes sur le caster en ce moment, et l’historique : rovers, sources (bases) et abonnements internes du hub.", "")
    f = chips([("Toutes", "577", True), ("Rovers", "412", False), ("Sources", "139", False), ("Internes", "26", False)])
    ss = [("rover", "rover-0412", "QVNT", "203.0.113.24", "1 h 12", "4,1 Mo"), ("source", "QVNT", "—", "203.0.113.24", "7 h 11", "212 Mo"), ("interne", "gnss-qc", "QVNS", "local", "3 j", "1,4 Go"),
          ("rover", "tracteur-07", "VBS", "198.51.100.12", "3 h 40", "12 Mo"), ("rover", "drone-mapa", "VBS", "198.51.100.90", "0 h 22", "1,3 Mo"), ("interne", "ppp", "SSRA00RTK0", "local", "3 j", "880 Mo")]
    rows = [f'<tr><td>{ty}</td><td class="m">{n}</td><td class="m">{m}</td><td class="m">{ip}</td><td class="m">{d}</td><td class="m">{v}</td><td>{btn("Couper") if ty != "interne" else ""}</td></tr>' for ty, n, m, ip, d, v in ss]
    t = card("cast", "Sessions ouvertes", "6 sur 577", table(["Type", "Nom", "Point de montage", "Adresse", "Durée", "Volume", ""], rows, 820, lambda ty, n, m, ip, d, v: prow(f'<span style="font-family:{MONO}">{n}</span>', f'<span style="font-size:12.5px;color:{C["mut"]}">{ty}</span>', f"{m} · {d} · {v}"), ss), "c12")
    return wrap("reseau", 2, f'{head}{f}<div class="g">{t}</div>')

def transformations():
    head = page_head("Transformations", "Un relais qui reprend le flux d’une base et le transforme avant de le republier sous un autre nom (…_C) : position de référence réécrite, messages filtrés ou espacés.", btn("Nouvelle transformation", "plus", "solid", C["ink"]))
    tr_ = [("BSFR → BSFR_C", "réécrit la position (1005/1006) avec la référence validée", "ok", "en marche"), ("CHPL → CHPL_C", "garde MSM7 GPS et Galileo, éphémérides toutes les 60 s", "ok", "en marche"),
           ("XPRX → XPRX_C", "base proxy : position annoncée fausse de 0,9 m, réécrite", "warn", "source muette")]
    rows = [f'<tr><td class="m">{n}</td><td style="white-space:normal">{w}</td><td>{pill(k, s)}</td><td>{small_btns(btn("Modifier"), btn("Arrêter"))}</td></tr>' for n, w, k, s in tr_]
    t = card("retry", "Transformations", "3", table(["Flux", "Ce qu’elle fait", "État", ""], rows, 800, lambda n, w, k, s: prow(f'<span style="font-family:{MONO}">{n}</span>', pill(k, s), w), tr_), "c12")
    ed = card("sliders", "Modifier BSFR → BSFR_C", "",
              f'<div class="fg fg3">{field("Source", "BSFR")}{field("Publié sous", "BSFR_C")}{field("Position diffusée", "Référence validée du hub", "select", opts=["Référence validée du hub", "Celle de la base (inchangée)"])}</div>'
              + f'<div style="margin-top:14px;display:flex;flex-direction:column;gap:10px">' + "".join(f'<div style="display:flex;align-items:center;gap:12px">{switch(on, t_)}<span style="font-size:14px">{t_}</span></div>' for t_, on in [("Garder les messages MSM7", True), ("Garder GLONASS", False), ("Espacer les éphémérides (60 s)", True)]) + '</div>'
              + acts(btn("Enregistrer", "check", "solid", C["ink"]), btn("Annuler")), "c12")
    return wrap("reseau", 3, f'{head}<div class="g">{t}{ed}</div>')

# =================================================================== Système
def serveur():
    head = page_head("Serveur", "La machine du hub : matériel, système, charge sur 24 heures. Les mises à jour, le nettoyage et le redémarrage sont demandés ici et faits par la machine.", btn("Redémarrer…", "retry"))
    k = (f'<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px">' + kpi("Processeur", "23", "%", "8 cœurs") + kpi("Mémoire", "41", "%", "13 Go sur 32")
         + kpi("Disque", "81", "%", "1,6 To sur 2", C["warn"]) + kpi("Température", "54", "°C", "boîtier ventilé") + kpi("Allumé depuis", "41", "jours", "dernier redémarrage 26 oct.") + '</div></section>')
    n = 288
    ch = card("flux", "Charge sur 24 heures", "", line_chart([("Processeur %", walk(31, n, 25, 8, 3), C["G"], ""), ("Mémoire %", walk(32, n, 41, 1, .4), C["E"], "6 4")], 0, 100, 180, ylab=("100", "50", "0"), aria="Processeur et mémoire sur 24 heures"), "c7")
    sg = card("check", "Suggestions", "", check("warn", "Le disque se remplit", "Les enregistrements bruts, gardés selon le réglage de conservation (182 jours par défaut), prennent 1,4 To et grossissent de 12 Go par jour : environ 30 jours de marge. Raccourcir la conservation, ou ajouter un disque.") + check("ok", "Mémoire", "Assez de marge pour Ginan et le caster.") + acts(btn("Nettoyer les fichiers temporaires")), "c5")
    sy = card("chip", "Système", "", kv("Machine", "serveur x86 · 8 cœurs") + kv("Système", "Debian 13") + kv("Hub", "version 3.4.0") + kv("Caster", "version 1.9.2") + kv("Heure", "synchronisée (NTP)"), "c12")
    return wrap("systeme", 0, f'{head}<div class="g">{k}{ch}{sg}{sy}</div>')

def maj():
    head = page_head("Mises à jour", "Les versions proposées pour le hub et pour les Stations du réseau. Le hub propose ; chaque propriétaire installe sur sa Station quand il le veut.", "")
    h = card("down", "Hub", "1 disponible", f'<div style="display:flex;flex-direction:column;gap:4px;margin-bottom:12px"><span style="font-size:15px;font-weight:600">Hub 3.5.0</span><span style="font-size:13.5px;color:{C["ink2"]};line-height:1.5">Installée : 3.4.0. Page des alertes plus rapide, correctif de sécurité de l’appairage.</span></div>'
             + kv("Coupure prévue", "environ 20 s, rovers reconnectés seuls") + acts(btn("Installer cette nuit à 03:30", "clock", "solid", C["ink"]), btn("Notes de version")), "c5")
    st = [("Station 2.9.0", "61 Stations", "18 à jour · 39 proposées · 4 refusées"), ("Station 2.8.3", "—", "version précédente, encore 39 Stations")]
    sc = card("antenna", "Stations du réseau", "", bars([("À jour (2.9.0)", 18, C["ok"]), ("Proposée, pas encore installée", 39, C["warn"]), ("Refusée par le propriétaire", 4, C["mut"])])
              + note("Les micrologiciels des récepteurs ne sont jamais installés d’office : le propriétaire décide, depuis sa Station.") + acts(btn("Proposer 2.9.0 aux 39 Stations", "arrow")), "c7")
    return wrap("systeme", 2, f'{head}<div class="g">{h}{sc}</div>')

def casters_publics():
    head = page_head("Casters publics", "Les adresses publiques sous lesquelles le réseau sert ses corrections, chacune avec ses bases. Une demande de mise en service n’est pas une mise en service : l’état observé est montré à part.", btn("Ajouter un caster", "plus", "solid", C["ink"]))
    cp = [("caster.reseau-bocage.example", "2101", "443", "148", "en service", "ok", "en service"), ("ntrip.lycee-demo.example", "2102", "443", "8", "en service", "warn", "en attente du certificat"),
          ("essais.reseau-bocage.example", "2103", "—", "3", "suspendu", "mut", "suspendu")]
    rows = [f'<tr><td class="m">{d}</td><td class="m">{p}</td><td class="m">{t}</td><td class="m">{n}</td><td>{dem}</td><td>{pill(k, obs) if k != "mut" else obs}</td><td>{btn("Bases")}</td></tr>' for d, p, t, n, dem, k, obs in cp]
    c = card("cast", "Casters", "3 sur 64 possibles", table(["Domaine", "Port clair", "Port TLS", "Bases", "Demandé", "Observé", ""], rows, 820, lambda d, p, t, n, dem, k, obs: prow(f'<span style="font-family:{MONO}">{d}</span>', pill(k, obs) if k != "mut" else obs, f"ports {p} · {t} · {n} bases"), cp)
             + note("Plusieurs casters peuvent partager le port TLS 443 ; un port clair ne se partage pas. Une base peut appartenir à plusieurs casters."), "c12")
    return wrap("systeme", 3, f'{head}<div class="g">{c}</div>')

def ressources():
    head = page_head("Ressources", "Ce que la machine du hub peut donner, ce que chaque service consomme, et le budget réservé à Ginan. Une valeur inconnue est écrite « inconnue », jamais 0.", "")
    sv = [("Caster", 6, C["G"]), ("Back-office et base de données", 9, C["G"]), ("Contrôle qualité (gnss-qc)", 11, C["G"]), ("PPP des bases", 14, C["G"]), ("Ginan", 31, C["E"]), ("Service VBS", 7, C["G"])]
    u = card("chip", "Mémoire par service", "% de 32 Go", bars(sv, unit=" %"), "c7")
    bd = card("sliders", "Budget de Ginan", "souhaité",
              f'<div class="fg fg2">{field("Cœurs", "5 sur 8", hint="Au moins 1 cœur reste au hub et au caster.")}{field("Mémoire", "14 Go", hint="Au moins 2 Go restent au hub et au caster.")}</div>'
              + note("L’enregistrement demande la double vérification et une confirmation. L’application au seul conteneur Ginan est un bouton à part.") + acts(btn("Enregistrer le budget", "check", "solid", C["ink"]), btn("Appliquer au seul conteneur Ginan")), "c5")
    return wrap("systeme", 4, f'{head}<div class="g">{u}{bd}</div>')

def disques():
    head = page_head("Disques et déplacement des données", "Les disques de la machine du hub et leur santé. Les données importantes ne devraient pas rester sur une carte SD : on peut les déplacer vers un SSD.", "")
    dk = [("Carte SD 64 Go", "système seulement", "38 %", "ok", "bonne", "—"), ("SSD 2 To (NVMe)", "données du hub et enregistrements", "81 %", "warn", "bonne", "alerte à 90 %, critique à 95 %"), ("Disque USB 4 To", "type inconnu", "12 %", "mut", "inconnue", "pas un SSD confirmé")]
    rows = [f'<tr><td>{n}</td><td>{u}</td><td class="m">{p}</td><td>{pill(k, h) if k != "mut" else h}</td><td style="white-space:normal">{w}</td></tr>' for n, u, p, k, h, w in dk]
    d = card("disk", "Disques", "3", table(["Disque", "Usage", "Rempli", "Santé (SMART)", "Remarque"], rows, 800, lambda n, u, p, k, h, w: prow(n, f'<span style="font-family:{MONO}">{p}</span>', f"{u} · santé {h}"), dk), "c12")
    mv = card("retry", "Déplacer les données vers un autre disque", "",
              para("Les enregistrements bruts occupent 1,4 To sur le SSD. Vous pouvez les déplacer vers le disque USB de 4 To. Le caster continue pendant le déplacement.")
              + check("warn", "Le disque USB n’est pas un SSD confirmé", "Il convient pour les archives, pas pour la base de données.") + acts(btn("Préparer le déplacement des archives", "arrow")), "c12")
    return wrap("systeme", 5, f'{head}<div class="g">{d}{mv}</div>')

PAGES = [("Signal", "Bases › Signal des bases", signal), ("Bases-moderation", "Bases › Modération", bases_mod), ("Appairages", "Bases › Appairages", appairages), ("Banc", "Bases › Banc", banc),
         ("Decipede", "Bases › Decipede", decipede), ("Rovers", "Rovers › Connectés", rovers), ("Rovers-carte", "Rovers › Carte", rovers_carte), ("Rovers-moderation", "Rovers › Modération", rovers_mod),
         ("Appareils", "Rovers › Appareils et applications", appareils), ("Alertes", "Alertes › Alertes", alertes), ("Rapports", "Alertes › Rapports", rapports), ("Agents", "Alertes › Agents IA", agents),
         ("Statistiques", "Statistiques", stats), ("Flux", "Réseau › Flux de corrections", flux), ("Sessions", "Réseau › Sessions", sessions), ("Transformations", "Réseau › Transformations", transformations),
         ("Serveur", "Système › Serveur", serveur), ("Mises-a-jour", "Système › Mises à jour", maj), ("Casters-publics", "Système › Casters publics", casters_publics),
         ("Ressources", "Système › Ressources", ressources), ("Disques", "Système › Déplacement SSD", disques)]
