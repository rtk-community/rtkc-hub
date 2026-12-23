// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Invitation » (invitation.html), propre au hub C (décision du
// propriétaire du 16/12) : la personne invitée ouvre le lien reçu (#jeton=…), choisit son mot de
// passe, et le hub crée son compte (POST /api/v1/account-invitations/accept). Le jeton est retiré
// de l'adresse dès la lecture ; rien n'est gardé dans le navigateur. Mêmes éléments que la page
// « Connexion » (champ, message, bouton).
(function () {
  "use strict";
  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var S_H1 = "margin:0;font-family:" + DISP + ";font-weight:600;font-size:30px;letter-spacing:-.02em";
  var S_INTRO = "margin:0;font-size:14.5px;line-height:1.55;color:var(--ink2)";
  var S_CHAMPS = "display:flex;flex-direction:column;gap:14px";
  var S_RANG = "display:flex;gap:10px 14px;flex-wrap:wrap;align-items:center";
  var S_PLEIN = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;" +
    "border-radius:10px;font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;background:var(--ink);color:var(--onacc);border:1px solid var(--ink)";
  var S_NOTE = "margin:0;font-size:13px;line-height:1.5;color:var(--mut)";
  var COUL = { ok: "var(--ok)", err: "var(--err)", warn: "var(--warn)" };
  var T = {
    fr: {
      titre: "Invitation", intro: "Vous êtes invité à rejoindre ce hub. Choisissez le mot de passe de votre compte.",
      mdp: "Mot de passe", mdpAide: "10 caractères au moins", encore: "Encore une fois", creer: "Créer mon compte",
      court: "10 caractères au moins.", different: "Les deux mots de passe ne sont pas les mêmes.",
      mort: "Ce lien d’invitation ne sert plus : il est invalide, expiré, révoqué ou déjà utilisé. Demandez-en un nouveau à un administrateur du réseau.",
      sansJeton: "Ce lien d’invitation est incomplet. Ouvrez le lien tel qu’il vous a été donné.",
      fait: "Compte créé : connectez-vous avec votre identifiant et ce mot de passe.", connexion: "Aller à la connexion",
      injoignable: "Le hub ne répond pas pour le moment. Réessayez dans un instant.", refus: function (m) { return "Le hub a refusé : " + m; },
      note: "Le lien ne sert qu’une fois. Votre identifiant a été choisi par l’administrateur qui vous a invité."
    },
    en: {
      titre: "Invitation", intro: "You are invited to join this hub. Choose the password of your account.",
      mdp: "Password", mdpAide: "at least 10 characters", encore: "Once more", creer: "Create my account",
      court: "At least 10 characters.", different: "The two passwords are not the same.",
      mort: "This invitation link no longer works: it is invalid, expired, revoked or already used. Ask a network administrator for a new one.",
      sansJeton: "This invitation link is incomplete. Open the link exactly as it was given to you.",
      fait: "Account created: sign in with your username and this password.", connexion: "Go to sign in",
      injoignable: "The hub does not answer right now. Try again in a moment.", refus: function (m) { return "The hub refused: " + m; },
      note: "The link works only once. Your username was chosen by the administrator who invited you."
    }
  };
  function esc(s) { return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;"); }
  function langue() { return document.documentElement.lang === "en" ? "en" : "fr"; }

  var jeton = "", st = { vue: "form", msg: null, occupe: false }, valeurs = { a: "", b: "" };
  var h = location.hash;
  if (h.indexOf("#jeton=") === 0) { jeton = decodeURIComponent(h.slice(7)); }
  // Le jeton quitte l'adresse (historique, copie d'écran) dès qu'il est lu.
  try { history.replaceState(null, "", location.pathname); } catch (e) { /* adresse gardée */ }
  if (!/^[A-HJ-NP-Za-km-z2-9]{40}$/.test(jeton)) { st.vue = "mort"; st.msg = ["err", "sansJeton"]; }

  function message(t) {
    if (!st.msg) { return ""; }
    var txt = typeof st.msg[1] === "function" ? st.msg[1](t) : t[st.msg[1]];
    return '<p role="' + (st.msg[0] === "err" ? "alert" : "status") + '" style="margin:0;padding:10px 12px;border-radius:10px;font-size:14px;line-height:1.5;border:1px solid ' +
      COUL[st.msg[0]] + ';color:var(--ink)">' + esc(txt) + "</p>";
  }
  function champ(id, lib, aide) {
    return '<div class="fd "><label for="' + id + '">' + esc(lib) + '</label><input id="' + id + '" type="password" autocomplete="new-password" value=""' +
      (aide ? ' aria-describedby="' + id + 'h"' : "") + ">" + (aide ? '<span class="hint" id="' + id + 'h">' + esc(aide) + "</span>" : "") + "</div>";
  }
  function rendre() {
    var t = T[langue()];
    document.querySelectorAll("[data-lang]").forEach(function (b) {
      var s = b.querySelector(".login > section");
      if (!s) { return; }
      if (b.hidden) { s.innerHTML = ""; return; }
      var c = '<h1 style="' + S_H1 + '">' + esc(t.titre) + "</h1>";
      if (st.vue === "form") {
        c += '<p style="' + S_INTRO + '">' + esc(t.intro) + "</p>" + message(t) + '<div style="' + S_CHAMPS + '">' + champ("inv-mdp", t.mdp, t.mdpAide) + champ("inv-encore", t.encore) +
          '</div><div style="' + S_RANG + '"><button type="button" data-inv="creer" style="' + S_PLEIN + '">' + esc(t.creer) + '</button></div><p style="' + S_NOTE + '">' + esc(t.note) + "</p>";
      } else if (st.vue === "fait") {
        c += message(t) + '<div style="' + S_RANG + '"><a href="connexion.html" style="' + S_PLEIN + ';text-decoration:none">' + esc(t.connexion) + "</a></div>";
      } else {
        c += message(t);
      }
      s.innerHTML = c;
      var a = s.querySelector("#inv-mdp"), e = s.querySelector("#inv-encore"), btn = s.querySelector("[data-inv=creer]");
      if (a) { a.value = valeurs.a; a.addEventListener("input", function () { valeurs.a = a.value; }); }
      if (e) { e.value = valeurs.b; e.addEventListener("input", function () { valeurs.b = e.value; }); }
      [a, e].forEach(function (i) { if (i) { i.addEventListener("keydown", function (ev) { if (ev.key === "Enter") { ev.preventDefault(); creer(); } }); } });
      if (btn) { btn.disabled = st.occupe; btn.addEventListener("click", creer); }
    });
    document.title = "RTKC Hub — " + t.titre;
  }
  function creer() {
    if (st.occupe) { return; }
    if (Array.from(valeurs.a).length < 10) { st.msg = ["err", "court"]; rendre(); return; }
    if (valeurs.a !== valeurs.b) { st.msg = ["err", "different"]; rendre(); return; }
    st.occupe = true; st.msg = null; rendre();
    fetch("/api/v1/account-invitations/accept", { method: "POST", credentials: "same-origin", cache: "no-store",
      headers: { "content-type": "application/json", accept: "application/json" }, body: JSON.stringify({ token: jeton, password: valeurs.a }) })
      .then(function (r) { return r.json().then(function (j) { return { s: r.status, j: j }; }, function () { return { s: r.status, j: {} }; }); },
        function () { return { s: 0, j: {} }; })
      .then(function (r) {
        st.occupe = false;
        if (r.s === 200) { st.vue = "fait"; st.msg = ["ok", "fait"]; valeurs = { a: "", b: "" }; jeton = ""; }
        else if (r.s === 404) { st.vue = "mort"; st.msg = ["err", "mort"]; valeurs = { a: "", b: "" }; }
        else if (r.s === 0 || r.s >= 502) { st.msg = ["warn", "injoignable"]; }
        else { var m = (r.j && r.j.error) || ("HTTP " + r.s); st.msg = ["err", function (t) { return t.refus(m); }]; }
        rendre();
      });
  }
  rendre();
  var obs = new MutationObserver(function () { rendre(); });
  document.querySelectorAll("[data-lang]").forEach(function (b) { obs.observe(b, { attributes: true, attributeFilter: ["hidden"] }); });
})();
