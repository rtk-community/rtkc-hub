// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Mon compte ». Faite avec les éléments communs (en-tête de page .ph, panneaux .p, lignes du panneau « Votre compte » de comptes.html,
// champs .fd, tableau .tbl, bouton .ib, interrupteur .tg, dialogues .voile/.dlg, messages), remplis
// avec les données du hub C. Reprend toutes les fonctions de la vue « Mon compte » (#/connexion) et de
// la partie « mon compte » de la page Comptes :
//   - identifiant, rôle et ce qu'il permet, session de cet appareil      GET  /api/v1/me, /api/v1/me/sessions
//   - changer son mot de passe (les autres appareils sont déconnectés)   POST /api/v1/me/password
//   - double authentification : état, activation (QR code, clé, premier code, codes de secours),
//     nouveaux codes de secours, désactivation                            GET  /api/v1/auth/totp, POST …/setup,
//                                                                          …/enable, …/recovery, …/disable
//   - appareils connectés : liste, fermer une session, déconnecter les autres, tout déconnecter
//                                                                          DELETE /api/v1/me/sessions/{id},
//                                                                          POST /api/v1/me/sessions/revoke-all
//   - mes notifications (courriel, Telegram, webhook)                    GET/PATCH /api/v1/me/channels
//   - accord pour la page d'état publique, base par base (ses bases)     GET/PUT /api/v1/public-status/consent
//   - se déconnecter                                                      POST /api/v1/auth/logout
// La langue, le thème et l'affichage restent dans le menu « Affichage » (gardés sur l'appareil,
// la langue se choisit dans le navigateur).
// Aucun mot de passe ni code n'est écrit dans le balisage ; les codes de secours ne sont montrés
// qu'une fois, dans le dialogue, et ne sont pas gardés par la page.
/* global Vigie */
(function () {
  "use strict";

  var ROLES = {
    fr: { admin: "administrateur", operator: "opérateur", owner: "propriétaire", viewer: "lecteur" },
    en: { admin: "administrator", operator: "operator", owner: "owner", viewer: "viewer" }
  };
  var T = {
    fr: {
      titre: "Mon compte",
      intro: "Votre identifiant, votre mot de passe, la double authentification, vos appareils connectés et vos notifications.",
      votre: "Votre compte", identifiant: "Identifiant", role: "Rôle", deuxfa: "Double authentification",
      secours: "Codes de secours", appareils: "Appareils connectés", cetAppareil: "Cet appareil",
      depuis: function (d) { return "connecté depuis " + d; }, sansSession: "connexion par jeton",
      activee: "activée", desactivee: "désactivée", inconnu: "non disponible",
      restants: function (n) { return n + (n > 1 ? " restants" : " restant"); },
      nAppareils: function (n, o, t) { return n + (o || t ? " · " + [o ? (o > 1 ? o + " ordinateurs" : "ordinateur") : "", t ? (t > 1 ? t + " téléphones" : "téléphone") : ""].filter(Boolean).join(", ") : ""); },
      roles: "Rôles : lecteur (consultation), propriétaire (ses propres bases), opérateur (actions sur les bases, sessions, relais et caster), administrateur (comptes).",
      affichage: "Langue, thème et couleurs : menu « Affichage », gardés sur cet appareil.",
      changerMdp: "Changer le mot de passe", autres: "Déconnecter les autres appareils", sortir: "Se déconnecter",
      mdpTitre: "Mot de passe", actuel: "Mot de passe actuel", nouveau: "Nouveau mot de passe",
      nouveauAide: "10 caractères au moins.", confirmation: "Encore une fois", changer: "Changer",
      mdpNote: "Changer le mot de passe déconnecte tous vos autres appareils ; celui-ci reste connecté.",
      mdpOk: "Mot de passe changé : vos autres appareils sont déconnectés.",
      mdpCourt: "10 caractères au moins.", mdpDiff: "Les deux mots de passe ne sont pas les mêmes.",
      mdpVide: "Entrez le mot de passe actuel.",
      politiqueReq: "Règle du hub : les actions sensibles (firmware des récepteurs, versions et plans de mise à jour, jetons de station, comptes) sont refusées sans double authentification.",
      politiqueOpt: "Facultative : une fois activée, la connexion demande un code, et les actions sensibles (firmware des récepteurs, versions et plans de mise à jour, jetons de station, comptes) le redemandent au plus toutes les 5 minutes.",
      applis: "Avec une application d’authentification (Aegis, FreeOTP, Google Authenticator, 1Password…) ; le téléphone peut en plus demander l’empreinte ou le visage pour l’ouvrir.",
      depuisLe: function (d) { return "depuis le " + d; },
      sansObjet: "Mode sans connexion (HUB_AUTH=off) : sans objet.",
      totpRefus: "État non disponible : le hub refuse cette demande d’ici (administration réservée au réseau privé).",
      activer: "Activer", nouveauxCodes: "Nouveaux codes de secours", desactiver: "Désactiver",
      totpOff: "Double authentification désactivée.", totpOn: "Double authentification activée.",
      codesOk: "Nouveaux codes de secours créés : les anciens ne valent plus.",
      appTitre: "Appareils connectés",
      appAide: "Une session reste ouverte sur un appareil jusqu’à « Se déconnecter ». Changer le mot de passe déconnecte tous les autres appareils.",
      appareil: "Appareil", adresse: "Adresse", ouverte: "Ouverte", derniere: "Dernière activité",
      cetteSession: "cet appareil", fermer: function (a) { return "Déconnecter " + a; },
      aucuneSession: "Aucune session de navigateur", aucuneSessionX: "Vous êtes connecté par un jeton seulement : aucun appareil à montrer.",
      tout: "Déconnecter tous les appareils", sessionFermee: "Appareil déconnecté.",
      autresFermes: function (n) { return n > 1 ? n + " appareils déconnectés." : "1 appareil déconnecté."; },
      notifTitre: "Mes notifications",
      notifAide: "Alertes de la surveillance automatique sur les bases dont vous êtes propriétaire (antenne déplacée, station hors ligne, équipement, accès internet), envoyées par courriel, Telegram ou webhook.",
      courriel: "Courriel", telegram: "Telegram : identifiant de conversation (chat id)",
      webhook: "Webhook (adresse https qui reçoit un JSON {text, level, mountpoint, message})",
      courrielOui: "Les alertes de vos bases vous seront envoyées par courriel.",
      courrielNon: "Aucun serveur de courriel réglé sur le hub (SMTP_URL, SMTP_FROM) : l’adresse est gardée pour plus tard.",
      tgOui: "Écrivez au robot Telegram du hub, puis indiquez ici votre chat id (par exemple avec @userinfobot).",
      tgNon: "Aucun robot Telegram réglé sur le hub (TELEGRAM_BOT_TOKEN) : seuls le courriel et le webhook servent.",
      enregistrer: "Enregistrer", notifOk: "Canaux de notification enregistrés.",
      notifNd: "Canaux non disponibles : le hub n’a pas répondu à cette demande.",
      pubTitre: "Page d’état publique",
      pubAide: function (km) { return "Si l’administrateur publie la page d’état du caster, une base n’y paraît qu’avec votre accord (non par défaut) : état, débit, messages et position arrondie à environ " + km + " km. Jamais votre nom ni votre compte. Vous pouvez retirer l’accord à tout moment."; },
      pubBase: function (mp) { return "Montrer " + mp + " sur la page publique"; },
      pubOui: "accord donné", pubNon: "pas d’accord",
      pubDonne: function (mp) { return "Accord donné : " + mp + " peut paraître sur la page publique."; },
      pubRetire: function (mp) { return "Accord retiré : " + mp + " ne paraît plus sur la page publique."; },
      sansConnexion: "Mode sans connexion (HUB_AUTH=off, choix explicite) : pas de mot de passe ; tout poste du réseau local déclaré est administrateur (jamais le tunnel WireGuard ni Docker). À réserver à un réseau de test isolé ; pour revenir aux comptes, retirer la variable.",
      annuler: "Annuler", continuer: "Continuer", fermerDlg: "Fermer",
      dlgActiver: "Activer la double authentification", dlgActiverTxt: "Entrez votre mot de passe actuel pour commencer.",
      dlgScanner: "Scanner avec l’application",
      cle: function (s, d, p) { return "Ou saisir la clé : <code style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;user-select:all;word-break:break-all;color:var(--ink)\">" + s + "</code> (TOTP, " + d + " chiffres, " + p + " s)."; },
      premierCode: "Premier code affiché par l’application",
      dlgCodes: "Codes de secours",
      dlgCodesTxt: "Chaque code de secours remplace une fois l’application (téléphone perdu). Gardez-les hors ligne : ils ne seront plus montrés. Sans eux : hubctl user totp-off sur la machine du hub.",
      copier: "Copier les codes", copies: "Codes copiés.", noter: "J’ai noté les codes",
      dlgDesactiver: "Désactiver la double authentification", dlgNouveaux: "Nouveaux codes de secours",
      dlgCourriel: "Changer l’adresse de courriel", dlgCourrielTxt: "Entrez votre mot de passe actuel : cette adresse sert aussi à « mot de passe oublié ».",
      courrielMdp: "Changer cette adresse demande votre mot de passe actuel.",
      dlgNouveauxTxt: "Les anciens codes de secours ne vaudront plus.",
      codeActuel: "Code actuel (ou code de secours)", codeSeul: "Code actuel",
      dlgTout: "Déconnecter tous les appareils ?",
      dlgToutTxt: "Toutes vos sessions sont fermées, celle de cet appareil comprise, et les jetons déjà donnés ne valent plus. Il faudra vous reconnecter.",
      dlgAutres: "Déconnecter les autres appareils ?",
      dlgAutresTxt: function (n) { return (n > 1 ? "Les " + n + " autres sessions de navigateur sont fermées" : "L’autre session de navigateur est fermée") + " ; cet appareil reste connecté."; },
      deconnecter: "Déconnecter",
      requis: "Ce champ est demandé.",
      muet: "Le hub ne répond pas pour le moment. Réessayez dans un instant."
    },
    en: {
      titre: "My account",
      intro: "Your username, password, two-factor authentication, signed-in devices and notifications.",
      votre: "Your account", identifiant: "Username", role: "Role", deuxfa: "Two-factor authentication",
      secours: "Recovery codes", appareils: "Signed-in devices", cetAppareil: "This device",
      depuis: function (d) { return "signed in since " + d; }, sansSession: "signed in with a token",
      activee: "on", desactivee: "off", inconnu: "not available",
      restants: function (n) { return n + " left"; },
      nAppareils: function (n, o, t) { return n + (o || t ? " · " + [o ? (o > 1 ? o + " computers" : "computer") : "", t ? (t > 1 ? t + " phones" : "phone") : ""].filter(Boolean).join(", ") : ""); },
      roles: "Roles: viewer (read only), owner (their own bases), operator (actions on bases, sessions, relays and caster), administrator (accounts).",
      affichage: "Language, theme and colours: “Display” menu, kept on this device.",
      changerMdp: "Change password", autres: "Sign out other devices", sortir: "Sign out",
      mdpTitre: "Password", actuel: "Current password", nouveau: "New password",
      nouveauAide: "At least 10 characters.", confirmation: "Once more", changer: "Change",
      mdpNote: "Changing the password signs out all your other devices; this one stays signed in.",
      mdpOk: "Password changed: your other devices are signed out.",
      mdpCourt: "At least 10 characters.", mdpDiff: "The two passwords are not the same.",
      mdpVide: "Enter the current password.",
      politiqueReq: "Hub rule: sensitive actions (receiver firmware, update versions and plans, station tokens, accounts) are refused without two-factor authentication.",
      politiqueOpt: "Optional: once on, signing in asks for a code, and sensitive actions (receiver firmware, update versions and plans, station tokens, accounts) ask for it again at most every 5 minutes.",
      applis: "With an authenticator app (Aegis, FreeOTP, Google Authenticator, 1Password…); the phone can also ask for a fingerprint or face to open it.",
      depuisLe: function (d) { return "since " + d; },
      sansObjet: "No-sign-in mode (HUB_AUTH=off): not applicable.",
      totpRefus: "Status not available: the hub refuses this request from here (administration is restricted to the private network).",
      activer: "Turn on", nouveauxCodes: "New recovery codes", desactiver: "Turn off",
      totpOff: "Two-factor authentication turned off.", totpOn: "Two-factor authentication turned on.",
      codesOk: "New recovery codes created: the old ones no longer work.",
      appTitre: "Signed-in devices",
      appAide: "A session stays open on a device until “Sign out”. Changing the password signs out all other devices.",
      appareil: "Device", adresse: "Address", ouverte: "Opened", derniere: "Last activity",
      cetteSession: "this device", fermer: function (a) { return "Sign out " + a; },
      aucuneSession: "No browser session", aucuneSessionX: "You are signed in with a token only: no device to show.",
      tout: "Sign out all devices", sessionFermee: "Device signed out.",
      autresFermes: function (n) { return n > 1 ? n + " devices signed out." : "1 device signed out."; },
      notifTitre: "My notifications",
      notifAide: "Alerts from automatic monitoring on the bases you own (antenna moved, station offline, equipment, internet access), sent by email, Telegram or webhook.",
      courriel: "Email", telegram: "Telegram: chat id",
      webhook: "Webhook (https address that receives a JSON {text, level, mountpoint, message})",
      courrielOui: "Alerts for your bases will be sent to you by email.",
      courrielNon: "No mail server set on the hub (SMTP_URL, SMTP_FROM): the address is kept for later.",
      tgOui: "Write to the hub’s Telegram bot, then enter your chat id here (for example with @userinfobot).",
      tgNon: "No Telegram bot set on the hub (TELEGRAM_BOT_TOKEN): only email and webhook are used.",
      enregistrer: "Save", notifOk: "Notification channels saved.",
      notifNd: "Channels not available: the hub did not answer this request.",
      pubTitre: "Public status page",
      pubAide: function (km) { return "If the administrator publishes the caster’s status page, a base only appears there with your consent (off by default): status, data rate, messages and a position rounded to about " + km + " km. Never your name or your account. You can withdraw consent at any time."; },
      pubBase: function (mp) { return "Show " + mp + " on the public page"; },
      pubOui: "consent given", pubNon: "no consent",
      pubDonne: function (mp) { return "Consent given: " + mp + " may appear on the public page."; },
      pubRetire: function (mp) { return "Consent withdrawn: " + mp + " no longer appears on the public page."; },
      sansConnexion: "No-sign-in mode (HUB_AUTH=off, explicit choice): no password; every computer of the declared local network is administrator (never the WireGuard tunnel or Docker). Keep it for an isolated test network; to go back to accounts, remove the variable.",
      annuler: "Cancel", continuer: "Continue", fermerDlg: "Close",
      dlgActiver: "Turn on two-factor authentication", dlgActiverTxt: "Enter your current password to start.",
      dlgScanner: "Scan with the app",
      cle: function (s, d, p) { return "Or type the key: <code style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;user-select:all;word-break:break-all;color:var(--ink)\">" + s + "</code> (TOTP, " + d + " digits, " + p + " s)."; },
      premierCode: "First code shown by the app",
      dlgCodes: "Recovery codes",
      dlgCodesTxt: "Each recovery code replaces the app once (lost phone). Keep them offline: they will not be shown again. Without them: hubctl user totp-off on the hub machine.",
      copier: "Copy the codes", copies: "Codes copied.", noter: "I have written the codes down",
      dlgDesactiver: "Turn off two-factor authentication", dlgNouveaux: "New recovery codes",
      dlgCourriel: "Change the email address", dlgCourrielTxt: "Enter your current password: this address is also used for “forgot password”.",
      courrielMdp: "Changing this address asks for your current password.",
      dlgNouveauxTxt: "The old recovery codes will no longer work.",
      codeActuel: "Current code (or recovery code)", codeSeul: "Current code",
      dlgTout: "Sign out all devices?",
      dlgToutTxt: "All your sessions are closed, this device’s included, and tokens already given no longer work. You will have to sign in again.",
      dlgAutres: "Sign out other devices?",
      dlgAutresTxt: function (n) { return (n > 1 ? "The " + n + " other browser sessions are closed" : "The other browser session is closed") + "; this device stays signed in."; },
      deconnecter: "Sign out",
      requis: "This field is required.",
      muet: "The hub is not answering right now. Try again in a moment."
    }
  };
  // Messages d'erreur du hub (français) : texte des deux langues.
  var ERREURS = {
    "mot de passe actuel incorrect": ["Mot de passe actuel incorrect.", "Current password is wrong."],
    "mot de passe incorrect": ["Mot de passe incorrect.", "Wrong password."],
    "10 caractères minimum": ["10 caractères au moins.", "At least 10 characters."],
    "code incorrect ou déjà utilisé": ["Code incorrect ou déjà utilisé.", "Wrong or already used code."],
    "code incorrect : vérifier l'heure du téléphone et recommencer": ["Code incorrect : vérifiez l’heure du téléphone et recommencez.", "Wrong code: check the phone’s clock and try again."],
    "aucune activation en cours : recommencer": ["Aucune activation en cours : recommencez.", "No activation in progress: start again."],
    "double authentification non activée": ["La double authentification n’est pas activée.", "Two-factor authentication is not on."],
    "adresse de courriel invalide": ["Adresse de courriel invalide.", "Invalid email address."],
    "mot de passe actuel requis pour changer l'adresse de courriel": ["Entrez votre mot de passe actuel pour changer l’adresse de courriel.", "Enter your current password to change the email address."],
    "webhook : URL http(s) attendue": ["Webhook : une adresse http(s) est attendue.", "Webhook: an http(s) address is expected."],
    "droits insuffisants": ["Vous n’avez pas le droit de faire cela.", "You are not allowed to do this."],
    "introuvable": ["Introuvable : la page n’est plus à jour, elle vient d’être relue.", "Not found: the page was out of date and has been reloaded."]
  };

  var ICONES = {
    personne: '<circle cx="12" cy="8.500" r="3.500"/><path d="M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500"/>',
    mdp: '<rect x="3" y="7" width="18" height="10" rx="2"/><path d="M7 12h.01M10.500 12h.01M15 12h3"/>',
    deuxfa: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    cloche: '<path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z"/><path d="M10 21h4"/>',
    ecran: '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/>',
    oeil: '<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="3"/>',
    x: '<path d="M6 6l12 12M18 6 6 18"/>'
  };
  function svg(n, t) {
    t = t || 18;
    return '<svg aria-hidden="true" width="' + t + '" height="' + t + '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + ICONES[n] + "</svg>";
  }
  var BOUTON = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";
  var PRINCIPAL = BOUTON + "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)";
  var SECOND = BOUTON + "background:transparent;color:var(--ink);border:1px solid var(--line)";
  function bouton(texte, attrs, principal) {
    return '<button type="' + (attrs.indexOf("data-envoi") >= 0 ? "submit" : "button") + '" style="' + (principal ? PRINCIPAL : SECOND) + '" ' + attrs + ">" + texte + "</button>";
  }

  // ---- état propre à la page : messages des panneaux (dans les deux langues, gardés au rendu suivant)
  var messages = {};
  var esc = Vigie.esc;
  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function dire(zone, ok, fr, en) { messages[zone] = { ok: ok, fr: fr, en: en }; }
  function texteErreur(e) {
    if (e instanceof Vigie.Muet) { return [T.fr.muet, T.en.muet]; }
    var m = e && e.message ? String(e.message) : "";
    if (ERREURS[m]) { return ERREURS[m]; }
    var s = m ? m.charAt(0).toUpperCase() + m.slice(1) + (/[.!?]$/.test(m) ? "" : ".") : "Erreur.";
    return [s, s];
  }
  function message(zone, l) {
    var m = messages[zone];
    if (!m) { return ""; }
    var c = m.ok ? "ok" : "err";
    var icone = m.ok ? '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>' : '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>';
    return '<div class="msg" role="' + (m.ok ? "status" : "alert") + '" data-zone="' + zone + '" style="display:flex;gap:10px;align-items:flex-start;margin-top:14px;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45;' +
      "border:1px solid color-mix(in srgb,var(--" + c + ") 45%,transparent);background:color-mix(in srgb,var(--" + c + ") 10%,transparent);color:var(--ink)\">" +
      '<svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="var(--' + c + ')" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + icone + "</svg>" +
      "<span>" + esc(m[l]) + "</span></div>";
  }

  // ---- dates et appareils
  function quand(iso, l) {
    var d = new Date(iso);
    if (!iso || isNaN(d.getTime())) { return "—"; }
    var p = {};
    new Intl.DateTimeFormat(l === "en" ? "en-GB" : "fr-FR", { day: "numeric", month: "short", year: "numeric" })
      .formatToParts(d).forEach(function (x) { p[x.type] = x.value; });
    return p.day + " " + p.month + " " + p.year + " · " + String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0");
  }
  function telephone(ua) { return /Mobi|Android|iPhone|iPad/.test(ua || ""); }
  // Nom lisible de l'appareil, tiré de l'en-tête User-Agent enregistré par le hub (texte entier en infobulle).
  function appareil(ua, l) {
    ua = ua || "";
    var nav = /Edg\//.test(ua) ? "Edge" : /OPR\//.test(ua) ? "Opera" : /Firefox\//.test(ua) ? "Firefox" :
      /Chrom(e|ium)\//.test(ua) ? "Chrome" : /Safari\//.test(ua) ? "Safari" : /curl\//.test(ua) ? "curl" : "";
    var sys = /Android/.test(ua) ? "Android" : /iPhone|iPad/.test(ua) ? "iOS" : /Windows/.test(ua) ? "Windows" :
      /Mac OS X/.test(ua) ? "macOS" : /Linux/.test(ua) ? "Linux" : "";
    var n = [nav, sys].filter(Boolean).join(" · ");
    if (n) { return n; }
    return ua ? (ua.length > 60 ? ua.slice(0, 60) + "…" : ua) : (l === "en" ? "unknown device" : "appareil inconnu");
  }

  // ---- balisage (éléments de base)
  function entetePanneau(icone, titre, droite) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' + svg(icone) + "</span>" +
      "<h2 style=\"margin:0;font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif;font-size:18px;font-weight:600;letter-spacing:-.01em\">" + titre + "</h2>" +
      (droite ? "<span style=\"margin-left:auto;font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:12px;color:var(--mut);text-align:right\">" + droite + "</span>" : "") + "</div>";
  }
  function ligne(lib, val, couleur) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)"><span style="font-size:13px;color:var(--mut)">' + lib + "</span>" +
      "<span style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:13.500px;color:var(--" + (couleur || "ink") + ');text-align:right">' + val + "</span></div>";
  }
  function pastille(on, texte, demandee) {
    return '<span style="display:inline-flex;align-items:center;white-space:nowrap;gap:7px;font-size:13px;color:var(--ink)">' +
      (on ? '<span class="" aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:50%;background:var(--ok)"></span>'
        : '<span class="' + (demandee ? "hw" : "") + '" aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:2px;background:var(--' + (demandee ? "warn" : "mut") + ')"></span>') + texte + "</span>";
  }
  function note(texte) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + texte + "</p>"; }
  function champ(id, lib, attrs, aide) {
    return '<div class="fd "><label for="' + id + '">' + lib + '</label><input id="' + id + '" ' + attrs + (aide ? ' aria-describedby="' + id + '-h"' : "") + ">" +
      (aide ? '<span class="hint" id="' + id + '-h">' + aide + "</span>" : "") + "</div>";
  }
  function actions(html) { return '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + html + "</div>"; }

  function panneauCompte(l, d) {
    var t = T[l], me = d.me, role = ROLES[l][me.role] || me.role;
    var s = d.sessions ? d.sessions.sessions : null, cur = null, o = 0, tel = 0;
    (s || []).forEach(function (x) { if (x.current) { cur = x; } if (telephone(x.user_agent)) { tel++; } else { o++; } });
    var autres = (s || []).filter(function (x) { return !x.current; }).length;
    var f = d.totp;
    var h = '<section class="p c5" id="cpt-compte">' + entetePanneau("personne", t.votre, esc(me.username)) +
      ligne(t.identifiant, esc(me.username)) + ligne(t.role, esc(role));
    if (me.auth !== "off") {
      h += ligne(t.deuxfa, f && f.available ? (f.enabled ? t.activee : t.desactivee) : t.inconnu, f && f.available ? (f.enabled ? "okt" : "ink") : "mut");
      if (f && f.available && f.enabled) { h += ligne(t.secours, esc(t.restants(f.recovery_left))); }
      h += ligne(t.appareils, s ? esc(t.nAppareils(s.length, o, tel)) : t.inconnu, s ? "ink" : "mut");
      h += ligne(t.cetAppareil, cur ? esc(t.depuis(quand(cur.created_at, l))) : t.sansSession);
    }
    h += note(t.roles) + note(t.affichage);
    if (me.auth === "off") {
      h += '<div style="margin-top:14px;padding:12px 14px;border-radius:12px;border:1px solid color-mix(in srgb,var(--warn) 45%,transparent);background:color-mix(in srgb,var(--warn) 8%,transparent);font-size:13.5px;line-height:1.5;color:var(--ink2)" class="hw">' + t.sansConnexion + "</div>";
    } else {
      h += actions(bouton(t.changerMdp, 'data-a="aller-mdp"') + (autres ? bouton(t.autres, 'data-a="autres"') : "") + bouton(t.sortir, 'data-a="sortir"'));
    }
    return h + message("compte", l) + "</section>";
  }
  function panneauMdp(l, d) {
    var t = T[l];
    return '<section class="p c6" id="cpt-mdp">' + entetePanneau("mdp", t.mdpTitre) +
      '<form data-f="mdp" novalidate autocomplete="on"><input type="text" autocomplete="username" value="' + esc(d.me.username) + '" hidden tabindex="-1" aria-hidden="true">' +
      '<div class="fg">' + champ("cpt-actuel", t.actuel, 'type="password" autocomplete="current-password" required') +
      '<div class="fg fg2">' + champ("cpt-nouveau", t.nouveau, 'type="password" autocomplete="new-password" minlength="10" required', t.nouveauAide) +
      champ("cpt-encore", t.confirmation, 'type="password" autocomplete="new-password" minlength="10" required') + "</div></div>" +
      note(t.mdpNote) + actions(bouton(t.changer, 'data-envoi="mdp"', true)) + "</form>" + message("mdp", l) + "</section>";
  }
  function panneauTotp(l, d) {
    var t = T[l], f = d.totp, h = '<section class="p c6" id="cpt-totp">';
    if (!f) {
      return h + entetePanneau("deuxfa", t.deuxfa, t.inconnu) + note(d.totpRefus ? t.totpRefus : t.inconnu) + message("totp", l) + "</section>";
    }
    if (!f.available) { return h + entetePanneau("deuxfa", t.deuxfa) + note(t.sansObjet) + "</section>"; }
    h += entetePanneau("deuxfa", t.deuxfa, f.enabled ? pastille(true, t.activee) : pastille(false, t.desactivee, f.policy === "required"));
    if (f.enabled) {
      h += ligne(l === "en" ? "Since" : "Depuis", esc(quand(f.enabled_at, l))) + ligne(t.secours, esc(t.restants(f.recovery_left)));
    }
    h += note(f.policy === "required" ? t.politiqueReq : t.politiqueOpt);
    if (!f.enabled) { h += note(t.applis); }
    h += actions(f.enabled ? bouton(t.nouveauxCodes, 'data-a="totp-codes"') + bouton(t.desactiver, 'data-a="totp-off"') : bouton(t.activer, 'data-a="totp-on"', true));
    return h + message("totp", l) + "</section>";
  }
  function panneauNotif(l, d) {
    var t = T[l], c = d.canaux, h = '<section class="p c12" id="cpt-notif">' + entetePanneau("cloche", t.notifTitre);
    if (!c) { return h + note(t.notifNd) + message("notif", l) + "</section>"; }
    h += '<p style="margin:0 0 14px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + t.notifAide + "</p>" +
      '<form data-f="notif" novalidate autocomplete="off"><div class="fg">' +
      champ("cpt-courriel", t.courriel, 'type="email" maxlength="200" value="' + esc(c.email || "") + '" data-actuel="' + esc(c.email || "") + '"', (c.email_available ? t.courrielOui : t.courrielNon) + " " + t.courrielMdp) +
      champ("cpt-telegram", t.telegram, 'maxlength="32" inputmode="numeric" value="' + esc(c.telegram_chat_id || "") + '"', c.telegram_available ? t.tgOui : t.tgNon) +
      champ("cpt-webhook", t.webhook, 'type="url" maxlength="300" value="' + esc(c.webhook_url || "") + '"') +
      "</div>" + actions(bouton(t.enregistrer, 'data-envoi="notif"', true)) + "</form>";
    return h + message("notif", l) + "</section>";
  }
  function panneauAppareils(l, d) {
    var t = T[l], s = d.sessions ? d.sessions.sessions : null;
    var h = '<section class="p c7" id="cpt-appareils">' + entetePanneau("ecran", t.appTitre, s ? esc(String(s.length)) : "") +
      '<p style="margin:0 0 14px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + t.appAide + "</p>";
    if (!s) {
      h += note(t.inconnu);
    } else if (!s.length) {
      h += '<div class="vide" role="status"><span class="vi">' + svg("ecran", 20) + '</span><div style="min-width:0"><p class="vt">' + t.aucuneSession + '</p><p class="vx">' + t.aucuneSessionX + "</p></div></div>";
    } else {
      h += '<div class="tbl appareils-compte"><table style="min-width:640px"><thead><tr><th>' + t.appareil + "</th><th>" + t.adresse + "</th><th>" + t.ouverte + "</th><th>" + t.derniere + "</th><th></th></tr></thead><tbody>" +
        s.map(function (x) {
          var nom = appareil(x.user_agent, l);
          return '<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:var(--ink);font-weight:500" title="' + esc(x.user_agent) + '">' + esc(nom) + "</span>" +
            (x.current ? '<span style="font-size:12.5px;color:var(--mut)">' + t.cetteSession + "</span>" : "") + "</div></td>" +
            '<td class="m" data-libelle="' + t.adresse + '">' + esc(x.ip || "—") + '</td><td class="m" data-libelle="' + t.ouverte + '">' + esc(quand(x.created_at, l)) + '</td><td class="m" data-libelle="' + t.derniere + '">' + esc(quand(x.last_seen, l)) + "</td><td>" +
            (x.current ? "" : '<button type="button" class="ib" data-a="fermer" data-id="' + esc(x.id) + '" aria-label="' + esc(t.fermer(nom)) + '">' + svg("x", 16) + "</button>") + "</td></tr>";
        }).join("") + "</tbody></table></div>";
    }
    h += actions(bouton(t.tout, 'data-a="tout"'));
    return h + message("appareils", l) + "</section>";
  }
  function panneauPublic(l, d) {
    var t = T[l], p = d.accord;
    var miennes = p && Array.isArray(p.bases) ? p.bases.filter(function (b) { return b.mine; }) : [];
    if (!miennes.length) { return ""; }
    var km = Math.round(p.grid_m / 100) / 10;
    return '<section class="p c12" id="cpt-public">' + entetePanneau("oeil", t.pubTitre) +
      '<p id="cpt-accord-aide" style="margin:0 0 14px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + esc(t.pubAide(km.toLocaleString(l === "en" ? "en-GB" : "fr-FR"))) + "</p>" +
      '<div style="display:flex;flex-direction:column;gap:10px">' + miennes.map(function (b) {
        return '<button type="button" class="tg" aria-pressed="' + (b.enabled ? "true" : "false") + '" aria-describedby="cpt-accord-aide" data-a="public" data-mp="' + esc(b.mountpoint) + '">' + svg("oeil") +
          '<span style="flex:1;text-align:left">' + esc(t.pubBase(b.mountpoint)) + "<small>" + (b.enabled ? t.pubOui : t.pubNon) + '</small></span><span class="k" aria-hidden="true"></span></button>';
      }).join("") + "</div>" + message("public", l) + "</section>";
  }

  function contenu(l, d) {
    var t = T[l];
    var bilan = "";
    if (d.me.auth !== "off") {
      var f = d.totp, sessions = d.sessions && d.sessions.sessions;
      var etat = !f || !f.available ? t.inconnu : f.enabled ? t.activee : t.desactivee;
      var style = f && f.available && !f.enabled && sessions ? ' data-etat="warn"' : "";
      bilan = '<p class="bilan-page"' + style + '>' + t.deuxfa + " · " + etat + " — " + t.appareils + " · " + (sessions ? sessions.length : t.inconnu) + "</p>";
    }
    var h = '<div class="ph"><div><h1>' + t.titre + "</h1><p>" + t.intro + '</p></div></div>' + bilan + '<div class="g compte-panneaux">' + panneauCompte(l, d);
    if (d.me.auth !== "off") {
      h += panneauAppareils(l, d) + panneauTotp(l, d) + panneauMdp(l, d) + panneauNotif(l, d) + panneauPublic(l, d);
    }
    return h + "</div>";
  }

  // ---- lecture
  function lireDoux(api, chemin) {
    return api(chemin).then(function (j) { return { j: j }; }, function (e) {
      if (e instanceof Vigie.Muet) { throw e; }
      return { j: null, statut: e && e.statut };
    });
  }
  function charger(api) {
    return Promise.all([api("/api/v1/me"), lireDoux(api, "/api/v1/auth/totp"), lireDoux(api, "/api/v1/me/sessions"),
      lireDoux(api, "/api/v1/me/channels"), lireDoux(api, "/api/v1/public-status/consent")]).then(function (r) {
      return { me: r[0], totp: r[1].j, totpRefus: r[1].statut === 403, sessions: r[2].j && Array.isArray(r[2].j.sessions) ? r[2].j : null,
        canaux: r[3].j, accord: r[4].j };
    });
  }

  // ---- dialogues (.voile .dlg), après </main>
  var dlg = null;
  function fermerDialogue() {
    if (!dlg) { return; }
    var d = dlg; dlg = null;
    document.removeEventListener("keydown", d.echap);
    d.voile.remove();
    if (d.retour && document.contains(d.retour)) { d.retour.focus(); }
  }
  function ouvrirDialogue(main, html, retour, pasEchap) {
    fermerDialogue();
    var v = document.createElement("div");
    v.className = "voile";
    v.innerHTML = '<div class="dlg" role="dialog" aria-modal="true" aria-labelledby="dlgT">' + html + "</div>";
    main.parentNode.appendChild(v);
    var d = { voile: v, retour: retour, echap: function (ev) { if (ev.key === "Escape" && !pasEchap) { ev.preventDefault(); fermerDialogue(); } } };
    dlg = d;
    document.addEventListener("keydown", d.echap);
    v.querySelectorAll("[data-a=annuler]").forEach(function (b) { b.addEventListener("click", fermerDialogue); });
    var premier = v.querySelector("input") || v.querySelector("button:last-child");
    if (premier) { premier.focus(); }
    return v;
  }
  function pied(okTexte) {
    var t = T[lg()];
    return '<div class="pied">' + bouton(t.annuler, 'data-a="annuler"') + bouton(okTexte, 'data-envoi="ok"', true) + "</div>";
  }
  // Champ en erreur dans un dialogue ou un formulaire : « fd bad », texte dans l'aide du champ.
  function champFaux(input, texte) {
    var fd = input.closest(".fd");
    fd.classList.add("bad");
    input.setAttribute("aria-invalid", "true");
    var h = fd.querySelector(".hint");
    if (!h) {
      h = document.createElement("span");
      h.className = "hint";
      h.id = input.id + "-h";
      fd.appendChild(h);
      input.setAttribute("aria-describedby", h.id);
    }
    h.setAttribute("role", "alert");
    h.textContent = texte;
    input.focus();
  }
  function nettoyer(form) {
    form.querySelectorAll(".fd.bad").forEach(function (fd) {
      fd.classList.remove("bad");
      var i = fd.querySelector("input");
      if (i) { i.removeAttribute("aria-invalid"); }
      var h = fd.querySelector(".hint[role=alert]");
      if (h) { if (h.dataset.aide !== undefined) { h.textContent = h.dataset.aide; h.removeAttribute("role"); } else { h.remove(); if (i) { i.removeAttribute("aria-describedby"); } } }
    });
  }
  // Formulaire dans un dialogue : champs [id, libellé, attributs] ; envoi(valeurs) rend une promesse.
  function dialogueChamps(main, retour, titre, texte, champs, okTexte, envoi) {
    var v = ouvrirDialogue(main, '<form novalidate><h2 id="dlgT">' + titre + "</h2>" + (texte ? "<p>" + texte + "</p>" : "") +
      '<div class="fg" style="margin-top:14px">' + champs.map(function (c) { return champ(c[0], c[1], c[2]); }).join("") + "</div>" + pied(okTexte) + "</form>", retour);
    var form = v.querySelector("form");
    form.addEventListener("submit", function (ev) {
      ev.preventDefault();
      nettoyer(form);
      var val = {}, vide = null;
      champs.forEach(function (c) { var i = form.querySelector("#" + c[0]); val[c[3]] = i.value.trim() === "" ? "" : (c[3] === "password" ? i.value : i.value.trim()); if (!val[c[3]] && !vide) { vide = i; } });
      if (vide) { champFaux(vide, T[lg()].requis); return; }
      var b = form.querySelector("[data-envoi]");
      b.disabled = true;
      envoi(val, form).catch(function (e) {
        var x = texteErreur(e);
        var cible = /code/.test(e && e.message || "") ? form.querySelector("input[id$=code]") : form.querySelector("input[type=password]");
        champFaux(cible || form.querySelector("input"), x[lg() === "en" ? 1 : 0]);
      }).then(function () { b.disabled = false; });
    });
    return v;
  }
  function montrerCodes(main, retour, codes) {
    var t = T[lg()];
    var v = ouvrirDialogue(main, '<h2 id="dlgT">' + t.dlgCodes + "</h2><p>" + t.dlgCodesTxt + "</p>" +
      '<ol data-codes style="margin:14px 0 0;padding:0;list-style:none;display:grid;grid-template-columns:repeat(auto-fill,minmax(130px,1fr));gap:8px">' +
      codes.map(function (c) { return "<li style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:15px;padding:8px 10px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);user-select:all\">" + esc(c) + "</li>"; }).join("") +
      '</ol><p data-copie role="status" style="font-size:12.5px;color:var(--mut)"></p><div class="pied">' + bouton(t.copier, 'data-a="copier"') + bouton(t.noter, 'data-a="annuler"', true) + "</div>", retour, true);
    v.querySelector("[data-a=copier]").addEventListener("click", function () {
      var texte = codes.join("\n");
      var fait = function () { v.querySelector("[data-copie]").textContent = T[lg()].copies; };
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(texte).then(fait, function () { choisir(v.querySelector("[data-codes]")); });
      } else { choisir(v.querySelector("[data-codes]")); }
    });
    return v;
  }
  function choisir(el) {
    var r = document.createRange();
    r.selectNodeContents(el);
    var s = window.getSelection();
    s.removeAllRanges();
    s.addRange(r);
  }
  function confirmer(main, retour, titre, texte, okTexte, faire) {
    var t = T[lg()];
    var v = ouvrirDialogue(main, '<h2 id="dlgT">' + titre + "</h2><p>" + texte + '</p><div class="pied">' + bouton(t.annuler, 'data-a="annuler"') +
      bouton(okTexte, 'class="validation-coupure" data-a="ok"', true) + "</div>", retour);
    v.querySelector("[data-a=ok]").focus();
    v.querySelector("[data-a=ok]").addEventListener("click", function (ev) {
      ev.currentTarget.disabled = true;
      faire().then(fermerDialogue, fermerDialogue);
    });
  }

  // ---- actions
  function brancher(main, d, o) {
    var api = o.api;
    function relire() {
      if (document.activeElement && main.contains(document.activeElement)) { document.activeElement.blur(); }
      return o.rafraichir();
    }
    function echec(zone) {
      return function (e) {
        var x = texteErreur(e);
        dire(zone, false, x[0], x[1]);
        if (e && e.statut === 404) { return relire(); }
        o.rendre();
      };
    }
    var a = function (nom) { return main.querySelectorAll("[data-a=" + nom + "]"); };

    a("aller-mdp").forEach(function (b) { b.addEventListener("click", function () { var i = main.querySelector("#cpt-actuel"); if (i) { i.scrollIntoView({ block: "center" }); i.focus(); } }); });
    a("sortir").forEach(function (b) {
      b.addEventListener("click", function () {
        b.disabled = true;
        fetch("/api/v1/auth/logout", { method: "POST", credentials: "same-origin" }).catch(function () { return null; })
          .then(function () { location.assign("connexion.html"); });
      });
    });

    // Mot de passe
    var fm = main.querySelector("form[data-f=mdp]");
    if (fm) {
      fm.addEventListener("submit", function (ev) {
        ev.preventDefault();
        var t = T[lg()], x = lg() === "en" ? 1 : 0;
        nettoyer(fm);
        delete messages.mdp;
        var cur = fm.querySelector("#cpt-actuel"), nv = fm.querySelector("#cpt-nouveau"), en = fm.querySelector("#cpt-encore");
        if (!cur.value) { champFaux(cur, t.mdpVide); return; }
        if (nv.value.length < 10) { champFaux(nv, t.mdpCourt); return; }
        if (nv.value !== en.value) { champFaux(en, t.mdpDiff); return; }
        var b = fm.querySelector("[data-envoi]");
        b.disabled = true;
        api("/api/v1/me/password", { methode: "POST", corps: { current: cur.value, new: nv.value } }).then(function () {
          dire("mdp", true, T.fr.mdpOk, T.en.mdpOk);
          // Mots de passe effacés des champs (le rendu partiel garde le texte tapé des champs inchangés).
          cur.value = ""; nv.value = ""; en.value = "";
          return relire();
        }, function (e) {
          b.disabled = false;
          var m = texteErreur(e);
          if (e && e.message === "mot de passe actuel incorrect") { cur.value = ""; champFaux(cur, m[x]); return; }
          if (e && e.message === "10 caractères minimum") { champFaux(nv, m[x]); return; }
          dire("mdp", false, m[0], m[1]);
          o.rendre();
        });
      });
      // Aide du nouveau mot de passe : rendue après une erreur (dataset.aide).
      var h = fm.querySelector("#cpt-nouveau-h");
      if (h) { h.dataset.aide = h.textContent; }
    }

    // Double authentification
    a("totp-on").forEach(function (b) {
      b.addEventListener("click", function () {
        var t = T[lg()];
        delete messages.totp;
        dialogueChamps(main, b, t.dlgActiver, t.dlgActiverTxt, [["cpt-dlg-mdp", t.actuel, 'type="password" autocomplete="current-password" required', "password"]], t.continuer, function (v) {
          return api("/api/v1/auth/totp/setup", { methode: "POST", corps: { password: v.password } }).then(function (r) {
            var t2 = T[lg()];
            var w = dialogueChamps(main, b, t2.dlgScanner, "", [["cpt-dlg-code", t2.premierCode, 'inputmode="numeric" autocomplete="one-time-code" maxlength="6" required', "code"]], t2.activer, function (v2) {
              return api("/api/v1/auth/totp/enable", { methode: "POST", corps: { code: v2.code } }).then(function (e) {
                dire("totp", true, T.fr.totpOn, T.en.totpOn);
                montrerCodes(main, b, e.recovery_codes || []);
                return relire();
              });
            });
            // QR code : SVG produit par le hub (qr.c), sans texte venu d'un utilisateur ; puis la clé.
            var q = document.createElement("div");
            q.setAttribute("data-qr", "");
            q.style.cssText = "margin-top:14px;width:200px;max-width:100%";
            q.innerHTML = r.qr_svg;
            var s = q.querySelector("svg");
            if (s) { s.setAttribute("role", "img"); s.setAttribute("aria-label", "QR code"); s.style.width = "100%"; s.style.height = "auto"; s.style.display = "block"; }
            var p = document.createElement("p");
            p.innerHTML = t2.cle(esc(r.secret), esc(r.digits), esc(r.period_s));
            var h2 = w.querySelector("h2");
            h2.parentNode.insertBefore(p, h2.nextSibling);
            h2.parentNode.insertBefore(q, p);
            w.querySelector("input").focus();
          });
        });
      });
    });
    a("totp-off").forEach(function (b) {
      b.addEventListener("click", function () {
        var t = T[lg()];
        delete messages.totp;
        dialogueChamps(main, b, t.dlgDesactiver, "", [["cpt-dlg-mdp", t.actuel, 'type="password" autocomplete="current-password" required', "password"],
          ["cpt-dlg-code", t.codeActuel, 'inputmode="numeric" autocomplete="one-time-code" maxlength="11" required', "code"]], t.desactiver, function (v) {
          return api("/api/v1/auth/totp/disable", { methode: "POST", corps: { password: v.password, code: v.code } }).then(function () {
            dire("totp", true, T.fr.totpOff, T.en.totpOff);
            fermerDialogue();
            return relire();
          });
        });
      });
    });
    a("totp-codes").forEach(function (b) {
      b.addEventListener("click", function () {
        var t = T[lg()];
        delete messages.totp;
        dialogueChamps(main, b, t.dlgNouveaux, t.dlgNouveauxTxt, [["cpt-dlg-mdp", t.actuel, 'type="password" autocomplete="current-password" required', "password"],
          ["cpt-dlg-code", t.codeSeul, 'inputmode="numeric" autocomplete="one-time-code" maxlength="11" required', "code"]], t.continuer, function (v) {
          return api("/api/v1/auth/totp/recovery", { methode: "POST", corps: { password: v.password, code: v.code } }).then(function (r) {
            dire("totp", true, T.fr.codesOk, T.en.codesOk);
            montrerCodes(main, b, r.recovery_codes || []);
            return relire();
          });
        });
      });
    });

    // Appareils connectés
    a("fermer").forEach(function (b) {
      b.addEventListener("click", function () {
        b.disabled = true;
        delete messages.appareils;
        api("/api/v1/me/sessions/" + encodeURIComponent(b.getAttribute("data-id")), { methode: "DELETE" }).then(function () {
          dire("appareils", true, T.fr.sessionFermee, T.en.sessionFermee);
          return relire();
        }, echec("appareils"));
      });
    });
    a("autres").forEach(function (b) {
      b.addEventListener("click", function () {
        var t = T[lg()];
        var autres = (d.sessions ? d.sessions.sessions : []).filter(function (x) { return !x.current; });
        delete messages.compte;
        confirmer(main, b, t.dlgAutres, t.dlgAutresTxt(autres.length), t.deconnecter, function () {
          var n = 0;
          return autres.reduce(function (p, x) {
            return p.then(function () {
              return api("/api/v1/me/sessions/" + encodeURIComponent(x.id), { methode: "DELETE" }).then(function () { n++; }, function (e) { if (!(e && e.statut === 404)) { throw e; } });
            });
          }, Promise.resolve()).then(function () {
            dire("compte", true, T.fr.autresFermes(n), T.en.autresFermes(n));
            return relire();
          }, echec("compte"));
        });
      });
    });
    a("tout").forEach(function (b) {
      b.addEventListener("click", function () {
        var t = T[lg()];
        delete messages.appareils;
        confirmer(main, b, t.dlgTout, t.dlgToutTxt, t.deconnecter, function () {
          return api("/api/v1/me/sessions/revoke-all", { methode: "POST" }).then(function () {
            location.assign("connexion.html");
          }, echec("appareils"));
        });
      });
    });

    // Notifications
    var fn = main.querySelector("form[data-f=notif]");
    if (fn) {
      fn.addEventListener("submit", function (ev) {
        ev.preventDefault();
        nettoyer(fn);
        delete messages.notif;
        var b = fn.querySelector("[data-envoi]");
        b.disabled = true;
        var ic = fn.querySelector("#cpt-courriel");
        var corps = { email: ic.value.trim(), telegram_chat_id: fn.querySelector("#cpt-telegram").value.trim(),
          webhook_url: fn.querySelector("#cpt-webhook").value.trim() };
        var refus = function (e) {
          b.disabled = false;
          var m = texteErreur(e), x = lg() === "en" ? 1 : 0;
          if (e && /courriel/.test(e.message || "")) { champFaux(ic, m[x]); return; }
          if (e && /webhook/.test(e.message || "")) { champFaux(fn.querySelector("#cpt-webhook"), m[x]); return; }
          dire("notif", false, m[0], m[1]);
          o.rendre();
        };
        var fait = function () {
          dire("notif", true, T.fr.notifOk, T.en.notifOk);
          return relire();
        };
        // Changer le courriel du compte : le hub exige le mot de passe actuel (le courriel reçoit le
        // lien de « mot de passe oublié »). Il est demandé dans un dialogue, seulement dans ce cas, et
        // n'est gardé nulle part.
        if (corps.email !== (ic.getAttribute("data-actuel") || "")) {
          var t = T[lg()];
          b.disabled = false;
          dialogueChamps(main, b, t.dlgCourriel, t.dlgCourrielTxt, [["cpt-dlg-mdp", t.actuel, 'type="password" autocomplete="current-password" required', "password"]], t.enregistrer, function (v) {
            corps.current_password = v.password;
            return api("/api/v1/me/channels", { methode: "PATCH", corps: corps }).then(function () {
              fermerDialogue();
              return fait();
            }, function (e) {
              if (e && /mot de passe/.test(e.message || "")) { throw e; }
              fermerDialogue();
              refus(e);
              // Le hub peut avoir déjà enregistré le courriel avant de refuser un autre champ
              // (webhook) : l'adresse du compte est relue, pour ne pas redemander le mot de passe.
              return lireDoux(api, "/api/v1/me/channels").then(function (r) {
                if (r.j && document.contains(ic)) { ic.setAttribute("data-actuel", r.j.email || ""); }
              });
            });
          });
          return;
        }
        api("/api/v1/me/channels", { methode: "PATCH", corps: corps }).then(fait, refus);
      });
      fn.querySelectorAll(".hint").forEach(function (h) { h.dataset.aide = h.textContent; });
    }

    // Page d'état publique
    a("public").forEach(function (b) {
      b.addEventListener("click", function () {
        var mp = b.getAttribute("data-mp"), on = b.getAttribute("aria-pressed") !== "true";
        b.disabled = true;
        delete messages.public;
        api("/api/v1/public-status/consent", { methode: "PUT", corps: { mountpoint: mp, enabled: on } }).then(function () {
          dire("public", true, on ? T.fr.pubDonne(mp) : T.fr.pubRetire(mp), on ? T.en.pubDonne(mp) : T.en.pubRetire(mp));
          return relire();
        }, echec("public"));
      });
    });
  }

  Vigie.page({
    onglet: "compte.html",
    titre: { fr: T.fr.titre, en: T.en.titre },
    charger: charger,
    contenu: contenu,
    brancher: brancher,
    intervalle: 60000
  });
})();
