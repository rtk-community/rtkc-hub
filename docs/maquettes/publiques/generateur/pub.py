#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Maquettes des pages publiques du hub, style « Vigie » (ligne C1 de docs/design/revue-details.md).

Usage : python3 pub.py DOSSIER   (d'habitude : python3 pub.py ..)

Règles propres aux pages publiques, reprises du vrai code (c/rtkc-hub/src/publiques.h) :
  - HTML et CSS seulement, AUCUN script : le thème suit le réglage de l'appareil (clair par défaut,
    sombre si l'appareil le demande) et la langue se change par un lien ;
  - aucune donnée personnelle : ni compte, ni adresse, ni propriétaire ; positions arrondies ;
  - une valeur absente s'écrit « non renseigné », rien n'est inventé.
Toutes les valeurs sont fictives. Le style, la structure et les couleurs sont ceux des maquettes Vigie.
"""
import os, sys, html as _html
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "..", "station-accueil", "vigie", "generateur"))
sys.path.insert(0, os.path.join(here, "..", "..", "hub", "generateur"))
import gen, pages, subpages, hub_pages
from gen import C, ico, MONO, DISP, a
from subpages import tbl
from hub_pages import pill

OUT = sys.argv[1]
POL = "../station-accueil/vigie/polices/"
LANG = "fr"
def L(fr, en): return fr if LANG == "fr" else en
def fn(stem, lang=None): return f"{stem}.html" if (lang or LANG) == "fr" else f"{stem}.en.html"

# ------------------------------------------------------------------ feuille de style
FACES = "".join(f'@font-face{{font-family:"{fam}";src:url("{POL}{f}") format("truetype");font-weight:{w};{x}font-display:swap}}\n' for fam, f, w, x in [
    ("Bricolage Grotesque", "BricolageGrotesque-variable.ttf", "200 800", "font-stretch:75% 100%;"),
    ("IBM Plex Sans", "IBMPlexSans-variable.ttf", "100 700", "font-stretch:85% 100%;"),
    ("IBM Plex Mono", "IBMPlexMono-Regular.ttf", "400", ""), ("IBM Plex Mono", "IBMPlexMono-Medium.ttf", "500", ""), ("IBM Plex Mono", "IBMPlexMono-SemiBold.ttf", "600", "")])
V = lambda P: ";".join(f"--{k}:{v}" for k, v in P.items())
CSS = FACES + gen.CSS + f"""
/* Pages publiques : pas de script. Clair par défaut ; sombre si l'appareil le demande. */
.app{{{V({**gen.NEU_LIGHT, **gen.PAL_LIGHT, **gen.INK_LIGHT})}}}
@media (prefers-color-scheme:dark){{.app{{{V({**gen.NEU_DARK, **gen.PAL_STD, **gen.INK_SAME})}}}}}
.app :focus-visible{{outline:2px solid var(--G)!important;outline-offset:2px}}
.app{{overflow-wrap:break-word}}
.skip{{position:absolute;left:-9999px}}.skip:focus{{left:12px;top:12px;z-index:50;padding:10px 14px;border-radius:10px;background:var(--ink);color:var(--bg)}}
.pnav{{display:flex;gap:2px;overflow-x:auto;padding:0 8px;scrollbar-width:thin}}
.pnav a{{flex:none;display:flex;align-items:center;min-height:48px;padding:0 12px;font-size:14px;font-weight:500;color:var(--mut);border-bottom:2px solid transparent}}
.pnav a[aria-current]{{color:var(--ink);border-bottom-color:var(--ink)}}
.lang{{display:inline-flex;align-items:center;min-height:44px;padding:0 14px;border-radius:12px;background:var(--p2);border:1px solid var(--line);color:var(--ink);font-weight:500;font-size:14px}}
.txt{{max-width:72ch}}.txt h2{{font-family:'Bricolage Grotesque',sans-serif;font-size:20px;margin:26px 0 8px}}.txt p,.txt li{{font-size:15px;line-height:1.6;color:var(--ink2)}}
.kp{{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px}}
.tbl td{{white-space:normal}}
.pf{{display:flex;flex-direction:column;gap:6px;font-size:12.5px;color:var(--mut);text-align:center;padding-top:6px}}
.pf a{{text-decoration:underline;text-underline-offset:3px}}
.rbtn{{display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:48px;padding:0 18px;border-radius:12px;font:600 15px 'IBM Plex Sans',sans-serif;border:1px solid var(--line);background:transparent;color:var(--ink);cursor:pointer}}
.rbtn.go{{background:var(--ink);color:var(--bg);border-color:var(--ink)}}
@container (min-width:900px){{.pnav{{padding:0 28px}}.kp{{grid-template-columns:repeat(4,minmax(0,1fr))}}}}
"""

NAV = [("etat", "État", "Status"), ("couverture", "Couverture", "Coverage"), ("recepteurs", "Récepteurs compatibles", "Compatible receivers"),
       ("bilan", "Bilan", "Yearly report"), ("rover", "Application Rover", "Rover app"), ("aide", "Aide", "Help"), ("vie-privee", "Vie privée", "Privacy")]

def page(stem, title, inner):
    mark = (f'<svg role="img" aria-label="RTK Community" width="38" height="38" viewBox="0 0 36 36" style="flex:none"><rect width="36" height="36" rx="10" style="fill:var(--ink)"/>'
            f'<circle cx="18" cy="21" r="3" style="fill:var(--bg)"/><path d="M11 21a7 7 0 0 1 14 0M6.5 21a11.5 11.5 0 0 1 23 0" fill="none" style="stroke:var(--bg)" stroke-width="2.4" stroke-linecap="round"/></svg>')
    nav = "".join(f'<a href="{fn(s)}"{" aria-current=\"page\"" if s == stem else ""}>{L(f, e)}</a>' for s, f, e in NAV)
    other = "en" if LANG == "fr" else "fr"
    body = f'''<div class="app">
<a class="skip" href="#contenu">{L("Aller au contenu", "Skip to content")}</a>
<header class="top"><div class="wrap"><div class="bar">
{mark}
<div style="flex:1 1 0;min-width:0"><div style="font-size:11px;font-weight:600;letter-spacing:.14em;text-transform:uppercase;color:{C["mut"]}">{L("Réseau RTK ouvert", "Open RTK network")}</div>
<div class="nm" style="font-family:{DISP};font-weight:600;letter-spacing:-.01em">Réseau Bocage</div></div>
<a class="lang" href="{fn(stem, other)}" hreflang="{other}" lang="{other}">{L("English", "Français")}</a>
</div>
<nav class="pnav" aria-label="{L("Pages publiques", "Public pages")}">{nav}</nav></div></header>
<main class="main wrap" id="contenu">
{inner}
<footer class="pf"><span>{L("Relevé du 8 déc. 2026 à 10:29. Cette page ne montre aucune donnée personnelle.", "Reading of 8 Dec 2026 at 10:29. This page shows no personal data.")}</span>
<span><a href="{fn("vie-privee")}">{L("Vie privée", "Privacy")}</a> · <a href="#">{L("Mentions légales", "Legal notice")}</a> · <a href="#">{L("Espace des opérateurs", "Operator sign-in")}</a></span>
<span>{L("Maquette : toutes les valeurs sont fictives.", "Mock-up: all values are made up.")}</span></footer>
</main></div>'''
    body = gen.inks(gen.svgvars(body))
    return ("<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n"
            f"<!-- Maquette des pages publiques, page « {stem} ». Fichier produit par le générateur : ne pas modifier à la main. -->\n"
            f'<html lang="{LANG}">\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width,initial-scale=1">\n'
            f'<meta name="color-scheme" content="light dark">\n<title>{_html.escape(title)} — Réseau Bocage</title>\n<link rel="stylesheet" href="publiques.css">\n</head>\n<body>\n' + body + "\n</body>\n</html>\n")

def head(title, text, right=""): return pages.page_head(title, text, right)
def card(icon, title, meta, body, cls=""): return pages.card(icon, title, meta, body, cls)
def chip(kind, text): return gen.chipc(kind, text)
def kpi(label, val, unit, sub=""):
    return (f'<div style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:{C["p2"]};min-width:0"><span style="font-size:12.5px;color:{C["mut"]}">{label}</span>'
            f'<div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap"><span class="kpi" style="font-family:{MONO};font-weight:500;letter-spacing:-.02em;line-height:1">{val}</span>'
            f'<span style="font-size:13px;color:{C["ink2"]}">{unit}</span></div><span style="font-size:12px;color:{C["mut"]}">{sub}</span></div>')
def cap(t): return f'<caption style="position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%)">{t}</caption>'
def table(caption, heads, rows, minw=520):
    # la zone qui défile de côté au téléphone est atteignable au clavier et porte le nom du tableau (E3)
    return (tbl(heads, rows, minw).replace('<div class="tbl">', f'<div class="tbl" tabindex="0" role="region" aria-label="{caption}">', 1)
            .replace("<thead>", cap(caption) + "<thead>", 1).replace("<th>", '<th scope="col">'))
def para(t): return f'<p style="margin:0 0 12px;font-size:14.5px;line-height:1.6;color:{C["ink2"]};max-width:70ch">{t}</p>'

# ------------------------------------------------------------------ /etat
def etat():
    S = {"ok": L("en service", "in service"), "warn": L("dégradé", "degraded"), "err": L("en panne", "down"), "mut": L("inconnu", "unknown")}
    sv = [(L("Corrections RTK (caster)", "RTK corrections (caster)"), "ok", ""), (L("Inscription des bases", "Base registration"), "ok", ""),
          (L("Station virtuelle (VBS)", "Virtual station (VBS)"), "warn", L("plus lente que d’habitude depuis 09:40", "slower than usual since 09:40")),
          (L("Application Rover", "Rover app"), "ok", ""), (L("Courriels du réseau", "Network e-mails"), "mut", L("pas de mesure pour le moment", "no measurement for now"))]
    rows = [f'<tr><td>{n}</td><td>{pill(k, S[k]) if k != "mut" else S[k]}</td><td>{note}</td></tr>' for n, k, note in sv]
    hero = (f'<section class="p" style="border-color:{a(C["warn"], 40)}"><div style="display:flex;flex-direction:column;gap:14px">'
            f'<div style="display:flex;align-items:center;gap:10px;flex-wrap:wrap">{chip("warn", L("1 service dégradé", "1 service degraded"))}<span style="font-family:{MONO};font-size:12px;color:{C["mut"]}">{L("relevé à 10:29", "reading at 10:29")}</span></div>'
            f'<h1 class="h1" style="margin:0;font-family:{DISP};font-weight:600;line-height:1.05;letter-spacing:-.02em;text-wrap:balance">{L("Le réseau diffuse ses corrections.", "The network is broadcasting corrections.")}</h1>'
            f'<p style="margin:0;font-size:16px;line-height:1.55;color:{C["ink2"]};max-width:56ch">{L("139 stations sur 148 sont en ligne. La station virtuelle répond plus lentement que d’habitude ; les bases, elles, ne sont pas touchées.", "139 of 148 stations are online. The virtual station answers more slowly than usual; the bases themselves are not affected.")}</p></div></section>')
    services = card("check", L("Services", "Services"), "5", table(L("État de chaque service", "Status of each service"), [L("Service", "Service"), L("État", "Status"), L("Remarque", "Note")], rows))
    st = card("antenna", L("Stations en ligne", "Stations online"), "", f'<div class="kp">{kpi(L("En ligne", "Online"), "139", L("sur 148", "of 148"))}{kpi(L("Hors ligne", "Offline"), "9", "", L("dont 2 depuis plus de 7 h", "2 of them for over 7 h"))}</div>'
              + f'<p style="margin:14px 0 0;font-size:13px;color:{C["mut"]}">{L("Les stations sont seulement comptées ici. Celles dont le propriétaire a donné son accord sont nommées sur la page Couverture.", "Stations are only counted here. Those whose owner agreed are named on the Coverage page.")}</p>')
    vide = card("clock", L("Quand il n’y a rien à montrer", "When there is nothing to show"), L("gabarit", "template"),
                f'<p style="margin:0;font-size:14.5px;color:{C["ink2"]}">{L("Aucun service n’est suivi pour le moment.", "No service is monitored for now.")}</p>')
    return page("etat", L("État du réseau", "Network status"), hero + services + st + vide)

# ------------------------------------------------------------------ /couverture
ST = [("QVNT", 47.22, -1.55, True), ("BRSL", 48.11, -1.68, False), ("CTRG", 46.67, -1.43, False), ("RCHG", 45.19, 5.72, True), ("SABL", 47.84, 0.2, True),
      ("GRNG", 46.58, 0.34, True), ("PRDV", 47.47, -0.55, True), ("LNDS", 44.84, -0.58, True), ("MRSL", 43.3, 5.37, True), ("LLLE", 50.63, 3.06, True)]
def couverture():
    W, H = 560, 300
    def xy(lat, lon): return (round((lon + 5.5) / 14 * W, 1), round((51.5 - lat) / 10 * H, 1))
    dots = "".join((f'<circle cx="{xy(la, lo)[0]}" cy="{xy(la, lo)[1]}" r="6" style="fill:var(--ok)"/>' if on else
                    f'<rect x="{xy(la, lo)[0] - 5}" y="{xy(la, lo)[1] - 5}" width="10" height="10" rx="2" style="fill:var(--err)"/>')
                   + f'<text x="{xy(la, lo)[0] + 10}" y="{xy(la, lo)[1] + 4}" style="fill:var(--ink2);font:500 11px {MONO}">{n}</text>' for n, la, lo, on in ST)
    grid = "".join(f'<line x1="{x}" y1="0" x2="{x}" y2="{H}" style="stroke:var(--line)"/>' for x in range(0, W + 1, 80)) + "".join(f'<line x1="0" y1="{y}" x2="{W}" y2="{y}" style="stroke:var(--line)"/>' for y in range(0, H + 1, 60))
    carte = (f'<svg role="img" aria-label="{L("Plan schématique des stations affichées ; la liste complète est dans le tableau", "Schematic plan of the stations shown; the full list is in the table")}" viewBox="0 0 {W} {H}" style="width:100%;height:auto;border-radius:12px;background:var(--p2)">{grid}{dots}</svg>'
             f'<div style="display:flex;gap:16px;flex-wrap:wrap;margin-top:12px">{pill("ok", L("en ligne", "online"))}{pill("err", L("hors ligne", "offline"))}</div>')
    rows = [f'<tr><td class="m">{n}</td><td class="m">{la:.2f}</td><td class="m">{lo:.2f}</td><td>{pill("ok", L("en ligne", "online")) if on else pill("err", L("hors ligne", "offline"))}</td></tr>' for n, la, lo, on in ST]
    rows.append(f'<tr><td class="m">TOIT2</td><td colspan="2">{L("position non connue", "position not known")}</td><td>{pill("ok", L("en ligne", "online"))}</td></tr>')
    intro = head(L("Couverture du réseau", "Network coverage"), L("Seules les stations dont le propriétaire a donné son accord paraissent ici. Les positions sont arrondies (environ 1 000 m).",
                 "Only stations whose owner agreed appear here. Positions are rounded (about 1,000 m)."), f'<a class="lang" href="#">{L("Télécharger en GeoJSON", "Download as GeoJSON")}</a>')
    c1 = card("pin", L("Plan", "Plan"), L("positions arrondies", "rounded positions"), carte, "c7")
    c2 = card("antenna", L("Stations affichées", "Stations shown"), L("148 dans le réseau, dont 11 affichées ici", "148 in the network, 11 shown here"),
              table(L("Stations affichées, positions arrondies", "Stations shown, rounded positions"), [L("Station", "Station"), L("Latitude", "Latitude"), L("Longitude", "Longitude"), L("État", "Status")], rows, 420), "c5")
    vide = card("clock", L("Quand il n’y a rien à montrer", "When there is nothing to show"), L("gabarit", "template"),
                f'<p style="margin:0;font-size:14.5px;color:{C["ink2"]}">{L("Aucune station n’est affichée pour le moment.", "No station is shown for now.")}</p>', "c12")
    return page("couverture", L("Couverture", "Coverage"), intro + f'<div class="g">{c1}{c2}{vide}</div>')

# ------------------------------------------------------------------ /recepteurs
def recepteurs():
    K = {"ok": L("compatible", "compatible"), "warn": L("compatible en partie", "partly compatible"), "err": L("non compatible", "not compatible")}
    R = [("Septentrio", "mosaic-X5", "ok", ""), ("Unicore", "UM980", "ok", ""), ("u-blox", "ZED-F9P", "ok", L("Galileo E6 non suivi", "Galileo E6 not tracked")),
         ("Quectel", "LC29H (DA)", "warn", L("deux fréquences seulement : fixe plus lent loin des bases", "two frequencies only: slower fix far from bases")),
         ("u-blox", "NEO-M8P", "err", L("une seule fréquence", "single frequency")), ("Exemple", "RX-100", "ok", L("non renseigné", "not given"))]
    rows = [f'<tr><td>{m}</td><td class="m">{mo}</td><td>{pill(k, K[k])}</td><td>{n}</td></tr>' for m, mo, k, n in R]
    h = [("2 déc. 2026", "2 Dec 2026", "Unicore UM980 : passe de « compatible en partie » à « compatible ».", "Unicore UM980: moved from “partly compatible” to “compatible”."),
         ("14 nov. 2026", "14 Nov 2026", "Quectel LC29H (DA) ajouté.", "Quectel LC29H (DA) added."), ("3 oct. 2026", "3 Oct 2026", "Première publication de la liste.", "List first published.")]
    hrows = [f'<tr><td class="m">{L(df, de)}</td><td>{L(tf, te)}</td></tr>' for df, de, tf, te in h]
    intro = head(L("Récepteurs compatibles", "Compatible receivers"), L("Les récepteurs essayés avec les corrections de ce réseau. Une ligne sans remarque n’a rien de particulier à signaler.",
                 "Receivers tried with this network’s corrections. A row with no note has nothing special to report."))
    c1 = card("chip", L("Liste", "List"), str(len(R)), table(L("Récepteurs et leur compatibilité", "Receivers and their compatibility"), [L("Marque", "Brand"), L("Modèle", "Model"), L("Compatibilité", "Compatibility"), L("Remarque", "Note")], rows, 560), "c8")
    c2 = card("clock", L("Historique de la liste", "List history"), "", table(L("Changements de la liste, sans nom de personne", "Changes to the list, with no person’s name"), [L("Date", "Date"), L("Changement", "Change")], hrows, 300), "c4")
    vide = card("clock", L("Quand il n’y a rien à montrer", "When there is nothing to show"), L("gabarit", "template"),
                f'<p style="margin:0;font-size:14.5px;color:{C["ink2"]}">{L("La liste n’est pas encore renseignée.", "The list has not been filled in yet.")}</p>', "c12")
    return page("recepteurs", L("Récepteurs compatibles", "Compatible receivers"), intro + f'<div class="g">{c1}{c2}{vide}</div>')

# ------------------------------------------------------------------ /bilan
def bilan():
    years = f'<nav aria-label="{L("Année du bilan", "Report year")}" style="display:flex;gap:8px;flex-wrap:wrap"><a class="lang" href="#">2025</a><a class="lang" href="#" aria-current="page" style="background:var(--ink);color:var(--bg);border-color:var(--ink)">2026</a></nav>'
    intro = head(L("Bilan de l’année 2026", "Report for the year 2026"), L("Ce que le réseau a fait cette année, et ce qu’il a coûté. Une valeur que personne n’a écrite est marquée « non renseigné ».",
                 "What the network did this year, and what it cost. A value nobody wrote is marked “not given”."), years)
    k = (f'<div class="kp">{kpi(L("Stations", "Stations"), "148", "", L("relevé du 8 déc. 2026", "reading of 8 Dec 2026"))}{kpi(L("Comptes", "Accounts"), "1 204" if LANG == "fr" else "1,204", "", L("relevé du 8 déc. 2026", "reading of 8 Dec 2026"))}'
         f'{kpi(L("Volume servi", "Volume served"), L("1,9", "1.9"), L("To", "TB"), L("sur la période mesurée", "over the measured period"))}{kpi(L("Disponibilité", "Availability"), L("99,71", "99.71"), "%", L("sur la période mesurée", "over the measured period"))}</div>'
         f'<p style="margin:14px 0 0;font-size:13px;color:{C["mut"]}">{L("Volume et disponibilité mesurés du 9 sept. au 8 déc. 2026 : le hub ne garde ces mesures que 90 jours.", "Volume and availability measured from 9 Sep to 8 Dec 2026: the hub keeps these measurements for 90 days only.")}</p>')
    c0 = card("flux", L("En chiffres", "In numbers"), "2026", k, "c12")
    c1 = card("disk", L("Coûts", "Costs"), L("écrit par l’association", "written by the association"), para(L("Serveur et nom de domaine : 412 € sur l’année. Aucun salarié : le réseau est tenu par des bénévoles.", "Server and domain name: €412 for the year. No employee: the network is run by volunteers.")), "c6")
    c2 = card("user", L("Soutiens", "Supporters"), "", para(L("non renseigné", "not given")), "c6")
    vide = card("clock", L("Quand il n’y a rien à montrer", "When there is nothing to show"), L("gabarit", "template"),
                f'<p style="margin:0;font-size:14.5px;color:{C["ink2"]}">{L("Aucun bilan n’est publié pour le moment.", "No report is published for now.")}</p>', "c12")
    return page("bilan", L("Bilan 2026", "2026 report"), intro + f'<div class="g">{c0}{c1}{c2}{vide}</div>')

# ------------------------------------------------------------------ /rover (application du téléphone)
def rover():
    def row(*b): return '<div style="display:flex;gap:10px;flex-wrap:wrap">' + "".join(b) + '</div>'
    def b(t, go=False): return f'<button type="button" class="rbtn{" go" if go else ""}">{t}</button>'
    def kvl(k, v): return gen.kv(k, v)
    intro = head("Rover de RTK Community", L("Reliez votre récepteur GNSS au téléphone, recevez les corrections de la base la plus proche et relevez des points au centimètre.",
                 "Link your GNSS receiver to the phone, get corrections from the nearest base and survey points to the centimetre."))
    off = (f'<div role="status" style="display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;border:1px solid {a(C["warn"], 45)};background:{a(C["warn"], 10)};font-size:14px;line-height:1.45">'
           f'{ico("warn", 18, C["warn"], 2)}<span>{L("Hors connexion : les corrections sont arrêtées. Vos points déjà relevés sont gardés dans le téléphone.", "Offline: corrections are stopped. The points you already surveyed are kept on the phone.")}</span></div>')
    c1 = card("chip", L("Récepteur", "Receiver"), "", f'<div style="margin-bottom:12px">{chip("mut", L("non relié", "not linked"))}</div>' + row(b(L("Relier", "Link"), True), b(L("Détacher", "Unlink")))
              + f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]}">{L("Par câble USB ou par Bluetooth. Rien n’est envoyé tant que vous n’avez pas relié un récepteur.", "By USB cable or Bluetooth. Nothing is sent until you link a receiver.")}</p>', "c6")
    c2 = card("cast", L("Base et corrections", "Base and corrections"), "", f'<div style="margin-bottom:12px">{chip("ok", L("reçues · QVNT à 4,2 km", "received · QVNT at 4.2 km"))}</div>'
              + kvl(L("Base", "Base"), "QVNT") + kvl(L("Âge des corrections", "Correction age"), "1 s") + f'<div style="margin-top:14px">{row(b(L("Arrêter", "Stop")), b(L("Changer de base", "Change base")))}</div>', "c6")
    c3 = card("pin", L("Position", "Position"), "", f'<div style="margin-bottom:12px">{chip("ok", L("fixe · 1,4 cm", "fixed · 1.4 cm"))}</div>' + kvl(L("Latitude", "Latitude"), L("non renseigné", "not given"))
              + kvl(L("Longitude", "Longitude"), L("non renseigné", "not given")) + kvl(L("Satellites utilisés", "Satellites used"), "31"), "c6")
    c4 = card("plus", L("Relevé de points", "Point survey"), L("3 points", "3 points"), row(b(L("Relever", "Survey"), True), b(L("Exporter en CSV", "Export as CSV")))
              + f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]}">{L("Les points restent dans ce téléphone. Ils ne sont envoyés nulle part.", "Points stay on this phone. They are not sent anywhere.")}</p>', "c6")
    return page("rover", L("Application Rover", "Rover app"), intro + off + f'<div class="g">{c1}{c2}{c3}{c4}</div>')

# ------------------------------------------------------------------ /vie-privee et /aide (pages de texte)
def vie_privee():
    rows = [(L("Trace des positions d’une session", "Position trace of a session"), L("24 h, pour la modération, puis effacée", "24 h, for moderation, then erased")),
            (L("Journal des connexions", "Connection log"), L("90 jours", "90 days")), (L("Compte et adresse de courriel", "Account and e-mail address"), L("tant que le compte existe", "as long as the account exists"))]
    t = table(L("Ce que le hub garde, et combien de temps", "What the hub keeps, and for how long"), [L("Donnée", "Data"), L("Conservation", "Kept for")], [f"<tr><td>{d}</td><td>{c}</td></tr>" for d, c in rows], 320)
    body = (f'<article class="txt">{head(L("Vie privée des utilisateurs de rovers", "Privacy of rover users"), L("La position d’un rover est celle d’une personne, d’un engin ou d’un chantier. Ce réseau n’en garde que ce qu’il faut pour servir les corrections et se protéger des abus.", "A rover’s position is that of a person, a machine or a site. This network keeps only what is needed to serve corrections and guard against abuse."))}'
            f'<p><strong>{L("Responsable du traitement :", "Data controller:")}</strong> Association Réseau Bocage (démo), contact@reseau-bocage.example.</p>'
            f'<h2>{L("Ce que le hub reçoit", "What the hub receives")}</h2><p>{L("La position approchée que votre logiciel envoie pour choisir la base la plus proche.", "The approximate position your software sends to choose the nearest base.")}</p>'
            f'<h2>{L("Ce qu’il garde, et combien de temps", "What it keeps, and for how long")}</h2></article>' + card("clock", L("Durées de conservation", "Retention periods"), "", t)
            + f'<article class="txt"><h2>{L("Vos droits", "Your rights")}</h2><p>{L("Vous pouvez demander à voir, corriger ou effacer vos données en écrivant à l’adresse ci-dessus.", "You can ask to see, correct or erase your data by writing to the address above.")}</p></article>')
    return page("vie-privee", L("Vie privée", "Privacy"), body)

def aide():
    ch = [L("Premiers pas", "Getting started"), L("Relier un rover", "Linking a rover"), L("Installer une base", "Setting up a base"), L("Questions fréquentes", "Frequent questions")]
    som = f'<nav aria-label="{L("Chapitres du manuel", "Manual chapters")}" style="display:flex;flex-direction:column;gap:4px">' + "".join(
        f'<a href="#"{" aria-current=\"page\"" if i == 1 else ""} style="display:flex;align-items:center;min-height:44px;padding:0 12px;border-radius:10px;font-size:14.5px;{"background:var(--p2);color:var(--ink);font-weight:600" if i == 1 else ""}">{c}</a>' for i, c in enumerate(ch)) + '</nav>'
    txt = (f'<article class="txt">{head(L("Relier un rover", "Linking a rover"), L("Trois réglages suffisent dans votre logiciel de terrain.", "Three settings are enough in your field software."))}'
           f'<ol><li>{L("Adresse du caster : caster.reseau-bocage.example, port 2101.", "Caster address: caster.reseau-bocage.example, port 2101.")}</li><li>{L("Point de montage : NEAR pour la base la plus proche, ou le nom d’une base.", "Mountpoint: NEAR for the nearest base, or the name of a base.")}</li>'
           f'<li>{L("Identifiant et mot de passe : ceux de votre compte.", "Username and password: those of your account.")}</li></ol>'
           f'<h2>{L("Si le fixe ne vient pas", "If the fix does not come")}</h2><p>{L("Regardez la page État : si un service est dégradé, il est nommé là-bas.", "Look at the Status page: if a service is degraded, it is named there.")}</p></article>')
    return page("aide", L("Aide", "Help"), f'<div class="g"><section class="p c4">{som}</section><div class="c8">{txt}</div></div>')

PAGES = [("etat", etat), ("couverture", couverture), ("recepteurs", recepteurs), ("bilan", bilan), ("rover", rover), ("vie-privee", vie_privee), ("aide", aide)]

if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    open(os.path.join(OUT, "publiques.css"), "w").write("/* SPDX-License-Identifier: AGPL-3.0-or-later */\n/* Maquettes des pages publiques : feuille de style, produite par le générateur. */\n" + CSS.strip() + "\n")
    rows = []
    for stem, f in PAGES:
        for LANG in ("fr", "en"):
            globals()["LANG"] = LANG
            open(os.path.join(OUT, fn(stem)), "w").write(f())
        globals()["LANG"] = "fr"
        label = dict((s, fr) for s, fr, _ in NAV)[stem]
        rows.append(f'<li><a href="{stem}.html">{label}</a> · <a href="{stem}.en.html" hreflang="en">English</a></li>')
    idx = ("<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n<html lang=\"fr\">\n<head>\n<meta charset=\"utf-8\">\n"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n<title>Pages publiques — maquettes, style Vigie</title>\n"
           "<style>body{font:16px/1.6 system-ui,sans-serif;max-width:760px;margin:40px auto;padding:0 20px;background:#EEF1F5;color:#0E1620}"
           "a{color:#1D4ED8}li{margin:6px 0}</style>\n</head>\n<body>\n<h1>Pages publiques — maquettes, style « Vigie »</h1>\n"
           "<p>Toutes les valeurs sont inventées. Aucun script : le thème suit le réglage de l'appareil, la langue se change par un lien.</p>\n<ul>\n" + "\n".join(rows) + "\n</ul>\n</body>\n</html>\n")
    open(os.path.join(OUT, "index.html"), "w").write(idx)
    print(len(PAGES) * 2, "pages")
