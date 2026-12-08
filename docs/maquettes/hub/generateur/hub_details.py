# SPDX-License-Identifier: AGPL-3.0-or-later
# Détails ajoutés après la revue du design (docs/design/revue-details.md), cochés par le propriétaire le
# 08/12/2026 : écran de connexion (C2), bandeau « le hub ne répond plus » (C5), gabarit « Disponible avec le
# hub C » (C8), repère du clavier (E1), zones qui défilent (E3), noms très longs (A2, A3).
# Le style, la structure et les couleurs du design validé ne changent pas.
import re
import gen, hub
import en as _en
from gen import C, ico, chipc, btn, MONO, DISP, a
from pages import field, card, page_head

gen.ICON["lock"] = '<rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/>'

gen.CSS += """
/* Revue des détails du design (docs/design/revue-details.md) */
.app :focus-visible{outline:2px solid var(--G)!important;outline-offset:2px}
.app{overflow-wrap:break-word}
.long,.tbl td.m{overflow-wrap:anywhere}
.app [style*="justify-content:space-between"]>*{overflow-wrap:anywhere}
.app [style*="justify-content:space-between"]>:first-child{min-width:0}
.app [style*="margin-left:auto;font-family"]{min-width:0;overflow-wrap:anywhere}
.tbl td,.tbl th{max-width:44ch;overflow:hidden;text-overflow:ellipsis}
.tbl td[style*="white-space:normal"]{overflow:visible}
.sc{scrollbar-width:thin;scrollbar-color:var(--line) transparent}
.sc.sc-r{-webkit-mask-image:linear-gradient(90deg,#000 calc(100% - 32px),transparent);mask-image:linear-gradient(90deg,#000 calc(100% - 32px),transparent)}
.sc.sc-l{-webkit-mask-image:linear-gradient(270deg,#000 calc(100% - 32px),transparent);mask-image:linear-gradient(270deg,#000 calc(100% - 32px),transparent)}
.sc.sc-l.sc-r{-webkit-mask-image:linear-gradient(90deg,transparent,#000 32px,#000 calc(100% - 32px),transparent);mask-image:linear-gradient(90deg,transparent,#000 32px,#000 calc(100% - 32px),transparent)}
.offbar{position:sticky;top:8px;z-index:20;display:flex;align-items:center;gap:10px 16px;flex-wrap:wrap;padding:12px 16px;border-radius:14px;background:var(--p);border:1px solid var(--ink2);box-shadow:0 12px 40px rgba(0,0,0,.35)}
.offbar p{margin:0;flex:1 1 260px;min-width:0;font-size:14px;line-height:1.45}
.offcard{border-style:dashed;border-color:var(--ink2);display:flex;flex-direction:column;gap:14px;align-items:flex-start}
.login{width:100%;max-width:460px;margin:24px auto 0;display:flex;flex-direction:column;gap:16px}
.login .msg{display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45}
@container (min-width:900px){.login{margin-top:56px}}
"""

# ------------------------------------------------------------------ en-tête sans menu (personne n'est connecté)
def bare_top():
    h = hub.chrome("accueil", 0, 0)
    h = re.sub(r'<nav class="tabs".*?</nav>', '', h, count=1, flags=re.S)
    h = re.sub(r'<div class="wrap subrow">.*?</nav>\s*</div>', '', h, count=1, flags=re.S)
    h = re.sub(r'<button type="button" aria-label="Alertes[^"]*".*?</button>', '', h, count=1, flags=re.S)
    h = re.sub(r'<button type="button" aria-label="Compte[^"]*".*?</button>', '', h, count=1, flags=re.S)
    h = re.sub(r'<span class="code"[^>]*>148 bases</span>', '', h, count=1)
    h = re.sub(r'<div class="clock".*?</div>', '', h, count=1, flags=re.S)
    assert "Rubriques" not in h and "148 bases" not in h and 'aria-label="Compte' not in h
    return h

def bare(inner):
    return f'''<div class="{{{{appClass}}}}">
{bare_top()}
<main class="main wrap">
{inner}
<footer style="font-size:12px;color:{C["mut"]};text-align:center;padding-top:4px">Maquette : toutes les valeurs sont fictives (bases, nombres, noms de lieux).</footer>
</main></div>'''

# ------------------------------------------------------------------ C2 : connexion
def msg(kind, text, role="status"):
    col = {"warn": C["warn"], "err": C["err"], "mut": C["ink2"]}[kind]
    icn = {"warn": "clock", "err": "stop", "mut": "clock"}[kind]
    return (f'<div class="msg" role="{role}" style="border:1px solid {a(col, 45)};background:{a(col, 10)};color:{C["ink"]}">'
            f'{ico(icn, 18, col, 2)}<span>{text}</span></div>')

def login(state="normal"):
    top = {"normal": "",
           "expiree": msg("warn", "Votre session est finie. Reconnectez-vous pour continuer. Ce que vous aviez déjà enregistré est gardé."),
           "refusee": msg("err", "Identifiant ou mot de passe incorrect. Vérifiez les majuscules, puis réessayez.", "alert"),
           "injoignable": msg("mut", "Le hub ne répond pas pour le moment. Nouvel essai automatique dans 5 secondes.")}[state]
    bad = "bad" if state == "refusee" else ""
    ident = field("Identifiant", "camille" if state != "normal" else "", cls=bad, fid="login-id")
    mdp = field("Mot de passe", "", cls=bad, fid="login-mdp").replace('<input id="login-mdp"', '<input id="login-mdp" type="password" autocomplete="current-password"')
    ident = ident.replace('<input id="login-id"', '<input id="login-id" autocomplete="username"')
    form = (f'<section class="p" style="display:flex;flex-direction:column;gap:16px"><h1 style="margin:0;font-family:{DISP};font-weight:600;font-size:30px;letter-spacing:-.02em">Connexion</h1>'
            f'<p style="margin:0;font-size:14.5px;line-height:1.55;color:{C["ink2"]}">Entrez l’identifiant et le mot de passe de votre compte du hub.</p>{top}'
            f'<div style="display:flex;flex-direction:column;gap:14px">{ident}{mdp}</div>'
            f'<div style="display:flex;gap:10px 14px;flex-wrap:wrap;align-items:center">{btn("Se connecter", "arrow", "solid", C["ink"])}</div>'
            f'<p style="margin:0;font-size:13px;line-height:1.5;color:{C["mut"]}">Mot de passe oublié ? Un administrateur du réseau peut vous en donner un nouveau.</p></section>')
    return bare(f'<div class="login">{form}</div>')

# ------------------------------------------------------------------ C5 : le hub ne répond plus
def offline(html):
    """Bandeau fixe et dernières valeurs en gris, sur n'importe quel écran du back-office."""
    barre = (f'<div class="offbar" role="alert">{ico("stop", 20, C["err"], 2)}<p><strong>Le hub ne répond plus.</strong> '
             f'Les valeurs à l’écran sont les dernières reçues, à 10:27 (il y a 2 min). Rien de ce que vous tapez n’est enregistré pour le moment.</p>'
             f'<span role="status" style="font-size:13px;color:{C["mut"]}">Nouvel essai dans 5 secondes.</span>{btn("Réessayer", "retry")}</div>'
             f'<div class="stale" role="group" aria-label="Dernières valeurs reçues à 10:27, peut-être dépassées">')
    html, n = re.subn(r'(<main class="main wrap">\n)', lambda m: m.group(1) + barre + "\n", html, count=1)
    assert n == 1
    html, n = re.subn(r'\n<footer style="font-size:12px', lambda m: "\n</div>" + m.group(0), html, count=1)
    assert n == 1
    return html.replace("en direct · ", "")

def accueil_injoignable():
    return offline(hub.tableau())

# ------------------------------------------------------------------ C8 : fonction éteinte « Disponible avec le hub C »
def off_chip():
    return (f'<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid {C["ink2"]};'
            f'color:{C["ink"]};font-size:12.500px;font-weight:600;white-space:nowrap">{ico("lock", 14, C["ink2"], 2)}Disponible avec le hub C</span>')

def off_card(title, why, cls="c12", big=True):
    """Le gabarit : cadre en pointillés, cadenas, « Disponible avec le hub C », et une phrase qui dit pourquoi."""
    head = (f'<h2 style="margin:0;font-family:{DISP};font-weight:600;font-size:{26 if big else 18}px;letter-spacing:-.01em">{title}</h2>')
    return (f'<section class="p offcard {cls}">{off_chip()}{head}'
            f'<p style="margin:0;font-size:{15 if big else 14}px;line-height:1.55;color:{C["ink2"]};max-width:62ch">{why}</p>'
            + (f'<p style="margin:0;font-size:14px;line-height:1.55;color:{C["ink2"]};max-width:62ch">Rien n’est en panne et il n’y a rien à régler : la fonction s’allumera d’elle-même le jour où ce serveur passera au hub C. Vos bases, vos comptes et vos réglages ne changent pas.</p>'
               f'<div style="display:flex;gap:10px;flex-wrap:wrap">{btn("En savoir plus dans le manuel", "arrow")}</div>' if big else "")
            + '</section>')

def lock_subs(html, labels):
    """Dans le sous-menu, l'entrée d'une fonction éteinte porte un cadenas et le dit au lecteur d'écran."""
    for lab in labels:
        html, n = re.subn(r'(<nav class="subs".*?<a [^>]*)>(' + re.escape(lab) + r')</a>',
                          lambda m: f'{m.group(1)} style="gap:7px;position:relative">{ico("lock", 14, "currentColor", 2)}<span>{m.group(2)}</span><span style="position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%)"> : disponible avec le hub C</span></a>',
                          html, count=1, flags=re.S)
        assert n == 1, lab
    return html

def fonction_eteinte():
    head = page_head("VBS (station virtuelle)", "Une base virtuelle calculée près de chaque rover, à partir des bases voisines.", "")
    main = off_card("Cette fonction est éteinte sur ce hub.",
                    "Les bases virtuelles sont calculées par le hub C. Ce serveur fait tourner le hub Rust, qui ne sait pas le faire.")
    autres = (f'<section class="p c12"><h2 style="margin:0 0 6px;font-size:16px;font-weight:600">Le même gabarit, en petit, dans une page</h2>'
              f'<p style="margin:0 0 16px;font-size:13.5px;line-height:1.5;color:{C["mut"]}">Quand une seule carte de la page est concernée, le reste de la page marche comme d’habitude.</p>'
              f'<div class="g">{off_card("Points de montage virtuels", "La liste des points virtuels (base la plus proche, station virtuelle) est tenue par le hub C.", "c6", False)}'
              f'{off_card("Carte du monde détaillée", "Les frontières des pays et les graphiques détaillés sont servis par le hub C. En attendant, la carte est montrée en version simplifiée.", "c6", False)}</div></section>')
    html = hub.wrap("reseau", 4, f'{head}<div class="g">{main}{autres}</div>')
    return lock_subs(html, ["VBS", "Calculs GNSS"])

PAGES = [("Connexion", "Accueil › Connexion", login),
         ("Connexion-expiree", "Accueil › Connexion, session expirée", lambda: login("expiree")),
         ("Connexion-refusee", "Accueil › Connexion, mot de passe refusé", lambda: login("refusee")),
         ("Accueil-injoignable", "Accueil › Le hub ne répond plus", accueil_injoignable),
         ("Fonction-eteinte", "Réseau › Fonction éteinte (disponible avec le hub C)", fonction_eteinte)]

T = {
"Connexion": "Sign in", "Entrez l’identifiant et le mot de passe de votre compte du hub.": "Enter the username and password of your hub account.",
"Identifiant": "Username", "Mot de passe": "Password", "Se connecter": "Sign in",
"Mot de passe oublié ? Un administrateur du réseau peut vous en donner un nouveau.": "Forgot your password? A network administrator can give you a new one.",
"Votre session est finie. Reconnectez-vous pour continuer. Ce que vous aviez déjà enregistré est gardé.": "Your session has ended. Sign in again to continue. What you had already saved is kept.",
"Identifiant ou mot de passe incorrect. Vérifiez les majuscules, puis réessayez.": "Wrong username or password. Check capital letters, then try again.",
"Le hub ne répond pas pour le moment. Nouvel essai automatique dans 5 secondes.": "The hub is not answering right now. Automatic retry in 5 seconds.",
"Le hub ne répond plus.": "The hub is no longer answering.",
"Les valeurs à l’écran sont les dernières reçues, à 10:27 (il y a 2 min). Rien de ce que vous tapez n’est enregistré pour le moment.": "The values on screen are the last ones received, at 10:27 (2 min ago). Nothing you type is saved for now.",
"Nouvel essai dans 5 secondes.": "Retrying in 5 seconds.", "Réessayer": "Try again",
"Dernières valeurs reçues à 10:27, peut-être dépassées": "Last values received at 10:27, possibly out of date",
"Disponible avec le hub C": "Available with the C hub", ": disponible avec le hub C": ": available with the C hub",
"Cette fonction est éteinte sur ce hub.": "This feature is off on this hub.",
"Une base virtuelle calculée près de chaque rover, à partir des bases voisines.": "A virtual base computed near each rover, from the neighbouring bases.",
"Les bases virtuelles sont calculées par le hub C. Ce serveur fait tourner le hub Rust, qui ne sait pas le faire.": "Virtual bases are computed by the C hub. This server runs the Rust hub, which cannot do it.",
"Rien n’est en panne et il n’y a rien à régler : la fonction s’allumera d’elle-même le jour où ce serveur passera au hub C. Vos bases, vos comptes et vos réglages ne changent pas.":
    "Nothing is broken and there is nothing to set: the feature will turn on by itself the day this server moves to the C hub. Your bases, accounts and settings do not change.",
"En savoir plus dans le manuel": "Read more in the manual",
"Le même gabarit, en petit, dans une page": "The same template, small, inside a page",
"Quand une seule carte de la page est concernée, le reste de la page marche comme d’habitude.": "When only one card of the page is affected, the rest of the page works as usual.",
"Points de montage virtuels": "Virtual mountpoints",
"La liste des points virtuels (base la plus proche, station virtuelle) est tenue par le hub C.": "The list of virtual mountpoints (nearest base, virtual station) is kept by the C hub.",
"Carte du monde détaillée": "Detailed world map",
"Les frontières des pays et les graphiques détaillés sont servis par le hub C. En attendant, la carte est montrée en version simplifiée.": "Country borders and detailed charts are served by the C hub. Meanwhile, the map is shown in a simplified version.",
}
for k, v in T.items():
    _en.EXACT.setdefault(k, v)
