// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Connexion » (connexion.html). Écrit le formulaire
// dans le bloc de la langue affichée, avec les états : normal, mot de passe refusé, session finie, hub injoignable (nouvel essai toutes les
// 5 secondes). Fonctions ajoutées, faites avec les mêmes
// éléments (champ, message, bouton) : code de double authentification, trop d'essais, lien de
// remplacement du mot de passe par courriel (si le hub sait envoyer des courriels) et page « Nouveau
// mot de passe » du lien reçu (#reinitialiser=…).
// Rien n'est gardé dans le navigateur, sauf l'identifiant d'une session finie (sessionStorage
// « rtkc.compte », posé par les autres pages, effacé à la lecture) ; le mot de passe ne va jamais
// dans le balisage de la page.
(function () {
  "use strict";
  var SUITE = "accueil.html", RESTAURATION = "rtkc.restauration";
  var RELANCE_MS = 5000;

  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var S_SECTION = "display:flex;flex-direction:column;gap:16px";
  var S_H1 = "margin:0;font-family:" + DISP + ";font-weight:600;font-size:30px;letter-spacing:-.02em";
  var S_INTRO = "margin:0;font-size:14.5px;line-height:1.55;color:var(--ink2)";
  var S_CHAMPS = "display:flex;flex-direction:column;gap:14px";
  var S_RANG = "display:flex;gap:10px 14px;flex-wrap:wrap;align-items:center";
  var S_BTN = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;" +
    "border-radius:10px;font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";
  var S_PLEIN = S_BTN + "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)";
  var S_VIDE = S_BTN + "background:transparent;color:var(--ink);border:1px solid var(--line)";
  var S_NOTE = "margin:0;font-size:13px;line-height:1.5;color:var(--mut)";
  var S_MONO = "font-family:'IBM Plex Mono',monospace;overflow-wrap:anywhere";

  var ICONES = {
    arrow: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
    check: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    stop: '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    lock: '<rect x="5" y="10.500" width="14" height="10" rx="2"/><path d="M8 10.500V8a4 4 0 0 1 8 0v2.500"/>',
    mail: '<rect x="3" y="5.500" width="18" height="13" rx="2"/><path d="m3.500 7 8.500 6.500L20.500 7"/>'
  };
  function ico(n, taille, trait) {
    return '<svg aria-hidden="true" width="' + taille + '" height="' + taille + '" viewBox="0 0 24 24" fill="none" stroke="' +
      trait + '" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + ICONES[n] + "</svg>";
  }
  function esc(s) {
    return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
  }

  var T = {
    fr: {
      titre: "Connexion", intro: "Entrez l’identifiant et le mot de passe de votre compte du hub.",
      ident: "Identifiant", mdp: "Mot de passe", entrer: "Se connecter",
      oubli: "Mot de passe oublié ? Un administrateur du réseau peut vous en donner un nouveau.",
      refusee: "Identifiant ou mot de passe incorrect. Vérifiez les majuscules, puis réessayez.",
      restauration: "Le hub a été restauré ou est en train de l’être. Connectez-vous avec un compte et un mot de passe de la sauvegarde.",
      expiree: "Votre session est finie. Reconnectez-vous pour continuer. Ce que vous aviez déjà enregistré est gardé.",
      injoignable: "Le hub ne répond pas pour le moment. Nouvel essai automatique dans 5 secondes.",
      vide: "Entrez l’identifiant et le mot de passe.",
      code: "Code de double authentification", codeAide: "6 chiffres de l’application, ou un code de secours",
      codeDemande: "Votre compte demande aussi le code de double authentification.",
      codeFaux: "Code de double authentification incorrect ou déjà utilisé.",
      trop: function (s) { return "Trop d’essais. Réessayez dans " + s + " s."; },
      erreur: function (m) { return "Le hub a refusé : " + m; },
      parCourriel: "Recevoir un lien par courriel",
      oubliTitre: "Mot de passe oublié",
      oubliIntro: "Un mot de passe ne se relit pas : on le remplace. Entrez l’identifiant ou l’adresse de courriel du compte ; si le compte a une adresse, un lien valable 30 minutes, à usage unique, y est envoyé.",
      oubliChamp: "Identifiant ou adresse de courriel", envoyer: "Envoyer le lien", retour: "Retour à la connexion",
      oubliVide: "Entrez l’identifiant ou l’adresse du compte.",
      envoye: "Si ce compte existe et a une adresse de courriel, un lien valable 30 minutes vient d’y être envoyé.",
      machine: "Sur la machine du hub, un administrateur peut aussi le remplacer :",
      sansCourriel: "Le courriel n’est pas réglé sur ce hub : un administrateur remplace le mot de passe sur la machine du hub :",
      reinitTitre: "Nouveau mot de passe",
      reinitIntro: "Lien à usage unique, valable 30 minutes. Toutes les sessions du compte seront déconnectées.",
      nouveau: "Nouveau mot de passe", nouveauAide: "10 caractères au moins", encore: "Encore une fois",
      remplacer: "Remplacer le mot de passe",
      court: "10 caractères au moins.", different: "Les deux mots de passe ne sont pas les mêmes.",
      lienMort: "Ce lien ne sert plus : il est invalide, expiré ou déjà utilisé. Demandez-en un nouveau.",
      remplace: "Mot de passe remplacé : connectez-vous avec le nouveau.",
      page: "Connexion"
    },
    en: {
      titre: "Sign in", intro: "Enter the username and password of your hub account.",
      ident: "Username", mdp: "Password", entrer: "Sign in",
      oubli: "Forgot your password? A network administrator can give you a new one.",
      refusee: "Wrong username or password. Check capital letters, then try again.",
      restauration: "The hub has been restored or is being restored. Sign in with an account and password from the backup.",
      expiree: "Your session has ended. Sign in again to continue. What you had already saved is kept.",
      injoignable: "The hub is not answering right now. Automatic retry in 5 seconds.",
      vide: "Enter the username and password.",
      code: "Two-factor authentication code", codeAide: "6 digits from the app, or a recovery code",
      codeDemande: "Your account also asks for the two-factor authentication code.",
      codeFaux: "Wrong or already used two-factor authentication code.",
      trop: function (s) { return "Too many attempts. Try again in " + s + " s."; },
      erreur: function (m) { return "The hub refused: " + m; },
      parCourriel: "Get a link by email",
      oubliTitre: "Forgotten password",
      oubliIntro: "A password cannot be read back: it is replaced. Enter the account’s username or email address; if the account has an address, a single-use link valid for 30 minutes is sent to it.",
      oubliChamp: "Username or email address", envoyer: "Send the link", retour: "Back to sign in",
      oubliVide: "Enter the account’s username or address.",
      envoye: "If this account exists and has an email address, a link valid for 30 minutes has just been sent to it.",
      machine: "On the hub machine, an administrator can also replace it:",
      sansCourriel: "Email is not set up on this hub: an administrator replaces the password on the hub machine:",
      reinitTitre: "New password",
      reinitIntro: "Single-use link, valid for 30 minutes. All sessions of the account will be signed out.",
      nouveau: "New password", nouveauAide: "At least 10 characters", encore: "Once more",
      remplacer: "Replace the password",
      court: "At least 10 characters.", different: "The two passwords are not the same.",
      lienMort: "This link no longer works: it is invalid, expired or already used. Ask for a new one.",
      remplace: "Password replaced: sign in with the new one.",
      page: "Sign in"
    }
  };

  var COULEURS = { warn: "var(--warn)", err: "var(--err)", mut: "var(--ink2)", ok: "var(--ok)" };
  var ICONE_MSG = { warn: "clock", err: "stop", mut: "clock", ok: "check" };
  function msg(m, t) {
    var c = COULEURS[m.genre];
    var texte = typeof t[m.cle] === "function" ? t[m.cle](m.arg) : t[m.cle];
    return '<div class="msg" role="' + (m.genre === "err" ? "alert" : "status") + '" style="border:1px solid color-mix(in srgb,' + c +
      " 45%,transparent);background:color-mix(in srgb," + c + " 10%,transparent);color:var(--ink)\">" + ico(ICONE_MSG[m.genre], 18, c) +
      "<span>" + esc(texte) + "</span></div>";
  }
  // Champ : la valeur n'est écrite dans le balisage que pour un
  // identifiant ; un mot de passe ou un code est remis par le script, hors du balisage.
  function champ(id, libelle, o) {
    var bad = o.bad ? "bad" : "";
    var aide = o.aide ? '<span class="hint" id="' + id + 'h">' + esc(o.aide) + "</span>" : "";
    return '<div class="fd ' + bad + '"><label for="' + id + '">' + esc(libelle) + '</label><input id="' + id + '"' +
      (o.type ? ' type="' + o.type + '"' : "") + (o.mode ? ' inputmode="' + o.mode + '"' : "") +
      ' autocomplete="' + o.auto + '" value="' + esc(o.valeur || "") + '"' + (o.bad ? ' aria-invalid="true"' : "") +
      (o.aide ? ' aria-describedby="' + id + 'h"' : "") + ">" + aide + "</div>";
  }
  function bouton(texte, icone, plein) {
    return '<button type="button" style="' + (plein ? S_PLEIN : S_VIDE) + '">' + (icone ? ico(icone, 16, "currentColor") : "") + esc(texte) + "</button>";
  }

  var st = {
    vue: "connexion", msg: null, bad: {}, totp: false, courriel: false,
    local: "docker compose exec backoffice hubctl reset-password <compte>",
    id: "", oubliId: "", jeton: "", occupe: false, relance: 0
  };
  var secrets = { mdp: "", code: "", nouveau: "", encore: "" }; // jamais dans le balisage

  function langue() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function blocVisible() {
    var b = document.querySelectorAll("[data-lang]");
    for (var i = 0; i < b.length; i++) { if (!b[i].hidden) { return b[i]; } }
    return null;
  }

  // Actions des boutons de la vue, dans l'ordre du balisage (ils n'ont aucun attribut).
  var actions = [];
  function contenu(t) {
    var h = "", m = st.msg ? msg(st.msg, t) : "";
    var retour = function () { aller("connexion"); };
    if (st.vue === "reinit") {
      h = '<h1 style="' + S_H1 + '">' + esc(t.reinitTitre) + '</h1><p style="' + S_INTRO + '">' + esc(t.reinitIntro) + "</p>" + m +
        '<div style="' + S_CHAMPS + '">' +
        champ("reinit-mdp", t.nouveau, { type: "password", auto: "new-password", aide: t.nouveauAide, bad: st.bad.nouveau }) +
        champ("reinit-encore", t.encore, { type: "password", auto: "new-password", bad: st.bad.encore }) + "</div>" +
        '<div style="' + S_RANG + '">' + bouton(t.remplacer, "lock", true) + "</div>";
      actions = [remplacer];
    } else if (st.vue === "oubli") {
      h = '<h1 style="' + S_H1 + '">' + esc(t.oubliTitre) + "</h1>";
      if (st.courriel) {
        h += '<p style="' + S_INTRO + '">' + esc(t.oubliIntro) + "</p>" + m + '<div style="' + S_CHAMPS + '">' +
          champ("oubli-id", t.oubliChamp, { auto: "username", valeur: st.oubliId, bad: st.bad.oubliId }) + "</div>" +
          '<div style="' + S_RANG + '">' + bouton(t.envoyer, "mail", true) + bouton(t.retour, "", false) + "</div>" +
          '<p style="' + S_NOTE + '">' + esc(t.machine) + ' <span style="' + S_MONO + '">' + esc(st.local) + "</span></p>";
        actions = [envoyerLien, retour];
      } else {
        h += m + '<p style="' + S_INTRO + '">' + esc(t.sansCourriel) + ' <span style="' + S_MONO + '">' + esc(st.local) + "</span></p>" +
          '<div style="' + S_RANG + '">' + bouton(t.retour, "", false) + "</div>";
        actions = [retour];
      }
    } else {
      h = '<h1 style="' + S_H1 + '">' + esc(t.titre) + '</h1><p style="' + S_INTRO + '">' + esc(t.intro) + "</p>" + m +
        '<div style="' + S_CHAMPS + '">' +
        champ("login-id", t.ident, { auto: "username", valeur: st.id, bad: st.bad.id }) +
        champ("login-mdp", t.mdp, { type: "password", auto: "current-password", bad: st.bad.mdp }) +
        (st.totp ? champ("login-code", t.code, { mode: "numeric", auto: "one-time-code", aide: t.codeAide, bad: st.bad.code }) : "") +
        "</div>" + '<div style="' + S_RANG + '">' + bouton(t.entrer, "arrow", true) +
        (st.courriel ? bouton(t.parCourriel, "mail", false) : "") + "</div>" +
        '<p style="' + S_NOTE + '">' + esc(t.oubli) + "</p>";
      actions = [function () { seConnecter(false); }, function () { aller("oubli"); }];
    }
    return h;
  }

  // Champs de la vue et l'endroit de l'état où va leur valeur.
  var LIENS = {
    "login-id": ["st", "id"], "login-mdp": ["sec", "mdp"], "login-code": ["sec", "code"],
    "oubli-id": ["st", "oubliId"], "reinit-mdp": ["sec", "nouveau"], "reinit-encore": ["sec", "encore"]
  };
  function lire(id) { var l = LIENS[id]; return l[0] === "st" ? st[l[1]] : secrets[l[1]]; }
  function ecrire(id, v) { var l = LIENS[id]; if (l[0] === "st") { st[l[1]] = v; } else { secrets[l[1]] = v; } }

  var focusVoulu = null;
  function rendre() {
    var t = T[langue()];
    var blocs = document.querySelectorAll("[data-lang]"), vis = blocVisible();
    var actif = document.activeElement && document.activeElement.id;
    for (var i = 0; i < blocs.length; i++) {
      var sec = blocs[i].querySelector(".login > section");
      if (!sec) { continue; }
      // Le formulaire n'est écrit que dans le bloc affiché : un seul champ porte chaque nom.
      sec.innerHTML = blocs[i] === vis ? contenu(t) : "";
    }
    if (!vis) { return; }
    var s = vis.querySelector(".login > section");
    s.querySelectorAll("input").forEach(function (inp) {
      var l = LIENS[inp.id];
      if (!l) { return; }
      if (l[0] === "sec") { inp.value = lire(inp.id); }
      inp.addEventListener("input", function () { ecrire(inp.id, inp.value); });
      inp.addEventListener("keydown", function (ev) { if (ev.key === "Enter") { ev.preventDefault(); valider(); } });
    });
    var btns = s.querySelectorAll("button");
    btns.forEach(function (b, i) { var a = actions[i]; b.addEventListener("click", function () { if (!st.occupe && a) { a(); } }); });
    if (st.occupe) { btns.forEach(function (b) { b.disabled = true; }); }
    var cible = focusVoulu || actif;
    focusVoulu = null;
    var el = cible && s.querySelector("#" + cible);
    if (el) { el.focus(); }
    document.title = (nomHub || "RTKC Hub") + " — " + t.page;
  }

  function aller(vue) {
    st.vue = vue; st.msg = null; st.bad = {};
    if (vue === "oubli" && !st.oubliId) { st.oubliId = st.id; }
    focusVoulu = vue === "oubli" ? "oubli-id" : vue === "reinit" ? "reinit-mdp" : (st.id ? "login-mdp" : "login-id");
    rendre();
  }

  function appel(chemin, corps) {
    return fetch(chemin, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: { "content-type": "application/json", accept: "application/json" }, body: JSON.stringify(corps)
    }).then(function (r) {
      return r.json().then(function (j) { return { s: r.status, j: j }; }, function () { return { s: r.status, j: {} }; });
    });
  }
  function hubMuet(s) { return s === 0 || s === 502 || s === 503 || s === 504; }
  function erreurGenerale(r) {
    if (r.s === 429) { return { genre: "err", cle: "trop", arg: (r.j && r.j.retry_after_s) || 60 }; }
    return { genre: "err", cle: "erreur", arg: (r.j && r.j.error) || ("HTTP " + r.s) };
  }

  // Entrée dans un champ : l'action du premier bouton de la vue.
  function valider() {
    if (!st.occupe && actions[0]) { actions[0](); }
  }

  function seConnecter(relance) {
    clearTimeout(st.relance);
    var id = st.id.trim();
    if (!id || !secrets.mdp) {
      st.msg = { genre: "err", cle: "vide" }; st.bad = { id: !id, mdp: !secrets.mdp };
      focusVoulu = !id ? "login-id" : "login-mdp";
      return rendre();
    }
    var corps = { username: id, password: secrets.mdp };
    if (st.totp && secrets.code.trim()) { corps.totp = secrets.code.trim(); }
    st.occupe = true;
    if (!relance) { rendre(); }
    appel("/api/v1/auth/login", corps).then(fin, function () { fin({ s: 0, j: {} }); });
    function fin(r) {
      st.occupe = false;
      if (r.s === 200) {
        secrets.mdp = ""; secrets.code = "";
        if (SUITE === "sauvegarde.html") {
          try { sessionStorage.removeItem(RESTAURATION); } catch (e) { /* stockage désactivé */ }
        }
        location.assign(SUITE);
        return;
      }
      st.bad = {};
      if (r.s === 401 && r.j && r.j.code === "totp_required") {
        var donne = !!corps.totp;
        st.totp = true; secrets.code = "";
        st.msg = donne ? { genre: "err", cle: "codeFaux" } : { genre: "warn", cle: "codeDemande" };
        st.bad = { code: donne };
        focusVoulu = "login-code";
      } else if (r.s === 401) {
        st.msg = { genre: "err", cle: "refusee" }; st.bad = { id: true, mdp: true };
        secrets.mdp = ""; secrets.code = "";
        focusVoulu = "login-mdp";
      } else if (hubMuet(r.s)) {
        st.msg = { genre: "mut", cle: "injoignable" };
        st.relance = setTimeout(function () { if (st.vue === "connexion" && st.msg && st.msg.cle === "injoignable") { seConnecter(true); } }, RELANCE_MS);
      } else {
        st.msg = erreurGenerale(r);
      }
      rendre();
    }
  }

  function envoyerLien() {
    var v = st.oubliId.trim();
    if (!v) { st.msg = { genre: "err", cle: "oubliVide" }; st.bad = { oubliId: true }; focusVoulu = "oubli-id"; return rendre(); }
    st.occupe = true; rendre();
    appel("/api/v1/auth/forgot", { login: v }).then(fin, function () { fin({ s: 0, j: {} }); });
    function fin(r) {
      st.occupe = false; st.bad = {};
      st.msg = r.s === 200 ? { genre: "ok", cle: "envoye" } : hubMuet(r.s) ? { genre: "mut", cle: "injoignable" } : erreurGenerale(r);
      rendre();
    }
  }

  function longueur(s) { return Array.from(s).length; }
  function remplacer() {
    if (longueur(secrets.nouveau) < 10) { st.msg = { genre: "err", cle: "court" }; st.bad = { nouveau: true }; focusVoulu = "reinit-mdp"; return rendre(); }
    if (secrets.nouveau !== secrets.encore) { st.msg = { genre: "err", cle: "different" }; st.bad = { encore: true }; focusVoulu = "reinit-encore"; return rendre(); }
    st.occupe = true; rendre();
    appel("/api/v1/auth/reset", { token: st.jeton, password: secrets.nouveau }).then(fin, function () { fin({ s: 0, j: {} }); });
    function fin(r) {
      st.occupe = false; st.bad = {};
      if (r.s === 200) {
        secrets.nouveau = ""; secrets.encore = ""; st.jeton = "";
        history.replaceState(null, "", location.pathname);
        st.vue = "connexion"; st.id = (r.j && typeof r.j.username === "string") ? r.j.username : "";
        st.msg = { genre: "ok", cle: "remplace" };
        focusVoulu = st.id ? "login-mdp" : "login-id";
      } else if (r.s === 400 && r.j && /lien/.test(r.j.error || "")) {
        st.msg = { genre: "err", cle: "lienMort" };
      } else {
        st.msg = hubMuet(r.s) ? { genre: "mut", cle: "injoignable" } : erreurGenerale(r);
      }
      rendre();
    }
  }

  // En-tête : nom du hub (réglable, « RTKC Hub » par défaut) et, dessous, le sous-titre réglable du hub.
  var nomHub = "";
  function lireJson(chemin) {
    return fetch(chemin, { credentials: "same-origin", cache: "no-store", headers: { accept: "application/json" } })
      .then(function (r) { return r.ok ? r.json() : null; }).catch(function () { return null; });
  }
  function entete(nom, reseau) {
    document.querySelectorAll("[data-lang] .bar").forEach(function (bar) {
      var lig = bar.querySelector(":scope > div[style^='flex:1'] > div");
      var nm = bar.querySelector(".nm");
      if (lig && nom) { lig.textContent = nom; }
      if (nm) { nm.textContent = reseau || ""; }
    });
  }

  // Départ : #reinitialiser=<jeton> (lien reçu par courriel), #expiree (session finie), #oubli.
  var h = location.hash;
  if (h.indexOf("#reinitialiser=") === 0) {
    st.jeton = decodeURIComponent(h.slice(15)); st.vue = "reinit";
  } else if (h === "#oubli") {
    st.vue = "oubli";
  } else if (h === "#expiree") {
    st.msg = { genre: "warn", cle: "expiree" };
    try { st.id = sessionStorage.getItem("rtkc.compte") || ""; sessionStorage.removeItem("rtkc.compte"); } catch (e) { st.id = ""; }
  }
  // Le remplacement de la base invalide la session et peut changer tous les comptes.
  if (!h || h === "#expiree") {
    try {
      var debut = Number(sessionStorage.getItem(RESTAURATION));
      if (debut > 0 && Date.now() >= debut && Date.now() - debut < 7200000) {
        st.id = "";
        st.msg = { genre: "warn", cle: "restauration" };
        SUITE = "sauvegarde.html";
      } else { sessionStorage.removeItem(RESTAURATION); }
    } catch (e) { /* stockage désactivé */ }
  }
  // Pas de champ choisi d'office à l'ouverture ; l'ordre du clavier commence au menu.
  rendre();
  // Changement de langue (menu « Affichage ») : le formulaire passe dans le bloc affiché.
  var obs = new MutationObserver(function () { rendre(); });
  document.querySelectorAll("[data-lang]").forEach(function (b) { obs.observe(b, { attributes: true, attributeFilter: ["hidden"] }); });

  Promise.all([lireJson("/api/v1/branding/name"), lireJson("/api/v1/branding"), lireJson("/api/v1/auth/forgot")]).then(function (r) {
    nomHub = r[0] && typeof r[0].name === "string" ? r[0].name : "";
    entete(nomHub, r[1] && typeof r[1].tagline === "string" ? r[1].tagline : "");
    if (r[2]) { st.courriel = r[2].email === true; if (typeof r[2].local === "string" && r[2].local) { st.local = r[2].local; } }
    rendre();
  });
})();
