"""Export the desktop artboards as standalone HTML pages for the repository.
Usage: python3 export.py OUTDIR"""
import re, sys, os, json, glob

SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "vigie", "project")
OUT = sys.argv[1]
os.makedirs(OUT, exist_ok=True)

RENAME = {"Main": "accueil", "Bureau-alerte": "accueil-alerte", "Bureau-panne": "accueil-panne",
          "Bureau-alerte-daltonien": "accueil-alerte-daltonien", "Bureau-alerte-clair": "accueil-alerte-clair", "Bureau-injoignable": "accueil-injoignable"}

def out_name(stem):
    return RENAME.get(stem, stem.lower()) + ".html"

CSS = re.search(r"<style>(.*?)</style>", open(os.path.join(SRC, "Reglages.dc.html")).read(), re.S).group(1)
FACES = """@font-face{font-family:"Bricolage Grotesque";src:url("polices/BricolageGrotesque-variable.ttf") format("truetype");font-weight:200 800;font-stretch:75% 100%;font-display:swap}
@font-face{font-family:"IBM Plex Sans";src:url("polices/IBMPlexSans-variable.ttf") format("truetype");font-weight:100 700;font-stretch:85% 100%;font-display:swap}
@font-face{font-family:"IBM Plex Mono";src:url("polices/IBMPlexMono-Regular.ttf") format("truetype");font-weight:400;font-display:swap}
@font-face{font-family:"IBM Plex Mono";src:url("polices/IBMPlexMono-Medium.ttf") format("truetype");font-weight:500;font-display:swap}
@font-face{font-family:"IBM Plex Mono";src:url("polices/IBMPlexMono-SemiBold.ttf") format("truetype");font-weight:600;font-display:swap}
"""
CSS = FACES + CSS
CSS += """
[data-menu]{display:contents}
[data-menu][hidden],[data-lang][hidden]{display:none}
"""
HEAD = "/* SPDX-License-Identifier: AGPL-3.0-or-later */\n/* Maquette Vigie : feuille de style commune, produite par le générateur. */\n"
open(os.path.join(OUT, "vigie.css"), "w").write(HEAD + CSS.strip() + "\n")

JS = r"""// SPDX-License-Identifier: AGPL-3.0-or-later
// Maquette Vigie : menu « Affichage » (langue, thème, couleurs pour daltoniens, animations).
// Le choix est gardé dans le navigateur (localStorage) et suit d'une page à l'autre.
(function () {
  "use strict";
  var KEY = "vigie-affichage";
  var root = document.documentElement;
  var page = JSON.parse(root.getAttribute("data-page") || "{}");
  var saved = null;
  try { saved = JSON.parse(localStorage.getItem(KEY) || "null"); } catch (e) { saved = null; }
  var base = { en: false, light: false, cb: false, still: false };
  var s = Object.assign({}, base, page.force ? page : (saved || {}));
  var open = !!page.menu;
  function save() { try { localStorage.setItem(KEY, JSON.stringify({ en: s.en, light: s.light, cb: s.cb, still: s.still })); } catch (e) { } }
  var pressed = { fr: function () { return !s.en; }, en: function () { return s.en; }, dark: function () { return !s.light; },
    light: function () { return s.light; }, cb: function () { return s.cb; }, still: function () { return s.still; } };
  function apply() {
    root.lang = s.en ? "en" : "fr";
    document.querySelectorAll(".app").forEach(function (el) {
      el.classList.toggle("cb", s.cb); el.classList.toggle("still", s.still); el.classList.toggle("light", s.light);
    });
    document.querySelectorAll("[data-lang]").forEach(function (el) { el.hidden = (el.getAttribute("data-lang") === "en") !== s.en; });
    document.querySelectorAll("[data-menu]").forEach(function (el) { el.hidden = !open; });
    document.querySelectorAll("[data-act=menu]").forEach(function (el) { el.setAttribute("aria-expanded", open ? "true" : "false"); });
    document.querySelectorAll("[data-p]").forEach(function (el) { el.setAttribute("aria-pressed", pressed[el.getAttribute("data-p")]() ? "true" : "false"); });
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
  apply();
})();
"""
open(os.path.join(OUT, "vigie.js"), "w").write(JS)

ACT = {"toggleMenu": "menu", "setFr": "fr", "setEn": "en", "setDark": "dark", "setLight": "light", "toggleCb": "cb", "toggleStill": "still"}
PRESS = {"frPressed": "fr", "enPressed": "en", "darkPressed": "dark", "lightPressed": "light", "cbPressed": "cb", "stillPressed": "still"}

written = []
for path in sorted(glob.glob(os.path.join(SRC, "*.dc.html"))):
    stem = os.path.basename(path)[:-len(".dc.html")]
    if stem.startswith("Telephone-"):
        continue
    t = open(path).read()
    title = re.search(r"<title>(.*?)</title>", t, re.S)
    props = json.loads(re.search(r"data-props='([^']*)'", t).group(1))
    d = {k: v.get("default") for k, v in props.items() if isinstance(v, dict) and "default" in v}
    st = {"en": d.get("langue") == "EN", "light": d.get("theme") == "clair", "cb": bool(d.get("daltonien")), "still": not d.get("animations", True)}
    page = dict(st, menu=bool(d.get("menu")))
    if any(st.values()):
        page["force"] = True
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
    ttl = title.group(1).strip() if title else "Station RTK Community"
    html = ("<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n"
            f"<!-- Maquette Vigie, page « {stem} ». Fichier produit par le générateur : ne pas modifier à la main. -->\n"
            f"<html lang=\"fr\" data-page='{json.dumps(page)}'>\n<head>\n<meta charset=\"utf-8\">\n"
            "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
            f"<title>{ttl}</title>\n"
            "<link rel=\"stylesheet\" href=\"vigie.css\">\n<script src=\"vigie.js\" defer></script>\n</head>\n<body>\n"
            + body.strip() + "\n</body>\n</html>\n")
    open(os.path.join(OUT, name), "w").write(html)
    written.append((stem, name))
print(len(written), "pages")
json.dump(written, open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "exported.json"), "w"))
