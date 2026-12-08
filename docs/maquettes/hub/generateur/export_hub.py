#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exporte les écrans du hub (bureau et téléphone) en pages HTML autonomes pour le dépôt.
Usage : python3 export_hub.py DOSSIER   (d'habitude : python3 export_hub.py ..)
Les polices et le menu « Affichage » sont ceux des maquettes de la Station (même famille)."""
import re, sys, os, json, glob, html

here = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(here, "hub", "project")
OUT = sys.argv[1]
os.makedirs(OUT, exist_ok=True)
STATION = os.path.join(here, "..", "..", "station-accueil", "vigie")
POL = "../station-accueil/vigie/polices/"

def out_name(stem):
    if stem == "Main": return "accueil.html"
    return stem.lower() + ".html"

CSS = re.search(r"<style>(.*?)</style>", open(os.path.join(SRC, "Main.dc.html")).read(), re.S).group(1)
FACES = "".join(f'@font-face{{font-family:"{fam}";src:url("{POL}{f}") format("truetype");font-weight:{w};{x}font-display:swap}}\n' for fam, f, w, x in [
    ("Bricolage Grotesque", "BricolageGrotesque-variable.ttf", "200 800", "font-stretch:75% 100%;"),
    ("IBM Plex Sans", "IBMPlexSans-variable.ttf", "100 700", "font-stretch:85% 100%;"),
    ("IBM Plex Mono", "IBMPlexMono-Regular.ttf", "400", ""), ("IBM Plex Mono", "IBMPlexMono-Medium.ttf", "500", ""), ("IBM Plex Mono", "IBMPlexMono-SemiBold.ttf", "600", "")])
CSS = FACES + CSS + "\n[data-menu]{display:contents}\n[data-menu][hidden],[data-lang][hidden]{display:none}\nbody.tel{max-width:430px;margin:0 auto}\n"
open(os.path.join(OUT, "hub.css"), "w").write("/* SPDX-License-Identifier: AGPL-3.0-or-later */\n/* Maquettes du hub : feuille de style commune, produite par le générateur. */\n" + CSS.strip() + "\n")
for f in re.findall(r"polices/([\w-]+\.ttf)", FACES):
    assert os.path.exists(os.path.join(STATION, "polices", f)), f

JS = r"""// SPDX-License-Identifier: AGPL-3.0-or-later
// Maquettes du hub : menu « Affichage » (langue, thème, couleurs pour daltoniens, animations) et
// zones qui défilent de côté.
// La langue et le thème sont rangés sous les mêmes noms que dans le vrai back-office
// (rtkc.lang, rtkc.theme) : un opérateur garde son réglage. Les deux autres choix sont
// rangés à côté (rtkc.daltonien, rtkc.animations). L'ancien rangement des maquettes
// (vigie-affichage) est encore lu et tenu à jour, pour les maquettes de la Station.
(function () {
  "use strict";
  var OLD = "vigie-affichage";
  var root = document.documentElement;
  var s = { en: false, light: false, cb: false, still: false };
  function get(k) { try { return localStorage.getItem(k); } catch (e) { return null; } }
  function put(k, v) { try { localStorage.setItem(k, v); } catch (e) { } }
  try { var saved = JSON.parse(get(OLD) || "null"); if (saved) { s = Object.assign(s, saved); } } catch (e) { }
  var lang = get("rtkc.lang"), theme = get("rtkc.theme"), cb = get("rtkc.daltonien"), anim = get("rtkc.animations");
  if (lang === "fr" || lang === "en") { s.en = lang === "en"; }
  if (theme === "light" || theme === "dark") { s.light = theme === "light"; }   // « auto » ou rien : le sombre du design
  if (cb === "1" || cb === "0") { s.cb = cb === "1"; }
  if (anim === "off" || anim === "on") { s.still = anim === "off"; }
  var open = false;
  function save() {
    put("rtkc.lang", s.en ? "en" : "fr"); put("rtkc.theme", s.light ? "light" : "dark");
    put("rtkc.daltonien", s.cb ? "1" : "0"); put("rtkc.animations", s.still ? "off" : "on");
    put(OLD, JSON.stringify(s));
  }
  var pressed = { fr: function () { return !s.en; }, en: function () { return s.en; }, dark: function () { return !s.light; },
    light: function () { return s.light; }, cb: function () { return s.cb; }, still: function () { return s.still; } };
  // Zones qui défilent de côté : une ombre au bord dit qu'il y a une suite ; une zone sans lien ni
  // bouton dedans (un tableau) devient atteignable au clavier et porte un nom.
  var SCROLLERS = ".tabs,.subs,.rx,.tbl";
  function nameOf(el) {
    var box = el.closest("section,article,main");
    var h = box && box.querySelector("h1,h2,h3");
    var en = root.lang === "en";
    return (en ? "Table: " : "Tableau : ") + (h ? h.textContent.trim() : (en ? "scrolls sideways" : "défile de côté"));
  }
  function edges(el) {
    var more = el.scrollWidth > el.clientWidth + 1;
    el.classList.toggle("sc", more);
    el.classList.toggle("sc-l", more && el.scrollLeft > 1);
    el.classList.toggle("sc-r", more && el.scrollLeft + el.clientWidth < el.scrollWidth - 1);
    if (el.classList.contains("tbl")) {
      if (more) { el.tabIndex = 0; el.setAttribute("role", "region"); el.setAttribute("aria-label", nameOf(el)); }
      else { el.removeAttribute("tabindex"); el.removeAttribute("role"); el.removeAttribute("aria-label"); }
    }
  }
  function scrollers() { document.querySelectorAll(SCROLLERS).forEach(edges); }
  function apply() {
    root.lang = s.en ? "en" : "fr";
    document.querySelectorAll(".app").forEach(function (el) {
      el.classList.toggle("cb", s.cb); el.classList.toggle("still", s.still); el.classList.toggle("light", s.light);
    });
    document.querySelectorAll("[data-lang]").forEach(function (el) { el.hidden = (el.getAttribute("data-lang") === "en") !== s.en; });
    document.querySelectorAll("[data-menu]").forEach(function (el) { el.hidden = !open; });
    document.querySelectorAll("[data-act=menu]").forEach(function (el) { el.setAttribute("aria-expanded", open ? "true" : "false"); });
    document.querySelectorAll("[data-p]").forEach(function (el) { el.setAttribute("aria-pressed", pressed[el.getAttribute("data-p")]() ? "true" : "false"); });
    scrollers();
  }
  var acts = {
    menu: function () { open = !open; },
    fr: function () { s.en = false; save(); }, en: function () { s.en = true; save(); },
    dark: function () { s.light = false; save(); }, light: function () { s.light = true; save(); },
    cb: function () { s.cb = !s.cb; save(); }, still: function () { s.still = !s.still; save(); }
  };
  document.addEventListener("click", function (ev) {
    var b = ev.target.closest("[data-act]");
    if (b) { ev.preventDefault(); acts[b.getAttribute("data-act")](); apply(); return; }
    if (open && !ev.target.closest("[data-menu]")) { open = false; apply(); }
  });
  document.addEventListener("keydown", function (ev) { if (ev.key === "Escape" && open) { open = false; apply(); } });
  document.addEventListener("scroll", function (ev) { if (ev.target.matches && ev.target.matches(SCROLLERS)) { edges(ev.target); } }, true);
  window.addEventListener("resize", scrollers);
  window.addEventListener("load", scrollers);
  apply();
})();
"""
open(os.path.join(OUT, "hub.js"), "w").write(JS)

ACT = {"toggleMenu": "menu", "setFr": "fr", "setEn": "en", "setDark": "dark", "setLight": "light", "toggleCb": "cb", "toggleStill": "still"}
PRESS = {"frPressed": "fr", "enPressed": "en", "darkPressed": "dark", "lightPressed": "light", "cbPressed": "cb", "stillPressed": "still"}

written = []
for path in sorted(glob.glob(os.path.join(SRC, "*.dc.html"))):
    stem = os.path.basename(path)[:-len(".dc.html")]
    tel = stem.startswith("Telephone-")
    t = open(path).read()
    title = re.search(r"<title>(.*?)</title>", t, re.S)
    body = re.search(r"</helmet>(.*?)</x-dc>", t, re.S).group(1)
    body = re.sub(r'<sc-if value="\{\{isFr\}\}"[^>]*>', '<div data-lang="fr">', body)
    body = re.sub(r'<sc-if value="\{\{isEn\}\}"[^>]*>', '<div data-lang="en" hidden>', body)
    body = re.sub(r'<sc-if value="\{\{menuOpen\}\}"[^>]*>', '<div data-menu hidden>', body)
    body = body.replace("</sc-if>", "</div>")
    body = body.replace('class="{{appClass}}"', 'class="app"')
    for k, v in ACT.items():
        body = body.replace(f'onClick="{{{{{k}}}}}"', f'data-act="{v}"')
    for k, v in PRESS.items():
        body = body.replace(f'aria-pressed="{{{{{k}}}}}"', f'aria-pressed="false" data-p="{v}"')
    body = body.replace('aria-expanded="{{menuExpanded}}"', 'aria-expanded="false"')
    body = re.sub(r'href="([A-Za-z0-9-]+)\.dc\.html"', lambda m: f'href="{out_name(m.group(1))}"', body)
    left = re.findall(r"\{\{[^}]*\}\}|sc-if|onClick", body)
    assert not left, (stem, left[:5])
    name = out_name(stem)
    ttl = title.group(1).strip() if title else "Hub RTK Community"
    page = ("<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n"
            f"<!-- Maquette du hub, page « {stem} ». Fichier produit par le générateur : ne pas modifier à la main. -->\n"
            "<html lang=\"fr\">\n<head>\n<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
            f"<title>{ttl}</title>\n<link rel=\"stylesheet\" href=\"hub.css\">\n<script src=\"hub.js\" defer></script>\n</head>\n"
            f"<body{' class=\"tel\"' if tel else ''}>\n" + body.strip() + "\n</body>\n</html>\n")
    open(os.path.join(OUT, name), "w").write(page)
    written.append((stem, name, ttl))

# Sommaire : une ligne par écran, bureau et téléphone.
rows = []
for stem, name, ttl in written:
    if stem.startswith("Telephone-"): continue
    tel = "telephone-accueil.html" if stem == "Main" else "telephone-" + name
    label = html.escape(ttl.replace("Hub — ", ""))
    rows.append(f'<li><a href="{name}">{label}</a> · <a href="{tel}">téléphone</a></li>')
idx = ("<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n<html lang=\"fr\">\n<head>\n<meta charset=\"utf-8\">\n"
       "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n<title>Hub RTK Community — maquettes, style Vigie</title>\n"
       "<style>body{font:16px/1.6 system-ui,sans-serif;max-width:760px;margin:40px auto;padding:0 20px;background:#0B0F14;color:#E8EDF2}"
       "a{color:#9CC8FF}li{margin:6px 0}</style>\n</head>\n<body>\n<h1>Hub RTK Community — maquettes, style « Vigie »</h1>\n"
       "<p>Toutes les valeurs sont inventées. Chaque écran existe au bureau et au téléphone.</p>\n<ul>\n" + "\n".join(rows) + "\n</ul>\n</body>\n</html>\n")
open(os.path.join(OUT, "index.html"), "w").write(idx)
print(len(written), "pages")
