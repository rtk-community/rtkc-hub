#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Génère les six planches du style « Vigie » (données inventées).
import math, random, os, json, datetime
from en import to_en, MISSING

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "vigie", "project")
os.makedirs(ROOT, exist_ok=True)

NEU_DARK = dict(bg="#0B0F14", p="#121821", p2="#19212C", line="#263243", ink="#EAF0F6", ink2="#B4C0CF", mut="#8C9BAE",
                onacc="#0B0F14", hatch="var(--hatch)")
NEU_LIGHT = dict(bg="#EEF1F5", p="#FFFFFF", p2="#F3F5F8", line="#D3DAE3", ink="#0E1620", ink2="#3B4858", mut="#5A6777",
                 onacc="#FFFFFF", hatch="rgba(255,255,255,.65)")
C = dict(bg="var(--bg)", p="var(--p)", p2="var(--p2)", line="var(--line)", ink="var(--ink)", ink2="var(--ink2)",
         mut="var(--mut)", onacc="var(--onacc)", ok="var(--ok)", warn="var(--warn)", err="var(--err)",
         G="var(--G)", E="var(--E)", R="var(--R)", B="var(--B)")
# okt, warnt, errt, Gt, Et : encre des MOTS d'état. En sombre, la même couleur que le fond d'état ; en clair, un cran
# plus foncée pour tenir le contraste 4,5:1 sur les petits textes. Les fonds et les pictogrammes ne changent pas.
INK_SAME = dict(okt="var(--ok)", warnt="var(--warn)", errt="var(--err)", Gt="var(--G)", Et="var(--E)")
INK_LIGHT = dict(okt="#126030", warnt="#8A4205", errt="#A81F1F", Gt="#1D4ED8", Et="var(--E)")
INK_LIGHT_CB = dict(okt="#00527F", warnt="#6A4D00", errt="#932800", Gt="#3350B0", Et="#972E76")
PAL_STD = dict(ok="#4ADE80", warn="#F5B83D", err="#FF7566", G="#6EA8FF", E="#C9A6FF", R="#E9E2C8", B="#46C8D8")
# Mode daltonien : bleu / jaune / vermillon (Okabe-Ito éclaircis pour fond sombre), écarts de clarté nets.
PAL_LIGHT = dict(ok="#15803D", warn="#B45309", err="#C62828", G="#2563EB", E="#8B3FD9", R="#7A6630", B="#0E7490")
PAL_LIGHT_CB = dict(ok="#0072B2", warn="#946C00", err="#B33100", G="#4363C9", E="#B4418E", R="#6B6250", B="#0B7F69")
PAL_CB = dict(ok="#56B4E9", warn="#F0E442", err="#FF7A45", G="#A9C1FF", E="#E08FC4", R="#E8E4D0", B="#2CC1A0")
def a(col, pct):
    return f"color-mix(in srgb,{col} {pct}%,transparent)"
MONO = "'IBM Plex Mono',ui-monospace,monospace"
DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif"

ICON = {
 "home": '<path d="M3 11.5 12 4l9 7.5"/><path d="M5.5 10v9.5h13V10"/><path d="M10 19.5v-5h4v5"/>',
 "flux": '<path d="M3 12h4l2.5-7 5 14 2.5-7h4"/>',
 "chip": '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5"/>',
 "disk": '<ellipse cx="12" cy="6" rx="7.5" ry="3"/><path d="M4.5 6v12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3V6"/><path d="M4.5 12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3"/>',
 "sliders": '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
 "bell": '<path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z"/><path d="M10 21h4"/>',
 "check": '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
 "warn": '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
 "stop": '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
 "antenna": '<path d="M12 21V11"/><circle cx="12" cy="9" r="2"/><path d="M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13"/><path d="M8 21h8"/>',
 "box": '<rect x="3" y="7" width="18" height="10" rx="2"/><path d="M7 12h.01M10.500 12h.01M15 12h3"/>',
 "hub": '<circle cx="12" cy="12" r="3"/><circle cx="4.500" cy="5" r="1.800"/><circle cx="19.500" cy="5" r="1.800"/><circle cx="4.500" cy="19" r="1.800"/><circle cx="19.500" cy="19" r="1.800"/><path d="m6 6.300 3.700 3.500M18 6.300l-3.700 3.500M6 17.700l3.700-3.500M18 17.700l-3.700-3.500"/>',
 "cast": '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>',
 "pin": '<circle cx="12" cy="12" r="3"/><path d="M12 2v4M12 18v4M2 12h4M18 12h4"/>',
 "down": '<path d="M12 4v11M7.500 11 12 15.500 16.500 11"/><path d="M4.500 20h15"/>',
 "retry": '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
 "arrow": '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
 "clock": '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
 "eye": '<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="3"/>',
 "pause": '<circle cx="12" cy="12" r="9"/><path d="M10 9v6M14 9v6"/>',
 "plus": '<path d="M12 5v14M5 12h14"/>',
 "search": '<circle cx="11" cy="11" r="6.500"/><path d="m20 20-4.200-4.200"/>',
 "display": '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/><path d="M9.500 10h5"/>',
 "close": '<path d="M6 6l12 12M18 6 6 18"/>',
 "moon": '<path d="M20 14.500A8 8 0 1 1 9.500 4a6.500 6.500 0 0 0 10.500 10.500z"/>',
 "sun": '<circle cx="12" cy="12" r="4"/><path d="M12 2.500v2M12 19.500v2M2.500 12h2M19.500 12h2M5.300 5.300l1.400 1.400M17.300 17.300l1.400 1.400M5.300 18.700l1.400-1.400M17.300 6.700l1.400-1.400"/>',
 "user": '<circle cx="12" cy="8.500" r="3.500"/><path d="M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500"/>',
}
def ico(n, s=20, col="currentColor", sw=1.7):
    return (f'<svg aria-hidden="true" width="{s}" height="{s}" viewBox="0 0 24 24" fill="none" stroke="{col}" '
            f'stroke-width="{sw}" stroke-linecap="round" stroke-linejoin="round" style="flex:none">{ICON[n]}</svg>')

# ---------- satellites ----------
SATS = [
 ("G","05",40,62,48),("G","07",310,35,44),("G","09",205,22,38),("G","13",120,48,46),("G","14",75,15,36),
 ("G","17",255,70,49),("G","19",160,30,42),("G","20",340,55,47),("G","30",20,12,36),("G","27",222,7,27),
 ("E","02",95,66,48),("E","07",280,25,41),("E","08",185,44,45),("E","11",330,18,37),("E","12",55,33,43),
 ("E","24",230,52,46),("E","25",140,14,36),("E","36",10,75,49),
 ("R","03",300,60,45),("R","04",245,28,39),("R","10",65,50,44),("R","11",115,20,37),("R","20",170,58,45),
 ("R","21",350,30,41),("R","12",238,9,29),
 ("B","19",215,40,43),("B","20",85,24,39),("B","23",30,45,45),("B","28",265,15,35),("B","29",150,68,47),
 ("B","30",320,42,44),("B","36",190,12,35),("B","37",100,38,42),("B","46",5,28,40),("B","33",212,6,26),
]
NAME = {"G":"GPS","E":"Galileo","R":"GLONASS","B":"BeiDou"}
LET = {"G":"G","E":"E","R":"R","B":"C"}

def sats_for(state):
    out = []
    for s, prn, az, el, cn in SATS:
        if state == "alerte" and 185 <= az <= 265 and el < 60:
            cn -= 9
        out.append(dict(s=s, prn=prn, az=az, el=el, cn=cn, used=cn >= 28))
    return out

def shape(s, x, y, r, fill, stroke="none", sw=0):
    st = f'fill="{fill}" stroke="{stroke}" stroke-width="{sw}"'
    if s == "G": return f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" {st}/>'
    if s == "E": return f'<path d="M{x:.1f} {y-r*1.25:.1f}l{r*1.25:.1f} {r*1.25:.1f}l{-r*1.25:.1f} {r*1.25:.1f}l{-r*1.25:.1f} {-r*1.25:.1f}z" {st}/>'
    if s == "R": return f'<path d="M{x:.1f} {y-r*1.2:.1f}l{r*1.15:.1f} {r*2.05:.1f}h{-r*2.3:.1f}z" {st}/>'
    return f'<rect x="{x-r*.95:.1f}" y="{y-r*.95:.1f}" width="{r*1.9:.1f}" height="{r*1.9:.1f}" rx="1" {st}/>'

def legend_shape(s):
    return f'<svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14" style="flex:none">{shape(s,0,0,4.2,C[s])}</svg>'

def skyplot(state, sats):
    o = [f'<svg role="img" aria-label="Carte du ciel : position des satellites au-dessus de l\'antenne" viewBox="-124 -124 248 248" style="width:100%;max-width:440px;display:block;margin:0 auto">']
    o.append(f'<circle r="100" fill="{C["p2"]}" stroke="{C["line"]}"/>')
    o.append('<defs><linearGradient id="sw" x1="0" y1="0" x2="1" y2="0"><stop offset="0" style="stop-color:var(--ink)" stop-opacity="0"/><stop offset="1" style="stop-color:var(--ink)" stop-opacity=".09"/></linearGradient></defs>')
    o.append('<g class="sweep"><circle r="100" fill="none"/><path d="M0 0L0 -100A100 100 0 0 1 50 -86.600z" fill="url(#sw)"/><path d="M0 0V-100" style="stroke:var(--ink)" stroke-opacity=".22"/></g>')
    if state == "alerte":
        def pt(az, r): a = math.radians(az); return r*math.sin(a), -r*math.cos(a)
        x1, y1 = pt(185, 100); x2, y2 = pt(265, 100); x3, y3 = pt(265, 33); x4, y4 = pt(185, 33)
        o.append(f'<path d="M{x1:.1f} {y1:.1f}A100 100 0 0 1 {x2:.1f} {y2:.1f}L{x3:.1f} {y3:.1f}A33 33 0 0 0 {x4:.1f} {y4:.1f}z" fill="{C["warn"]}" fill-opacity=".14" stroke="{C["warn"]}" stroke-dasharray="3 3"/>')
    for r in (66.7, 33.3):
        o.append(f'<circle r="{r}" fill="none" stroke="{C["line"]}"/>')
    o.append(f'<circle r="88.900" fill="none" stroke="{C["mut"]}" stroke-opacity=".55" stroke-dasharray="2 4"/>')
    o.append(f'<path d="M-100 0H100M0-100V100" stroke="{C["line"]}"/>')
    for t, x, y in (("N",0,-108),("E",112,3.500),("S",0,116),("O",-112,3.500)):
        o.append(f'<text x="{x}" y="{y}" text-anchor="middle" font-family="{MONO}" font-size="9" font-weight="600" fill="{C["ink2"]}">{t}</text>')
    for t, y in ():
        o.append(f'<text x="3" y="{y}" font-family="{MONO}" font-size="6.500" fill="{C["mut"]}">{t}</text>')
    for d in sats:
        r = (90-d["el"])/90*100; a = math.radians(d["az"]); x, y = r*math.sin(a), -r*math.cos(a)
        col = C[d["s"]]
        if not d["used"]:
            o.append(shape(d["s"], x, y, 4, C["p2"], col, 1.2))
        elif d["cn"] < 35:
            o.append(shape(d["s"], x, y, 4.600, col, C["warn"], 1.800))
        else:
            o.append(shape(d["s"], x, y, 4.600, col))
        anchor, dx = ("end", -7.500) if x > 70 else ("start", 7.500)
        o.append(f'<text x="{x+dx:.1f}" y="{y+2.600:.1f}" text-anchor="{anchor}" font-family="{MONO}" font-size="7" fill="{C["ink"] if d["used"] else C["mut"]}">{LET[d["s"]]}{d["prn"]}</text>')
    o.append('</svg>')
    return "".join(o)

def bars(sats):
    o = []
    for s in "GERB":
        grp = sorted([d for d in sats if d["s"] == s], key=lambda d: d["prn"])
        used = [d for d in grp if d["used"]]
        moy = round(sum(d["cn"] for d in used)/len(used))
        cols = []
        for d in grp:
            h = max(6, round((d["cn"]-20)/35*100))
            if not d["used"]:
                fill = f'background:transparent;border:1px dashed {C["mut"]};box-sizing:border-box'
            elif d["cn"] < 35:
                fill = f'background:{C["warn"]}" class="hw'
            else:
                fill = f'background:{C[s]}'
            cols.append(f'<div style="flex:1 1 0;max-width:26px;display:flex;flex-direction:column;align-items:center;gap:5px" title="{LET[s]}{d["prn"]} : {d["cn"]} dB-Hz">'
                        f'<div style="height:54px;width:100%;display:flex;align-items:flex-end"><div style="width:100%;height:{h}%;border-radius:3px 3px 1px 1px;{fill}"></div></div>'
                        f'<span style="font-family:{MONO};font-size:10.500px;color:{C["ink2"] if d["used"] else C["mut"]}">{d["prn"]}</span></div>')
        o.append(f'<div style="display:flex;flex-direction:column;gap:8px">'
                 f'<div style="display:flex;align-items:center;gap:8px;font-size:13px">{legend_shape(s)}<span style="font-weight:600">{NAME[s]}</span>'
                 f'<span style="color:{C["mut"]}">{len(used)} utilisés</span><span style="margin-left:auto;font-family:{MONO};font-size:12.500px;color:{C["ink2"]}">moy. {moy} dB-Hz</span></div>'
                 f'<div style="position:relative;display:flex;gap:4px"><div aria-hidden="true" style="position:absolute;left:0;right:0;top:31px;border-top:1px dashed {C["mut"]};opacity:.6"></div>{"".join(cols)}</div></div>')
    return "".join(o)

# ---------- courbes 24 h ----------
N = 288
def series(state, used=33, moy=42):
    rnd = random.Random(7)
    sat, sig, deb = [], [], []
    for i in range(N):
        a = 31.200 + 1.800*math.sin(i/23-0.6) + 1.100*math.sin(i/7+1)
        b = 43 + 1.200*math.sin(i/31+2) + rnd.uniform(-.4, .4)
        c = 5.800 + .3*math.sin(i/17) + rnd.uniform(-.15, .15)
        if i in (200, 201): c = 0
        if state == "alerte" and i >= N-20:
            k = min(1, (i-(N-20))/8); a -= 2*k; b -= 4.200*k
        if state == "panne" and i >= N-10: c = 0
        sat.append(max(26, min(35, round(a)))); sig.append(b); deb.append(c)
    sat[-1] = used; sig[-1] = moy
    return sat, sig, deb

def chart(vals, lo, hi, col, zones):
    W, H = 900, 120
    def X(i): return i/(N-1)*W
    def Y(v): return H-6-(v-lo)/(hi-lo)*(H-14)
    pts = " ".join(f'{"M" if i == 0 else "L"}{X(i):.1f} {Y(v):.1f}' for i, v in enumerate(vals))
    o = [f'<svg aria-hidden="true" viewBox="0 0 {W} {H}" preserveAspectRatio="none" style="width:100%;height:{H}px;display:block">']
    for f in (0, .5, 1):
        y = 8+f*(H-14)
        o.append(f'<path d="M0 {y:.1f}H{W}" stroke="{C["line"]}" stroke-width="1" vector-effect="non-scaling-stroke"/>')
    for a, b, zc in zones:
        o.append(f'<rect x="{X(a)-2:.1f}" y="2" width="{max(5, X(b)-X(a)+4):.1f}" height="{H-4}" fill="{zc}" fill-opacity=".2"/>')
    o.append(f'<path d="{pts}L{W} {H}L0 {H}z" fill="{col}" fill-opacity=".1"/>')
    o.append(f'<path d="{pts}" fill="none" stroke="{col}" stroke-width="2.200" stroke-linejoin="round" vector-effect="non-scaling-stroke"/>')
    o.append('</svg>')
    return "".join(o)

def fr(v, d=1): return f"{v:.{d}f}".replace(".", ",")

def chart_block(title, val, unit, col, sub, svg, hi, lo):
    return (f'<div style="display:flex;flex-direction:column;gap:10px;min-width:0">'
            f'<div style="display:flex;align-items:baseline;gap:8px;flex-wrap:wrap"><span style="font-size:13px;color:{C["ink2"]}">{title}</span>'
            f'<span style="margin-left:auto;font-family:{MONO};font-size:22px;font-weight:500;color:{col}">{val}</span><span style="font-size:12.500px;color:{C["mut"]}">{unit}</span></div>'
            f'<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:{MONO};font-size:10.500px;color:{C["mut"]};padding:2px 0"><span>{hi}</span><span>{lo}</span></div><div style="flex:1;min-width:0">{svg}</div></div>'
            f'<div style="display:flex;justify-content:space-between;font-family:{MONO};font-size:10.500px;color:{C["mut"]};padding-left:26px"><span>hier 10:30</span><span>16:30</span><span>22:30</span><span>04:30</span><span>10:29</span></div>'
            f'<p style="margin:0;font-size:12.500px;color:{C["mut"]}">{sub}</p></div>')

# ---------- cible de position ----------
def target():
    rnd = random.Random(3)
    o = ['<svg role="img" aria-label="Écart entre la position mesurée en direct et la position de référence, sur 24 heures" viewBox="-50 -50 100 100" style="width:148px;height:148px;flex:none">']
    for r in (39, 26, 13):
        o.append(f'<circle r="{r}" fill="{C["p2"] if r == 39 else "none"}" stroke="{C["line"]}"/>')
    o.append(f'<path d="M-39 0H39M0-39V39" stroke="{C["line"]}"/>')
    for _ in range(46):
        o.append(f'<circle cx="{rnd.gauss(2,7):.1f}" cy="{rnd.gauss(-2,8):.1f}" r="1.300" fill="{C["ink2"]}" fill-opacity=".55"/>')
    o.append(f'<circle cx="9.100" cy="-10.400" r="3.200" fill="{C["ok"]}" stroke="{C["p"]}" stroke-width="1.200"/>')
    o.append(f'<path d="M-3.500 0h7M0-3.500v7" stroke="{C["ink"]}" stroke-width="1.400"/>')
    o.append(f'<text x="2" y="-27.500" font-family="{MONO}" font-size="6" fill="{C["mut"]}">20 mm</text><text x="2" y="-40.500" font-family="{MONO}" font-size="6" fill="{C["mut"]}">30 mm</text></svg>')
    return "".join(o)

def chipc(kind, text):
    col = {"ok": C["ok"], "warn": C["warn"], "err": C["err"], "mut": C["ink2"]}[kind]
    ic = {"ok": "check", "warn": "warn", "err": "stop", "mut": "clock"}[kind]
    return (f'<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid {a(col,33)};'
            f'background:{a(col,10)};color:{col};font-size:12.500px;font-weight:600;white-space:nowrap">{ico(ic,14,col,2)}{text}</span>')

def panel_head(icon, title, meta=""):
    m = f'<span style="margin-left:auto;font-family:{MONO};font-size:12px;color:{C["mut"]};text-align:right">{meta}</span>' if meta else ""
    return (f'<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:{C["mut"]};display:flex">{ico(icon,18)}</span>'
            f'<h2 style="margin:0;font-family:{DISP};font-size:18px;font-weight:600;letter-spacing:-.01em">{title}</h2>{m}</div>')

def btn(text, icon=None, kind="ghost", col=None):
    if kind == "solid":
        st = f'background:{col};color:{C["onacc"]};border:1px solid {col}'
    else:
        st = f'background:transparent;color:{C["ink"]};border:1px solid {C["line"]}'
    i = ico(icon, 16, "currentColor", 2) if icon else ""
    return (f'<button type="button" style="display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;'
            f'font:600 14px \'IBM Plex Sans\',sans-serif;cursor:pointer;{st}">{i}{text}</button>')

def kv(k, v, col=None):
    return (f'<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid {C["line"]}">'
            f'<span style="font-size:13px;color:{C["mut"]}">{k}</span><span style="font-family:{MONO};font-size:13.500px;color:{col or C["ink"]};text-align:right">{v}</span></div>')

def node(icon, title, host, chip, facts, col, last=False, broken=False):
    linec = f'border-left:2px {"dashed" if broken else "solid"} {col if broken else C["line"]}'
    tail = "" if last else f'<div aria-hidden="true" style="flex:1;min-height:14px;{linec}"></div>'
    h = f'<span style="font-family:{MONO};font-size:12px;color:{C["mut"]};overflow-wrap:anywhere">{host}</span>' if host else ""
    return (f'<div style="display:flex;gap:14px"><div style="display:flex;flex-direction:column;align-items:center;gap:6px">'
            f'<div style="width:40px;height:40px;border-radius:11px;background:{C["p2"]};border:1px solid {a(col,40)};color:{col};display:flex;align-items:center;justify-content:center">{ico(icon,20)}</div>{tail}</div>'
            f'<div style="flex:1;min-width:0;padding-bottom:{0 if last else 18}px;display:flex;flex-direction:column;gap:6px">'
            f'<div style="display:flex;align-items:center;gap:8px 10px;flex-wrap:wrap"><span style="font-size:15px;font-weight:600">{title}</span>{chip}</div>{h}'
            f'<p style="margin:0;font-size:13.500px;line-height:1.5;color:{C["ink2"]}">{facts}</p></div></div>')

def alert_card(kind, title, body, since, actions):
    col = C[kind]; ic = "warn" if kind == "warn" else "stop"
    return (f'<div style="display:flex;gap:14px;padding:16px;border-radius:12px;background:{a(col,8)};border:1px solid {a(col,35)}">'
            f'<span style="color:{col};display:flex;padding-top:1px">{ico(ic,22,col,1.900)}</span><div style="flex:1;min-width:0;display:flex;flex-direction:column;gap:8px">'
            f'<div style="display:flex;gap:6px 12px;flex-wrap:wrap;align-items:baseline"><h3 style="margin:0;font-size:15.500px;font-weight:600">{title}</h3>'
            f'<span style="font-family:{MONO};font-size:12px;color:{C["ink2"]}">{since}</span></div>'
            f'<p style="margin:0;font-size:14px;line-height:1.55;color:{C["ink2"]}">{body}</p><div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:4px">{actions}</div></div></div>')

def journal(rows):
    o = []
    for t, txt, kind in rows:
        col = {"ok": C["ok"], "warn": C["warn"], "err": C["err"], "mut": C["mut"]}[kind]
        o.append(f'<div style="display:flex;gap:12px;align-items:baseline;padding:10px 0;border-top:1px solid {C["line"]}">'
                 f'<span style="font-family:{MONO};font-size:12px;color:{C["mut"]};flex:0 0 82px">{t}</span>'
                 f'<span aria-hidden="true" style="width:8px;height:8px;border-radius:50%;background:{col};flex:none;position:relative;top:-1px"></span>'
                 f'<span style="font-size:13.500px;line-height:1.5;color:{C["ink2"]}">{txt}</span></div>')
    return "".join(o)

CSS = """
body{margin:0}
a{color:%(ink2)s;text-decoration:none}a:hover{color:%(ink)s}
button:hover{filter:brightness(1.12)}
.app{min-height:100vh;container-type:inline-size;background:%(bg)s;color:%(ink)s;font-family:'IBM Plex Sans',system-ui,sans-serif;font-size:15px;line-height:1.4}
.app *{box-sizing:border-box}
.top{background:%(p)s;border-bottom:1px solid %(line)s}
.bar{display:flex;align-items:center;gap:12px;padding:12px 16px 8px}
.nm{font-size:17px}.code{display:none}
.tabs{display:flex;gap:2px;overflow-x:auto;padding:0 8px;scrollbar-width:none}
.tabs a{flex:none;display:flex;align-items:center;gap:8px;min-height:48px;padding:0 12px;font-size:14px;font-weight:500;color:%(mut)s;border-bottom:2px solid transparent}
.tabs a.on{color:%(ink)s;border-bottom-color:%(ink)s}
.subs{display:flex;gap:6px;overflow-x:auto;padding:12px 16px 0;scrollbar-width:none}
.subs a{flex:none;display:flex;align-items:center;min-height:36px;padding:0 14px;border-radius:999px;font-size:13.500px;font-weight:500;color:%(ink2)s;border:1px solid %(line)s}
.subs a.on{background:%(ink)s;color:%(bg)s;border-color:%(ink)s}
.wrap{max-width:1440px;margin:0 auto}
.main{min-width:0;padding:16px 16px 32px;display:flex;flex-direction:column;gap:16px}
.g{display:grid;grid-template-columns:minmax(0,1fr);gap:16px}
.p{background:%(p)s;border:1px solid %(line)s;border-radius:16px;padding:18px;min-width:0}
.h1{font-size:31px}.kpi{font-size:26px}.clock{display:none}
@container (min-width:900px){
.bar{padding:14px 36px 6px;gap:18px}.nm{font-size:20px}.code{display:inline}.tabs{padding:0 28px}.subs{padding:18px 36px 0}
.main{padding:20px 36px 44px;gap:20px}
.g{grid-template-columns:repeat(12,minmax(0,1fr));gap:20px}
.c3{grid-column:span 3}.c4{grid-column:span 4}.c5{grid-column:span 5}.c6{grid-column:span 6}.c7{grid-column:span 7}.c8{grid-column:span 8}.c12{grid-column:span 12}
.p{padding:24px}
.h1{font-size:46px}.kpi{font-size:32px}.clock{display:flex}
.g3{grid-template-columns:minmax(0,1fr);gap:26px}
}
""" % C
VARS = lambda P, sel: sel + "{" + ";".join(f"--{k}:{v}" for k, v in P.items()) + "}"
CSS += VARS({**NEU_DARK, **PAL_STD, **INK_SAME}, ".app") + "\n" + VARS(PAL_CB, ".app.cb") + "\n" + VARS({**NEU_LIGHT, **PAL_LIGHT, **INK_LIGHT}, ".app.light") + "\n" + VARS({**PAL_LIGHT_CB, **INK_LIGHT_CB}, ".app.light.cb") + "\n" + """
.cb .hw{background-image:repeating-linear-gradient(135deg,transparent 0 3px,var(--hatch) 3px 5px)}
.cb .he{background-image:repeating-linear-gradient(45deg,transparent 0 3px,var(--hatch) 3px 5px),repeating-linear-gradient(135deg,transparent 0 3px,var(--hatch) 3px 5px)}
.sweep{transform-box:fill-box;transform-origin:center;animation:spin 14s linear infinite}
.live{animation:pulse 2.4s ease-in-out infinite}
.now{animation:blink 1.6s ease-in-out infinite}
@keyframes spin{to{transform:rotate(360deg)}}
@keyframes pulse{0%,100%{box-shadow:0 0 0 0 color-mix(in srgb,var(--ink) 45%,transparent)}60%{box-shadow:0 0 0 7px transparent}}
@keyframes blink{50%{opacity:.35}}
.still .sweep,.still .live,.still .now{animation:none}.still .sweep{display:none}
@media (prefers-reduced-motion:reduce){.sweep,.live,.now{animation:none}.sweep{display:none}}
.stale{display:flex;flex-direction:column;gap:16px;filter:grayscale(1)}
.stale .sweep,.stale .live,.stale .now{animation:none}.stale .sweep{display:none}
/* Animations (décision du propriétaire du 08/12/2026). Toutes s'arrêtent avec « Arrêter les animations »
   et avec le réglage « réduire les animations » de l'appareil. */
.app{position:relative}
.app::before{content:"";position:absolute;z-index:60;top:0;left:0;right:0;height:2px;background:var(--G);transform-origin:left;opacity:0;pointer-events:none;animation:load 1.1s ease-out}
@keyframes load{0%{opacity:1;transform:scaleX(0)}70%{opacity:1;transform:scaleX(1)}100%{opacity:0;transform:scaleX(1)}}
.app section.p{animation:rise .5s cubic-bezier(.2,.7,.2,1) both}
.app section.p:nth-child(2){animation-delay:.06s}.app section.p:nth-child(3){animation-delay:.12s}.app section.p:nth-child(4){animation-delay:.18s}
.app section.p:nth-child(5){animation-delay:.24s}.app section.p:nth-child(6){animation-delay:.3s}.app section.p:nth-child(n+7){animation-delay:.36s}
@keyframes rise{from{opacity:0;transform:translateY(10px)}}
.kpi{border-radius:6px;animation:tick 9s ease-out infinite}
:nth-child(2)>*>.kpi{animation-delay:-6.5s}:nth-child(3)>*>.kpi{animation-delay:-3.5s}:nth-child(4)>*>.kpi{animation-delay:-1.5s}
@keyframes tick{0%,9%,100%{background:transparent;box-shadow:0 0 0 0 transparent}2%{background:color-mix(in srgb,var(--G) 16%,transparent);box-shadow:0 0 0 5px color-mix(in srgb,var(--G) 16%,transparent)}}
.draw{animation:draw 1.2s ease-out both}
@keyframes draw{from{clip-path:inset(0 100% 0 0)}to{clip-path:inset(0 0 0 0)}}
.grow{transform-origin:left center;animation:grow .8s cubic-bezier(.2,.7,.2,1) both}
@keyframes grow{from{transform:scaleX(0)}}
.ping{transform-box:fill-box;transform-origin:center;opacity:0;pointer-events:none;animation:ping 2.8s ease-out infinite}
@keyframes ping{0%{opacity:.9;transform:scale(.6)}70%,100%{opacity:0;transform:scale(2.6)}}
.app a,.app button,.app .tbl tr{transition:background-color .15s ease,border-color .15s ease,color .15s ease,transform .1s ease,filter .15s ease}
.app button:active{transform:scale(.97)}
.app .tbl tbody tr:hover{background:color-mix(in srgb,var(--ink) 5%,transparent)}
.stalebar,.offbar{animation:drop .45s cubic-bezier(.2,.7,.2,1) both}
@keyframes drop{from{opacity:0;transform:translateY(-14px)}}
.stale{animation:grey .9s ease-out both}
@keyframes grey{from{filter:grayscale(0)}}
.stale .kpi,.stale .ping{animation:none}
.app.still::before,.still *,.still *::before,.still *::after{animation:none!important;transition:none!important}
@media (prefers-reduced-motion:reduce){.app::before,.app *,.app *::before,.app *::after{animation:none!important;transition:none!important}}
.stalebar{margin:0;display:flex;align-items:center;gap:8px;padding:10px 14px;border-radius:12px;border:1px dashed var(--ink2);color:var(--ink2);font-size:13.5px}
@container (min-width:900px){.stale{gap:20px}}
.subrow{display:flex;align-items:center;justify-content:space-between;gap:10px 16px;flex-wrap:wrap}
.opts{display:flex;gap:8px;flex-wrap:wrap;padding:0 16px}
.tg{display:flex;align-items:center;gap:12px;min-height:44px;padding:0 14px 0 10px;border-radius:12px;border:1px solid var(--line);background:var(--p);color:var(--ink2);font:500 13.5px 'IBM Plex Sans',sans-serif;cursor:pointer}
.tg .k{position:relative;width:34px;height:20px;border-radius:10px;background:var(--line);flex:none;transition:background .2s}
.tg .k::after{content:"";position:absolute;top:3px;left:3px;width:14px;height:14px;border-radius:50%;background:var(--mut);transition:transform .2s,background .2s}
.tg[aria-pressed="true"]{color:var(--ink);border-color:var(--ink2)}
.tg[aria-pressed="true"] .k{background:var(--ink)}.tg[aria-pressed="true"] .k::after{transform:translateX(14px);background:var(--bg)}
.still .tg .k,.still .tg .k::after{transition:none}
.top>.wrap{position:relative}
.dispb{display:flex;align-items:center;gap:8px;height:44px;min-width:44px;padding:0 12px;border-radius:12px;background:var(--p2);border:1px solid var(--line);color:var(--ink);font:500 14px 'IBM Plex Sans',sans-serif;cursor:pointer;justify-content:center}
.dispb[aria-expanded="true"]{border-color:var(--ink2)}
.menu{position:absolute;z-index:40;top:66px;right:12px;left:12px;display:flex;flex-direction:column;gap:14px;padding:18px;border-radius:16px;background:var(--p);border:1px solid var(--line);box-shadow:0 18px 50px rgba(0,0,0,.35)}
.menu .x{width:44px;height:44px;border-radius:10px;border:0;background:transparent;color:var(--ink2);display:flex;align-items:center;justify-content:center;cursor:pointer}
.mrow{display:flex;flex-direction:column;gap:8px}.ml{font-size:12.5px;color:var(--mut)}
.seg{display:grid;grid-template-columns:1fr 1fr;padding:3px;border-radius:12px;background:var(--p2);border:1px solid var(--line)}
.seg button{display:flex;align-items:center;justify-content:center;gap:8px;min-height:40px;border:0;border-radius:9px;background:transparent;color:var(--ink2);font:500 14px 'IBM Plex Sans',sans-serif;cursor:pointer}
.seg button[aria-pressed="true"]{background:var(--ink);color:var(--bg)}
.menu .tg{width:100%;padding:10px 14px 10px 12px;min-height:56px}
.tg small{display:block;font-size:12px;color:var(--mut);font-weight:400;margin-top:2px}
.rx{display:grid;grid-auto-flow:column;grid-auto-columns:minmax(260px,82%);gap:12px;overflow-x:auto;scrollbar-width:none;margin:0 -16px;padding:0 16px}
.rxc:hover{border-color:var(--mut)}.dispb .lg{display:none}
@container (min-width:900px){.menu{left:auto;right:36px;width:360px;top:72px}.rx{grid-auto-flow:row;grid-template-columns:repeat(4,minmax(0,1fr));margin:0;padding:0;overflow:visible}.dispb .lg{display:inline}}
"""


DEV = "d"   # "d" bureau, "t" téléphone : sert aux liens entre écrans
TABS = [("etat","État","home"),("reglages","Réglages","sliders"),("enregistrements","Enregistrements","disk"),
        ("flux","Flux","flux"),("diagnostics","Diagnostics","search"),("systeme","Système","chip")]
HOME_SUBS = ["Vue d'ensemble","Ciel et signal","Position","Liaisons","Journal"]
def target_file(tab, dev=None):
    dev = dev or DEV
    if tab == "etat": return "Main.dc.html" if dev == "d" else "Telephone-normal.dc.html"
    stem = {"reglages":"Reglages","enregistrements":"Enregistrements","flux":"Flux","diagnostics":"Diagnostics","systeme":"Systeme"}[tab]
    return f"{stem}.dc.html" if dev == "d" else f"Telephone-{stem.lower()}.dc.html"

SUB_KEYS = {
 "etat": [None, "ciel", "position", "liaisons", "journal"],
 "reglages": [None, "r2", "r3", "station", "avance", "appairage", "appairage-debut", "appairage-refuse", "appairage-relie"],
 "enregistrements": [None, "r1", "r2", "r3"],
 "flux": [None, "qualite", "dispo", "detail"],
 "diagnostics": [None, "recepteurs", "reseau", "machine", "journaux"],
 "systeme": [None, "programme", "recepteurs", "maj", "sauvegardes", "disques", "arret"],
}
STEM = {"etat": "Etat", "reglages": "Reglages", "enregistrements": "Enregistrements", "flux": "Flux", "diagnostics": "Diagnostics", "systeme": "Systeme"}
def sub_file(tab, i, dev=None):
    dev = dev or DEV
    key = SUB_KEYS[tab][i]
    if key is None: return target_file(tab, dev)
    return f"{STEM[tab]}-{key}.dc.html" if dev == "d" else f"Telephone-{STEM[tab].lower()}-{key}.dc.html"

def chrome(active, subs, sub_on, nb=0, col=None, diag_nb=None):
    col = col or C["warn"]
    navh = ""
    for key, label, icon in TABS:
        on = key == active
        extra = ""
        if key == "diagnostics" and diag_nb:
            extra = f'<span style="min-width:20px;height:20px;padding:0 6px;border-radius:10px;background:{diag_nb[1]};color:{C["onacc"]};font:600 11.5px {MONO};display:inline-flex;align-items:center;justify-content:center">{diag_nb[0]}</span>'
        navh += f'<a href="{target_file(key)}" class="{"on" if on else ""}"{" aria-current=\"page\"" if on else ""}>{ico(icon,18)}<span>{label}</span>{extra}</a>'
    subh = "".join(f'<a href="{sub_file(active, i)}" class="{"on" if i == sub_on else ""}"{" aria-current=\"page\"" if i == sub_on else ""}>{t}</a>' for i, t in enumerate(subs))
    tab_label = dict((k, l) for k, l, _ in TABS)[active]
    mark = f'<svg role="img" aria-label="RTK Community" width="38" height="38" viewBox="0 0 36 36" style="flex:none"><rect width="36" height="36" rx="10" fill="{C["ink"]}"/><circle cx="18" cy="21" r="3" fill="{C["bg"]}"/><path d="M11 21a7 7 0 0 1 14 0M6.500 21a11.500 11.500 0 0 1 23 0" fill="none" stroke="{C["bg"]}" stroke-width="2.400" stroke-linecap="round"/></svg>'
    badge = (f'<span style="position:absolute;top:-4px;right:-4px;min-width:20px;height:20px;padding:0 5px;border-radius:10px;background:{col};color:{C["onacc"]};font:600 12px {MONO};display:flex;align-items:center;justify-content:center">{nb}</span>' if nb else "")
    top = f'''<header class="top"><div class="wrap"><div class="bar">
{mark}
<div style="flex:1 1 0;min-width:0"><div style="font-size:11px;font-weight:600;letter-spacing:.14em;text-transform:uppercase;color:{C["mut"]}">Station RTK Community</div>
<div style="display:flex;align-items:center;gap:4px 10px;flex-wrap:wrap"><span class="nm" style="font-family:{DISP};font-weight:600;letter-spacing:-.01em;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;max-width:100%">Ferme des Quatre-Vents</span>
<span class="code" style="font-family:{MONO};font-size:12px;padding:2px 8px;border-radius:6px;border:1px solid {C["line"]};color:{C["ink2"]}">QVNT</span></div></div>
<div class="clock" style="align-items:center;gap:8px;font-family:{MONO};font-size:13px;color:{C["ink2"]}">{ico("clock",16,C["mut"])}dim. 6 déc. 2026 · 10:29</div>
<div style="display:flex;gap:8px;flex:none">
<button type="button" class="dispb" aria-expanded="{{{{menuExpanded}}}}" aria-controls="affichage" onClick="{{{{toggleMenu}}}}">{ico("display",20)}<span class="lg">Affichage</span></button>
<button type="button" aria-label="Alertes : {nb} en cours" style="position:relative;width:44px;height:44px;border-radius:12px;background:{C["p2"]};border:1px solid {C["line"]};color:{C["ink"]};display:flex;align-items:center;justify-content:center;cursor:pointer">{ico("bell",20)}{badge}</button>
<button type="button" aria-label="Compte" style="width:44px;height:44px;border-radius:12px;background:{C["p2"]};border:1px solid {C["line"]};color:{C["ink"]};display:flex;align-items:center;justify-content:center;cursor:pointer">{ico("user",20)}</button>
</div></div>
<nav class="tabs" aria-label="Rubriques">{navh}</nav>
<sc-if value="{{{{menuOpen}}}}" hint-placeholder-val="{{{{false}}}}">
<div id="affichage" class="menu" role="dialog" aria-label="Affichage">
<div style="display:flex;align-items:center;justify-content:space-between;gap:12px"><span style="font-family:{DISP};font-size:17px;font-weight:600">Affichage</span>
<button type="button" class="x" aria-label="Fermer" onClick="{{{{toggleMenu}}}}">{ico("close",18)}</button></div>
<div class="mrow"><span class="ml">Langue</span><div class="seg" role="group" aria-label="Langue">
<button type="button" aria-pressed="{{{{frPressed}}}}" onClick="{{{{setFr}}}}">Français</button><button type="button" aria-pressed="{{{{enPressed}}}}" onClick="{{{{setEn}}}}">English</button></div></div>
<div class="mrow"><span class="ml">Thème</span><div class="seg" role="group" aria-label="Thème">
<button type="button" aria-pressed="{{{{darkPressed}}}}" onClick="{{{{setDark}}}}">{ico("moon",16)}Sombre</button><button type="button" aria-pressed="{{{{lightPressed}}}}" onClick="{{{{setLight}}}}">{ico("sun",16)}Clair</button></div></div>
<button type="button" class="tg" aria-pressed="{{{{cbPressed}}}}" onClick="{{{{toggleCb}}}}">{ico("eye",18)}<span style="flex:1;text-align:left">Couleurs pour daltoniens<small>bleu, jaune et vermillon, avec des motifs</small></span><span class="k" aria-hidden="true"></span></button>
<button type="button" class="tg" aria-pressed="{{{{stillPressed}}}}" onClick="{{{{toggleStill}}}}">{ico("pause",18)}<span style="flex:1;text-align:left">Arrêter les animations<small>aussi arrêtées si l'appareil le demande</small></span><span class="k" aria-hidden="true"></span></button>
<p style="margin:0;font-size:12px;color:{C["mut"]}">Ces choix sont gardés sur cet appareil.</p>
</div></sc-if></div></header>
<div class="wrap subrow"><nav class="subs" aria-label="Sous-rubriques : {tab_label}" style="flex:1 1 auto;min-width:0">{subh}</nav>
</div>'''

    return top

def build(state):
    sats = sats_for(state)
    used = sum(d["used"] for d in sats); seen = len(sats)
    weak = sum(1 for d in sats if d["used"] and d["cn"] < 35) + (seen-used if state == "alerte" else 0)
    moy = round(sum(d["cn"] for d in sats if d["used"])/used)
    sat, sig, deb = series(state, used, moy)
    S = dict(
      normal=dict(col=C["ok"], icon="check", word="En service",
        h1="La station diffuse.",
        sub="Les 3 récepteurs envoient leurs corrections sans interruption depuis 7 h 11 min. 11 rovers servis en ce moment.",
        debit="5,8", debc=C["ink"], sigc=C["ink"], dispo="99,58", nb=0),
      alerte=dict(col=C["warn"], icon="warn", word="À surveiller",
        h1="La station diffuse, deux points à surveiller.",
        sub="Les 3 récepteurs diffusent et les rovers reçoivent leurs corrections. Le récepteur 1 voit son signal faiblir au sud-ouest, et la liaison au hub décroche par moments.",
        debit="5,6", debc=C["ink"], sigc=C["warn"], dispo="99,58", nb=2),
      panne=dict(col=C["err"], icon="stop", word="Diffusion arrêtée",
        h1="La station ne diffuse plus.",
        sub="Arrêt depuis 09:42, soit 47 min, sur les 3 récepteurs. Les rovers ne reçoivent plus aucune correction de cette base.",
        debit="0", debc=C["err"], sigc=C["ink"], dispo="96,32", nb=1),
    )[state]
    col = S["col"]

    # bande de disponibilité : 96 quarts d'heure
    seg = []
    for i in range(96):
        c = C["ok"]
        if i == 66: c = C["warn"]
        if state == "alerte" and i >= 90: c = C["warn"]
        if state == "panne" and i >= 93: c = C["err"]
        op = "1" if c != C["ok"] else ".55"
        cls = {C["warn"]: "hw", C["err"]: "he"}.get(c, "")
        if i == 95: cls += " now"
        seg.append(f'<div class="{cls}" style="flex:1 1 0;height:{26 if c != C["ok"] else 18}px;border-radius:2px;background:{c};opacity:{op}"></div>')
    strip_note = {"normal": "Une coupure de 6 min à 03:12, reprise automatique.",
                  "alerte": "Diffusion maintenue. Signal affaibli depuis 08:52.",
                  "panne": "Arrêt en cours depuis 09:42. Coupure de 6 min à 03:12."}[state]

    def kpi(label, val, unit, c=C["ink"], sub=""):
        return (f'<div style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:{C["p2"]};min-width:0">'
                f'<span style="font-size:12.500px;color:{C["mut"]}">{label}</span>'
                f'<div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap"><span class="kpi" style="font-family:{MONO};font-weight:500;letter-spacing:-.02em;color:{c};line-height:1">{val}</span>'
                f'<span style="font-size:13px;color:{C["ink2"]}">{unit}</span></div><span style="font-size:12px;color:{C["mut"]}">{sub}</span></div>')

    hero_actions = ""
    if state == "panne":
        hero_actions = f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:6px">{btn("Relancer la liaison","retry","solid",C["err"])}{btn("Diagnostic réseau","flux")}</div>'
    if state == "alerte":
        hero_actions = f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:6px">{btn("Voir les 2 alertes","arrow","solid",C["warn"])}</div>'

    hero = f'''<section class="p" style="border-color:{a(col,40)};background:linear-gradient(0deg,{C["p"]},{C["p"]})">
<div class="g" style="align-items:center">
<div class="c7" style="display:flex;flex-direction:column;gap:14px;min-width:0">
<div style="display:flex;align-items:center;gap:10px">{chipc({"normal":"ok","alerte":"warn","panne":"err"}[state], S["word"])}<span style="display:inline-flex;align-items:center;gap:8px;font-family:{MONO};font-size:12px;color:{C["mut"]}"><span class="live" aria-hidden="true" style="width:8px;height:8px;border-radius:50%;background:{C["ink2"]}"></span>en direct · relevé à 10:29:14</span></div>
<h1 class="h1" style="margin:0;font-family:{DISP};font-weight:600;line-height:1.04;letter-spacing:-.025em;text-wrap:balance">{S["h1"]}</h1>
<p style="margin:0;font-size:16px;line-height:1.55;color:{C["ink2"]};max-width:56ch">{S["sub"]}</p>{hero_actions}
</div>
<div class="c5" style="display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px">
{kpi("Récepteurs qui diffusent", "0" if state=="panne" else "3", "sur 3", C["err"] if state=="panne" else C["ink"], "4 au maximum")}
{kpi("Rovers servis", "0" if state=="panne" else "11", "en ce moment", C["err"] if state=="panne" else C["ink"], "7 + 3 + 1" if state!="panne" else "plus aucun")}
{kpi("Débit envoyé", {"normal":"14,2","alerte":"14,0","panne":"0"}[state], "kb/s", S["debc"], "les 3 récepteurs")}
{kpi("Disponibilité 24 h", S["dispo"], "%", C["ink"], "objectif 99,5 %")}
</div>
<div class="c12" style="display:flex;flex-direction:column;gap:8px;min-width:0">
<div role="img" aria-label="Diffusion sur les dernières 24 heures, par quart d'heure" style="display:flex;gap:2px;align-items:flex-end;height:26px">{"".join(seg)}</div>
<div style="display:flex;justify-content:space-between;gap:12px;flex-wrap:wrap;font-size:12px;color:{C["mut"]}"><span style="font-family:{MONO}">hier 10:30</span><span>{strip_note}</span><span style="font-family:{MONO}">maintenant</span></div>
</div>
</div>
</section>'''

    RX = [("1","Toit nord","Septentrio mosaic-X5","QVNT",f"{used}/{seen}",str(moy),S["debit"],{"normal":"ok","alerte":"warn","panne":"err"}[state]),
          ("2","Mât sud","Unicore UM980","QVNS","31/34","43","5,1" if state!="panne" else "0","ok" if state!="panne" else "err"),
          ("3","Banc d'essai","Quectel LC29H","QVNE","24/29","38","3,3" if state!="panne" else "0","ok" if state!="panne" else "err")]
    WORD = {"ok":"Diffuse","warn":"À surveiller","err":"Arrêté"}
    cards = []
    for n, nm, mdl, mp, sv, cn, kb, k in RX:
        on = n == "1"
        bd = C["ink2"] if on else C["line"]
        cards.append(f'''<a href="#" class="rxc"{' aria-current="true"' if on else ''} style="display:flex;flex-direction:column;gap:12px;padding:16px;border-radius:14px;border:1px solid {bd};background:{C["p2"] if on else C["p"]};color:{C["ink"]};min-width:0">
<div style="display:flex;align-items:center;gap:10px"><span style="width:28px;height:28px;border-radius:8px;flex:none;display:flex;align-items:center;justify-content:center;font:600 13px {MONO};background:{C["ink"] if on else C["p2"]};color:{C["bg"] if on else C["ink2"]};border:1px solid {C["line"]}">{n}</span>
<span style="flex:1;min-width:0"><span style="display:block;font-size:15px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis">{nm}</span><span style="display:block;font-size:12px;color:{C["mut"]};white-space:nowrap;overflow:hidden;text-overflow:ellipsis">{mdl}</span></span>{chipc(k, WORD[k])}</div>
<div style="display:flex;gap:6px 16px;flex-wrap:wrap;align-items:baseline;font-size:12px;color:{C["mut"]}"><span style="font-family:{MONO};font-size:12px;padding:2px 7px;border-radius:6px;border:1px solid {C["line"]};color:{C["ink2"]}">{mp}</span>
<span><b style="font:500 15px {MONO};color:{C["ink"]}">{sv}</b> sat.</span><span><b style="font:500 15px {MONO};color:{C["warn"] if k=="warn" else C["ink"]}">{cn}</b> dB-Hz</span><span><b style="font:500 15px {MONO};color:{C["err"] if kb=="0" else C["ink"]}">{kb}</b> kb/s</span></div></a>''')
    cards.append(f'''<a href="#" class="rxc" style="display:flex;flex-direction:column;align-items:center;justify-content:center;gap:6px;padding:16px;border-radius:14px;border:1px dashed {C["line"]};color:{C["ink2"]};min-height:104px;text-align:center">
<span style="width:32px;height:32px;border-radius:50%;border:1px solid {C["line"]};display:flex;align-items:center;justify-content:center">{ico("plus",18)}</span><span style="font-size:14px;font-weight:600;color:{C["ink"]}">Ajouter un récepteur</span><span style="font-size:12px;color:{C["mut"]}">3 sur 4 branchés</span></a>''')
    rxrow = f'''<section aria-labelledby="rxh" style="display:flex;flex-direction:column;gap:12px">
<div style="display:flex;align-items:baseline;gap:10px"><h2 id="rxh" style="margin:0;font-family:{DISP};font-size:18px;font-weight:600">Récepteurs</h2><span style="font-size:13px;color:{C["mut"]}">choisissez celui à détailler</span></div>
<div class="rx">{"".join(cards)}</div>
<div style="display:flex;align-items:center;gap:12px;flex-wrap:wrap;margin-top:12px;padding-top:18px;border-top:1px solid {C["line"]}"><span style="font-size:12px;font-weight:600;letter-spacing:.12em;text-transform:uppercase;color:{C["mut"]}">Détail</span>
<span style="font-family:{DISP};font-size:24px;font-weight:600;letter-spacing:-.01em">Récepteur 1 · Toit nord</span><span style="font-size:13px;color:{C["ink2"]}">Septentrio mosaic-X5, point de montage QVNT</span></div></section>'''
    sky_meta = f"{used} utilisés · {seen} vus"
    legend = "".join(f'<span style="display:inline-flex;align-items:center;gap:6px;font-size:13px;color:{C["ink2"]}">{legend_shape(s)}{NAME[s]} <span style="font-family:{MONO};color:{C["ink"]}">{sum(1 for d in sats if d["s"]==s and d["used"])}</span></span>' for s in "GERB")
    sky_note = (f'<p style="margin:0;font-size:13px;color:{C["warn"]};display:flex;gap:8px;align-items:flex-start">{ico("warn",16,C["warn"],2)}<span>Zone hachurée : signal affaibli entre 185° et 265°, sous 60° de hauteur.</span></p>'
                if state == "alerte" else f'<p style="margin:0;font-size:12.500px;color:{C["mut"]}">Centre : zénith. Cercles : 60° et 30° de hauteur. Pointillé : masque à 10°. Contour vide : satellite vu mais pas utilisé.</p>')
    sky = f'''<section class="p c5">{panel_head("antenna","Carte du ciel",sky_meta)}
<div style="display:flex;flex-direction:column;gap:16px">{skyplot(state, sats)}
<div style="display:flex;gap:8px 18px;flex-wrap:wrap;justify-content:center">{legend}</div>{sky_note}</div></section>'''

    sig_meta = "seuil 35 dB-Hz"
    sig_foot = (f'<span style="display:inline-flex;align-items:center;gap:6px"><span aria-hidden="true" class="hw" style="width:12px;height:12px;border-radius:2px;background:{C["warn"]}"></span>sous le seuil : {weak}</span>'
                f'<span style="display:inline-flex;align-items:center;gap:6px"><span aria-hidden="true" style="width:10px;height:10px;border-radius:2px;border:1px dashed {C["mut"]}"></span>non utilisé : {seen-used}</span>')
    sigp = f'''<section class="p c4">{panel_head("flux","Force du signal",sig_meta)}
<div style="display:flex;flex-direction:column;gap:18px">{bars(sats)}
<div style="display:flex;gap:8px 18px;flex-wrap:wrap;font-size:12.500px;color:{C["ink2"]};padding-top:12px;border-top:1px solid {C["line"]}">{sig_foot}</div></div></section>'''

    pos = f'''<section class="p c3">{panel_head("pin","Position")}
<div style="display:flex;flex-direction:column;gap:16px">
<div>{chipc("ok","Référence figée")}</div>
<div style="display:flex;flex-direction:column;gap:10px">
<div><div style="font-size:12.500px;color:{C["mut"]}">Latitude</div><div style="font-family:{MONO};font-size:19px;font-weight:500">45,500 000 00° N</div></div>
<div><div style="font-size:12.500px;color:{C["mut"]}">Longitude</div><div style="font-family:{MONO};font-size:19px;font-weight:500">1,500 000 00° O</div></div>
<div><div style="font-size:12.500px;color:{C["mut"]}">Hauteur sur l'ellipsoïde</div><div style="font-family:{MONO};font-size:19px;font-weight:500">87,412 m</div></div>
</div>
<div style="display:flex;gap:14px;align-items:center;flex-wrap:wrap">{target()}
<div style="flex:1 1 110px;display:flex;flex-direction:column;gap:2px"><span style="font-size:12.500px;color:{C["mut"]}">Écart en direct</span><span style="font-family:{MONO};font-size:26px;font-weight:500;color:{C["ok"]};line-height:1.1">11 mm</span><span style="font-size:12px;color:{C["mut"]}">alerte au-delà de 50 mm</span></div></div>
<div>{kv("Précision horizontale","± 8 mm")}{kv("Précision verticale","± 14 mm")}{kv("Moyenne","24 h, validée le 3 déc.")}{kv("Hauteur d'antenne","1,620 m")}</div>
</div></section>'''

    zc = [(200, 201, C["warn"])]
    zs = list(zc); zd = list(zc)
    if state == "alerte": zs.append((N-20, N-1, C["warn"]))
    if state == "panne": zd.append((N-10, N-1, C["err"]))
    curves = f'''<section class="p c8">{panel_head("clock","Dernières 24 heures","un point toutes les 5 min")}
<div class="g g3">
{chart_block("Satellites utilisés", sat[-1], "", C["G"], f"mini {min(sat)} · maxi {max(sat)}", chart(sat,24,36,C["G"],zs if state=="alerte" else zc), 36, 24)}
{chart_block("Signal moyen", fr(sig[-1],0), "dB-Hz", C["E"], f"mini {fr(min(sig),0)} · maxi {fr(max(sig),0)}", chart(sig,30,50,C["E"],zs), 50, 30)}
{chart_block("Débit envoyé", S["debit"], "kb/s", C["B"], "mini 0 · maxi " + fr(max(deb)), chart(deb,0,8,C["B"],zd), 8, 0)}
</div>
<p style="margin:16px 0 0;font-size:12.500px;color:{C["mut"]}">Bandes colorées : périodes signalées (coupure de 03:12{", signal affaibli depuis 08:52" if state=="alerte" else ""}{", arrêt en cours" if state=="panne" else ""}).</p></section>'''

    if state == "normal":
        n2 = node("hub","Hub","hub.rtkc.example",chipc("ok","Relié"),"Réponse en 38 ms. Dernier échange il y a 2 s. Réglages à jour, révision 214.",C["ok"])
        n3 = node("cast","Caster","caster.rtkc.example:2101",chipc("ok","Diffuse"),"Point de montage QVNT, NTRIP 2.0 chiffré. 7 rovers servis en ce moment.",C["ok"],last=True)
    elif state == "alerte":
        n2 = node("hub","Hub","hub.rtkc.example",chipc("warn","Instable"),"3 coupures brèves en 1 h, la plus longue de 18 s. Réponse en 412 ms au lieu de 40 ms d'habitude.",C["warn"],broken=True)
        n3 = node("cast","Caster","caster.rtkc.example:2101",chipc("ok","Diffuse"),"Point de montage QVNT, NTRIP 2.0 chiffré. 7 rovers servis en ce moment.",C["ok"],last=True)
    else:
        n2 = node("hub","Hub","hub.rtkc.example",chipc("err","Injoignable"),"Plus de réponse depuis 09:42. 31 essais, le prochain dans 24 s.",C["err"],broken=True)
        n3 = node("cast","Caster","caster.rtkc.example:2101",chipc("err","Injoignable"),"Plus rien ne part vers le point de montage QVNT depuis 09:42.",C["err"],last=True)
    n0 = node("antenna","Antenne et récepteur","",chipc("ok","Reçoit"),f"{used} satellites, 4 constellations, une mesure par seconde.",C["ok"])
    if state == "panne":
        n1 = node("box","Ce boîtier","192.168.1.57",chipc("err","Sans Internet"),"La passerelle 192.168.1.1 ne répond pas. Les mesures sont gardées sur le boîtier, place pour 61 jours.",C["err"],broken=True)
    else:
        n1 = node("box","Ce boîtier","192.168.1.57",chipc("ok","En marche"),"Allumé depuis 41 jours. Processeur 12 %, 46 °C, stockage libre 58 Go.",C["ok"])
    rtcm = "".join(f'<span style="font-family:{MONO};font-size:12px;padding:3px 8px;border-radius:6px;background:{C["p2"]};border:1px solid {C["line"]};color:{C["ink2"]}">{m}</span>' for m in ("1006","1033","1077","1087","1097","1127","1230"))
    links = f'''<section class="p c4">{panel_head("hub","Liaisons","de l'antenne aux rovers")}
<div style="display:flex;flex-direction:column">{n0}{n1}{n2}{n3}</div>
<div style="margin-top:18px;padding-top:14px;border-top:1px solid {C["line"]};display:flex;flex-direction:column;gap:8px"><span style="font-size:12.500px;color:{C["mut"]}">Messages RTCM {"envoyés" if state!="panne" else "prêts à partir"}</span><div style="display:flex;gap:6px;flex-wrap:wrap">{rtcm}</div></div></section>'''

    jr = [("03:18","Diffusion rétablie d'elle-même après 6 min d'arrêt.","ok"),
          ("03:12","Liaison au caster coupée : Internet absent sur le site.","warn"),
          ("hier 18:40","Nouveaux réglages reçus du hub, révision 214.","mut"),
          ("3 déc.","Position de référence validée par le hub.","mut")]
    if state == "normal":
        body = (f'<div style="display:flex;gap:14px;align-items:center;padding:16px;border-radius:12px;background:{C["p2"]}">'
                f'<span style="color:{C["ok"]};display:flex">{ico("check",26,C["ok"],1.800)}</span><div><div style="font-size:15.500px;font-weight:600">Aucune alerte en cours</div>'
                f'<div style="font-size:13.500px;color:{C["ink2"]}">Rien ne demande votre attention. Dernière alerte close cette nuit à 03:18.</div></div></div>')
        meta = "0 en cours"
    elif state == "alerte":
        body = (alert_card("warn","Signal affaibli au sud-ouest",f"{weak} satellites sont passés sous 35 dB-Hz dans la même direction. Cause fréquente : un obstacle nouveau devant l'antenne (branche, engin, bâche) ou de l'eau sur l'antenne.","depuis 08:52 · 1 h 37",btn("Voir le ciel en détail","antenna"))
                + alert_card("warn","Liaison au hub instable","3 coupures brèves en 1 h. L'envoi vers le caster n'est pas touché, mais le hub ne voit plus la station en continu.","depuis 09:31 · 58 min",btn("Tester la liaison","retry")))
        meta = "2 en cours"
        jr = [("09:31","Première coupure de la liaison au hub (18 s).","warn"),("08:52","Signal en baisse au sud-ouest.","warn")] + jr[:2]
    else:
        body = alert_card("err","Diffusion arrêtée : le boîtier n'a plus Internet","La passerelle du site (192.168.1.1) ne répond pas. Le récepteur fonctionne. À vérifier sur place : la box ou le routeur est allumé, le câble réseau du boîtier est branché, le forfait 4G n'est pas épuisé.","depuis 09:42 · 47 min",btn("Relancer la liaison","retry","solid",C["err"])+btn("Diagnostic réseau","flux"))
        meta = "1 en cours"
        jr = [("09:42","Hub et caster injoignables en même temps.","err")] + jr[:3]
    alerts = f'''<section class="p c7">{panel_head("bell","Alertes",meta)}
<div style="display:flex;flex-direction:column;gap:12px">{body}</div>
<div style="margin-top:18px"><div style="font-size:12.500px;color:{C["mut"]};margin-bottom:6px">Journal récent</div>{journal(jr)}</div></section>'''

    if state == "panne":
        upd_chip = chipc("mut","Vérification impossible")
        upd_txt = "Sans Internet, le boîtier ne peut ni chercher ni télécharger de mise à jour. Dernière vérification à 09:30 : la version 2.9.0 était proposée."
        upd_btn = f'<div style="font-size:13px;color:{C["mut"]}">L\'installation sera proposée au retour de la liaison.</div>'
    else:
        upd_chip = f'<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid {a(C["G"],33)};background:{a(C["G"],10)};color:{C["G"]};font-size:12.500px;font-weight:600">{ico("down",14,C["G"],2)}Mise à jour disponible</span>'
        upd_txt = "Version 2.9.0, publiée le 2 déc. 2026 : reprise plus rapide après une coupure Internet, suivi de BeiDou B2b, correctif de sécurité sur l'accès à cette page."
        upd_btn = (f'<div style="display:flex;gap:10px;flex-wrap:wrap">{btn("Installer la 2.9.0","down","solid",C["G"])}{btn("Lire les nouveautés")}</div>'
                   f'<div style="font-size:12.500px;color:{C["mut"]}">Source des mises à jour : (adresse réglée dans Réglages › Adresses et sources)</div>'
                   f'<div style="font-size:12.500px;color:{C["mut"]}">Environ 2 min, dont 40 s sans diffusion. Retour à la 2.8.1 possible.</div>')
    soft = f'''<section class="p c5">{panel_head("chip","Logiciel")}
<div style="display:flex;flex-direction:column;gap:16px">
<div style="display:flex;align-items:flex-end;gap:14px;flex-wrap:wrap"><div><div style="font-size:12.500px;color:{C["mut"]}">Version installée</div><div style="font-family:{MONO};font-size:34px;font-weight:500;letter-spacing:-.02em;line-height:1.1">2.8.1</div></div><div style="padding-bottom:6px">{upd_chip}</div></div>
<p style="margin:0;font-size:14px;line-height:1.55;color:{C["ink2"]}">{upd_txt}</p>{upd_btn}
<div>{kv("Installée le","12 nov. 2026")}{kv("Micrologiciel récepteur 1","4.14.4")}{kv("Micrologiciel récepteur 2","1.1.4")}{kv("Micrologiciel récepteur 3","1.32")}{kv("Numéro de série","RTK-0427-QV")}</div>
</div></section>'''

    top = chrome("etat", HOME_SUBS, 0, S["nb"], col)

    return f'''<div class="{{{{appClass}}}}">
{top}
<main class="main wrap">
{hero}
{rxrow}
<div class="g">{sky}{sigp}{pos}</div>
<div class="g">{curves}{links}</div>
<div class="g">{alerts}{soft}</div>
<footer style="font-size:12px;color:{C["mut"]};text-align:center;padding-top:4px">Maquette : toutes les valeurs sont inventées.</footer>
</main></div>'''

import re
def inks(html):
    # Les mots d'état prennent l'encre de texte (--okt, --warnt, --errt, --Gt, --Et) ; fonds, bordures et dessins gardent la couleur d'état.
    return re.sub(r'(?<![\w-])color:var\(--(ok|warn|err|G|E)\)', r'color:var(--\1t)', html)

def stale(html):
    """État « Station injoignable » : l'accueil normal, avec un bandeau en tête et les dernières valeurs en gris."""
    hero = f'''<section class="p" role="alert" style="border-color:{C["ink2"]}">
<div class="g" style="align-items:start">
<div class="c7" style="display:flex;flex-direction:column;gap:14px;min-width:0">
<div style="display:flex;align-items:center;gap:10px;flex-wrap:wrap">{chipc("mut","Station injoignable")}<span style="font-family:{MONO};font-size:12px;color:{C["mut"]}">dernier relevé reçu à 10:29:14, il y a 3 min</span></div>
<h1 class="h1" style="margin:0;font-family:{DISP};font-weight:600;line-height:1.04;letter-spacing:-.025em;text-wrap:balance">Cette page ne reçoit plus rien de la station.</h1>
<p style="margin:0;font-size:16px;line-height:1.55;color:{C["ink2"]};max-width:56ch">La station diffuse peut-être encore : c’est le lien entre cet écran et le boîtier qui est coupé. Les valeurs plus bas sont les dernières reçues, elles ne bougent plus.</p>
<div style="display:flex;gap:10px 14px;flex-wrap:wrap;align-items:center;margin-top:6px">{btn("Réessayer maintenant","retry","solid",C["ink"])}<span role="status" style="font-size:13px;color:{C["mut"]}">Nouvel essai automatique toutes les 2 secondes.</span></div>
</div>
<div class="c5" style="display:flex;flex-direction:column;gap:10px;padding:16px 18px;border-radius:12px;background:{C["p2"]};min-width:0">
<h2 style="margin:0;font-size:14px;font-weight:600">Que faire</h2>
<ol style="margin:0;padding-left:20px;display:flex;flex-direction:column;gap:8px;font-size:14px;line-height:1.5;color:{C["ink2"]}">
<li>Vérifiez que cet appareil est sur le même réseau que la station (Wi-Fi ou câble).</li>
<li>Regardez le boîtier : voyant allumé, câble réseau branché.</li>
<li>Si le boîtier est éteint, rebranchez-le et attendez 2 minutes.</li>
</ol>
<p style="margin:0;font-size:12.500px;color:{C["mut"]}">Ce n’est pas l’état « Diffusion arrêtée » : celui-là, c’est la station elle-même qui le dit.</p>
</div>
</div>
</section>
<div class="stale" role="group" aria-label="Dernières valeurs reçues à 10:29:14, peut-être dépassées">
<p class="stalebar">{ico("clock",16,C["ink2"],2)}<span>Dernières valeurs reçues à 10:29:14. Elles sont peut-être dépassées.</span></p>'''
    html, n = re.subn(r'<section class="p" style="border-color:[^"]*;background:linear-gradient.*?</section>', lambda m: hero, html, count=1, flags=re.S)
    assert n == 1
    html, n = re.subn(r'\n<footer style="font-size:12px', lambda m: '\n</div>' + m.group(0), html, count=1)
    assert n == 1
    return html.replace("en direct · ", "")

def svgvars(html):
    # Les attributs de présentation SVG ne lisent pas var() partout : on passe par style.
    def fix(m):
        tag = m.group(0)
        found = re.findall(r' (fill|stroke)="(var\(--[A-Za-z0-9]+\))"', tag)
        if not found: return tag
        tag = re.sub(r' (fill|stroke)="var\(--[A-Za-z0-9]+\)"', '', tag)
        st = ";".join(f"{k}:{v}" for k, v in found)
        end = "/>" if tag.endswith("/>") else ">"
        return tag[:-len(end)] + f' style="{st}"' + end
    return re.sub(r'<(circle|path|rect|text)\b[^>]*>', fix, html)

def page(title, body, w, h, cb=False, theme="sombre", lang="FR", menu=False, body_en=None):
    body = inks(svgvars(body)); body_en = inks(svgvars(body_en)) if body_en else ""
    props = json.dumps({"langue": {"editor": "enum", "options": ["FR", "EN"], "default": lang}, "theme": {"editor": "enum", "options": ["sombre", "clair"], "default": theme},
                        "daltonien": {"editor": "boolean", "default": cb}, "animations": {"editor": "boolean", "default": True}, "menu": {"editor": "boolean", "default": menu}, "$preview": {"width": w, "height": h}}, ensure_ascii=False)
    return f'''<!doctype html>
<html lang="{lang.lower()}">
<head>
<meta charset="utf-8">
<title>{title}</title>
<script src="./support.js"></script>
</head>
<body>
<x-dc>
<helmet>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Bricolage+Grotesque:opsz,wght@12..96,500..700&family=IBM+Plex+Mono:wght@400;500;600&family=IBM+Plex+Sans:wght@400;500;600&display=swap">
<style>{CSS}</style>
</helmet>
<sc-if value="{{{{isFr}}}}" hint-placeholder-val="{{{{true}}}}">
{body}
</sc-if>
<sc-if value="{{{{isEn}}}}" hint-placeholder-val="{{{{false}}}}">
{body_en or ""}
</sc-if>
</x-dc>
<script type="text/x-dc" data-dc-script data-props='{props}'>
class Component extends DCLogic {{
renderVals() {{
const s = this.state || {{}};
const p = this.props;
const cb = s.cb ?? (p.daltonien ?? {"true" if cb else "false"});
const still = s.still ?? !(p.animations ?? true);
const light = s.light ?? ((p.theme ?? '{theme}') === 'clair');
const en = s.en ?? ((p.langue ?? '{lang}') === 'EN');
const open = s.open ?? (p.menu ?? {"true" if menu else "false"});
const set = (k, v) => () => this.setState({{ [k]: v }});
return {{
appClass: 'app' + (cb ? ' cb' : '') + (still ? ' still' : '') + (light ? ' light' : ''),
isFr: !en, isEn: en,
menuOpen: open, menuExpanded: open ? 'true' : 'false', toggleMenu: set('open', !open),
frPressed: en ? 'false' : 'true', enPressed: en ? 'true' : 'false', setFr: set('en', false), setEn: set('en', true),
darkPressed: light ? 'false' : 'true', lightPressed: light ? 'true' : 'false', setDark: set('light', false), setLight: set('light', true),
cbPressed: cb ? 'true' : 'false', toggleCb: set('cb', !cb),
stillPressed: still ? 'true' : 'false', toggleStill: set('still', !still),
}};
}}
}}
</script>
</body>
</html>
'''

if __name__ == "__main__":
    DW, PW = 1440, 390
    HT = {"normal":(2900,5500),"alerte":(3100,6000),"panne":(2860,5800)}
    DH = 3100
    boards = []
    for i, (st, lab) in enumerate((("normal","normal"),("alerte","alerte"),("panne","panne"))):
        f = "Main.dc.html" if st == "normal" else f"Bureau-{st}.dc.html"
        boards.append((f, st, f"Bureau · {lab}", DW, HT[st][0], i*(DW+80), 0))
    for i, st in enumerate(("normal","alerte","panne")):
        boards.append((f"Telephone-{st}.dc.html", st, f"Téléphone · {st}", PW, HT[st][1], i*(PW+80), DH+343))
    idx = {"v":3,"createdOnFiles":{"v":1,"at":datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")},
           "title":"Station RTK Community — accueil, style 1","launch":{"view":"canvas"},"pages":[],"boards":{},"order":[],
           "notes":{"t1":{"x":0,"y":-300,"text":"Style 1 « Vigie » — bureau","kind":"title1","maxW":5*DW+320},
                    "t2":{"x":0,"y":DH+43,"text":"Style 1 « Vigie » — téléphone","kind":"title1","maxW":5*DW+320}},
           "designSystems":[]}
    boards.append(("Bureau-alerte-daltonien.dc.html","alerte","Bureau · alerte · daltonien",DW,HT["alerte"][0],3*(DW+80),0,dict(cb=True)))
    boards.append(("Telephone-alerte-daltonien.dc.html","alerte","Téléphone · alerte · daltonien",PW,HT["alerte"][1],3*(PW+80),DH+343,dict(cb=True)))
    boards.append(("Bureau-alerte-clair.dc.html","alerte","Bureau · alerte · thème clair, menu Affichage ouvert",DW,HT["alerte"][0],4*(DW+80),0,dict(theme="clair",menu=True)))
    boards.append(("Telephone-alerte-clair.dc.html","alerte","Téléphone · alerte · thème clair",PW,HT["alerte"][1],4*(PW+80),DH+343,dict(theme="clair")))
    boards.append(("Bureau-injoignable.dc.html","injoignable","Bureau · station injoignable",DW,HT["normal"][0]+260,5*(DW+80),0))
    boards.append(("Telephone-injoignable.dc.html","injoignable","Téléphone · station injoignable",PW,HT["normal"][1]+520,5*(PW+80),DH+343))
    for b in boards:
        f, st, title, w, h, x, y = b[:7]; opt = b[7] if len(b) > 7 else {}
        with open(os.path.join(ROOT, f), "w") as fh:
            DEV = "d" if w > 1000 else "t"
            fr_html = stale(build("normal")) if st == "injoignable" else build(st)
            fh.write(page("État de la Station — " + title, fr_html, w, h, body_en=to_en(fr_html), **opt))
        e = {"x":x,"y":y,"w":w,"h":h,"title":title,"is_interactive":True}
        if w > 1000: e["expand"] = "fill"
        idx["boards"][f] = e; idx["order"].append(f)
    with open(os.path.join(ROOT, "canvas.json"), "w") as fh:
        json.dump(idx, fh, ensure_ascii=False)
    print("ok", sorted(MISSING))
