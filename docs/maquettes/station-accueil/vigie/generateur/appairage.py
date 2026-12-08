# SPDX-License-Identifier: AGPL-3.0-or-later
# Réglages › Appairage : relier un récepteur de la station au hub (données inventées).
import gen
from gen import C, ico, chipc, btn, kv, MONO, DISP, a
from pages import field, card, page_head, switch, wrap, RX_SUBS
from subpages import tbl

SUB = 5          # place du sous-onglet « Appairage » dans RX_SUBS
STATES = [(5, "En attente"), (6, "Pas encore relié"), (7, "Refusée"), (8, "Reliée")]
CODE = ("K7Q2", "9XMP")

def P(t): return f'<p style="margin:0 0 14px;font-size:14px;color:{C["ink2"]};line-height:1.6">{t}</p>'

def link_btn(text, href, icon=None):
    i = ico(icon, 16, "currentColor", 2) if icon else ""
    return (f'<a href="{href}" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;'
            f'font:600 14px \'IBM Plex Sans\',sans-serif;color:{C["ink"]};border:1px solid {C["line"]}">{i}{text}</a>')

def switcher(on):
    ls = "".join(f'<a href="{gen.sub_file("reglages", i)}" style="padding:6px 12px;border-radius:8px;font-size:13px;'
                 f'{"background:" + C["p2"] + ";color:" + C["ink"] + ";font-weight:600" if i == on else "color:" + C["ink2"]}"'
                 f'{" aria-current=\"true\"" if i == on else ""}>{t}</a>' for i, t in STATES)
    return (f'<nav aria-label="Autres états de la maquette" style="display:flex;align-items:center;gap:6px 8px;flex-wrap:wrap;padding:8px 12px;'
            f'border:1px dashed {C["line"]};border-radius:12px;font-size:12.5px;color:{C["mut"]}"><span>Maquette, autres états :</span>{ls}</nav>')

def steps(cur, failed=False):
    items = [("Demande envoyée", "10:21:08"), ("Code affiché des deux côtés", "10:21:09"), ("Accord de l'administrateur du hub", ""), ("Réglages reçus, récepteur relancé", "")]
    o = []
    for k, (t, h) in enumerate(items):
        if k < cur: col, icn, st = C["ok"], "check", "fait"
        elif k == cur and failed: col, icn, st = C["err"], "stop", "refusé"
        elif k == cur: col, icn, st = C["warn"], "clock", "en cours"
        else: col, icn, st = C["mut"], None, "à venir"
        dot = (f'<span style="width:28px;height:28px;border-radius:50%;flex:none;display:flex;align-items:center;justify-content:center;'
               f'border:1.5px solid {col};background:{a(col,12) if icn else "transparent"};color:{col}">'
               + (ico(icn, 15, col, 2.2) if icn else f'<span style="font:600 12px {MONO}">{k+1}</span>') + '</span>')
        o.append(f'<li style="display:flex;gap:12px;align-items:center;padding:8px 0"><span class="sr" style="position:absolute;left:-9999px">{st} :</span>{dot}'
                 f'<span style="flex:1;font-size:14px;color:{C["ink"] if k <= cur else C["ink2"]};font-weight:{600 if k == cur else 400}">{t}</span>'
                 f'<span style="font-family:{MONO};font-size:12px;color:{C["mut"]}">{h}</span></li>')
    return f'<ol aria-label="Étapes de l\'appairage" style="list-style:none;margin:0;padding:0">{"".join(o)}</ol>'

def code_box(dim=False):
    g = "".join(f'<span style="padding:10px 16px;border-radius:12px;background:{C["p2"]};border:1px solid {C["line"]}">{x}</span>' for x in CODE)
    sep = f'<span aria-hidden="true" style="color:{C["mut"]}">–</span>'
    return (f'<div aria-label="Code à comparer : {" ".join(" ".join(x) for x in CODE)}" style="display:flex;align-items:center;gap:10px;flex-wrap:wrap;'
            f'font:600 clamp(30px,6vw,46px)/1 {MONO};letter-spacing:.08em;color:{C["mut"] if dim else C["ink"]}">{g.replace("</span><span", "</span>" + sep + "<span", 1)}</div>')

def sent_card():
    return card("box", "Ce que voit le hub", "envoyé avec la demande",
        kv("Station", "Ferme des Quatre-Vents") + kv("Base proposée", "QVNE") + kv("Récepteur", "Quectel LC29H") +
        kv("Position approchée", "45,00° N · 1,00° O") + kv("Logiciel", "2.8.1") + kv("Adresse vue par le hub", "203.0.113.12") +
        f'<p style="margin:12px 0 0;font-size:12.5px;color:{C["mut"]};line-height:1.5">La position est arrondie à 1 km environ. Aucun mot de passe n\'est envoyé.</p>', "c5")

def rx_table(r3):
    S = {"ok": chipc("ok", "Reliée"), "warn": chipc("warn", "En attente"), "err": chipc("err", "Refusée"), "mut": chipc("mut", "Pas encore reliée")}
    def row(n, nm, mp, k, since, act):
        return (f'<tr><td class="m">{n}</td><td>{nm}</td><td class="m">{mp}</td><td>{S[k]}</td><td class="m">{since}</td><td>{act}</td></tr>')
    lk = lambda t: f'<a href="#" style="color:{C["ink"]};text-decoration:underline;text-underline-offset:3px">{t}</a>'
    r3a = {"ok": lk("Refaire l'appairage"), "warn": lk("Annuler la demande"), "err": lk("Relancer la demande"), "mut": lk("Relier au hub")}[r3[0]]
    rows = [row(1, "Toit nord", "QVNT", "ok", "2 mai 2026", lk("Refaire l'appairage")), row(2, "Mât sud", "QVNS", "ok", "14 sept. 2026", lk("Refaire l'appairage")),
            row(3, "Banc d'essai", "QVNE", r3[0], r3[1], r3a)]
    return card("hub", "Récepteurs et hub", "hub.rtkc.example:8443", tbl(["N°", "Récepteur", "Base", "Liaison au hub", "Depuis", ""], rows, 640) +
                f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]}">Un emplacement libre : 3 récepteurs branchés sur 4.</p>', "c12")

def why_card():
    return card("eye", "Pourquoi un code ?", "",
        P("La station et le hub calculent chacun ce code de leur côté. S'il est <b style=\"color:" + C["ink"] + "\">le même</b> sur les deux écrans, la station parle au bon hub.") +
        P("S'il est différent, l'administrateur ne doit pas accepter : un autre appareil s'est peut-être glissé entre les deux. La station abandonne d'elle-même et le dit.").replace("margin:0 0 14px", "margin:0"), "c5")

def head(right):
    return page_head("Appairage avec le hub", "Relier un récepteur au hub, comme on appaire un appareil : la station envoie une demande, l'administrateur du hub vérifie le code et accepte. Aucun fichier à modifier.", right)

def body(inner, on, chip):
    return wrap("reglages", RX_SUBS, SUB, f'{head(chip)}<div style="margin:-4px 0 18px">{switcher(on)}</div><div class="g">{inner}</div>')

def attente():
    bar = (f'<div style="margin:18px 0 6px;height:6px;border-radius:3px;background:{C["line"]}" role="img" aria-label="Temps restant : 7 minutes 42 sur 10">'
           f'<div style="width:77%;height:100%;border-radius:3px;background:{C["warn"]}"></div></div>'
           f'<div style="display:flex;justify-content:space-between;font-family:{MONO};font-size:12px;color:{C["mut"]}"><span>demande valable 10 min</span><span>expire dans 7 min 42</span></div>')
    main = card("hub", "Demande en cours · Récepteur 3 · Banc d'essai", "envoyée à 10:21",
        f'<div style="font-size:13px;color:{C["mut"]};margin-bottom:10px">Code à comparer</div>' + code_box() +
        f'<p style="margin:16px 0 0;font-size:14.5px;line-height:1.6;color:{C["ink2"]}">Sur le hub, l\'administrateur voit la demande dans <b style="color:{C["ink"]}">Bases › Appairages</b>. '
        f'Il tape ce code pour accepter. Vous pouvez aussi le lui lire au téléphone.</p>' + bar +
        f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:18px">{btn("Annuler la demande", "close")}</div>', "c7")
    st = card("clock", "Où en est la demande", "vérifié toutes les 3 s", steps(2) +
        f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]};line-height:1.5">Vous pouvez fermer cette page : la station attend seule et vous préviendra.</p>', "c5")
    return body(main + st + sent_card() + why_card().replace('class="p c5"', 'class="p c7"') + rx_table(("warn", "aujourd'hui 10:21")), 5,
                chipc("warn", "En attente de l'administrateur"))

def debut():
    f = card("hub", "Relier un récepteur au hub", "",
        '<div class="fg fg2">' + field("Récepteur", "3 · Banc d'essai", "select", opts=["3 · Banc d'essai", "1 · Toit nord", "2 · Mât sud"]) +
        field("Nom de base proposé", "QVNE", hint="Le hub peut en choisir un autre.") +
        field("Adresse du hub", "hub.rtkc.example", hint="Donnée par l'administrateur du réseau.") +
        field("Port", "8443") + '</div>' +
        f'<div style="display:flex;align-items:center;gap:14px;padding:16px 0 4px;margin-top:8px;border-top:1px solid {C["line"]}"><div style="flex:1">'
        f'<div style="font-weight:600;font-size:14.5px">Envoyer la position approchée</div><div style="font-size:13.5px;color:{C["ink2"]}">Arrondie à 1 km. Aide l\'administrateur à reconnaître la base.</div></div>{switch(True, "Envoyer la position approchée")}</div>'
        f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:18px">{btn("Relier au hub", "arrow", "solid", C["ink"])}</div>', "c7")
    how = card("eye", "Comment ça se passe", "", steps(0).replace(C["warn"], C["mut"]) +
        f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]};line-height:1.5">Comptez quelques minutes, selon la disponibilité de l\'administrateur. Sans réponse, la demande expire au bout de 10 min ; on peut la relancer.</p>', "c5")
    return body(f + how + rx_table(("mut", "—")), 6, chipc("mut", "Récepteur 3 pas encore relié"))

def refuse():
    m = card("stop", "Demande refusée · Récepteur 3 · Banc d'essai", "refusée à 10:26",
        f'<div style="padding:14px 16px;border-radius:12px;border:1px solid {a(C["err"],40)};background:{a(C["err"],8)};margin-bottom:16px">'
        f'<div style="font-weight:600;color:{C["err"]};margin-bottom:4px">Refusée par l\'administrateur du hub</div>'
        f'<div style="font-size:14px;color:{C["ink"]};line-height:1.55">Motif : « Le nom QVNE est déjà pris par une base de Nantes. Proposez QVNB, merci. »</div></div>' +
        P("Rien n'a été changé sur la station. Corrigez ce que demande l'administrateur, puis relancez : un nouveau code sera calculé.") +
        '<div class="fg fg2">' + field("Nom de base proposé", "QVNB", cls="mod") + field("Adresse du hub", "hub.rtkc.example") + '</div>' +
        f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:18px">{btn("Relancer la demande", "retry", "solid", C["ink"])}{btn("Abandonner", "close")}</div>', "c7")
    st = card("clock", "Où en était la demande", "", steps(2, True) + code_box(True).replace("font:600 clamp(30px,6vw,46px)", "margin-top:14px;font:600 22px"), "c5")
    return body(m + st + rx_table(("err", "aujourd'hui 10:26")), 7, chipc("err", "Refusée : nom de base déjà pris"))

def relie():
    m = card("check", "Récepteur 3 · Banc d'essai relié au hub", "aujourd'hui 10:24",
        f'<div style="display:flex;align-items:center;gap:14px;margin-bottom:16px"><span style="width:48px;height:48px;border-radius:50%;display:flex;align-items:center;justify-content:center;background:{a(C["ok"],14)};color:{C["ok"]}">{ico("check",26,C["ok"],2.2)}</span>'
        f'<div><div style="font:600 22px/1.2 {DISP}">Validée par l\'administrateur</div><div style="font-size:14px;color:{C["ink2"]}">Code comparé : {"–".join(CODE)}. Le récepteur a redémarré à 10:24:31.</div></div></div>' +
        kv("Hub", "hub.rtkc.example:8443") + kv("Base", "QVNE") + kv("Clé d'accès de la station", "•••••••• (gardée sur la station)") +
        kv("Empreinte du certificat du hub", "3F9A…C21E") +
        f'<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:18px">{btn("Refaire l’appairage", "retry")}{btn("Relier à un autre hub", "hub")}</div>', "c7")
    rights = card("user", "Ce que le hub peut faire", "accordé à l'appairage",
        "".join(kv(k, v) for k, v in [("Lire l'état de la station", "oui"), ("Recevoir les mesures de qualité", "oui"), ("Valider la position de référence", "oui"),
                                       ("Envoyer des réglages", "oui"), ("Mettre à jour le récepteur", "non")]) +
        f'<p style="margin:12px 0 0;font-size:13px;color:{C["mut"]};line-height:1.5">La mise à jour du récepteur n\'est jamais accordée d\'office.</p>', "c5")
    return body(m + rights + rx_table(("ok", "aujourd'hui 10:24")), 8, chipc("ok", "3 récepteurs reliés"))

PAGES = [("reglages", 5, "Réglages › Appairage, en attente", attente), ("reglages", 6, "Réglages › Appairage, pas encore relié", debut),
         ("reglages", 7, "Réglages › Appairage, refusée", refuse), ("reglages", 8, "Réglages › Appairage, reliée", relie)]
