// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Rovers › Comptes NTRIP (comptes des rovers, bases réservées, journal et
// totaux d'usage). Confirmations et droits identiques à ceux de l'API. Routes propres au hub C
// (src/routes_rovers_comptes.c) :
//   GET    /api/v1/rover-accounts                 équipe : comptes, bases réservées, « tout réservé », totaux
//   POST   /api/v1/rover-accounts                 administrateur : créer (mot de passe tiré si vide, affiché une fois)
//   GET    /api/v1/rover-accounts/{id}            équipe : le compte et son journal des changements
//   PATCH  /api/v1/rover-accounts/{id}            administrateur : modifier, suspendre, reprendre, nouveau mot de passe
//   DELETE /api/v1/rover-accounts/{id}            administrateur
//   GET    /api/v1/rover-accounts/{id}/connections équipe : connexions du compte (journal)
//   PUT    /api/v1/rover-access                   administrateur : bases réservées aux comptes, tout le réseau
//   GET/PUT /api/v1/rover-access/journal          durée du journal des connexions (7 jours par défaut)
//   GET/PUT /api/v1/rover-access/usage-daily      totaux d'usage par jour (éteints par défaut)
//   GET/PUT /api/v1/rover-access/self-service     espace « Mon compte » des rovers (fermé par défaut)
//   GET    /api/v1/rover-access/usage.csv?days=N  usage par compte (CSV)
//   GET    /api/v1/bases?rights=rover&q=…&limit=…&offset=…     recherche de bases pour les droits
// Boutons reliés par leur attribut data-rc (action) et data-id (compte), jamais par leur position.
// Saisie gardée d'une relecture à l'autre (brouillon) jusqu'à « Enregistrer ».
/* global Vigie, VR */
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc;
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var st = { role: "", q: "", etat: "", message: null, brouillon: {}, debut: 0 };
  var PAR_PAGE = 50;

  function admin() { return st.role === "admin"; }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  function cheminComptes() {
    return "/api/v1/rover-accounts?limit=" + PAR_PAGE + "&offset=" + st.debut +
      (st.q ? "&q=" + encodeURIComponent(st.q) : "") + (st.etat ? "&state=" + encodeURIComponent(st.etat) : "");
  }
  function pageValide(li, debut) {
    return li && li.summary && Number.isSafeInteger(li.summary.total) && Number.isSafeInteger(li.matched) &&
      typeof li.reserve_all === "boolean" && Array.isArray(li.reserved) &&
      li.reserved.every(function (mp) { return typeof mp === "string" && mp; }) &&
      li.matched >= 0 && li.matched <= li.summary.total && Array.isArray(li.accounts) &&
      li.accounts.length === Math.max(0, Math.min(PAR_PAGE, li.matched - debut)) &&
      li.accounts.every(function (a) { return a && Number.isSafeInteger(a.id) && typeof a.username === "string" && Array.isArray(a.mounts); });
  }
  function idCompte() {
    var id = new URLSearchParams(location.search).get("compte");
    return id && /^[1-9][0-9]*$/.test(id) ? id : "";
  }
  function aller(o, id) {
    var url = new URL(location.href);
    if (id) { url.searchParams.set("compte",id); } else { url.searchParams.delete("compte"); }
    history.pushState(null,"",url); o.rafraichir();
  }
  window.addEventListener("popstate",function () { Vigie.rafraichir(); });
  function sansNear(noms) { return noms.filter(function (nom) { return nom !== "NEAR"; }); }
  function ligne(lg,id,titre,aide,on,bloque) {
    return '<div class="rg"><span class="ri">' + VR.ico("lock",18) + '</span><span><b>' + titre + "</b><small>" + aide +
      '</small></span><label class="sw"><b>' + (on ? L(lg,"Oui","Yes") : L(lg,"Non","No")) +
      '</b><input class="interrupteur" type="checkbox" role="switch" aria-label="' + titre + '" id="' + id + '"' +
      (on ? " checked" : "") + (!admin() || bloque ? " disabled" : "") + "></label></div>";
  }
  function charger(api) {
    var chemin = cheminComptes(), debut = st.debut, id = idCompte(), compte = "/api/v1/rover-accounts/" + id;
    return lire(api, "/api/v1/me").then(function (me) {
      st.role = me && me.role ? me.role : "";
      return Promise.all([lire(api, chemin), lire(api, "/api/v1/rover-access/journal"),
        lire(api, "/api/v1/rover-access/usage-daily"), lire(api, "/api/v1/rover-access/self-service"),
        id && lire(api,compte), id && lire(api,compte + "/connections"), id && lire(api,"/api/v1/caster/virtual")]);
    }).then(function (r) {
      return { id:id, compte:r[4], connexions:r[5], virtuel:r[6], chemin: chemin, liste: pageValide(r[0], debut) ? r[0] : null, erreur: r[0] && r[0].erreur, journal: r[1] && !r[1].erreur ? r[1] : null,
        totaux: r[2] && !r[2].erreur ? r[2] : null, libre: r[3] && !r[3].erreur ? r[3] : null };
    });
  }

  // ---- écriture
  function jour(t, lg) {
    var d = t ? new Date(t) : null;
    return d && !isNaN(d.getTime()) ? d.toLocaleDateString(lg === "en" ? "en-GB" : "fr-FR", { day: "numeric", month: "short", year: "numeric" }) : "—";
  }
  function etat(s, lg) {
    var e = { active: ["ok", L(lg, "actif", "active")], suspended: ["warn", L(lg, "suspendu", "suspended")], expired: ["mut", L(lg, "expiré", "expired")] }[s] || ["mut", esc(s)];
    return VR.pill(e[0], e[1]);
  }
  function droits(a, lg) {
    return a.all_mounts ? L(lg, "toutes les bases", "all bases") : '<span style="font-family:' + MONO + '">' + esc(sansNear(a.mounts || []).join(", ")) + (a.mounts.includes("NEAR") ? " · NEAR" : "") + "</span>";
  }
  // NEAR et la liste de bases d'un compte : ne compte que si tout le réseau est réservé (sinon NEAR ne donne que
  // des bases ouvertes à tous). NEAR suit la liste (st.suit) : averti si elle n'a aucune base. Il ne la suit pas :
  // averti dès que NEAR y est. Réglage du caster illisible : rien d'affirmé.
  function parNear(tout, mounts) {
    var virtuel = function (m) { return /^NEAR4?$/.test(m); };
    return st.reserve === true && !tout && mounts.some(virtuel) &&
      (st.suit === true ? mounts.every(function (m) { return virtuel(m) || m === "VBS"; }) : st.suit === false);
  }
  function avisNear(id, montrer, lg) {
    return '<p class="nr-alerte" role="status" id="' + id + '"' + (montrer ? "" : " hidden") + ">" + ALERTE + "<span>" +
      (st.suit === true ? L(lg, "<b>NEAR ne donnera rien à ce compte :</b> sa liste n’a aucune base. Ajoutez ses bases, ou cochez « Toutes les bases ».",
        "<b>NEAR will give nothing to this account:</b> its list has no base. Add its bases, or tick “All bases”.")
        : L(lg, "<b>NEAR ne suit pas cette liste :</b> il peut donner une autre base. Pour limiter vraiment ce compte, retirez-lui NEAR.",
          "<b>NEAR does not follow this list:</b> it may give another base. To really limit this account, take NEAR away from it.")) + "</span></p>";
  }
  // Tout le réseau est réservé : ce que NEAR donne à un compte, et les comptes à compléter.
  function noteNear(li, lg) {
    var n = (li.summary && li.summary.near_only) || 0, q = ' (<span style="font-family:' + MONO + '">near_respect_rights</span>)';
    if (st.suit === true) {
      return note(L(lg, "NEAR ne donne à un compte que les bases de sa liste.", "NEAR gives an account only the bases in its list.")) +
        (n ? '<p class="nr-alerte" role="status" id="rc-near-seul">' + ALERTE + "<span>" + (n > 1
          ? L(lg, "<b>" + VR.nb(n, lg) + " comptes actifs ont NEAR sans aucune base :</b> par NEAR, ils ne reçoivent rien. Ajoutez leurs bases, ou donnez-leur toutes les bases.",
            "<b>" + VR.nb(n, lg) + " active accounts have NEAR but no base:</b> through NEAR they get nothing. Add their bases, or give them all bases.")
          : L(lg, "<b>1 compte actif a NEAR sans aucune base :</b> par NEAR, il ne reçoit rien. Ajoutez ses bases, ou donnez-lui toutes les bases.",
            "<b>1 active account has NEAR but no base:</b> through NEAR it gets nothing. Add its bases, or give it all bases.")) + "</span></p>" : "");
    }
    return note(st.suit === false
      ? L(lg, "Dans la configuration du caster, NEAR ne suit pas la liste de bases d’un compte" + q + " : un compte limité à quelques bases, NEAR compris, peut recevoir une autre base.",
        "In the caster configuration, NEAR does not follow the base list of an account" + q + ": an account limited to a few bases, NEAR included, may get another base.")
      : L(lg, "La configuration du caster n’a pas pu être lue : le hub ne sait pas si NEAR suit la liste de bases d’un compte" + q + ".",
        "The caster configuration could not be read: the hub does not know whether NEAR follows the base list of an account" + q + "."));
  }
  var ALERTE = '<svg aria-hidden="true" width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="flex:none"><path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/></svg>';
  function sessions(n, lg) { return n === -1 ? L(lg, "sans limite", "no limit") : VR.nb(n, lg); }
  // Valeur gardée (brouillon) ou valeur du hub.
  function val(id, v) { return Object.prototype.hasOwnProperty.call(st.brouillon, id) ? st.brouillon[id] : v; }
  function texte(id, label, v, attrs, aide) {
    return VR.champ(id, label, '<input id="' + id + '" data-b value="' + esc(val(id, v)) + '"' + (attrs || "") + (aide ? ' aria-describedby="' + id + 'h"' : "") + ">",
      aide ? aide : null).replace('<span class="hint"', '<span class="hint" style="font-size:13px"');
  }
  function caseC(id, label, coche) {
    var c = val(id, coche);
    return '<label for="' + id + '" style="display:flex;align-items:center;gap:10px;min-height:44px;font-size:14px;color:var(--ink);cursor:pointer">' +
      '<input type="checkbox" id="' + id + '" data-b' + (c ? " checked" : "") + ' style="width:20px;height:20px;margin:0;flex:none">' + label + "</label>";
  }
  function note(t) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t + "</p>"; }
  function tableau(tete, lignes, minw) {
    return '<div class="tbl"><table style="min-width:' + minw + 'px"><thead><tr>' + tete.map(function (h) { return '<th style="font-size:13px">' + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function rangee(html) { return '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin-top:14px">' + html + "</div>"; }
  function badge(kind, t) { return VR.pill(kind, t); }

  function liste(lg, li) {
    var l = li.accounts, total = li.summary.total, nav = "";
    // Quand toute la liste tient sur une page, le filtre peut répondre immédiatement.
    if (l.length === total) {
      var q = st.q.toLowerCase(), e = st.etat;
      l = l.filter(function (a) { return (!q || a.username.toLowerCase().includes(q)) && (!e || a.state === e); });
    } else if (st.debut || l.length < li.matched) {
      var fin = st.debut + l.length;
      nav = rangee((st.debut ? VR.btn(L(lg, "Précédente", "Previous"), null, false, ' data-page="' + (st.debut - PAR_PAGE) + '"') : "") +
        (l.length ? '<span role="status">' + (st.debut + 1) + "–" + fin + " / " + li.matched + "</span>" : "") +
        (fin < li.matched ? VR.btn(L(lg, "Suivante", "Next"), null, false, ' data-page="' + fin + '"') : ""));
    }
    if (!l.length) {
      return VR.vide("vide", total ? L(lg, "Aucun compte ne correspond", "No account matches") : L(lg, "Aucun compte", "No account"),
        total ? L(lg, "Changez la recherche ou l’état choisi.", "Change the search or the chosen status.")
          : L(lg, "Tant qu’aucune base n’est réservée, aucun compte n’est nécessaire.", "As long as no base is reserved, no account is needed."), null, lg) + nav;
    }
    if (!VR.bureau()) {
      return l.map(function (a) {
        return '<div style="display:flex;flex-direction:column;gap:6px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center">' +
          '<span style="font-weight:600;font-family:' + MONO + ';min-width:0;overflow-wrap:anywhere">' + esc(a.username) + "</span>" + etat(a.state, lg) + "</span>" +
          '<span style="font-size:13px;color:var(--mut);line-height:1.45">' + droits(a, lg) + " · " + sessions(a.max_sessions, lg) + L(lg, " connexion(s)", " connection(s)") + " · " +
          L(lg, "fin : ", "end: ") + (a.expires_at ? jour(a.expires_at, lg) : L(lg, "sans fin", "none")) + "</span>" +
          "<span>" + VR.btn(L(lg, "Ouvrir", "Open"), null, false, ' data-rc="ouvrir" data-id="' + Number(a.id) + '" aria-label="' + esc(L(lg, "Ouvrir le compte ", "Open account ") + a.username) + '"') + "</span></div>";
      }).join("") + nav;
    }
    return tableau([L(lg, "Identifiant", "Login"), L(lg, "Droits", "Rights"), L(lg, "Connexions simultanées", "Simultaneous connections"), L(lg, "Fin", "End"),
      L(lg, "État", "Status"), L(lg, "Modifié", "Changed"), ""], l.map(function (a) {
      return '<tr><td class="m">' + esc(a.username) + "</td><td>" + droits(a, lg) + "</td><td>" + sessions(a.max_sessions, lg) + "</td><td>" +
        (a.expires_at ? jour(a.expires_at, lg) : "—") + "</td><td>" + etat(a.state, lg) + "</td><td>" + VR.depuis(a.updated_at, lg) + "</td><td>" +
        VR.btn(L(lg, "Ouvrir", "Open"), null, false, ' data-rc="ouvrir" data-id="' + Number(a.id) + '" aria-label="' + esc(L(lg, "Ouvrir le compte ", "Open account ") + a.username) + '"') + "</td></tr>";
    }), 860) + nav;
  }

  function contenu(lg, d) {
    var ad = admin();
    var head = VR.pageHead(L(lg, "Comptes NTRIP", "NTRIP accounts"),
      L(lg, "Qui a droit à quoi. Le réseau est ouvert d’origine. Un compte sert sur ce que vous réservez.",
        "Who may use what. The network is open by default. An account matters on what you reserve."),
      ad && d.liste && !d.id ? VR.btn(L(lg, "Nouveau compte", "New account"), "plus", true, ' data-rc="nouveau"') : "");
    if (!d.liste) {
      var e = d.erreur;
      return head + '<div class="g"><section class="p c12">' + (VR.refuse(e) ? VR.videReserve(L(lg, "Les comptes NTRIP", "NTRIP accounts"), lg)
        : VR.videInconnu(L(lg, "La liste des comptes n’a pas pu être lue (", "The account list could not be read (") + esc(e && e.message ? e.message : "?") + ").", lg)) + "</section></div>";
    }
    var li = d.liste, res = sansNear(li.reserved), sm = li.summary || {};
    st.reserve = li.reserve_all; st.suit = li.near_respects_rights;
    st.near = li.reserved.includes("NEAR");
    if (d.id) {
      return head + VR.recent(st) + (d.compte && d.compte.account ? fiche(lg,d) :
        VR.msg("err",L(lg,"Compte indisponible.","Account unavailable.")) + VR.btn(L(lg,"Fermer","Close"), null,false,' data-rc="fermer"'));
    }
    // Accès des rovers.
    var mode = li.reserve_all ? badge("warn", L(lg, "tout réservé", "all reserved")) + " " + L(lg, "Tout le réseau est réservé aux comptes : un rover sans compte est refusé partout.", "The whole network is reserved to accounts: a rover without an account is refused everywhere.")
      : res.length ? badge("warn", VR.nb(res.length, lg) + L(lg, res.length > 1 ? " bases réservées" : " base réservée", res.length > 1 ? " reserved bases" : " reserved base")) + " " + L(lg, "Les autres bases restent ouvertes à tous.", "The other bases stay open to all.")
        : badge("mut", L(lg, "ouvert à tous", "open to all")) + " " + L(lg, "Comme sur Centipède : aucun identifiant demandé, des identifiants quelconques sont acceptés.", "As on Centipede: no login asked, any login is accepted.");
    var acces = '<p id="rc-mode" class="bilan-page"' + (li.reserve_all || res.length ? ' data-etat="warn"' : "") + '>' + mode + "</p>" + (li.reserve_all ? noteNear(li, lg) : "");
    acces = '<div class="near-ui">' + ligne(lg,"rc-tout",L(lg,"Tout le réseau réservé aux comptes","Whole network reserved for accounts"),
      st.reserve ? L(lg,"Un rover sans compte est refusé partout, NEAR compris.","A rover without an account is refused everywhere, NEAR included.") :
        L(lg,"Seules les bases que vous réservez demandent un compte.","Only the bases you reserve need an account."),st.reserve) +
      ligne(lg,"rc-near",L(lg,"NEAR réservé aux comptes","NEAR reserved for accounts"),st.reserve ?
        L(lg,"Déjà compris dans le réglage du dessus.","Already included in the setting above.") : st.near ?
        L(lg,"Un rover sans compte n’a plus NEAR. Les bases ouvertes restent accessibles par leur nom.","A rover without an account no longer gets NEAR. Open bases stay reachable by name.") :
        L(lg,"Tout rover peut utiliser NEAR, avec ou sans compte.","Any rover may use NEAR, with or without an account."),st.reserve || st.near,st.reserve) + "</div>" + acces;
    if (ad) {
      acces += '<div class="fg" style="margin-top:14px">' + texte("rc-reserves", L(lg, "Bases réservées aux comptes (points de montage séparés par des virgules ; vide : toutes ouvertes)", "Bases reserved to accounts (mountpoints separated by commas; empty: all open)"),
        res.join(", "), ' autocomplete="off"') + rechercheBases("rc-reserves", lg) + "</div>" +
        rangee(VR.btn(L(lg, "Enregistrer l’accès", "Save access"), "check", true, ' data-rc="acces"')) +
        note(L(lg, "Appliqué au caster aussitôt, sans redémarrage : un rover sans compte est coupé d’une base qui devient réservée. Une base réservée ainsi, une par une, n’est plus servie par le point virtuel NEAR, même à un compte qui y a droit : son rover la demande par son nom. Les services internes du hub (contrôle qualité, inspection, VBS, Ginan) lisent les bases réservées avec leur compte de service « hub-services » (mot de passe NTRIP_SERVICE_PASSWORD de .env) ; sans ce mot de passe, ils ne les lisent plus.",
          "Applied to the caster at once, without restart: a rover without an account is cut from a base that becomes reserved. A base reserved this way, one by one, is no longer served by the NEAR virtual point, even to an account entitled to it: its rover asks for it by name. The hub’s internal services (quality control, inspection, VBS, Ginan) read reserved bases with their “hub-services” service account (NTRIP_SERVICE_PASSWORD in .env); without that password they no longer read them."));
    } else {
      acces += note(L(lg, "Seul un administrateur peut changer l’accès et les comptes ; vous les voyez en lecture seule.", "Only an administrator can change the access and the accounts; you see them read-only."));
    }
    var corps = [VR.card("lock", L(lg, "Accès des rovers", "Rover access"), null, acces, "c12", ' id="rc-acces"')];
    // Comptes.
    var totaux = '<p class="rv-totaux">' + L(lg, "Comptes : ", "Accounts: ") + "<b>" + VR.nb(sm.total || 0, lg) + "</b> · " +
      L(lg, "actifs ", "active ") + "<b>" + VR.nb(sm.active || 0, lg) + "</b> · " + L(lg, "suspendus ", "suspended ") + "<b>" + VR.nb(sm.suspended || 0, lg) + "</b> · " +
      L(lg, "expirés ", "expired ") + "<b>" + VR.nb(sm.expired || 0, lg) + "</b></p>";
    var filtres = '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-bottom:12px"><div style="flex:1 1 220px;min-width:0">' +
      VR.champ("rc-q", L(lg, "Recherche", "Search"), '<input id="rc-q" type="search" autocomplete="off" placeholder="' + L(lg, "identifiant", "login") + '" value="' + esc(st.q) + '">') +
      '</div><div style="flex:0 1 200px;min-width:0">' + VR.champ("rc-etat", L(lg, "État", "Status"), '<select id="rc-etat">' +
      [["", L(lg, "tous", "all")], ["active", L(lg, "actifs", "active")], ["suspended", L(lg, "suspendus", "suspended")], ["expired", L(lg, "expirés", "expired")]].map(function (o) {
        return '<option value="' + o[0] + '"' + (o[0] === st.etat ? " selected" : "") + ">" + o[1] + "</option>";
      }).join("") + "</select>") + "</div></div>";
    var transferts = ad ? rangee(VR.btn(L(lg, "Importer un CSV", "Import CSV"), null, false, ' data-rc="import"') +
      VR.btn(L(lg, "Exporter les comptes", "Export accounts"), "down", false, ' data-rc="export"')) : "";
    corps.push(VR.card("user", L(lg, "Comptes", "Accounts"), null, totaux + transferts + filtres + '<div id="rc-liste">' + liste(lg, li) + "</div>" +
      note(L(lg, "Données gardées : l’identifiant, l’empreinte du mot de passe (jamais le mot de passe), les droits, le plafond de connexions et les dates. Aucune position. Le service reste gratuit : un compte ne sert qu’à l’accès.",
        "Data kept: the login, the password hash (never the password), the rights, the connection cap and the dates. No position. The service stays free: an account is only for access.")), "c12"));
    // Journal des connexions.
    var j = d.journal, cj;
    if (!j) { cj = VR.videInconnu(L(lg, "La durée du journal n’a pas pu être lue.", "The log duration could not be read."), lg); }
    else {
      cj = '<p id="rc-journal-etat" style="margin:0;font-size:14px;line-height:1.6;color:var(--ink)">' + (j.extended ? badge("warn", VR.nb(j.days, lg) + L(lg, " jours", " days")) + " " + L(lg, "durée allongée par l’administrateur", "duration extended by the administrator")
        : badge("ok", VR.nb(j.default_days, lg) + L(lg, " jours", " days")) + " " + L(lg, "durée par défaut", "default duration")) + " · " + VR.nb(j.rows, lg) +
        L(lg, j.rows > 1 ? " connexions gardées" : " connexion gardée", j.rows === 1 ? " connection kept" : " connections kept") + ".</p>" +
        note(L(lg, "Pour chaque compte : base, début, durée et octets envoyés ; ni adresse ni position.", "For each account: base, start, duration and bytes sent; no address, no position.")) +
        rangee(VR.btn(L(lg, "Usage par compte, CSV (", "Usage per account, CSV (") + VR.nb(j.days, lg) + L(lg, " j)", " d)"), "down", false, ' data-rc="csv" data-jours="' + Number(j.days) + '"'));
      if (ad) {
        cj += '<div class="fg" style="margin-top:14px">' + caseC("rc-j-etendu", L(lg, "Garder plus de ", "Keep more than ") + VR.nb(j.default_days, lg) + L(lg, " jours", " days"), !!j.extended) +
          texte("rc-j-jours", L(lg, "Jours (8 à ", "Days (8 to ") + VR.nb(j.max_days, lg) + ")", String(j.extended ? j.days : 30), ' inputmode="numeric" autocomplete="off"') + "</div>" +
          rangee(VR.btn(L(lg, "Enregistrer la durée", "Save the duration"), "check", false, ' data-rc="journal"')) +
          note(L(lg, "Garder plus longtemps est un choix de l’administrateur : indiquez-le dans la politique de confidentialité de votre service. Revenir à ", "Keeping longer is the administrator’s choice: say so in your service’s privacy policy. Going back to ") +
            VR.nb(j.default_days, lg) + L(lg, " jours efface aussitôt les connexions plus anciennes.", " days erases older connections at once."));
      }
    }
    corps.push(VR.card("clock", L(lg, "Journal des connexions", "Connection log"), null, cj, "c6", ' id="rc-journal"'));
    // Totaux par jour.
    var t = d.totaux, ct;
    if (!t) { ct = VR.videInconnu(L(lg, "Le réglage des totaux n’a pas pu être lu.", "The totals setting could not be read."), lg); }
    else {
      ct = '<p id="rc-totaux-etat" style="margin:0;font-size:14px;line-height:1.6;color:var(--ink)">' + (t.enabled ? badge("warn", VR.nb(t.days, lg) + L(lg, " jours", " days")) + " " +
        L(lg, "gardés par choix de l’administrateur · ", "kept by the administrator’s choice · ") + VR.nb(t.rows, lg) + L(lg, t.rows > 1 ? " lignes" : " ligne", t.rows === 1 ? " row" : " rows") +
        (t.oldest ? L(lg, " depuis le ", " since ") + jour(t.oldest + "T00:00:00Z", lg) : "")
        : badge("ok", L(lg, "éteints", "off")) + " " + L(lg, "rien n’est gardé au-delà du journal des connexions", "nothing is kept beyond the connection log")) + ".</p>" +
        note(L(lg, "Par compte, jour et base : nombre de sessions, durée et octets envoyés ; ni adresse ni position.", "Per account, day and base: number of sessions, duration and bytes sent; no address, no position.")) +
        (t.enabled ? rangee(VR.btn(L(lg, "Usage par compte, CSV (", "Usage per account, CSV (") + VR.nb(t.days, lg) + L(lg, " j)", " d)"), "down", false, ' data-rc="csv" data-jours="' + Number(t.days) + '"')) : "");
      if (ad) {
        ct += '<div class="fg" style="margin-top:14px">' + caseC("rc-t-actif", L(lg, "Garder les totaux par jour", "Keep daily totals"), !!t.enabled) +
          texte("rc-t-jours", L(lg, "Jours (", "Days (") + VR.nb(t.min_days, lg) + L(lg, " à ", " to ") + VR.nb(t.max_days, lg) + ")", String(t.enabled ? t.days : t.default_days), ' inputmode="numeric" autocomplete="off"') + "</div>" +
          rangee(VR.btn(L(lg, "Enregistrer les totaux", "Save the totals"), "check", false, ' data-rc="totaux"')) +
          note(L(lg, "Garder ces totaux est un choix de l’administrateur : indiquez-le dans la politique de confidentialité de votre service. Les éteindre efface aussitôt tous les totaux gardés.",
            "Keeping these totals is the administrator’s choice: say so in your service’s privacy policy. Turning them off erases all kept totals at once."));
      }
    }
    corps.push(VR.card("flux", L(lg, "Totaux d’usage par jour", "Daily usage totals"), null, ct, "c6", ' id="rc-totaux"'));
    // Libre-service.
    var lb = d.libre, cl;
    if (!lb) { cl = VR.videInconnu(L(lg, "Le réglage de l’espace « Mon compte » n’a pas pu être lu.", "The “My account” setting could not be read."), lg); }
    else {
      cl = '<p id="rc-libre-etat" style="margin:0;font-size:14px;line-height:1.6;color:var(--ink)">' + (lb.enabled ? badge("warn", L(lg, "ouvert", "open")) : badge("ok", L(lg, "fermé", "closed"))) + " " +
        L(lg, "Dans l’application Rover, le titulaire d’un compte voit ses bases, sa fin de validité et ses connexions, et peut changer son mot de passe. Essais limités par adresse et par compte ; rien n’est gardé de l’adresse du rover.",
          "In the Rover app, an account holder sees their bases, end of validity and connections, and can change their password. Attempts limited per address and per account; nothing is kept of the rover address.") + "</p>";
      if (ad) {
        cl += '<div class="fg" style="margin-top:14px">' + caseC("rc-l-ouvert", L(lg, "Ouvrir l’espace « Mon compte »", "Open the “My account” space"), !!lb.enabled) + "</div>" +
          rangee(VR.btn(L(lg, "Enregistrer", "Save"), "check", false, ' data-rc="libre"'));
      }
    }
    corps.push(VR.card("user", L(lg, "Espace « Mon compte » des rovers", "Rovers’ “My account” space"), null, cl, "c12", ' id="rc-libre"'));
    return head + VR.recent(st) + '<div class="g">' + corps.join("") + "</div>";
  }

  // ---- fenêtres
  // La couleur de coupure est réservée au dernier bouton de confirmation.
  function danger(texte, attrs) {
    return VR.btn(texte, null, true, attrs + ' class="rv-coupure"');
  }
  // Confirmation d'une action qui coupe ou efface : « Annuler » est le bouton par défaut (il a le
  // curseur ; Entrée l'actionne).
  function prudent(titre, texte, ok, lg) {
    return new Promise(function (res) {
      var fait = false;
      var d = VR.ouvrir('<h2 id="dlgT">' + titre + "</h2><p>" + texte + '</p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, true, " data-fermer") +
        danger(ok, " data-ok") + "</div>", function (dlg) {
        dlg.querySelector("[data-ok]").addEventListener("click", function () { fait = true; VR.fermer(); res(true); });
        dlg.querySelectorAll("[data-fermer]").forEach(function (b) { b.addEventListener("click", function () { if (!fait) { res(false); } }); });
        dlg.addEventListener("keydown", function (ev) { if (ev.key === "Escape" && !fait) { res(false); } });
      });
      var annuler = d.querySelector("[data-fermer]");
      if (annuler) { annuler.focus(); }
    });
  }
  function secret(titre, lignes, aide, lg) {
    VR.ouvrir('<h2 id="dlgT">' + titre + "</h2><p>" + aide + '</p><p style="font-weight:600;color:var(--warnt)">' +
      L(lg, "Affiché une seule fois : notez-le maintenant, il ne pourra plus être relu.", "Shown only once: write it down now, it cannot be read again.") + '</p><div class="fg" style="margin-top:14px">' + lignes.map(function (l, i) {
      return VR.champ("rc-s" + i, l[0], '<input id="rc-s' + i + '" readonly value="' + esc(l[1]) + '" style="font-family:' + MONO + '">');
    }).join("") + '</div><div class="pied">' + VR.btn(L(lg, "J’ai noté, fermer", "Noted, close"), null, true, " data-fermer") + "</div>", function (dlg) {
      dlg.querySelectorAll("input[readonly]").forEach(function (i) { i.addEventListener("focus", function () { i.select(); }); });
    });
  }
  // Réponse d'une écriture : appliquée par le caster, ou le dire (le hub refait le rechargement à la minute).
  function applique(r, fait, lg) {
    if (r && r.caster_reloaded === false) {
      return VR.msg("warn", fait + " " + L(lg, "Le caster n’a pas pu être rechargé tout de suite : le hub réessaie dans la minute.", "The caster could not be reloaded right away: the hub retries within the minute."));
    }
    return VR.msg("ok", fait + " " + L(lg, "Appliqué par le caster.", "Applied by the caster."));
  }
  function bases(v) { return String(v || "").split(/[\s,;]+/).map(function (x) { return x.trim(); }).filter(Boolean); }
  // La saisie directe reste disponible même si la recherche est indisponible.
  function rechercheBases(id, lg) {
    return '<details id="' + id + '-aide" style="min-width:0;grid-column:1/-1"><summary style="cursor:pointer;line-height:44px">' +
      L(lg, "Rechercher et ajouter une base", "Find and add a base") + "</summary>" +
      VR.champ(id + "-q", L(lg, "Point de montage ou identifiant", "Mountpoint or identifier"),
        '<input type="search" autocomplete="off" id="' + id + '-q">') +
      '<p role="status" style="font-size:14px;color:var(--ink2)"></p><div style="display:flex;flex-wrap:wrap;gap:8px"></div></details>';
  }
  function brancherBases(parent, id, lg, o) {
    var aide = parent.querySelector("#" + id + "-aide"), champ = parent.querySelector("#" + id);
    if (!aide || !champ || !admin()) { return; }
    var q = aide.querySelector("input"), etat = aide.querySelector("[role=status]"), liste = aide.lastElementChild;
    var limite = 20, minuterie;
    function chercher(offset, delai) {
      clearTimeout(minuterie);
      var lecture = aide.lecture = (aide.lecture || 0) + 1;
      function valable() { return aide.isConnected && aide.open && aide.lecture === lecture && admin(); }
      liste.replaceChildren();
      etat.textContent = L(lg, "Recherche…", "Searching…");
      minuterie = setTimeout(function () {
        if (!valable()) { return; }
        o.api("/api/v1/bases?rights=rover&q=" + encodeURIComponent(q.value.trim()) + "&limit=" + limite + "&offset=" + offset).then(function (r) {
          if (!valable()) { return; }
          if (!r || r.rights !== "rover" || !Number.isSafeInteger(r.total) || r.total < 0 || !Array.isArray(r.items) ||
              r.items.length !== Math.max(0, Math.min(limite, r.total - offset)) ||
              r.items.some(function (b) { return !b || typeof b.mountpoint !== "string" || !b.mountpoint; })) { echec(); return; }
          // Si la dernière page a disparu, relire la première avec le même filtre.
          if (offset && !r.items.length) { chercher(0, 0); return; }
          // L’offset tient compte des lignes écartées. Une page sans proposition
          // n’empêche donc jamais de consulter la suivante.
          var choix = r.items.filter(function (b) { return b.state !== "archived" && b.demo !== true; });
          etat.textContent = (r.total ? "Page " + (offset / limite + 1) + " / " + Math.ceil(r.total / limite) + " · " : "") +
            (choix.length ? L(lg, "Choisissez une base à ajouter.", "Select a base to add.") :
              L(lg, "Aucune base proposée sur cette page.", "No suggested bases on this page."));
          liste.innerHTML = choix.map(function (b) {
            return VR.btn(esc(b.mountpoint), null, false, ' data-ajouter="' + esc(b.mountpoint) + '"');
          }).join("") +
            (offset ? VR.btn(L(lg, "Précédente", "Previous"), null, false, ' data-offset="' + (offset - limite) + '"') : "") +
            (offset + limite < r.total ? VR.btn(L(lg, "Suivante", "Next"), null, false, ' data-offset="' + (offset + limite) + '"') : "");
        }, echec);
      }, delai);
      function echec() {
        if (!valable()) { return; }
        etat.textContent = L(lg, "Recherche indisponible. Vous pouvez saisir les points de montage.", "Search unavailable. You can enter mountpoints manually.");
        liste.innerHTML = (offset ? VR.btn(L(lg, "Précédente", "Previous"), null, false, ' data-offset="' + (offset - limite) + '"') : "") +
          VR.btn(L(lg, "Réessayer", "Retry"), null, false, ' data-offset="' + offset + '"');
      }
    }
    aide.addEventListener("toggle", function () {
      if (aide.open) { q.focus(); chercher(0, 0); }
      else { q.value = ""; clearTimeout(minuterie); }
    });
    if (aide.open) { chercher(0, 0); }
    q.addEventListener("input", function () { chercher(0, 250); });
    liste.addEventListener("click", function (ev) {
      var b = ev.target.closest("button");
      if (!b || !admin()) { return; }
      if (b.hasAttribute("data-offset")) { q.focus(); chercher(Number(b.dataset.offset), 0); return; }
      var mp = b.dataset.ajouter, actuelles = bases(champ.value);
      if (actuelles.includes(mp)) { etat.textContent = mp + L(lg, " est déjà dans la liste.", " is already listed."); return; }
      champ.value = actuelles.concat(mp).join(", ");
      champ.dispatchEvent(new Event("input", { bubbles: true }));
      etat.textContent = mp + L(lg, " ajoutée à la liste. Enregistrez pour appliquer.", " added to the list. Save to apply.");
    });
  }
  function fin(v) { return v ? new Date(v + "T23:59:59").toISOString().replace(/\.\d+Z$/, "Z") : null; }
  function dateChamp(t) {
    var d = t ? new Date(t) : null;
    if (!d || isNaN(d.getTime())) { return ""; }
    return d.getFullYear() + "-" + String(d.getMonth() + 1).padStart(2, "0") + "-" + String(d.getDate()).padStart(2, "0");
  }
  // Champs d'un compte (création et modification).
  function champBases(a,lg) {
    return VR.champ("rcf-bases", L(lg, "Ou ces bases (points de montage séparés par des virgules)", "Or these bases (mountpoints separated by commas)"),
        '<input id="rcf-bases" autocomplete="off" value="' + esc(a ? sansNear(a.mounts).join(", ") : "") + '">') + rechercheBases("rcf-bases", lg) + '<div style="grid-column:1/-1">' + avisNear("rcf-near", !!a && parNear(a.all_mounts, a.mounts || []), lg) + "</div>";
  }
  function formulaire(a, lg) {
    var h = "";
    if (!a) {
      h += VR.champ("rcf-nom", L(lg, "Identifiant *", "Login *"), '<input id="rcf-nom" maxlength="64" autocomplete="off" placeholder="geometre.dupont">') +
        VR.champ("rcf-mdp", L(lg, "Mot de passe (8 à 128 caractères ; vide : tiré au sort et affiché une fois)", "Password (8 to 128 characters; empty: drawn at random and shown once)"),
          '<input id="rcf-mdp" type="password" minlength="8" maxlength="128" autocomplete="new-password">');
    }
    h += '<label for="rcf-tout" style="display:flex;align-items:center;gap:10px;min-height:44px;font-size:14px;color:var(--ink);cursor:pointer"><input type="checkbox" id="rcf-tout"' +
      (a && a.all_mounts ? " checked" : "") + ' style="width:20px;height:20px;margin:0;flex:none">' + L(lg, "Toutes les bases", "All bases") + "</label>" +
      (!a ? droitCompte(lg,{all_mounts:false,mounts:[]}) + champBases(null,lg) : "") +
      VR.champ("rcf-max", L(lg, "Connexions simultanées (1 à 1000, ou -1 sans limite)", "Simultaneous connections (1 to 1000, or -1 for no limit)"),
        '<input id="rcf-max" inputmode="numeric" value="' + esc(a ? String(a.max_sessions) : "1") + '">') +
      VR.champ("rcf-fin", L(lg, "Date de fin (vide : sans fin)", "End date (empty: none)"), '<input id="rcf-fin" type="date" value="' + esc(a ? dateChamp(a.expires_at) : "") + '">');
    return '<div class="fg" style="margin-top:14px">' + h + '</div><p class="err" role="alert" hidden style="color:var(--errt);font-size:14px"></p>';
  }
  function corpsFormulaire(dlg, lg) {
    var err = dlg.querySelector(".err");
    var c = { all_mounts: dlg.querySelector("#rcf-tout").checked, mounts: bases(dlg.querySelector("#rcf-bases").value), max_sessions: Number(dlg.querySelector("#rcf-max").value) };
    var permis = dlg.querySelector("#rcf-permis");
    var explicite = c.mounts.includes("NEAR");
    c.mounts = sansNear(c.mounts);
    if (!c.all_mounts && (explicite || permis && permis.checked)) { c.mounts.push("NEAR"); }
    var faux = !c.all_mounts && !c.mounts.length ? L(lg, "Choisissez au moins une base, ou toutes les bases.", "Choose at least one base, or all bases.")
      : !Number.isInteger(c.max_sessions) || c.max_sessions === 0 || c.max_sessions < -1 || c.max_sessions > 1000 ? L(lg, "Connexions simultanées : 1 à 1000, ou -1 sans limite.", "Simultaneous connections: 1 to 1000, or -1 for no limit.") : "";
    if (!c.all_mounts && c.mounts.length > 500) {
      faux = L(lg,"500 noms au maximum, NEAR compris.","At most 500 names including NEAR.");
    }
    if (faux) { err.hidden = false; err.textContent = faux; return null; }
    c.expires_at = fin(dlg.querySelector("#rcf-fin").value);
    return c;
  }
  // L'avertissement suit la saisie : NEAR ajouté, retiré, ou « toutes les bases ».
  function suivreNear(dlg, lg) {
    var tout = dlg.querySelector("#rcf-tout"), ch = dlg.querySelector("#rcf-bases"), p = dlg.querySelector("#rcf-near");
    if (!tout || !ch || !p) { return; }
    var permis = dlg.querySelector("#rcf-permis");
    function voir() {
      var noms = bases(ch.value);
      if (permis) {
        permis.disabled = tout.checked || !(st.reserve || st.near);
        if (permis.checked) { noms.push("NEAR"); }
      }
      p.hidden = !parNear(tout.checked, noms);
    }
    if (permis) {
      function etat() {
        permis.previousElementSibling.textContent = permis.checked ? L(lg,"Oui","Yes") : L(lg,"Non","No");
        voir();
      }
      permis.onchange = etat;
      // Attendre la fin de la saisie afin de ne pas couper « NEAR4 ».
      ch.addEventListener("change", function () {
        var liste = bases(ch.value);
        if (!tout.checked && liste.includes("NEAR")) {
          ch.value = sansNear(liste).join(", ");
          permis.checked = true;
          etat();
        }
      });
    }
    tout.addEventListener("change", voir); ch.addEventListener("input", voir);
  }
  function nouveau(o, lg) {
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Nouveau compte NTRIP", "New NTRIP account") + "</h2>" + formulaire(null, lg) + '<div class="pied">' +
      VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Créer", "Create"), null, true, " data-ok") + "</div>", function (dlg) {
      brancherBases(dlg, "rcf-bases", lg, o);
      suivreNear(dlg, lg);
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var err = dlg.querySelector(".err"), bt = this, nom = dlg.querySelector("#rcf-nom").value.trim(), mdp = dlg.querySelector("#rcf-mdp").value;
        if (!/^[A-Za-z0-9._@+-]{1,64}$/.test(nom)) { err.hidden = false; err.textContent = L(lg, "Identifiant : 1 à 64 lettres, chiffres ou . _ @ + -", "Login: 1 to 64 letters, digits or . _ @ + -"); return; }
        if (mdp && (mdp.length < 8 || mdp.length > 128)) { err.hidden = false; err.textContent = L(lg, "Mot de passe : 8 à 128 caractères, ou vide.", "Password: 8 to 128 characters, or empty."); return; }
        var c = corpsFormulaire(dlg, lg);
        if (!c) { return; }
        c.username = nom;
        if (mdp) { c.password = mdp; }
        if (!c.expires_at) { delete c.expires_at; }
        bt.disabled = true;
        o.api("/api/v1/rover-accounts", { methode: "POST", corps: c }).then(function (r) {
          st.message = applique(r, L(lg, "Compte créé.", "Account created."), lg);
          if (r && r.password) {
            secret(L(lg, "Compte « ", "Account “") + esc(r.account.username) + L(lg, " »", "”"), [[L(lg, "Identifiant", "Login"), r.account.username], [L(lg, "Mot de passe", "Password"), r.password]],
              L(lg, "À remettre à l’utilisateur du rover par un canal sûr. Le hub n’en garde que l’empreinte.", "Give it to the rover user through a safe channel. The hub keeps only its hash."), lg);
          } else { VR.fermer(); }
          o.rafraichir();
        }, function (e) { bt.disabled = false; err.hidden = false; err.innerHTML = VR.erreur(e, lg); });
      });
    });
  }
  var ACTIONS = { rover_account_create: ["créé", "created"], rover_account_update: ["modifié", "changed"], rover_account_suspend: ["suspendu", "suspended"],
    rover_account_resume: ["repris", "resumed"], rover_account_delete: ["supprimé", "deleted"] };
  function accesReseau(o,lg,el,cle,valeur) {
    var tout = cle === "tout", pres = cle === "near";
    var confirmation = !valeur || (!tout && !pres) ? Promise.resolve(true) : tout ?
      prudent(L(lg,"Réserver tout le réseau aux comptes ?","Reserve the whole network to accounts?"),
        L(lg,"Tout rover sans compte sera refusé, sur toutes les bases.","Any rover without an account will be refused, on every base."),L(lg,"Tout réserver","Reserve all"),lg) :
      prudent(L(lg,"Réserver NEAR aux comptes ?","Reserve NEAR for accounts?"),
        L(lg,"Un rover sans compte n’aura plus NEAR. Les bases ouvertes resteront accessibles par leur nom.","A rover without an account will no longer get NEAR. Open bases stay reachable by name."),
        L(lg,"Réserver NEAR","Reserve NEAR"),lg);
    el.disabled = true;
    confirmation.then(function (ok) {
      if (!ok) { return; }
      return o.api(cheminComptes()).then(function (li) {
        if (!Array.isArray(li.reserved) || typeof li.reserve_all !== "boolean") { throw new Error("Access"); }
        var corps = {};
        if (tout) { corps.reserve_all = valeur; corps.reserved = li.reserved; }
        else if (pres) {
          if (li.reserve_all) { o.rafraichir(); return; }
          corps.reserved = sansNear(li.reserved).concat(valeur ? ["NEAR"] : []);
        } else {
          if (li.reserve_all !== st.reserve) { o.rafraichir(); return; }
          corps.reserve_all = li.reserve_all;
          corps.reserved = valeur.concat(li.reserved.includes("NEAR") ? ["NEAR"] : []);
        }
        if (corps.reserved.length > 500) {
          st.message = VR.msg("err",L(lg,"500 noms au maximum, NEAR compris.","At most 500 names including NEAR."));
          o.rendre();
          return;
        }
        return o.api("/api/v1/rover-access",{methode:"PUT",corps:corps}).then(function (r) {
          if (cle === "bases") { oublier(["rc-reserves"]); }
          st.message = applique(r,L(lg,"Accès enregistré.","Access saved."),lg); o.rafraichir();
        });
      });
    }).catch(function (e) { st.message = VR.msg("err",VR.erreur(e,lg)); o.rendre(); })
      .finally(function () { el.disabled = false; if (tout || pres) { el.checked = tout ? st.reserve : st.near || st.reserve; } });
  }
  function baseFixe(lg,a,v,reserves) {
    var h = "<p>" + L(lg,"Cela se règle dans le rover : écrire le nom de la base à la place de NEAR.",
      "This is set in the rover: enter the base name instead of NEAR.") + "</p>";
    var age = v ? Date.now() - Date.parse(v.at || v.checked_at) : NaN;
    if (!v || v.state !== "ok" || !Number.isFinite(age) || age > 30000 || !Array.isArray(v.rovers)) {
      return h + note(L(lg,"Base servie inconnue pour le moment.","The base served is currently unknown."));
    }
    var points = Array.from(new Set(v.rovers.filter(function (r) {
      return r.user === a.username && r.mountpoint === "NEAR" && r.served_by === "base" && r.base;
    }).map(function (r) { return r.base; })));
    if (!points.length) { return h + note(v.truncated ? L(lg,"Relevé partiel.","Partial reading.") :
      L(lg,"Ce compte n’utilise pas NEAR en ce moment.","This account is not using NEAR right now.")); }
    return h + points.slice(0,5).map(function (mp) {
      if ((st.reserve || reserves.includes(mp)) && !a.all_mounts && !a.mounts.includes(mp)) {
        return note(L(lg,"Ajoutez d’abord " + esc(mp) + " aux bases permises.",
          "First add " + esc(mp) + " to the allowed bases."));
      }
      return '<div class="ech"><span><small>' + L(lg,"Point de montage","Mountpoint") + "</small><s>NEAR</s></span> → <span><small>" +
        L(lg,"Base servie en ce moment","Base served right now") + "</small><b>" + esc(mp) + "</b></span>" +
        VR.btn(L(lg,"Copier ","Copy ") + esc(mp),null,false,' data-copie="' + esc(mp) + '"') + "</div>" +
        note(L(lg,"Utile pour un chantier de plusieurs jours. Si " + esc(mp) + " s’arrête, le rover n’a plus de corrections.",
          "Useful for a job lasting several days. If " + esc(mp) + " stops, the rover gets no corrections."));
    }).join("") + (points.length > 5 ? note(L(lg,"et ","and ") + (points.length-5) + L(lg," autres"," others")) : "");
  }
  function droitCompte(lg,a) {
    var ouvert = !st.reserve && !st.near;
    var h = ligne(lg,"rcf-permis",L(lg,"Peut utiliser NEAR","May use NEAR"),ouvert ?
      L(lg,"Sans effet : NEAR est ouvert à tous","No effect: NEAR is open to all") : L(lg,"La base la plus proche, sans la choisir","The nearest base, without choosing it"),
      a.all_mounts || a.mounts.includes("NEAR"),ouvert || a.all_mounts);
    return h + (a.all_mounts ? note(L(lg,"Ce compte a droit à toutes les bases. Pour lui retirer NEAR, choisissez d’abord ses bases.",
      "This account may use all bases. To take NEAR away, first choose its bases.")) : "");
  }
  function enteteCompte(lg,a,v,autres,reserves) {
    var ad = admin();
    var haut = droitCompte(lg,a) + '<div class="near-zone"><strong>' + L(lg,"Bases permises par leur nom","Bases allowed by name") + '</strong><div class="pus">' +
      sansNear(a.mounts).map(function (mp) { return "<i>" + esc(mp) + "</i>"; }).join("") +
      (ad ? VR.btn(L(lg,"+ Ajouter","+ Add"),null,false,' data-ajout-base') : "") + "</div>" +
      (ad ? champBases(a,lg) : avisNear("rcf-near",parNear(a.all_mounts,a.mounts),lg)) + "</div>";
    if (!st.reserve) { haut += note(L(lg,"Le réseau est ouvert : cette liste ne compte que pour les bases réservées, et NEAR ne donne jamais une base réservée.",
      "The network is open: this list only matters for reserved bases, and NEAR never gives a reserved base.")); }
    haut += '<div class="act">' + VR.btn(L(lg,"Fermer","Close"),null,false,' data-rc="fermer"') +
      (ad ? VR.btn(L(lg,"Enregistrer","Save"),"check",true,' data-rcd="enregistrer"') : "") + "</div>";
    return '<div class="g near-ui" id="rc-fiche">' + VR.card("user",esc(a.username),etat(a.state,lg),haut,"c7") +
      '<section class="p c5 meme"><h2>' + L(lg,"Garder toujours la même base","Always keep the same base") + "</h2>" + baseFixe(lg,a,v,reserves) +
      '</section><section class="p c12"><details class="plus"><summary>' + L(lg,"Autres réglages du compte","Other account settings") +
      "</summary>" + autres + "</details></section></div>";
  }
  function fiche(lg,d) {
      var a = d.compte.account, log = d.compte.log || [], c = d.connexions, ad = admin();
      var h = '<h2 id="dlgT">' + L(lg, "Compte ", "Account ") + '<span style="font-family:' + MONO + '">' + esc(a.username) + "</span></h2>" +
        '<div style="margin-top:10px">' + etat(a.state, lg) + "</div>" +
        '<div style="margin-top:10px">' + VR.kv(L(lg, "Droits", "Rights"), droits(a, lg)) + VR.kv(L(lg, "Connexions simultanées", "Simultaneous connections"), sessions(a.max_sessions, lg)) +
        VR.kv(L(lg, "Fin", "End"), a.expires_at ? jour(a.expires_at, lg) : L(lg, "sans fin", "none")) + VR.kv(L(lg, "Créé", "Created"), VR.depuis(a.created_at, lg)) +
        VR.kv(L(lg, "Modifié", "Changed"), VR.depuis(a.updated_at, lg)) + "</div>";
      if (ad) {
        h += '<h3 style="margin:18px 0 0;font-size:16px">' + L(lg, "Modifier", "Change") + "</h3>" + formulaire(a, lg) +
          '<div class="pied" style="justify-content:flex-start">' + VR.btn(L(lg, "Enregistrer", "Save"), "check", true, ' data-rcd="enregistrer-suite"') + "</div>" +
          '<div class="pied" style="justify-content:flex-start">' + VR.btn(a.suspended ? L(lg, "Reprendre", "Resume") : L(lg, "Suspendre", "Suspend"), null, false, ' data-rcd="' + (a.suspended ? "reprendre" : "suspendre") + '"') +
          VR.btn(L(lg, "Nouveau mot de passe", "New password"), null, false, ' data-rcd="mdp"') + VR.btn(L(lg, "Supprimer", "Delete"), null, false, ' data-rcd="supprimer"') + "</div>";
      }
      var l = c && Array.isArray(c.connections) ? c.connections : null;
      h += '<h3 style="margin:18px 0 0;font-size:16px">' + L(lg, "Connexions", "Connections") + "</h3>" + (!l ? '<p>' + L(lg, "Connexions : lecture impossible.", "Connections: could not be read.") + "</p>"
        : !l.length ? "<p>" + L(lg, "Aucune connexion sur les ", "No connection over the last ") + VR.nb(c.retention_days, lg) + L(lg, " derniers jours.", " days.") + "</p>"
          : "<p>" + VR.nb(l.length, lg) + L(lg, " connexion(s) sur les ", " connection(s) over the last ") + VR.nb(c.retention_days, lg) + L(lg, " derniers jours (500 au plus).", " days (500 at most).") + "</p>" +
            tableau([L(lg, "Base", "Base"), L(lg, "Début", "Start"), L(lg, "Durée", "Duration"), L(lg, "Envoyé", "Sent"), L(lg, "État", "Status")], l.map(function (x) {
              return '<tr><td class="m">' + esc(x.mountpoint || "—") + "</td><td>" + VR.quand(x.started_at, lg) + "</td><td>" + VR.duree(x.duration_s, lg) + "</td><td>" + VR.nb(x.sent_bytes, lg) + L(lg, " o", " B") +
                "</td><td>" + (x.open ? VR.pill("ok", L(lg, "ouverte", "open")) : VR.pill("mut", L(lg, "fermée", "closed"))) + "</td></tr>";
            }), 520));
      h += '<h3 style="margin:18px 0 0;font-size:16px">' + L(lg, "Journal des changements", "Change log") + "</h3>" + (log.length ? tableau([L(lg, "Quand", "When"), L(lg, "Par", "By"), L(lg, "Changement", "Change")], log.map(function (x) {
        var t = ACTIONS[x.action];
        return "<tr><td>" + VR.quand(x.at, lg) + "</td><td>" + esc(x.actor || "—") + "</td><td>" + (t ? L(lg, t[0], t[1]) : esc(x.action)) +
          (x.details && Array.isArray(x.details.fields) ? " (" + esc(x.details.fields.join(", ")) + ")" : "") + "</td></tr>";
      }), 440) : "<p>" + L(lg, "Aucun changement noté.", "No change recorded.") + "</p>");
      return enteteCompte(lg, a, d.virtuel, h, d.liste.reserved);
  }
  function actionCompte(o, lg, a, act, dlg, bt) {
    var chemin = "/api/v1/rover-accounts/" + encodeURIComponent(a.id), nom = esc(a.username);
    var echec = function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); VR.fermer(); o.rendre(); };
    if (act === "enregistrer" || act === "enregistrer-suite") {
      var c = corpsFormulaire(dlg, lg);
      if (!c) {
        var erreur = dlg.querySelector(".err"), volet = erreur.closest("details");
        if (volet) { volet.open = true; }
        erreur.scrollIntoView({block:"nearest"});
        return;
      }
      bt.disabled = true;
      o.api(chemin, { methode: "PATCH", corps: c }).then(function (r) {
        st.message = applique(r, L(lg, "Compte modifié.", "Account changed."), lg); aller(o,"");
      }, function (e) { bt.disabled = false; var sw = dlg.querySelector("#rcf-permis");
        sw.checked = a.all_mounts || a.mounts.includes("NEAR"); sw.onchange();
        var err = dlg.querySelector(".err"); err.closest("details") && (err.closest("details").open = true); err.hidden = false; err.innerHTML = VR.erreur(e, lg); });
      return;
    }
    if (act === "reprendre") {
      o.api(chemin, { methode: "PATCH", corps: { suspended: false } }).then(function (r) {
        st.message = applique(r, L(lg, "Compte repris.", "Account resumed."), lg); aller(o,"");
      }, echec);
      return;
    }
    if (act === "suspendre") {
      prudent(L(lg, "Suspendre le compte « ", "Suspend the account “") + nom + L(lg, " » ?", "”?"), L(lg, "Ses connexions ouvertes seront coupées et les nouvelles refusées.", "Its open connections will be cut and new ones refused."),
        L(lg, "Suspendre", "Suspend"), lg).then(function (ok) {
        if (!ok) { return; }
        o.api(chemin, { methode: "PATCH", corps: { suspended: true } }).then(function (r) {
          st.message = applique(r, L(lg, "Compte suspendu.", "Account suspended."), lg); aller(o,"");
        }, echec);
      });
      return;
    }
    if (act === "mdp") {
      prudent(L(lg, "Tirer un nouveau mot de passe pour « ", "Draw a new password for “") + nom + L(lg, " » ?", "”?"), L(lg, "L’ancien sera refusé et ses connexions ouvertes coupées.", "The old one will be refused and its open connections cut."),
        L(lg, "Nouveau mot de passe", "New password"), lg).then(function (ok) {
        if (!ok) { return; }
        o.api(chemin, { methode: "PATCH", corps: { generate_password: true } }).then(function (r) {
          st.message = applique(r, L(lg, "Mot de passe changé.", "Password changed."), lg);
          secret(L(lg, "Compte « ", "Account “") + nom + L(lg, " »", "”"), [[L(lg, "Identifiant", "Login"), a.username], [L(lg, "Nouveau mot de passe", "New password"), r.password || ""]],
            L(lg, "À remettre à l’utilisateur du rover par un canal sûr. Le hub n’en garde que l’empreinte.", "Give it to the rover user through a safe channel. The hub keeps only its hash."), lg);
          aller(o,"");
        }, echec);
      });
      return;
    }
    if (act === "supprimer") {
      prudent(L(lg, "Supprimer le compte « ", "Delete the account “") + nom + L(lg, " » ?", "”?"), L(lg, "Ses connexions ouvertes seront coupées. Le compte et son journal de connexions sont effacés.", "Its open connections will be cut. The account and its connection log are erased."),
        L(lg, "Supprimer", "Delete"), lg).then(function (ok) {
        if (!ok) { return; }
        o.api(chemin, { methode: "DELETE" }).then(function (r) {
          st.message = applique(r, L(lg, "Compte supprimé.", "Account deleted."), lg); aller(o,"");
        }, echec);
      });
    }
  }
  function telechargerTableau(blob, nom) {
    var a = document.createElement("a");
    a.href = URL.createObjectURL(blob);
    a.download = nom;
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 10000);
  }
  var enteteCsv = "username,max_sessions,mounts,expires_at,suspended";
  function fichierCsv(texte) { return new Blob([texte], { type: "text/csv;charset=utf-8" }); }
  function causeCsv(code, lg) {
    var mots = {
      username: ["identifiant incorrect ou réservé", "invalid or reserved login"],
      sessions: ["indiquez de 1 à 1 000 connexions ou −1", "enter 1 to 1,000 sessions or −1"],
      mounts: ["vérifiez les points de montage", "check the mountpoints"],
      expires: ["indiquez une date future en UTC ou laissez vide", "enter a future UTC date or leave blank"],
      suspended: ["indiquez true ou false", "enter true or false"],
      exists: ["compte déjà présent", "account already exists"],
      duplicate: ["identifiant en double", "duplicate login"]
    };
    var ligne = mots[code] || ["cinq colonnes attendues", "expected five columns"];
    return L(lg, ligne[0], ligne[1]);
  }
  function retraitCsv(o, lg, r) {
    var comptes = r.accounts;
    var avertir = L(lg, "Les mots de passe sont disponibles une seule fois. Gardez le fichier en lieu sûr et remettez à chacun ses seuls accès.",
      "Passwords are available once. Keep the file safe and give each person only their own sign-in details.");
    st.message = applique(r, L(lg, "Comptes créés.", "Accounts created."), lg);
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Remettre les accès", "Hand out logins") + "</h2>" +
      st.message + "<p>" + avertir + '</p><div class="pied">' + VR.btn(L(lg, "Fermer", "Close"), null, false, " data-fermer") +
      VR.btn(L(lg, "Télécharger les accès", "Download logins"), "down", true, " data-retrait-csv data-ok") + "</div>", function (d) {
      d.querySelector("[data-retrait-csv]").addEventListener("click", function () {
        if (!comptes.length) return;
        var texte = comptes.map(function (x) {
          return '"' + (/^[=+@-]/.test(x.username) ? "'" : "") + x.username + '","' + x.password + '"';
        }).join("\r\n");
        telechargerTableau(fichierCsv("username,password\r\n" + texte + "\r\n"), "acces-rovers.csv");
        comptes.length = 0;
        this.disabled = true;
        this.textContent = L(lg, "Téléchargement demandé", "Download requested");
      });
    });
    o.rafraichir();
  }
  function importerCsv(o, lg) {
    var titre = L(lg, "Importer des comptes", "Import accounts");
    var aide = L(lg, "Choisissez un CSV de 1 à 500 comptes. Le Hub vérifie toutes les lignes avant la création et garde les comptes existants.",
      "Choose a CSV with 1 to 500 accounts. The Hub checks every row before creating accounts and keeps existing ones.");
    var exemple = enteteCsv + "\r\nrover01,1,BASE1|BASE2,,false\r\n";
    VR.ouvrir('<h2 id="dlgT">' + titre + '</h2><p>' + aide + '</p>' +
      rangee(VR.btn(L(lg, "Télécharger un modèle", "Download template"), "down", false, " data-modele-csv")) +
      '<label class="rc-fichier">' + L(lg, "Fichier CSV", "CSV file") + '<input type="file" accept=".csv,text/csv"></label>' +
      '<div class="rc-apercu" role="status" aria-live="polite"></div><div class="pied">' +
      VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") +
      VR.btn(L(lg, "Créer les comptes", "Create accounts"), null, true, " disabled data-creer-csv") + "</div>",
      function (d) {
        var f = d.querySelector("input"), creer = d.querySelector("[data-creer-csv]"), annuler = d.querySelector("[data-fermer]");
        var sortie = d.querySelector(".rc-apercu"), lot = null, numero = 0, enCours = false;
        function dire(texte) { sortie.textContent = texte; }
        function envoyer(rows, apply) {
          return o.api("/api/v1/rover-access/import", { methode:"POST", corps:{ rows:rows, apply:apply } });
        }
        d.querySelector("[data-modele-csv]").onclick = function () { telechargerTableau(fichierCsv(exemple), "modele-rovers.csv"); };
        f.onchange = async function () {
          var lecture = ++numero, fichier = f.files[0];
          lot = null;
          creer.disabled = true;
          dire("");
          if (!fichier) return;
          var refus = L(lg, "Vérifiez le modèle, le format UTF-8 et la limite de 500 lignes et 240 Kio.",
            "Check the template, UTF-8 format and the limit of 500 rows and 240 KiB.");
          if (fichier.size > 240 * 1024) { dire(refus); return; }
          dire(L(lg, "Vérification du fichier…", "Checking file…"));
          try {
            var texte = new TextDecoder("utf-8", {fatal:true}).decode(await fichier.arrayBuffer());
            if (lecture !== numero) return;
            var lignes = texte.replace(/\r?\n$/, "").split(/\r?\n/);
            if (lignes.shift() !== enteteCsv || !lignes.length || lignes.length > 500) { dire(refus); return; }
            var apercu = await envoyer(lignes, false);
            if (lecture !== numero || !d.isConnected) return;
            if (!apercu || !Array.isArray(apercu.errors) || apercu.valid + apercu.errors.length !== lignes.length) { dire(refus); return; }
            var bilan = '<strong>' + apercu.valid + ' / ' + lignes.length + ' ' + L(lg, "lignes valides", "valid rows") + '</strong>';
            if (apercu.errors.length) {
              sortie.innerHTML = bilan + '<p>' + L(lg, "Corrigez ces lignes et choisissez à nouveau le fichier. Aucun compte créé.",
                "Correct these rows and select the file again. No accounts created.") + '</p><ul>' +
                apercu.errors.map(function (x) {
                  return '<li data-erreur-csv>' + L(lg, "Ligne ", "Row ") + Number(x.line) + ' · ' + causeCsv(x.code, lg) + '</li>';
                }).join("") + '</ul>';
              return;
            }
            sortie.innerHTML = bilan + '<p>' + L(lg, "Un nouveau mot de passe par compte, à télécharger une seule fois après confirmation.",
              "One new password per account, available for download once after confirmation.") + '</p><details><summary>' +
              L(lg, "Relire les lignes", "Review rows") + '</summary><ul>' +
              lignes.map(function (x) { return '<li>' + esc(x) + '</li>'; }).join("") + '</ul></details>';
            lot = lignes;
            creer.disabled = false;
          } catch (e) {
            if (lecture === numero) dire(e instanceof TypeError ? refus : VR.erreur(e, lg));
          }
        };
        function attendre(ev) {
          if (enCours && (ev.key === "Escape" || ev.target === d)) { ev.preventDefault(); ev.stopImmediatePropagation(); }
        }
        d.addEventListener("click", attendre, true);
        d.addEventListener("keydown", attendre, true);
        creer.onclick = function () {
          if (!lot || enCours) return;
          f.disabled = annuler.disabled = creer.disabled = enCours = true;
          dire(L(lg, "Création en cours. Gardez la page ouverte.", "Creating accounts. Keep this page open."));
          envoyer(lot, true).then(function (r) {
            enCours = false;
            retraitCsv(o, lg, r);
          }, function () {
            lot = null;
            f.value = "";
            annuler.disabled = f.disabled = enCours = false;
            dire(L(lg, "Création non confirmée. Relisez la liste des comptes avant de recommencer.",
              "Creation not confirmed. Check the list of accounts before retrying."));
          });
        };
      });
  }
  function csv(o, lg, jours, bt) {
    var n = Math.min(730, Math.max(1, Number(jours) || 7));
    bt.disabled = true;
    fetch("/api/v1/rover-access/usage.csv?days=" + n, { credentials: "same-origin", cache: "no-store" }).then(function (r) {
      if (!r.ok) { throw new Error("HTTP " + r.status); }
      return r.blob();
    }).then(function (b) {
      var a = document.createElement("a");
      a.href = URL.createObjectURL(b);
      a.download = "usage-comptes-rovers-" + n + "j-" + new Date().toISOString().slice(0, 10) + ".csv";
      document.body.appendChild(a);
      a.click();
      setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 10000);
      bt.disabled = false;
    }, function (e) { bt.disabled = false; st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
  }
  function oublier(ids) { ids.forEach(function (k) { delete st.brouillon[k]; }); }

  function agir(o, lg, main, act, id, el) {
    var champ = function (i) { return main.querySelector("#" + i); };
    if (act === "import" && admin()) { importerCsv(o, lg); return; }
    if (act === "export" && admin()) {
      el.disabled = true;
      fetch("/api/v1/rover-access/accounts.csv", { credentials:"same-origin", cache:"no-store" }).then(function (r) {
        if (!r.ok || !(r.headers.get("content-type") || "").startsWith("text/csv")) throw new Error("HTTP " + r.status);
        return r.blob();
      }).then(function (f) { telechargerTableau(f, "comptes-rovers.csv"); el.disabled = false; },
        function (e) { el.disabled = false; st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
      return;
    }
    if (act === "nouveau") { nouveau(o, lg); return; }
    if (act === "ouvrir" || act === "fermer") { aller(o,act === "ouvrir" ? id : ""); return; }
    if (act === "csv") { csv(o, lg, el.getAttribute("data-jours"), el); return; }
    if (act === "acces") {
      accesReseau(o,lg,el,"bases",sansNear(bases(champ("rc-reserves").value)));
      return;
    }
    if (act === "journal") {
      var c = { extended: champ("rc-j-etendu").checked };
      if (c.extended) {
        c.days = Number(champ("rc-j-jours").value);
        if (!Number.isInteger(c.days) || c.days < 8 || c.days > 365) { st.message = VR.msg("warn", L(lg, "Durée allongée : 8 à 365 jours.", "Extended duration: 8 to 365 days.")); o.rendre(); return; }
      }
      (c.extended ? Promise.resolve(true) : prudent(L(lg, "Revenir à 7 jours ?", "Go back to 7 days?"), L(lg, "Les connexions plus anciennes seront effacées tout de suite.", "Older connections will be erased right away."),
        L(lg, "Revenir à 7 jours", "Go back to 7 days"), lg)).then(function (ok) {
        if (!ok) { return; }
        el.disabled = true;
        o.api("/api/v1/rover-access/journal", { methode: "PUT", corps: c }).then(function (r) {
          oublier(["rc-j-etendu", "rc-j-jours"]);
          st.message = VR.msg("ok", r && r.erased ? L(lg, "Durée enregistrée ; " + r.erased + " connexion(s) effacée(s).", "Duration saved; " + r.erased + " connection(s) erased.") : L(lg, "Durée enregistrée.", "Duration saved."));
          o.rafraichir();
        }, function (e) { el.disabled = false; st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
      });
      return;
    }
    if (act === "totaux") {
      var t = { enabled: champ("rc-t-actif").checked };
      if (t.enabled) {
        t.days = Number(champ("rc-t-jours").value);
        if (!Number.isInteger(t.days) || t.days < 30 || t.days > 730) { st.message = VR.msg("warn", L(lg, "Totaux par jour : 30 à 730 jours.", "Daily totals: 30 to 730 days.")); o.rendre(); return; }
      }
      (t.enabled ? Promise.resolve(true) : prudent(L(lg, "Éteindre les totaux par jour ?", "Turn daily totals off?"), L(lg, "Tous les totaux gardés seront effacés tout de suite.", "All kept totals will be erased right away."),
        L(lg, "Éteindre et effacer", "Turn off and erase"), lg)).then(function (ok) {
        if (!ok) { return; }
        el.disabled = true;
        o.api("/api/v1/rover-access/usage-daily", { methode: "PUT", corps: t }).then(function (r) {
          oublier(["rc-t-actif", "rc-t-jours"]);
          st.message = VR.msg("ok", r && r.erased ? L(lg, "Réglage enregistré ; " + r.erased + " ligne(s) effacée(s).", "Setting saved; " + r.erased + " row(s) erased.") : L(lg, "Réglage enregistré.", "Setting saved."));
          o.rafraichir();
        }, function (e) { el.disabled = false; st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
      });
      return;
    }
    if (act === "libre") {
      var ouvert = champ("rc-l-ouvert").checked;
      el.disabled = true;
      o.api("/api/v1/rover-access/self-service", { methode: "PUT", corps: { enabled: ouvert } }).then(function () {
        oublier(["rc-l-ouvert"]);
        st.message = VR.msg("ok", ouvert ? L(lg, "Espace « Mon compte » ouvert.", "“My account” space opened.") : L(lg, "Espace « Mon compte » fermé.", "“My account” space closed."));
        o.rafraichir();
      }, function (e) { el.disabled = false; st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
    }
  }

  function brancher(main, d, o) {
    VR.rattacher();
    VR.surFermeture(o.rendre);
    var lg = o.langue();
    var dlg = main.querySelector("#rc-fiche");
    if (dlg) {
      brancherBases(dlg, "rcf-bases", lg, o);
      suivreNear(dlg, lg);
      var ajouter = dlg.querySelector("[data-ajout-base]");
      if (ajouter) { ajouter.onclick = function () { dlg.querySelector("#rcf-bases").focus(); }; }
      dlg.querySelectorAll("[data-rcd]").forEach(function (b) {
        b.onclick = function () { actionCompte(o,lg,d.compte.account,b.dataset.rcd,dlg,b); };
      });
      dlg.querySelectorAll("[data-copie]").forEach(function (b) {
        b.onclick = function () {
          var texte = b.dataset.copie;
          function manuel() {
            var champ = document.createElement("input");
            champ.readOnly = true; champ.value = texte; b.after(champ); champ.select();
            champ.setAttribute("aria-label",L(lg,"À copier","Copy this"));
            try {
              if (document.execCommand && document.execCommand("copy")) { champ.remove(); copie(); }
            } catch (_) { /* La sélection reste disponible au clavier. */ }
          }
          function copie() { b.textContent = L(lg,"Copié","Copied"); }
          if (navigator.clipboard && navigator.clipboard.writeText) { navigator.clipboard.writeText(texte).then(copie,manuel); }
          else { manuel(); }
        };
      });
    }
    main.querySelectorAll("#rc-tout,#rc-near").forEach(function (b) {
      b.onchange = function () { accesReseau(o,lg,b,b.id.slice(3),b.checked); };
    });
    brancherBases(main, "rc-reserves", lg, o);
    var reserves = main.querySelector("#rc-reserves"), bouton = main.querySelector("#rc-near");
    if (reserves && bouton) {
      reserves.addEventListener("change",function () {
        if (!bases(reserves.value).includes("NEAR")) { return; }
        reserves.value = sansNear(bases(reserves.value)).join(", ");
        if (!bouton.checked && !bouton.disabled) { bouton.click(); }
      });
    }
    // Brouillon : chaque champ marqué data-b garde sa valeur d'une relecture à l'autre.
    main.querySelectorAll("[data-b]").forEach(function (el) {
      var garder = function () { st.brouillon[el.id] = el.type === "checkbox" ? el.checked : el.value; };
      el.addEventListener("input", garder);
      el.addEventListener("change", garder);
    });
    // Recherche et état : la liste seule est récrite (le champ garde le curseur).
    var q = main.querySelector("#rc-q"), et = main.querySelector("#rc-etat"), boite = main.querySelector("#rc-liste");
    if (q && et && boite) {
      var minuterie;
      boite.lecture = (boite.lecture || 0) + 1;
      function chercher(debut, delai) {
        clearTimeout(minuterie);
        var numero = ++boite.lecture;
        st.q = q.value.trim(); st.etat = et.value; st.debut = debut;
        if (d.liste.accounts.length === d.liste.summary.total) { boite.innerHTML = liste(lg, d.liste); return; }
        var chemin = cheminComptes();
        function valable() { return numero === boite.lecture && boite.isConnected; }
        function echec() {
          if (!valable()) { return; }
          boite.innerHTML = '<p role="status">' + L(lg, "Recherche indisponible.", "Search unavailable.") + "</p>" +
            VR.btn(L(lg, "Réessayer", "Retry"), null, false, ' data-page="' + debut + '"');
        }
        boite.innerHTML = '<p role="status">' + L(lg, "Recherche…", "Searching…") + "</p>";
        minuterie = setTimeout(function () {
          if (!valable()) { return; }
          o.api(chemin).then(function (li) {
            if (!valable()) { return; }
            if (!pageValide(li, debut)) { echec(); return; }
            boite.innerHTML = liste(lg, li);
          }, echec);
        }, delai);
      }
      q.addEventListener("input", function () { chercher(0, 250); });
      et.addEventListener("change", function () { chercher(0, 0); });
      boite.addEventListener("click", function (ev) {
        var b = ev.target.closest("[data-page]");
        if (b) { q.focus(); chercher(Number(b.dataset.page), 0); }
      });
      if (d.chemin !== cheminComptes()) { chercher(st.debut, 0); }
    }
    main.addEventListener("click", function (ev) {
      var el = ev.target.closest("[data-rc]");
      if (!el || !main.contains(el)) { return; }
      ev.preventDefault();
      agir(o, lg, main, el.getAttribute("data-rc"), el.getAttribute("data-id"), el);
    });
  }

  Vigie.page({
    onglet: "rovers.html", sous: "rovers-comptes.html", titre: { fr: "Comptes NTRIP", en: "NTRIP accounts" }, intervalle: 30000,
    destination: function (id, main, d, o) {
      if (id === "nouveau" && admin() && d.liste) { nouveau(o, o.langue()); }
      if (id === "rc-journal" || id === "rc-totaux") {
        var carte = main.querySelector("#" + id);
        if (carte) { carte.tabIndex = -1; carte.focus({ preventScroll: true }); carte.scrollIntoView({ block: "start" }); }
      }
    },
    charger: VR.dernierSeul(charger), contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
