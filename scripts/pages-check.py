#!/usr/bin/env python3
"""Pages du back-office rendues par un vrai navigateur (Chrome sans écran), sans dépendance.

    HUB_TOKEN=… python3 scripts/pages-check.py http://127.0.0.1:18080 [route…]

Un petit mandataire local (même origine que le hub) pose le jeton dans sessionStorage puis
ouvre chaque route ; le DOM rendu est relu et son texte visible ne doit contenir ni
« [object Object] », ni HTML échappé (« <time », « <span »…), ni « undefined » / « NaN ».
Le JSON brut montré exprès (détails d'alerte, règles de relais) est écarté : balises
<pre> et <details>. Sans Chrome ni Chromium : rien n'est vérifié, code 0 et un avis.
Défauts trouvés ainsi le 7/11 : réseau « [object Object] », date Ginan en HTML brut.

Règle commune (11/11) : aucun bouton de danger en rouge au repos. Un petit script ajouté à la
page par le mandataire relève, après le rendu, les boutons visibles hors fenêtre de
confirmation dont la couleur calculée est le rouge de la charte ; il doit n'y en avoir aucun.
"""
import html
import http.server
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import urllib.error
import urllib.parse
import urllib.request

ROUTES = ["apercu", "monitoring", "bases", "bases/appairages", "bases/moderation", "bases/decipede",
          "bases/maj", "bases/recepteurs", "banc", "sessions",
          "rovers", "carte", "stats", "alertes", "rapports", "ia", "relais", "vbs", "moteur",
          "caster", "serveur", "comptes"]
BAD = [(r"\[object Object\]", "objet affiché tel quel"),
       (r"<(time|span|div|a|b|code|small)[\s>]|</(time|span|div|a|b|code|small)>", "HTML échappé"),
       (r"\bundefined\b", "« undefined »"),
       (r"\bNaN\b", "« NaN »")]


# Boutons de danger visibles au repos (hors <dialog>) peints en rouge : relevés dans un <p> lu
# ensuite dans le DOM rendu.
DANGER_PROBE = b"""<script>setTimeout(function () {
  var probe = document.createElement('span'); probe.style.color = 'var(--crit-ink)'; probe.style.background = 'var(--crit)';
  document.body.appendChild(probe); var red = getComputedStyle(probe).color, redBg = getComputedStyle(probe).backgroundColor; probe.remove();
  var bad = [].slice.call(document.querySelectorAll('button.danger, .btn.danger')).filter(function (b) {
    if (b.closest('dialog') || !b.offsetParent) return false;
    var s = getComputedStyle(b); return s.color === red || s.backgroundColor === redBg;
  }).map(function (b) { return (b.textContent || '').trim(); });
  var p = document.createElement('p'); p.id = '__danger_repos'; p.textContent = bad.length + ':' + bad.join('|'); document.body.appendChild(p);
}, 6000);</script>"""


def chrome():
    for name in ("google-chrome", "google-chrome-stable", "chromium", "chromium-browser"):
        p = shutil.which(name)
        if p:
            return p
    return None


def main():
    hub = sys.argv[1].rstrip("/")
    routes = sys.argv[2:] or ROUTES
    token = os.environ["HUB_TOKEN"]
    exe = chrome()
    if not exe:
        print("avis : ni Chrome ni Chromium, pages non vérifiées")
        return 0

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _go(self, method):
            if self.path.startswith("/__pose"):
                to = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)["to"][0]
                b = ("<script>sessionStorage.setItem('rtkc.token', %s); location.replace('/#/' + %s);</script>"
                     % (json.dumps(token), json.dumps(to))).encode()
                self.send_response(200)
                self.send_header("content-type", "text/html")
                self.send_header("content-length", str(len(b)))
                self.end_headers()
                self.wfile.write(b)
                return
            n = int(self.headers.get("content-length") or 0)
            req = urllib.request.Request(hub + self.path, data=self.rfile.read(n) if n else None, method=method)
            for k, v in self.headers.items():
                if k.lower() not in ("host", "content-length", "connection"):
                    req.add_header(k, v)
            try:
                r = urllib.request.urlopen(req, timeout=30)
                code = r.status
            except urllib.error.HTTPError as e:
                r, code = e, e.code
            data = r.read()
            if self.path in ("/", "/index.html") and b"</body>" in data:
                data = data.replace(b"</body>", DANGER_PROBE + b"</body>", 1)
            self.send_response(code)
            for k, v in r.headers.items():
                if k.lower() not in ("transfer-encoding", "connection", "content-length"):
                    self.send_header(k, v)
            self.send_header("content-length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            self._go("GET")

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d" % srv.server_address[1]
    fails = []
    for route in routes:
        url = base + "/__pose?to=" + urllib.parse.quote(route, safe="")
        try:
            dom = subprocess.run([exe, "--headless=new", "--no-sandbox", "--disable-gpu", "--no-first-run",
                                  "--virtual-time-budget=10000", "--dump-dom", url],
                                 capture_output=True, text=True, timeout=90).stdout
        except subprocess.TimeoutExpired:
            fails.append(f"{route} : délai dépassé")
            continue
        m = re.search(r'<p id="__danger_repos">(\d+):([^<]*)</p>', dom)
        if not m:
            fails.append(f"{route} : relevé des boutons de danger absent (page non chargée ?)")
        elif m.group(1) != "0":
            fails.append(f"{route} : bouton de danger en rouge au repos : {html.unescape(m.group(2))}")
        dom = re.sub(r'<p id="__danger_repos">[^<]*</p>', "", dom)
        body = re.sub(r"<(script|style|pre|details)\b.*?</\1>", " ", dom, flags=re.S | re.I)
        text = html.unescape(re.sub(r"<[^>]+>", " ", body))
        if len(text.strip()) < 200 or "RTK Community" not in dom:
            fails.append(f"{route} : page vide ou non rendue ({len(text.strip())} caractères)")
            continue
        for pat, what in BAD:
            m = re.search(pat, text)
            if m:
                ctx = re.sub(r"\s+", " ", text[max(0, m.start() - 60):m.end() + 40])
                fails.append(f"{route} : {what} : …{ctx}…")
    srv.shutdown()
    if fails:
        print("ÉCHEC pages rendues :\n  " + "\n  ".join(fails))
        return 1
    print(f"{len(routes)} pages rendues par {os.path.basename(exe)} sans défaut d'affichage")
    return 0


if __name__ == "__main__":
    sys.exit(main())
