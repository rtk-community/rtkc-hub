#!/usr/bin/env python3
"""Dossier de plans (PDF) des supports d'antenne et de la plaque du boîtier.

Chaque pièce plate est dessinée à l'échelle 1:1 quand elle tient sur une feuille A4 ou A3, sinon
réduite (échelle indiquée) ; un carré de contrôle de 50 mm permet de vérifier l'impression.
Les fichiers de découpe sont les DXF (cotes exactes) ; ce PDF sert à lire et vérifier.
"""
import base64
import re
import subprocess
import sys
from pathlib import Path

OUT = Path(sys.argv[1])
PAGES = OUT / "_pages"
PAGES.mkdir(exist_ok=True)
DATE = "6 novembre 2026"
FONT = "DejaVu Sans"
A4 = (297, 210)
A3 = (420, 297)
pages = []


def esc(t):
    return t.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def frame(w, h, title, sub, body, scale_note, square=True):
    """Feuille en mm : cadre, cartouche, carré de contrôle de 50 mm."""
    m = 10
    cart = f"""
    <rect x="{m}" y="{m}" width="{w-2*m}" height="{h-2*m}" fill="none" stroke="#111" stroke-width="0.5"/>
    <rect x="{w-m-120}" y="{h-m-28}" width="120" height="28" fill="#fff" stroke="#111" stroke-width="0.4"/>
    <text x="{w-m-117}" y="{h-m-21}" font-size="4.2" font-weight="bold">{esc(title)}</text>
    <text x="{w-m-117}" y="{h-m-15.5}" font-size="3">{esc(sub)}</text>
    <text x="{w-m-117}" y="{h-m-10}" font-size="3">{esc(scale_note)}</text>
    <text x="{w-m-117}" y="{h-m-4.5}" font-size="2.6" fill="#444">RTK Community · base expérimentale SSR · {DATE} · AGPL-3.0</text>
    """ + (f"""<g transform="translate({m+6},{h-m-58})">
      <rect x="0" y="0" width="50" height="50" fill="none" stroke="#c00" stroke-width="0.3"/>
      <text x="0" y="54" font-size="2.6" fill="#c00">contrôle : 50 × 50 mm à l'impression (100 %, sans ajustement)</text>
    </g>""" if square else "")
    return f"""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
      width="{w}mm" height="{h}mm" viewBox="0 0 {w} {h}" font-family="{FONT}">
      <rect width="{w}" height="{h}" fill="#fff"/>{body}{cart}</svg>"""


def add(name, svg):
    p = PAGES / f"{len(pages):02d}-{name}.svg"
    p.write_text(svg, encoding="utf-8")
    pdf = p.with_suffix(".pdf")
    subprocess.run(["rsvg-convert", "-f", "pdf", "-o", str(pdf), str(p)], check=True)
    pages.append(pdf)


def drawing(svg_path, title, sub, note):
    """Pièce plate : 1:1 sur A4 ou A3 si elle tient, sinon réduite à 1:2, 1:3, 1:4…"""
    text = svg_path.read_text()
    vb = [float(x) for x in re.search(r'viewBox="([^"]+)"', text).group(1).split()]
    inner = re.sub(r"(?s)^.*?<svg[^>]*>", "", text)
    inner = re.sub(r"(?s)</svg>\s*$", "", inner).replace("<title>OpenSCAD Model</title>", "")
    inner = inner.replace('stroke="black"', 'stroke="#111"').replace('fill="lightgray"', 'fill="#e8eef4"')
    pw, ph = vb[2], vb[3]
    for k in (1, 2, 3, 4, 5, 6):
        for (W, H) in (A4, A3, (A4[1], A4[0]), (A3[1], A3[0])):
            if pw / k <= W - 40 and ph / k <= H - 80:
                break
        else:
            continue
        break
    x0 = (W - pw / k) / 2
    y0 = 18 + (H - 80 - ph / k) / 2
    body = f"""<text x="16" y="20" font-size="6" font-weight="bold">{esc(title)}</text>
      <text x="16" y="27" font-size="3.6">{esc(sub)}</text>
      <text x="16" y="32.5" font-size="3.2" fill="#444">Encombrement {pw:.0f} × {ph:.0f} mm · {esc(note)}</text>
      <svg x="{x0}" y="{y0 + 14}" width="{pw / k}" height="{ph / k}" viewBox="{' '.join(str(v) for v in vb)}">
        <g fill="#e8eef4" stroke="#111" stroke-width="{0.35 * k}">{inner}</g>
      </svg>"""
    add(svg_path.stem, frame(W, H, title, sub, body, f"Échelle 1:{k}" + (" — cotes exactes dans le DXF" if k > 1 else " — à vérifier avec le carré")))


def image(png, title, sub, lines):
    W, H = A4
    b64 = base64.b64encode(png.read_bytes()).decode()
    import textwrap
    wrapped = [w for l in lines for w in (textwrap.wrap(l, 58) or [""])]
    txt = "".join(f'<text x="16" y="{42 + 5.6 * i}" font-size="3.4">{esc(l)}</text>' for i, l in enumerate(wrapped))
    body = f"""<text x="16" y="20" font-size="6" font-weight="bold">{esc(title)}</text>
      <text x="16" y="27" font-size="3.6">{esc(sub)}</text>{txt}
      <image x="140" y="34" width="145" height="109" xlink:href="data:image/png;base64,{b64}"/>"""
    add(png.parent.name + "-" + png.stem, frame(W, H, title, sub, body, "Rendu, sans échelle", square=False))


# Couverture
W, H = A4
cover = [
    "Contenu du dossier (fichiers joints dans les dossiers mural/, sol/, boitier/) :",
    "",
    "Mât mural coulissant (pignon), retenu le 6/11 : rendus, découpe laser des pattes et de la",
    "  tête (DXF, SVG), pièces à imprimer (STL), notice support-pignon.md, source OpenSCAD.",
    "Support mural à bras (remplacé par le mât) : rendus, découpe laser, STL, source.",
    "Support sol ou toit-terrasse : rendu, découpe laser (semelle lestée ou chevillée, gousset,",
    "  collerette, plateau, planches) en DXF et SVG, pièces à imprimer en STL, source OpenSCAD.",
    "Boîtier : plaque de fond 350 × 260 mm (rail DIN, Pi 5, récepteurs, séparateur).",
    "",
    "Les DXF portent les cotes exactes (en mm) : ce sont eux qui partent chez le découpeur.",
    "L'épaisseur de tôle n'est pas dans le dessin : la donner à la commande (inox 3 à 5 mm,",
    "  aluminium 5 à 8 mm, voir support-mural.md §11 et support-sol.md §3).",
    "Le boulon de l'antenne est un 5/8\"-11 UNC ; aplomb à 0,5° ou mieux ; ARP mesuré à 1 mm.",
    "",
    "Avertissement : ces supports n'ont pas été validés par un essai de charge, de vent ni de",
    "vieillissement. Pour une base de référence pérenne, préférer un support métallique du",
    "commerce et n'imprimer que la tête de réglage. Toiture : ne pas percer une étanchéité.",
]
txt = "".join(f'<text x="16" y="{48 + 6.2 * i}" font-size="3.8">{esc(l)}</text>' for i, l in enumerate(cover))
add("couverture", frame(W, H, "Plans des supports d'antenne", "Base expérimentale SSR RTK Community", f"""
  <text x="16" y="24" font-size="9" font-weight="bold">Plans des supports d'antenne et du boîtier</text>
  <text x="16" y="34" font-size="5">Base expérimentale SSR RTK Community — {DATE}</text>{txt}""", "Sommaire", square=False))

image(OUT / "pignon/assemblage.png", "Mât mural coulissant (pignon) — assemblage", "Support retenu le 6/11 : tube rond, 2 pattes (4 points), tube coulissant", [
    "Tube extérieur Ø 50 × 2 tenu par deux pattes à déport (2 chevilles M10 chacune).",
    "Tube intérieur Ø 45 × 2 coulissant : dépasse le faîtage ; collier et goupille Ø 8.",
    "Recouvrement ≥ 300 mm et ≥ 40 % de la sortie ; entraxe des pattes ≥ moitié de la hauteur libre.",
    "Hauteur libre > 1,6 m : haubans.",
    "Câble dans le tube : passe-câble en bas, fenêtre sous la platine.",
    "Niveaux : pince à 2 niveaux tubulaires sur le mât, niveau circulaire sur la platine.",
    "Platine : inclinaison par 3 vis à 120°, orientation ± 20° par oblongs, boulon 5/8\".",
])
image(OUT / "pignon/tete.png", "Mât sur pignon — tête (vue éclatée)", "Manchon et embase, vis de calage, plateau orientable, antenne", [
    "Manchon emboîté sur le tube intérieur, 3 vis pointeau M6 à 120°.",
    "Fenêtre latérale de sortie du câble sous le disque d'embase.",
    "3 vis de calage M8 (60/180/300°) : inclinaison sur deux axes.",
    "3 vis de tenue M6 (0/120/240°) dans des oblongs : orientation nord ± 20°.",
    "Niveau circulaire Ø 20 dans la languette sud du plateau.",
])
image(OUT / "pignon/patte.png", "Mât sur pignon — patte à déport (×2)", "Platine murale, flasque, gousset, plaque d'étrier, 2 boulons en U", [
    "Platine murale 90 × 160 × 8 : 2 oblongs horizontaux (aplomb latéral ± 8 mm).",
    "Avant-arrière : cales inox sous la platine de la patte haute ou basse.",
    "Flasque horizontale et gousset soudés ; plaque d'étrier verticale au bout.",
    "2 boulons en U M8 serrent le mât contre une cale en V (étrier du commerce).",
])
for f, t, s in [
    ("patte_platine", "Mât sur pignon — platine murale (×2)", "2 oblongs horizontaux pour chevilles M10"),
    ("patte_flasque", "Mât sur pignon — flasque (×2)", "Soudée à la platine murale et à la plaque d'étrier"),
    ("patte_plaque", "Mât sur pignon — plaque d'étrier (×2)", "4 trous pour 2 boulons en U M8"),
    ("patte_gousset", "Mât sur pignon — gousset (×2)", "Sous la flasque"),
    ("plateau", "Mât sur pignon — plateau (version tôle)", "Oblongs d'orientation, logement du niveau, boulon 5/8\""),
    ("embase", "Mât sur pignon — disque d'embase (version tôle)", "Vis de calage et de tenue, passage du câble"),
    ("planche", "Mât sur pignon — planche de découpe", "Toutes les pièces plates des deux pattes et de la tête"),
]:
    drawing(OUT / f"pignon/laser-{f}.svg", t, s, "acier 8 mm (pattes), inox ou aluminium (plateau, embase)")

image(OUT / "mural/assemblage.png", "Support mural à bras — assemblage (remplacé)", "Platine murale, tube Ø 40, tête de réglage 3 vis à 120°", [
    "Éloignement mur → axe d'antenne : 300 mm au moins (le fichier refuse moins).",
    "Fixation : 4 goujons M8 (entraxes 80 × 120 mm par défaut).",
    "Tête : embase + plateau, boulon 5/8\"-11 UNC, niveau à bulle Ø 20.",
    "Flèche nord gravée selon azimut_bras (défaut 180°).",
    "Impression : PETG ou ASA (UV), voir support-mural.md §4.",
    "Variante métal : platine laser + tube soudé + goussets.",
])
for f, t, s in [
    ("platine", "Support mural — platine", "Tôle : 4 trous de fixation ; variante métal, tube soudé au centre"),
    ("plateau", "Support mural — plateau", "Disque Ø 140, trou du boulon 5/8\", 3 trous M6, flèche nord, languette du niveau"),
    ("gousset", "Support mural — gousset (2 à 4)", "Triangle 55 × 70 mm, angle chanfreiné 8 mm"),
    ("planche", "Support mural — planche de découpe", "Platine, plateau et 4 goussets sans recouvrement : une seule commande"),
]:
    drawing(OUT / f"mural/laser-{f}.svg", t, s, "tôle inox 3–5 mm ou aluminium 5–8 mm")

image(OUT / "sol/assemblage.png", "Support sol / toit-terrasse — assemblage", "Semelle lestée ou chevillée, mât, même tête de réglage", [
    "Lestée : semelle 600 × 600, 4 dalles béton 250 × 250 × 40 (≈ 23 kg), rien n'est percé.",
    "Chevillée : platine 280 × 280, 4 chevilles M10.",
    "Mât : 500 mm sans haubans, 1 000 mm haubanné (le fichier refuse > 600 sans haubans).",
    "Pièce imprimée : manchon (et plateau si imprimé).",
    "Toiture : accord du syndic ou du propriétaire, ne pas percer l'étanchéité.",
])
for f, t, s in [
    ("semelle-lestee", "Support sol — semelle lestée", "600 × 600 mm, emplacements des dalles, trous de hauban"),
    ("semelle-chevillee", "Support sol — semelle chevillée", "280 × 280 mm, 4 trous M10"),
    ("gousset", "Support sol — gousset (×4)", "Soudé entre semelle et mât"),
    ("collerette", "Support sol — collerette", "Bague de centrage du mât"),
    ("plateau", "Support sol — plateau", "Même plateau que le support mural (tête commune)"),
    ("planche-lestee", "Support sol — planche (lestée)", "Semelle, plateau, collerette et 4 goussets"),
    ("planche-chevillee", "Support sol — planche (chevillée)", "Semelle, plateau, collerette et 4 goussets"),
]:
    drawing(OUT / f"sol/laser-{f}.svg", t, s, "tôle inox 3–5 mm ou aluminium 5–8 mm")

image(OUT / "boitier/boitier-plaque.png", "Boîtier — plaque de fond", "350 × 260 mm, trois rails DIN", [
    "Rail haut : énergie (disjoncteur, parafoudre, alimentation, secours 12 V).",
    "Rail milieu : Pi 5, hub USB, récepteurs (1 à 4), séparateur.",
    "Rail bas : borniers, passages de câbles.",
    "Boîtier conseillé : 400 × 300 × 160 mm (version complète, batterie).",
    "Détail : boitier.md (bilan de puissance, séparateur, câbles).",
])

subprocess.run(["pdfunite", *map(str, pages), str(OUT / "plans-supports-antenne.pdf")], check=True)
print(OUT / "plans-supports-antenne.pdf", len(pages), "pages")
