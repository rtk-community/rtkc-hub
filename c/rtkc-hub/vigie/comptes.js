// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Comptes et droits » : données du hub :
//   GET/POST /api/v1/users, PATCH/DELETE /api/v1/users/{id}, POST /api/v1/users/{id}/totp/reset,
//   POST /api/v1/users/{id}/remind (rappel de la double vérification), GET /api/v1/bases (bases de
//   chaque propriétaire), GET /api/v1/roles (droits de chaque rôle), GET /api/v1/auth/totp et
//   POST /api/v1/auth/totp/… (double vérification du compte connecté), POST /api/v1/me/password,
//   GET /api/v1/me/sessions et DELETE /api/v1/me/sessions/{id} (appareils connectés), GET/PATCH
//   /api/v1/me/channels (mes notifications), GET/POST/DELETE /api/v1/agents (comptes
//   IA), GET /api/v1/agent/proposals?status=pending et POST …/approve|reject (propositions) ;
//   propres au hub C : GET/POST /api/v1/account-invitations, POST …/{id}/revoke (invitations par
//   lien à usage unique), GET /api/v1/users/last-seen (dernière venue, arrondie au jour).
// Fonctions reprises de la page « Comptes » : création d'un compte (« Inviter une
// personne »), modification (courriel, rôle, actif, mot de passe), retrait de la double
// vérification, suppression, mot de passe et double vérification du compte connecté, comptes IA
// (création, révocation) ; les fenêtres de dialogue reprennent celle.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var ROLES = ["admin", "operator", "owner", "viewer"];
  // Onglets de la page, dans l'adresse (« comptes.html#ia ») : un onglet montre seulement son contenu.
  var ONGLETS = ["personnes", "roles", "ia", "appareils"];
  var T = {
    fr: {
      titre: "Comptes et droits", desc: "Qui peut entrer dans le hub, et ce que chacun a le droit de faire. Un propriétaire ne voit que ses bases.",
      inviter: "Inviter une personne", parties: "Parties des comptes", personnes: "Personnes", personnesInconnu: "La liste des comptes n’a pas pu être lue. La valeur n’est pas zéro : elle n’est pas connue.", roles: "Rôles et droits", ia: "Comptes IA", appareils: "Appareils connectés",
      rolesInconnus: "Les droits de chaque rôle n’ont pas pu être lus.", iaInconnus: "liste indisponible", propositionsInconnues: "propositions indisponibles",
      appareilsAide: "Appareils connectés à votre compte. Déconnectez ceux que vous ne reconnaissez pas.", appareil: "Appareil", adresse: "Adresse", ouverte: "Connecté le", activite: "Dernière activité",
      appareilDeconnecte: "Appareil déconnecté.", deconnecterN: function (n, ip) { return "Déconnecter : " + n + (ip ? " (" + ip + ")" : ""); },
      nComptes: function (n) { return n + (n > 1 ? " comptes" : " compte"); },
      personne: "Personne", role: "Rôle", bases: "Bases", dv: "Double vérification", derniere: "Dernière venue",
      roleL: { admin: "Administrateur", operator: "Opérateur", owner: "Propriétaire", viewer: "Lecteur" },
      toutes: "toutes les bases", toutesSansPos: "toutes, sans positions", aucune: "aucune", desactive: "désactivé",
      basesAttente: "Chargement des bases…", basesErreur: "Bases indisponibles. Rechargez la page pour réessayer.",
      filtreBases: "Filtrer les bases de ", precedente: "Précédente", suivante: "Suivante", reglerNombre: function (n) { return "régler " + n + " bases"; },
      activee: "activée", nonActivee: "non activée", modifier: function (n) { return "Modifier " + n; },
      rappel: function (n, quoi) { return " n’a pas activé la double vérification, alors que ce compte peut " + quoi + "."; },
      regler1: function (b) { return "régler la base " + b; }, reglerN: function (b) { return "régler les bases " + b; }, reglerTout: "régler tout le réseau",
      rappeler: "Lui rappeler", rappelFait: function (n) { return "Rappel envoyé à " + n + "."; },
      votre: "Votre compte", codes: "Codes de secours", codesN: function (n) { return n + " sur 10 restants"; },
      ordinateur: "ordinateur", telephone: "téléphone", changerMdp: "Changer le mot de passe", deconnecterAutres: "Déconnecter les autres appareils",
      gererDv: "Double vérification…", autresDeconnectes: "Les autres appareils sont déconnectés.",
      aucunAutre: "Aucun autre appareil connecté.", listeIndisponible: "Liste des appareils indisponible.",
      monCompte: "Ouvrir « Mon compte »", monCompteX: "Tout votre compte sur une page : mot de passe, double vérification, appareils connectés et notifications.",
      permet: "Ce que permet chaque rôle", droit: "Droit", oui: "oui", non: "non", sesBases: "ses bases",
      aRelire: function (n) { return n ? n + (n > 1 ? " propositions à relire" : " proposition à relire") : "aucune proposition à relire"; },
      iaTexte: "Un compte IA <b>propose</b> ; une personne opérateur ou administrateur <b>accepte ou refuse</b>. Il n’agit jamais seul.",
      cle: function (id) { return "clé ai1.••••••••" + id.slice(-3); }, droits: "Droits", droitsIa: "voir le réseau, proposer",
      proposeA: function (h) { return "proposé à " + h; }, refuser: "Refuser", accepter: "Accepter", decide: "Décision enregistrée.",
      nouveauIa: "Nouveau compte IA", revoquerIa: "Révoquer un compte IA…", aucunIa: "Aucun compte IA.",
      venueInconnue: "inconnue", venueAide: "jour de la dernière session dans le navigateur (UTC) ; inconnue au-delà de la conservation du hub",
      envoyee: function (q) { return "envoyée le " + q; }, parInvitation: " · invitation", lienUnique: "lien à usage unique",
      gererInv: function (n) { return "Gérer l’invitation de " + n; }, nInvitations: function (n) { return n > 1 ? ", " + n + " invitations" : ", 1 invitation"; },
      aucuneFinie: "Aucune invitation finie.", modifierT: "Modifier un compte", securiteT: "Sécurité et notifications", securiteX: "Double vérification de votre compte et canaux d’alerte pour les bases dont vous êtes propriétaire.",
      iaGerer: "Jetons des agents IA", iaGererX: "Un compte IA reçoit un jeton à durée limitée ; il ne fait que proposer, un humain accepte ou refuse.",
      invitations: "Invitations", invitationsAide: function (j) { return "Lien à usage unique : la personne choisit son mot de passe. Le hub ne garde que l’empreinte du lien ; une invitation finie est effacée après " + j + " jours."; },
      aucuneInvitation: "Aucune invitation.", etatsInv: { pending: "en attente", used: "utilisée", revoked: "révoquée", expired: "expirée" },
      expire: function (q) { return "valable jusqu’au " + q; }, finie: function (q) { return "finie le " + q; }, revoquer: "Révoquer", revoquerN: function (n) { return "Révoquer l’invitation de " + n; },
      revoqueeOk: "Invitation révoquée.", revoquerTxt: "Le lien ne servira plus ; aucun compte n’est créé.", lien: "Envoyer un lien d’invitation", jours: "Validité du lien (jours, 1 à 30)",
      lienAide: "Le lien d’invitation n’utilise que l’identifiant, le rôle et la validité ; « Créer » crée le compte tout de suite.",
      lienTitre: function (n) { return "Lien d’invitation pour « " + n + " »"; }, lienL: "Lien", valable: "Valable jusqu’au",
      lienTxt: "Copiez ce lien maintenant et donnez-le à la personne : il ne sera plus affiché. Il ne sert qu’une fois.",
      joursFaux: "Validité : un nombre entier de 1 à 30.",
      annuler: "Annuler", enregistrer: "Enregistrer", fermer: "Fermer", creer: "Créer", supprimer: "Supprimer", retirerDv: "Retirer la double vérification",
      identifiant: "Identifiant", courriel: "Courriel", mdpVide: "Mot de passe (vide : choisi par le hub)", nouveauMdp: "Nouveau mot de passe (vide : inchangé)",
      etat: "État", actif: "actif", desactiveL: "désactivé", dixCar: "10 caractères au moins.", identifiantRequis: "Un identifiant est demandé.",
      cree: function (n) { return "Compte « " + n + " » créé"; }, secretTxt: "Notez-le maintenant : il ne sera plus affiché.",
      modifie: "Compte modifié.", supprimeQ: function (n) { return "Supprimer le compte « " + n + " » ?"; },
      supprimeTxt: "Ses bases n’auront plus de propriétaire. Rien ne peut être annulé.", supprime: "Compte supprimé.",
      retirerDvQ: "Retirer la double vérification de ce compte ?", retirerDvTxt: "À faire seulement si son téléphone et ses codes de secours sont perdus.", dvRetiree: "Double vérification retirée.",
      mdpActuel: "Mot de passe actuel", mdpNouveau: "Nouveau mot de passe", mdpConfirm: "Confirmation", mdpDiff: "Les deux mots de passe ne sont pas les mêmes.",
      mdpFaux: "Mot de passe actuel refusé.", mdpChange: "Mot de passe changé : vos autres appareils sont déconnectés.",
      dvDesactivee: "La double vérification n’est pas activée.", dvPolitique: { required: "Règle du hub : les actions sensibles sont refusées sans double vérification.", optional: "Facultative : une fois activée, la connexion demande un code." },
      activer: "Activer", desactiver: "Désactiver", nouveauxCodes: "Nouveaux codes de secours", code: "Code de l’application (ou code de secours)",
      scanner: "Scannez ce code avec l’application d’authentification, ou saisissez la clé : ", premierCode: "Premier code affiché par l’application",
      codesTitre: "Codes de secours", codesTxt: "Chaque code remplace une fois l’application. Gardez-les hors ligne : ils ne seront plus affichés.",
      dvOff: "Double vérification désactivée.", nonDispo: "Sans objet sur ce hub (mode sans connexion).",
      cetAppareil: "cet appareil",
      nomIa: "Nom", missions: "Missions", echeance: "Échéance du jeton (jours, 1 à 365)", jetonIa: function (n) { return "Jeton du compte IA « " + n + " »"; },
      jetonTxt: "À déposer dans la configuration de l’agent (variable d’environnement ou fichier 0600), jamais dans une conversation, une adresse ou un dépôt.",
      revoquer: "Révoquer", revoque: "Compte IA révoqué.", choisir: "Compte IA",
      notifs: "Mes notifications…", notifsT: "Mes notifications", notifsTxt: "Alertes de la surveillance sur les bases dont vous êtes propriétaire, envoyées par courriel, Telegram ou webhook.",
      telegram: "Telegram : identifiant de conversation (chat id)", webhook: "Webhook (adresse https qui reçoit un JSON {text, level, mountpoint, message})",
      sansSmtp: "Aucun serveur de courriel réglé sur le hub : l’adresse est gardée pour plus tard.", sansTelegram: "Aucun robot Telegram réglé sur le hub : seul le webhook sert.",
      notifsOk: "Canaux de notification enregistrés.",
      notifsMdpAide: "Demandé pour changer l’adresse de courriel : elle sert aussi à « mot de passe oublié ».",
      notifsMdpRequis: "Entrez votre mot de passe actuel pour changer l’adresse de courriel.", notifsMdpFaux: "Mot de passe incorrect."
    },
    en: {
      titre: "Accounts and rights", desc: "Who can enter the hub, and what each person may do. An owner only sees their own bases.",
      inviter: "Invite someone", parties: "Account sections", personnes: "People", personnesInconnu: "The account list could not be read. The value is not zero: it is unknown.", roles: "Roles and rights", ia: "AI accounts", appareils: "Signed-in devices",
      rolesInconnus: "The rights of each role could not be read.", iaInconnus: "list unavailable", propositionsInconnues: "proposals unavailable",
      appareilsAide: "Devices signed in to your account. Sign out any you do not recognise.", appareil: "Device", adresse: "Address", ouverte: "Signed in on", activite: "Last activity",
      appareilDeconnecte: "Device signed out.", deconnecterN: function (n, ip) { return "Sign out: " + n + (ip ? " (" + ip + ")" : ""); },
      nComptes: function (n) { return n + (n > 1 ? " accounts" : " account"); },
      personne: "Person", role: "Role", bases: "Bases", dv: "Two-step verification", derniere: "Last seen",
      roleL: { admin: "Administrator", operator: "Operator", owner: "Owner", viewer: "Reader" },
      toutes: "all bases", toutesSansPos: "all, without positions", aucune: "none", desactive: "disabled",
      basesAttente: "Loading bases…", basesErreur: "Bases unavailable. Reload the page to try again.",
      filtreBases: "Filter bases for ", precedente: "Previous", suivante: "Next", reglerNombre: function (n) { return "configure " + n + " bases"; },
      activee: "enabled", nonActivee: "not enabled", modifier: function (n) { return "Edit " + n; },
      rappel: function (n, quoi) { return " has not enabled two-step verification, although this account can " + quoi + "."; },
      regler1: function (b) { return "configure base " + b; }, reglerN: function (b) { return "configure bases " + b; }, reglerTout: "configure the whole network",
      rappeler: "Send a reminder", rappelFait: function (n) { return "Reminder sent to " + n + "."; },
      votre: "Your account", codes: "Recovery codes", codesN: function (n) { return n + " of 10 left"; },
      ordinateur: "computer", telephone: "phone", changerMdp: "Change password", deconnecterAutres: "Sign out other devices",
      gererDv: "Two-step verification…", autresDeconnectes: "Other devices are signed out.",
      aucunAutre: "No other devices signed in.", listeIndisponible: "Device list unavailable.",
      monCompte: "Open “My account”", monCompteX: "Your whole account on one page: password, two-step verification, signed-in devices and notifications.",
      permet: "What each role allows", droit: "Right", oui: "yes", non: "no", sesBases: "own bases",
      aRelire: function (n) { return n ? n + (n > 1 ? " proposals to review" : " proposal to review") : "no proposal to review"; },
      iaTexte: "An AI account <b>proposes</b> ; an operator or administrator <b>accepts or refuses</b>. It never acts alone.",
      cle: function (id) { return "key ai1.••••••••" + id.slice(-3); }, droits: "Rights", droitsIa: "see the network, propose",
      proposeA: function (h) { return "proposed at " + h; }, refuser: "Refuse", accepter: "Accept", decide: "Decision saved.",
      nouveauIa: "New AI account", revoquerIa: "Revoke an AI account…", aucunIa: "No AI account.",
      venueInconnue: "unknown", venueAide: "day of the last browser session (UTC); unknown beyond the hub's retention",
      envoyee: function (q) { return "sent " + q; }, parInvitation: " · invitation", lienUnique: "single-use link",
      gererInv: function (n) { return "Manage the invitation of " + n; }, nInvitations: function (n) { return n > 1 ? ", " + n + " invitations" : ", 1 invitation"; },
      aucuneFinie: "No finished invitation.", modifierT: "Change an account", securiteT: "Security and notifications", securiteX: "Two-step verification of your account and alert channels for the bases you own.",
      iaGerer: "AI agent tokens", iaGererX: "An AI account gets a token with a limited lifetime; it only proposes, a human accepts or refuses.",
      invitations: "Invitations", invitationsAide: function (j) { return "Single-use link: the person chooses their password. The hub only keeps the link's fingerprint; a finished invitation is erased after " + j + " days."; },
      aucuneInvitation: "No invitation.", etatsInv: { pending: "pending", used: "used", revoked: "revoked", expired: "expired" },
      expire: function (q) { return "valid until " + q; }, finie: function (q) { return "ended on " + q; }, revoquer: "Revoke", revoquerN: function (n) { return "Revoke the invitation of " + n; },
      revoqueeOk: "Invitation revoked.", revoquerTxt: "The link will no longer work; no account is created.", lien: "Send an invitation link", jours: "Link validity (days, 1 to 30)",
      lienAide: "The invitation link only uses the username, the role and the validity; “Create” creates the account right away.",
      lienTitre: function (n) { return "Invitation link for “" + n + "”"; }, lienL: "Link", valable: "Valid until",
      lienTxt: "Copy this link now and give it to the person: it will not be shown again. It works only once.",
      joursFaux: "Validity: a whole number from 1 to 30.",
      annuler: "Cancel", enregistrer: "Save", fermer: "Close", creer: "Create", supprimer: "Delete", retirerDv: "Remove two-step verification",
      identifiant: "Username", courriel: "Email", mdpVide: "Password (empty: chosen by the hub)", nouveauMdp: "New password (empty: unchanged)",
      etat: "State", actif: "active", desactiveL: "disabled", dixCar: "At least 10 characters.", identifiantRequis: "A username is needed.",
      cree: function (n) { return "Account “" + n + "” created"; }, secretTxt: "Write it down now: it will not be shown again.",
      modifie: "Account changed.", supprimeQ: function (n) { return "Delete the account “" + n + "”?"; },
      supprimeTxt: "Its bases will have no owner any more. This cannot be undone.", supprime: "Account deleted.",
      retirerDvQ: "Remove two-step verification from this account?", retirerDvTxt: "Only if its phone and recovery codes are lost.", dvRetiree: "Two-step verification removed.",
      mdpActuel: "Current password", mdpNouveau: "New password", mdpConfirm: "Confirmation", mdpDiff: "The two passwords are not the same.",
      mdpFaux: "Current password refused.", mdpChange: "Password changed: your other devices are signed out.",
      dvDesactivee: "Two-step verification is not enabled.", dvPolitique: { required: "Hub rule: sensitive actions are refused without two-step verification.", optional: "Optional: once enabled, signing in asks for a code." },
      activer: "Enable", desactiver: "Disable", nouveauxCodes: "New recovery codes", code: "Code from the app (or a recovery code)",
      scanner: "Scan this code with the authenticator app, or type the key: ", premierCode: "First code shown by the app",
      codesTitre: "Recovery codes", codesTxt: "Each code replaces the app once. Keep them offline: they will not be shown again.",
      dvOff: "Two-step verification disabled.", nonDispo: "Not applicable on this hub (no sign-in mode).",
      cetAppareil: "this device",
      nomIa: "Name", missions: "Missions", echeance: "Token lifetime (days, 1 to 365)", jetonIa: function (n) { return "Token of the AI account “" + n + "”"; },
      jetonTxt: "Put it in the agent configuration (environment variable or 0600 file), never in a conversation, an address or a repository.",
      revoquer: "Revoke", revoque: "AI account revoked.", choisir: "AI account",
      notifs: "My notifications…", notifsT: "My notifications", notifsTxt: "Monitoring alerts on the bases you own, sent by email, Telegram or webhook.",
      telegram: "Telegram: chat id", webhook: "Webhook (https address receiving a JSON {text, level, mountpoint, message})",
      sansSmtp: "No mail server set up on the hub: the address is kept for later.", sansTelegram: "No Telegram bot set up on the hub: only the webhook is used.",
      notifsOk: "Notification channels saved.",
      notifsMdpAide: "Asked to change the email address: it is also used for “forgot password”.",
      notifsMdpRequis: "Enter your current password to change the email address.", notifsMdpFaux: "Wrong password."
    }
  };
  var LIEN = "flex:none;display:flex;align-items:center;gap:8px;min-height:44px;padding:0 14px;font-size:14px;";
  function telephone() { return window.matchMedia("(max-width: 700px)").matches; }
  function admin(d) { return d.me && d.me.role === "admin"; }
  function equipe(d) { return admin(d) || !!d.me && d.me.role === "operator"; }
  // Onglets utiles à ce compte. Ils ne dépendent que du rôle : une lecture en échec n'en retire aucun.
  function ongletsDe(d) {
    return ONGLETS.filter(function (k) { return k === "ia" ? equipe(d) : k !== "appareils" || !d.me || d.me.auth !== "off"; });
  }
  function onglet(d) { var k = location.hash.slice(1); return ongletsDe(d).indexOf(k) >= 0 ? k : "personnes"; }
  // La double vérification est facultative : couleur neutre, sauf si la règle du hub la demande.
  function dvDemandee(d) { return !!d.totp && d.totp.policy === "required"; }
  function genre(ua) { return /Mobi|Android|iPhone|iPad/.test(ua || "") ? "telephone" : "ordinateur"; }

  // Le hub donne un total et les dix premiers noms, archives comprises.
  // Une réponse incomplète ne suffit pas pour annoncer les droits ou proposer un rappel.
  var TAILLE_PAGE = 10;
  function pageValide(total, noms, debut) {
    return Number.isSafeInteger(total) && total >= 0 && Array.isArray(noms) &&
      noms.length === Math.max(0, Math.min(TAILLE_PAGE, total - debut)) && new Set(noms).size === noms.length &&
      noms.every(function (nom) { return typeof nom === "string" && nom; });
  }
  function lireProprietaires(users) {
    return Vigie.api("/api/v1/bases?rights=owners").then(function (r) {
      if (!r || r.rights !== "owners" || !Array.isArray(r.owners)) { return null; }
      var parId = Object.create(null);
      for (var i = 0; i < r.owners.length; i++) {
        var b = r.owners[i];
        if (!b || !Number.isSafeInteger(b.owner_id) || parId[b.owner_id] || !pageValide(b.total, b.items, 0)) { return null; }
        parId[b.owner_id] = b;
      }
      return users.every(function (u) { return u.role !== "owner" || parId[u.id]; }) ? parId : null;
    }).catch(function () { return null; });
  }
  function basesDe(d, u, x) {
    if (u.role === "viewer") { return x.toutesSansPos; }
    if (u.role !== "owner") { return x.toutes; }
    if (!d.bases) { return '<span role="status">' + (d.bases === null ? x.basesErreur : x.basesAttente) + "</span>"; }
    var droits = d.bases[u.id], l = droits.items;
    if (droits.total <= TAILLE_PAGE) {
      return l.length ? droits.total + (droits.total > 1 ? " bases · " : " base · ") + '<span style="white-space:normal;overflow-wrap:anywhere">' + Vigie.esc(l.join(", ")) + "</span>" : x.aucune;
    }
    return '<details data-bases-de="' + Vigie.esc(u.id) + '" style="white-space:normal;overflow-wrap:anywhere;min-width:12em">' +
      '<summary style="cursor:pointer;line-height:44px">' + droits.total + ' bases</summary>' +
      '<input type="search" autocomplete="off" aria-label="' + Vigie.esc(x.filtreBases + u.username) + '" placeholder="' + x.bases +
      '" style="width:100%;height:44px;padding:0 10px;color:var(--ink);background:var(--p2);border:1px solid var(--line);border-radius:10px">' +
      '<p role="status"></p>' + S.rangee(S.bouton(x.precedente, { horsPage: true, attrs: " data-prec" }) +
        S.bouton(x.suivante, { horsPage: true, attrs: " data-suite" })) + "</details>";
  }
  function brancherProprietaires(main, d, x) {
    main.querySelectorAll("[data-bases-de]").forEach(function (volet) {
      var id = Number(volet.dataset.basesDe), apercu = d.bases[id], q = volet.querySelector("input");
      var prec = volet.querySelector("[data-prec]"), suite = volet.querySelector("[data-suite]"), etat = volet.querySelector("p");
      var debutPage = 0, minuterie;
      function afficher(debut, total, noms) {
        var fin = debut + noms.length;
        etat.textContent = total ? (debut + 1) + "–" + fin + " / " + total + " · " + noms.join(", ") : x.aucune;
        prec.disabled = !debut;
        suite.disabled = fin >= total;
        debutPage = debut;
      }
      function chercher(debut, delai, relire) {
        clearTimeout(minuterie);
        // La coquille peut garder le volet entre deux rendus de la page.
        var numero = volet.lecture = (volet.lecture || 0) + 1, terme = q.value.trim();
        if (!terme && !debut && !relire) { afficher(0, apercu.total, apercu.items); return; }
        function valable() { return numero === volet.lecture && volet.isConnected && volet.open; }
        function echec() {
          if (!valable()) { return; }
          etat.textContent = x.basesErreur;
          debutPage = debut;
          prec.disabled = !debut;
        }
        prec.disabled = suite.disabled = true;
        etat.textContent = x.basesAttente;
        minuterie = setTimeout(function () {
          if (!valable()) { return; }
          Vigie.api("/api/v1/bases?rights=owner&owner_id=" + id + "&q=" + encodeURIComponent(terme) +
            "&limit=" + TAILLE_PAGE + "&offset=" + debut).then(function (r) {
            if (!valable()) { return; }
            if (!r || r.rights !== "owner" || !Array.isArray(r.items) ||
                r.items.some(function (b) { return !b || b.demo === true || b.owner_id !== id; })) { echec(); return; }
            var noms = r.items.map(function (b) { return b.mountpoint; });
            if (!pageValide(r.total, noms, debut)) { echec(); return; }
            // Une réattribution peut avoir supprimé la page et périmé l’aperçu.
            if (debut && !noms.length) { chercher(0, 0, true); return; }
            if (!terme && !debut) {
              apercu = { total: r.total, items: noms };
              volet.querySelector("summary").textContent = r.total + (r.total === 1 ? " base" : " bases");
            }
            afficher(debut, r.total, noms);
          }, echec);
        }, delai);
      }
      q.addEventListener("input", function () { chercher(0, 250); });
      prec.addEventListener("click", function () { chercher(debutPage - TAILLE_PAGE, 0); });
      suite.addEventListener("click", function () { chercher(debutPage + TAILLE_PAGE, 0); });
      volet.addEventListener("toggle", function () { if (!volet.open) { q.value = ""; chercher(0, 0); } });
      chercher(0, 0);
    });
  }
  function personnes(d, lg, x) {
    var esc = Vigie.esc, us = d.users || [];
    var role = function (u) { return (x.roleL[u.role] || esc(u.role)) + (u.disabled ? " · " + x.desactive : ""); };
    var dv = function (u) { return u.totp ? S.etat("ok", x.activee) : S.etat(dvDemandee(d) ? "warn" : "mut", x.nonActivee); };
    // Dernière venue (hub C) : jour UTC de la dernière session, rien de plus précis.
    var jours = (d.venues && d.venues.days) || null;
    // Texte nu ; l'aide est dans le title de la cellule.
    var venue = function (u) {
      var j = jours && jours[String(u.id)];
      if (!j) { return jours ? x.venueInconnue : "—"; }
      var p = j.split("-");
      return esc(S.jourMois(new Date(Number(p[0]), Number(p[1]) - 1, Number(p[2])), lg) + " " + p[0]);
    };
    // Invitations en attente : une ligne du tableau, comme l'invitation.
    var attente = ((d.invitations && d.invitations.items) || []).filter(function (v) { return v.state === "pending"; });
    if (!admin(d)) { attente = []; }
    var envoyee = function (v) { return esc(x.envoyee(S.dateHeure(v.created_at, lg))); };
    var corps;
    if (telephone()) {
      corps = us.map(function (u) {
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-weight:600">' + esc(u.username) +
          '</span><div style="font-size:13px;color:var(--ink2)">' + role(u) + " · " + basesDe(d, u, x) + '</div><span style="display:flex;gap:10px;align-items:center;font-size:12.5px;color:var(--mut)">' +
          dv(u) + " · " + x.derniere + " " + venue(u) + "</span></div>";
      }).join("") + attente.map(function (v) {
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-weight:600">' + esc(v.username) +
          '</span><span style="font-size:13px;color:var(--ink2)">' + (x.roleL[v.role] || esc(v.role)) + x.parInvitation + " · " + x.aucune + '</span><span style="display:flex;gap:10px;align-items:center;font-size:12.5px;color:var(--mut)">' +
          '<span style="font-size:13px;color:var(--mut)">—</span> · ' + envoyee(v) + "</span></div>";
      }).join("");
    } else {
      corps = '<div class="tbl personnes-comptes"><table style="min-width:700px"><thead><tr><th>' + x.personne + "</th><th>" + x.role + "</th><th>" + x.bases + "</th><th>" + x.dv + "</th><th>" + x.derniere +
        "</th><th></th></tr></thead><tbody>" + us.map(function (u) {
          return '<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:var(--ink);font-weight:500">' + esc(u.username) + '</span><span style="font-size:12.5px;color:var(--mut)">' +
            esc(u.email || "—") + "</span></div></td><td>" + role(u) + "</td><td>" + basesDe(d, u, x) + "</td><td>" + dv(u) + '</td><td class="m" title="' + esc(x.venueAide) + '">' + venue(u) + "</td><td>" +
            (admin(d) ? S.boutonIcone(esc(x.modifier(u.username)), "reglages", "modifier", u) : "") + "</td></tr>";
        }).join("") + attente.map(function (v) {
          return '<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:var(--ink);font-weight:500">' + esc(v.username) + '</span><span style="font-size:12.5px;color:var(--mut)">' +
            x.lienUnique + "</span></div></td><td>" + (x.roleL[v.role] || esc(v.role)) + x.parInvitation + "</td><td>" + x.aucune + '</td><td><span style="font-size:13px;color:var(--mut)">—</span></td><td class="m">' +
            envoyee(v) + "</td><td>" + S.boutonIcone(esc(x.gererInv(v.username)), "reglages", "revoquer", v) + "</td></tr>";
        }).join("") + "</tbody></table></div>";
    }
    // Rappel : premier compte actif qui peut régler quelque chose sans double vérification.
    var r = us.filter(function (u) { return !u.totp && !u.disabled && u.role !== "viewer" && (!d.me || u.id !== d.me.id); })[0];
    if (r && admin(d)) {
      var droits = d.bases && d.bases[r.id], bs = droits ? droits.items : [];
      var quoi = r.role !== "owner" ? x.reglerTout : droits && droits.total > TAILLE_PAGE ? x.reglerNombre(droits.total) :
        bs.length > 1 ? x.reglerN(bs.join(", ")) : bs.length ? x.regler1(bs[0]) : null;
      if (quoi) {
        corps += '<div style="margin-top:14px;padding:12px 14px;border-radius:12px;' + (dvDemandee(d) ? "border:1px solid color-mix(in srgb,var(--warn) 45%,transparent);background:color-mix(in srgb,var(--warn) 8%,transparent)" : "border:1px solid var(--line);background:var(--p2)") +
          ';font-size:13.5px;line-height:1.5;color:var(--ink2)" class="rappel-dv' + (dvDemandee(d) ? " hw" : "") + '"><div style="display:flex;align-items:center;gap:10px 16px;flex-wrap:wrap"><span style="flex:1 1 300px"><b style="color:var(--ink)">' +
          esc(r.username) + "</b>" + esc(x.rappel(r.username, quoi)) + "</span>" + S.bouton(x.rappeler, { act: "rappeler", donnee: r }) + "</div></div>";
      }
    }
    return '<section class="p c8">' + S.tete("personne", x.personnes, x.nComptes(us.length) + (attente.length ? x.nInvitations(attente.length) : "")) + corps + S.annonce("personnes") + "</section>";
  }
  // Invitations de comptes (hub C) : lien à usage unique, jeton jamais gardé en clair. Celles en
  // attente sont des lignes du tableau des personnes ; ce panneau (partie ajoutée) dit la règle et
  // garde les invitations finies (utilisées, révoquées, expirées) jusqu'à leur effacement.
  function invitations(d, lg, x) {
    var esc = Vigie.esc, iv = d.invitations;
    if (!iv || !admin(d)) { return ""; }
    var l = (iv.items || []).filter(function (v) { return v.state !== "pending"; });
    var c = '<p style="margin:0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + esc(x.invitationsAide(iv.kept_days_after_end)) + "</p>";
    if (!l.length) { return S.panneau("", "personne", x.invitations, "", c + '<p style="margin:12px 0 0;font-size:13.5px;color:var(--mut)">' + x.aucuneFinie + "</p>"); }
    c += l.map(function (v) {
      var niv = v.state === "pending" ? "info" : v.state === "used" ? "ok" : "mut";
      var quand = v.state === "pending" ? x.expire(S.dateHeure(v.expires_at, lg)) : x.finie(S.dateHeure(v.ended_at, lg));
      return '<div style="display:flex;gap:8px 12px;align-items:center;flex-wrap:wrap;padding:10px 0;border-top:1px solid var(--line)"><span style="font-weight:500;min-width:0;overflow-wrap:anywhere">' + esc(v.username) +
        '</span><span style="font-size:13px;color:var(--ink2)">' + (x.roleL[v.role] || esc(v.role)) + "</span>" + S.etat(niv, x.etatsInv[v.state] || esc(v.state)) +
        '<span style="font-size:12.5px;color:var(--mut);flex:1 1 180px">' + esc(quand) + "</span></div>";
    }).join("");
    return S.panneau("", "personne", x.invitations, S.nb(l.length, lg), c);
  }
  function listeSessions(d) {
    var ss = d.sessions && d.sessions.sessions;
    return Array.isArray(ss) && ss.every(function (s) {
      return s && typeof s.current === "boolean" && (typeof s.id === "string" && s.id.length > 0 || Number.isSafeInteger(s.id));
    }) ? ss : null;
  }
  // « Déconnecter les autres appareils » : grisé avec sa raison quand il n'y en a pas (ou liste non lue).
  function autresAppareils(d, x, avant) {
    var liste = listeSessions(d), raison = !liste ? x.listeIndisponible : liste.some(function (s) { return !s.current; }) ? "" : x.aucunAutre;
    return S.rangee((avant || "") + S.bouton(x.deconnecterAutres, { act: "autres", attrs: raison ? ' disabled aria-describedby="cpt-autres-etat"' : "" })) +
      (raison ? '<p id="cpt-autres-etat" style="color:var(--mut);font-size:14px">' + raison + "</p>" : "");
  }
  function votre(d, lg, x) {
    var esc = Vigie.esc, t = d.totp || {}, liste = listeSessions(d), ss = liste || [];
    var genres = [];
    ss.forEach(function (s) { var g = genre(s.user_agent); if (genres.indexOf(g) < 0) { genres.push(g); } });
    genres.sort();
    var c = S.cle(x.dv, t.enabled ? x.activee : x.nonActivee, t.enabled ? "var(--okt)" : dvDemandee(d) ? "var(--warnt)" : "var(--ink2)") +
      S.cle(x.codes, t.enabled ? x.codesN(t.recovery_left || 0) : "—") +
      S.cle(x.appareils, !liste ? "—" : ss.length + (genres.length ? " · " + genres.map(function (g) { return x[g]; }).join(", ") : ""));
    return '<section class="p c4">' + S.tete("oeil", x.votre, d.me ? esc(d.me.username) : "") + c +
      autresAppareils(d, x, S.bouton(x.changerMdp, { act: "mdp" })) + S.annonce("votre") + "</section>";
  }
  // Onglet « Appareils connectés » : mêmes colonnes et même mise en page étroite que « Mon compte ».
  function appareils(d, lg, x) {
    var esc = Vigie.esc, liste = listeSessions(d);
    var c = '<p style="margin:0 0 14px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.appareilsAide + "</p>";
    if (liste && liste.length) {
      c += '<div class="tbl appareils-compte"><table style="min-width:640px"><thead><tr><th>' + x.appareil + "</th><th>" + x.adresse + "</th><th>" + x.ouverte + "</th><th>" + x.activite + "</th><th></th></tr></thead><tbody>" +
        liste.map(function (s) {
          var nom = x[genre(s.user_agent)];
          return '<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:var(--ink);font-weight:500" title="' + esc(s.user_agent || "") + '">' + nom + "</span>" +
            (s.current ? '<span style="font-size:12.5px;color:var(--mut)">' + x.cetAppareil + "</span>" : "") + '</div></td><td class="m" data-libelle="' + x.adresse + '">' + esc(s.ip || "—") +
            '</td><td class="m" data-libelle="' + x.ouverte + '">' + (s.created_at ? esc(S.dateHeure(s.created_at, lg)) : "—") + '</td><td class="m" data-libelle="' + x.activite + '">' + (s.last_seen ? esc(S.quand(s.last_seen, lg)) : "—") +
            "</td><td>" + (s.current ? "" : S.boutonIcone(esc(x.deconnecterN(nom, s.ip)), "croix", "deconnecter", s)) + "</td></tr>";
        }).join("") + "</tbody></table></div>";
    }
    return '<section class="p c12" id="cpt-appareils">' + S.tete("oeil", x.appareils, liste ? S.nb(liste.length, lg) : "") + c + autresAppareils(d, x) + S.annonce("appareils") + "</section>";
  }
  // Téléphone : pas de bouton dans les fiches des personnes ; un compte (ou une
  // invitation en attente) se choisit ici pour le modifier (partie ajoutée).
  function modifierTel(d, lg, x) {
    if (!telephone() || !admin(d) || !d.users) { return ""; }
    var esc = Vigie.esc;
    var bs = (d.users || []).map(function (u) { return S.bouton(esc(x.modifier(u.username)), { act: "modifier", donnee: u }); }).concat(((d.invitations && d.invitations.items) || []).filter(function (v) {
      return v.state === "pending";
    }).map(function (v) { return S.bouton(esc(x.gererInv(v.username)), { act: "revoquer", donnee: v }); }));
    return S.panneau("", "reglages", x.modifierT, "", S.rangee(bs.join("")));
  }
  // Double vérification et notifications (ajout) : partie ajoutée.
  function votreAjouts(d, lg, x) {
    var b = (d.totp && d.totp.available ? S.bouton(x.gererDv, { act: "dv" }) : "") + (d.canaux ? S.bouton(x.notifs, { act: "notifs" }) : "");
    // Page « Mon compte » (compte.html), quand elle est intégrée au hub : lien simple (pas « a.va »,
    // que la page relie à « Réessayer »).
    var lien = Vigie.faite("compte.html") ? '<p style="margin:12px 0 0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.monCompteX + ' <a href="compte.html" style="color:var(--ink);font-weight:600">' +
      x.monCompte + "</a></p>" : "";
    return b || lien ? S.panneau(admin(d) ? "" : "c8", "oeil", x.securiteT, "", '<p style="margin:0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.securiteX + "</p>" + (b ? S.rangee(b) : "") + lien) : "";
  }
  function permet(d, lg, x) {
    var esc = Vigie.esc, rs = (d.roles && d.roles.rights) || [];
    var cel = function (v) {
      if (v === "all") { return '<td style="text-align:center"><span role="img" aria-label="' + x.oui + '" style="color:var(--okt);display:inline-flex">' + S.ico("ok", 16, "var(--ok)", 2.4) + "</span></td>"; }
      if (v === "own") { return '<td style="text-align:center"><span style="font-size:12px;color:var(--ink2)">' + x.sesBases + "</span></td>"; }
      return '<td style="text-align:center"><span role="img" aria-label="' + x.non + '" style="color:var(--mut);display:inline-flex">' + S.ico("croix", 15, "var(--mut)", 2) + "</span></td>";
    };
    if (!rs.length) { return S.vide(lg, "c12", "reglages", x.permet, "inconnu", x.rolesInconnus); }
    return '<section class="p c12">' + S.tete("reglages", x.permet) + '<div class="tbl droits-roles"><table><thead><tr><th>' + x.droit + "</th>" +
      ROLES.map(function (r) { return '<th style="text-align:center">' + x.roleL[r] + "</th>"; }).join("") + "</tr></thead><tbody>" +
      rs.map(function (r) {
        return "<tr><td>" + esc(lg === "en" && r.label_en ? r.label_en : r.label) + "</td>" + ROLES.map(function (k) { return cel(r[k]); }).join("") + "</tr>";
      }).join("") + "</tbody></table></div></section>";
  }
  function comptesIa(d, lg, x) {
    var esc = Vigie.esc, ag = ((d.agents && d.agents.agents) || []).filter(function (a) { return !a.revoked_at_utc; });
    var pr = (d.propositions && d.propositions.proposals) || [];
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.iaTexte + "</p>";
    ag.forEach(function (a) { c += S.cle(esc(a.name), esc(x.cle(a.id))) + S.cle(x.droits, x.droitsIa); });
    // Un opérateur relit les propositions ; la liste des comptes IA est réservée à l'administrateur.
    if (!ag.length && admin(d)) { c += S.cle(x.ia, d.agents ? x.aucunIa : x.iaInconnus, "var(--mut)"); }
    pr.forEach(function (p) {
      var t = Date.parse(p.created_at_utc);
      c += '<div style="display:flex;gap:10px 12px;align-items:center;flex-wrap:wrap;padding:12px 0;border-top:1px solid var(--line)"><div style="flex:1 1 220px;min-width:0;display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">' +
        esc(p.title) + '</span><span style="font-size:12.5px;color:var(--mut)">' + esc(p.rationale) + (isFinite(t) ? " · " + esc(x.proposeA(S.hm(new Date(t)))) : "") + "</span></div>" +
        (d.me && (d.me.role === "admin" || d.me.role === "operator") ? '<div style="display:flex;gap:8px">' + S.bouton(x.refuser, { act: "refuser", donnee: p }) + S.bouton(x.accepter, { icone: "ok", act: "accepter", donnee: p }) + "</div>" : "") + "</div>";
    });
    return '<section class="p ' + (d.agents && admin(d) ? "c7" : "c12") + '">' + S.tete("puce", x.ia, d.propositions ? x.aRelire(pr.length) : x.propositionsInconnues) + c + S.annonce("ia") + "</section>";
  }
  // Création et révocation des comptes IA (ajout) : partie ajoutée.
  function iaAjouts(d, lg, x) {
    if (!d.agents || !admin(d)) { return ""; }
    var ag = ((d.agents && d.agents.agents) || []).filter(function (a) { return !a.revoked_at_utc; });
    return S.panneau("c5", "puce", x.iaGerer, "", '<p style="margin:0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.iaGererX + "</p>" +
      S.rangee(S.bouton(x.nouveauIa, { icone: "plus", act: "nouveauIa" }) + (ag.length ? S.bouton(x.revoquerIa, { act: "revoquerIa" }) : "")));
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    var pr = ((d.propositions && d.propositions.proposals) || []).length;
    // Liens (Entrée au clavier, « Retour » du navigateur, ouverture à part) : même modèle que les onglets du caster.
    var cur = onglet(d), lien = function (k) {
      var on = k === cur;
      return '<a href="#' + k + '"' + (on ? ' aria-current="page"' : "") + ' style="' + LIEN + (on ? "font-weight:600;color:var(--ink);border-bottom:2px solid var(--ink)" : "font-weight:500;color:var(--mut);border-bottom:2px solid transparent") + '">' +
        (k === "personnes" && !admin(d) ? x.votre : x[k]) +
        (k === "ia" && pr ? '<span style="font:600 11.5px ' + "'IBM Plex Mono',ui-monospace,monospace;padding:1px 7px;border-radius:9px;background:var(--warn);color:var(--onacc)\">" + pr + "</span>" : "") + "</a>";
    };
    var bilan = "";
    if (admin(d) && d.users) {
      var actifs = d.users.filter(function (u) { return !u.disabled; }).length;
      var invites = d.invitations && (d.invitations.items || []).filter(function (u) { return u.state === "pending"; }).length;
      bilan = S.bilanPage(x.nComptes(actifs) + (lg === "en" ? " enabled" : actifs > 1 ? " actifs" : " actif") +
        (invites ? x.nInvitations(invites) + " " + x.etatsInv.pending : ""), invites ? "warn" : "");
    }
    return S.enTete(x.titre, x.desc, admin(d) ? S.bouton(x.inviter, { plein: true, icone: "plus", act: "inviter" }) : "") +
      bilan + '<nav class="sections-comptes" aria-label="' + x.parties + '" style="display:flex;gap:4px;flex-wrap:wrap;border-bottom:1px solid var(--line)">' + ongletsDe(d).map(lien).join("") + "</nav>" +
      '<div class="g">' + vue(cur, d, lg, x) + "</div>";
  }
  // Contenu de l'onglet choisi. Personnes (administrateur) : deux colonnes qui se remplissent chacune de
  // haut en bas, sans vide sous une liste courte.
  function vue(cur, d, lg, x) {
    if (cur === "roles") { return permet(d, lg, x); }
    if (cur === "ia") { return comptesIa(d, lg, x) + iaAjouts(d, lg, x); }
    if (cur === "appareils") { return appareils(d, lg, x); }
    if (!admin(d)) { return votre(d, lg, x) + votreAjouts(d, lg, x); }
    return '<div class="c8 pile">' + (d.users ? personnes(d, lg, x) : S.vide(lg, "", "personne", x.personnes, "inconnu", x.personnesInconnu)) + modifierTel(d, lg, x) + invitations(d, lg, x) +
      '</div><div class="c4 pile">' + votre(d, lg, x) + votreAjouts(d, lg, x) + "</div>";
  }

  var ouverte = false;
  function charger(api) {
    var L = function (c) { return S.lire(api, c); };
    return api("/api/v1/me").then(function (me) {
      var staff = me.role === "admin" || me.role === "operator";
      return Promise.all([me.role === "admin" ? L("/api/v1/users") : null, L("/api/v1/roles"), L("/api/v1/auth/totp"),
        L("/api/v1/me/sessions"), me.role === "admin" ? L("/api/v1/agents") : null, staff ? L("/api/v1/agent/proposals?status=pending") : null, L("/api/v1/me/channels"),
        me.role === "admin" ? L("/api/v1/account-invitations") : null, me.role === "admin" ? L("/api/v1/users/last-seen") : null]).then(function (r) {
        var d = { me: me, users: r[0], roles: r[1], totp: r[2], sessions: r[3], agents: r[4], propositions: r[5], canaux: r[6], invitations: r[7], venues: r[8] };
        if (!admin(d) || !(d.users || []).some(function (u) { return u.role === "owner"; })) { return d; }
        // À l’ouverture, montrer les personnes tout de suite. Les relectures périodiques
        // incluent ensuite les droits dans la comparaison de la coquille.
        if (!ouverte) { d.attente = lireProprietaires(d.users); return d; }
        return lireProprietaires(d.users).then(function (bases) { d.bases = bases; return d; });
      });
    });
  }

  // Appel sans la règle « 401 = session finie » de la coquille (mot de passe actuel refusé). Écriture
  // déclarée à la coquille (Vigie.ecriture) : les relectures parties avant elle sont ignorées.
  function appel(methode, chemin, corps) {
    var faire = function () {
      return fetch(chemin, { method: methode, credentials: "same-origin", cache: "no-store", headers: { "content-type": "application/json", accept: "application/json" }, body: corps ? JSON.stringify(corps) : undefined })
        .then(function (r) { return r.text().then(function (t) { var j = null; try { j = t ? JSON.parse(t) : null; } catch (e) { j = null; } return { s: r.status, j: j }; }); });
    };
    return methode === "GET" ? faire() : Vigie.ecriture(faire);
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api, esc = Vigie.esc;
    rendreLa = outils.rendre;
    S.suivre(main, outils);
    brancherProprietaires(main, d, x);
    ouverte = true;
    if (d.attente) {
      d.attente.then(function (bases) { d.bases = bases; outils.rendre(); });
      delete d.attente;
    }
    var apres = function (cle, sorte, texte) { S.annoncer(cle, sorte, texte); return outils.rafraichir(); };
    var lire = function (v, id) { var el = v.querySelector("#" + id); return el ? el.value : ""; };
    var secret = function (titre, lignes, txt) {
      S.dialogue(esc(titre), lignes.map(function (l) { return S.cle(esc(l[0]), esc(l[1])); }).join("") + "<p>" + esc(txt) + "</p>", [[x.fermer, { plein: true }, null]]);
    };
    var choixRoles = ROLES.map(function (r) { return [r, x.roleL[r]]; });
    var actions = {
      reessayer: function () { outils.rafraichir(); },
      inviter: function (b) {
        S.dialogue(x.inviter, '<div class="fg" style="margin-top:14px">' + S.champ("cpt-id", x.identifiant, "", { attrs: ' autocomplete="off"' }) +
          S.champ("cpt-role", x.role, "viewer", { choix: choixRoles, valeurs: true }) + S.champ("cpt-mail", x.courriel, "", { attrs: ' type="email" autocomplete="off"' }) +
          S.champ("cpt-mdp", x.mdpVide, "", { attrs: ' type="password" autocomplete="new-password"' }) +
          (d.invitations ? S.champ("cpt-jours", x.jours, String(d.invitations.days_default || 7), { attrs: ' inputmode="numeric"', aide: x.lienAide }) : "") + "</div>",
        [[x.annuler, null, null]].concat(d.invitations ? [[x.lien, { icone: "lien" }, function (v) {
          var nom = lire(v, "cpt-id").trim(), j = Number(lire(v, "cpt-jours"));
          if (!nom) { return Promise.reject(new Error(x.identifiantRequis)); }
          if (!Number.isInteger(j) || j < 1 || j > 30) { return Promise.reject(new Error(x.joursFaux)); }
          return api("/api/v1/account-invitations", { methode: "POST", corps: { username: nom, role: lire(v, "cpt-role"), days: j } }).then(function (r) {
            S.fermer(); outils.rafraichir();
            secret(x.lienTitre(nom), [[x.lienL, location.origin + r.path], [x.valable, S.dateHeure(r.invitation && r.invitation.expires_at, lg)]], x.lienTxt);
            return false;
          });
        }]] : []).concat([[x.creer, { plein: true, icone: "plus" }, function (v) {
          var corps = { username: lire(v, "cpt-id").trim(), role: lire(v, "cpt-role") };
          if (!corps.username) { return Promise.reject(new Error(x.identifiantRequis)); }
          if (lire(v, "cpt-mail").trim()) { corps.email = lire(v, "cpt-mail").trim(); }
          var m = lire(v, "cpt-mdp");
          if (m) { if (m.length < 10) { return Promise.reject(new Error(x.dixCar)); } corps.password = m; }
          return api("/api/v1/users", { methode: "POST", corps: corps }).then(function (r) {
            S.fermer(); outils.rafraichir();
            secret(x.cree(r.username), [[x.identifiant, r.username], [lg === "en" ? "Password" : "Mot de passe", r.password || m]], x.secretTxt);
            return false;
          });
        }]]), b);
      },
      revoquer: function (b, v) {
        S.confirmer(esc(x.revoquerN(v.username)), x.revoquerTxt, x.revoquer, { danger: true }, function () {
          return api("/api/v1/account-invitations/" + encodeURIComponent(v.id) + "/revoke", { methode: "POST" }).then(function () { apres("personnes", "ok", x.revoqueeOk); });
        }, b);
      },
      modifier: function (b, u) {
        var soi = d.me && u.id === d.me.id;
        var corps = '<div class="fg" style="margin-top:14px">' + S.champ("cpt-mail", x.courriel, u.email || "", { attrs: ' type="email" autocomplete="off"' }) +
          (soi ? "" : S.champ("cpt-role", x.role, u.role, { choix: choixRoles, valeurs: true }) + S.champ("cpt-etat", x.etat, u.disabled ? "off" : "on", { choix: [["on", x.actif], ["off", x.desactiveL]], valeurs: true })) +
          S.champ("cpt-mdp", x.nouveauMdp, "", { attrs: ' type="password" autocomplete="new-password"' }) + "</div>";
        var boutons = [[x.annuler, null, null]];
        if (!soi && u.totp) {
          boutons.push([x.retirerDv, null, function () {
            S.confirmer(x.retirerDvQ, x.retirerDvTxt, x.retirerDv, { danger: true }, function () {
              return api("/api/v1/users/" + u.id + "/totp/reset", { methode: "POST" }).then(function () { apres("personnes", "ok", x.dvRetiree); });
            }, b);
            return false;
          }]);
        }
        if (!soi) {
          boutons.push([x.supprimer, null, function () {
            S.confirmer(esc(x.supprimeQ(u.username)), x.supprimeTxt, x.supprimer, { danger: true }, function () {
              return api("/api/v1/users/" + u.id, { methode: "DELETE" }).then(function () { apres("personnes", "ok", x.supprime); });
            }, b);
            return false;
          }]);
        }
        boutons.push([x.enregistrer, { plein: true, icone: "ok" }, function (v) {
          var p = {};
          if (lire(v, "cpt-mail") !== (u.email || "")) { p.email = lire(v, "cpt-mail"); }
          if (!soi && lire(v, "cpt-role") !== u.role) { p.role = lire(v, "cpt-role"); }
          if (!soi && (lire(v, "cpt-etat") === "off") !== !!u.disabled) { p.disabled = lire(v, "cpt-etat") === "off"; }
          var m = lire(v, "cpt-mdp");
          if (m) { if (m.length < 10) { return Promise.reject(new Error(x.dixCar)); } p.password = m; }
          if (!Object.keys(p).length) { return true; }
          return api("/api/v1/users/" + u.id, { methode: "PATCH", corps: p }).then(function () { apres("personnes", "ok", x.modifie); });
        }]);
        S.dialogue(esc(x.modifier(u.username)), corps, boutons, b);
      },
      rappeler: function (b, u) {
        b.disabled = true;
        api("/api/v1/users/" + u.id + "/remind", { methode: "POST" }).then(function () { apres("personnes", "ok", x.rappelFait(u.username)); },
          function (e) { S.annoncer("personnes", "err", e.message); outils.rendre(); });
      },
      mdp: function (b) {
        S.dialogue(x.changerMdp, '<div class="fg" style="margin-top:14px">' + S.champ("mdp-actuel", x.mdpActuel, "", { attrs: ' type="password" autocomplete="current-password"' }) +
          S.champ("mdp-nouveau", x.mdpNouveau, "", { attrs: ' type="password" autocomplete="new-password"', aide: x.dixCar }) +
          S.champ("mdp-confirm", x.mdpConfirm, "", { attrs: ' type="password" autocomplete="new-password"' }) + "</div>",
        [[x.annuler, null, null], [x.changerMdp, { plein: true }, function (v) {
          var n = lire(v, "mdp-nouveau");
          if (n.length < 10) { return Promise.reject(new Error(x.dixCar)); }
          if (n !== lire(v, "mdp-confirm")) { return Promise.reject(new Error(x.mdpDiff)); }
          return appel("POST", "/api/v1/me/password", { current: lire(v, "mdp-actuel"), "new": n }).then(function (r) {
            // Le hub répond 400 « mot de passe actuel incorrect » (texte en français seulement).
            if (r.s === 401 || (r.s === 400 && r.j && /actuel/.test(r.j.error || ""))) { throw new Error(x.mdpFaux); }
            if (r.s >= 400) { throw new Error((r.j && r.j.error) || "HTTP " + r.s); }
            apres("votre", "ok", x.mdpChange);
          });
        }]], b);
      },
      deconnecter: function (b, s) {
        b.disabled = true;
        api("/api/v1/me/sessions/" + encodeURIComponent(s.id), { methode: "DELETE" }).then(function () { apres("appareils", "ok", x.appareilDeconnecte); },
          function (e) { b.disabled = false; S.annoncer("appareils", "err", e.message); outils.rendre(); });
      },
      autres: function (b) {
        var cle = onglet(d) === "appareils" ? "appareils" : "votre";
        var autres = (listeSessions(d) || []).filter(function (s) { return !s.current; });
        if (!autres.length || b.disabled) { return; }
        b.disabled = true;
        // POST /me/sessions/revoke-all fermerait aussi cet appareil : on ferme les autres une à une.
        Promise.all(autres.map(function (s) { return api("/api/v1/me/sessions/" + encodeURIComponent(s.id), { methode: "DELETE" }); }))
          .then(function () { apres(cle, "ok", x.autresDeconnectes); },
          function (e) { b.disabled = false; S.annoncer(cle, "err", e.message); outils.rendre(); });
      },
      dv: function (b) {
        var t = d.totp || {};
        var codes = function (l) { secret(x.codesTitre, l.map(function (c, i) { return ["Code " + (i + 1), c]; }), x.codesTxt); };
        if (!t.enabled) {
          S.dialogue(x.dv, "<p>" + x.dvDesactivee + " " + (x.dvPolitique[t.policy] || x.dvPolitique.optional) + '</p><div class="fg" style="margin-top:14px">' +
            S.champ("dv-mdp", x.mdpActuel, "", { attrs: ' type="password" autocomplete="current-password"' }) + "</div>",
          [[x.annuler, null, null], [x.activer, { plein: true }, function (v) {
            return api("/api/v1/auth/totp/setup", { methode: "POST", corps: { password: lire(v, "dv-mdp") } }).then(function (r) {
              var w = S.dialogue(x.dv, '<div style="margin-top:12px;display:inline-block;padding:6px;border-radius:8px;background:#fff" data-qr></div><p>' + x.scanner + "<span style=\"font-family:" + S.MONO + ';word-break:break-all;user-select:all">' + esc(r.secret) + '</span></p><div class="fg" style="margin-top:14px">' +
                S.champ("dv-code", x.premierCode, "", { attrs: ' inputmode="numeric" autocomplete="one-time-code" maxlength="6"' }) + "</div>",
              [[x.annuler, null, null], [x.activer, { plein: true }, function (w2) {
                return api("/api/v1/auth/totp/enable", { methode: "POST", corps: { code: lire(w2, "dv-code").trim() } }).then(function (e) {
                  S.fermer(); outils.rafraichir(); codes(e.recovery_codes || []); return false;
                });
              }]], b);
              // Code QR en SVG écrit par le hub (aucun texte venu d'une personne).
              if (w) { w.querySelector("[data-qr]").innerHTML = r.qr_svg; }
              return false;
            });
          }]], b);
          return;
        }
        S.dialogue(x.dv, "<p>" + (x.dvPolitique[t.policy] || x.dvPolitique.optional) + '</p><div class="fg" style="margin-top:14px">' +
          S.champ("dv-mdp", x.mdpActuel, "", { attrs: ' type="password" autocomplete="current-password"' }) + S.champ("dv-code", x.code, "", { attrs: ' autocomplete="one-time-code" maxlength="11"' }) + "</div>",
        [[x.annuler, null, null], [x.desactiver, { danger: true }, function (v) {
          return api("/api/v1/auth/totp/disable", { methode: "POST", corps: { password: lire(v, "dv-mdp"), code: lire(v, "dv-code").trim() } }).then(function () { apres("votre", "ok", x.dvOff); });
        }], [x.nouveauxCodes, { plein: true }, function (v) {
          return api("/api/v1/auth/totp/recovery", { methode: "POST", corps: { password: lire(v, "dv-mdp"), code: lire(v, "dv-code").trim() } }).then(function (r) {
            S.fermer(); outils.rafraichir(); codes(r.recovery_codes || []); return false;
          });
        }]], b);
      },
      notifs: function (b) {
        // Changer le courriel du compte : le hub exige le mot de passe actuel (le courriel reçoit le
        // lien de « mot de passe oublié »). Le champ n'existe que tant que l'adresse saisie diffère
        // de celle du compte ; le mot de passe n'est gardé nulle part (il part avec la fenêtre).
        var c = d.canaux || {}, actuel = c.email || "";
        var champMdp = function (v) {
          var ic = v.querySelector("#nt-mail"), im = v.querySelector("#nt-mdp"), change = ic.value.trim() !== actuel;
          if (change && !im) {
            ic.closest(".fd").insertAdjacentHTML("afterend", S.champ("nt-mdp", x.mdpActuel, "", { attrs: ' type="password" autocomplete="current-password"', aide: x.notifsMdpAide }));
          } else if (!change && im) {
            im.closest(".fd").remove();
          }
          return v.querySelector("#nt-mdp");
        };
        var w = S.dialogue(x.notifsT, "<p>" + x.notifsTxt + '</p><div class="fg" style="margin-top:14px">' +
          S.champ("nt-mail", x.courriel, actuel, { attrs: ' type="email" autocomplete="email"', aide: c.email_available ? null : x.sansSmtp }) +
          S.champ("nt-tg", x.telegram, c.telegram_chat_id || "", { attrs: ' autocomplete="off" inputmode="numeric"', aide: c.telegram_available ? null : x.sansTelegram }) +
          S.champ("nt-wh", x.webhook, c.webhook_url || "", { attrs: ' type="url" autocomplete="off"' }) + "</div>",
        [[x.annuler, null, null], [x.enregistrer, { plein: true, icone: "ok" }, function (v) {
          var corps = { email: lire(v, "nt-mail").trim(), telegram_chat_id: lire(v, "nt-tg").trim(), webhook_url: lire(v, "nt-wh").trim() };
          var im = champMdp(v);
          if (im) {
            if (!im.value) { im.focus(); return Promise.reject(new Error(x.notifsMdpRequis)); }
            corps.current_password = im.value;
          }
          return api("/api/v1/me/channels", { methode: "PATCH", corps: corps }).then(function () { apres("votre", "ok", x.notifsOk); }, function (e) {
            if (im && e && /mot de passe incorrect/.test(e.message || "")) {
              im.value = "";
              im.focus();
              throw new Error(x.notifsMdpFaux);
            }
            if (!im || e instanceof Vigie.Muet) { throw e; }
            // Le hub peut avoir enregistré le courriel avant de refuser un autre champ (webhook) :
            // l'adresse du compte est relue, pour ne pas redemander le mot de passe.
            return api("/api/v1/me/channels").then(function (r) {
              if (r && v.isConnected) { actuel = r.email || ""; champMdp(v); }
            }, function () {}).then(function () { throw e; });
          });
        }]], b);
        if (w) { w.querySelector("#nt-mail").addEventListener("input", function () { champMdp(w); }); }
      },
      refuser: function (b, p) {
        b.disabled = true;
        api("/api/v1/agent/proposals/" + p.id + "/reject", { methode: "POST", corps: {} }).then(function () { apres("ia", "ok", x.decide); }, function (e) { S.annoncer("ia", "err", e.message); outils.rendre(); });
      },
      accepter: function (b, p) {
        b.disabled = true;
        api("/api/v1/agent/proposals/" + p.id + "/approve", { methode: "POST", corps: {} }).then(function () { apres("ia", "ok", x.decide); }, function (e) { S.annoncer("ia", "err", e.message); outils.rendre(); });
      },
      nouveauIa: function (b) {
        S.dialogue(x.nouveauIa, '<div class="fg" style="margin-top:14px">' + S.champ("ia-nom", x.nomIa, "", { attrs: ' autocomplete="off"' }) + S.champ("ia-missions", x.missions, "", {}) +
          S.champ("ia-jours", x.echeance, "90", { attrs: ' type="number" min="1" max="365"' }) + "</div>",
        [[x.annuler, null, null], [x.creer, { plein: true, icone: "plus" }, function (v) {
          return api("/api/v1/agents", { methode: "POST", corps: { name: lire(v, "ia-nom").trim(), missions: lire(v, "ia-missions"), expires_days: Number(lire(v, "ia-jours")) || 90 } }).then(function (r) {
            S.fermer(); outils.rafraichir(); secret(x.jetonIa(r.name), [["ai1", r.token]], x.jetonTxt); return false;
          });
        }]], b);
      },
      revoquerIa: function (b) {
        var ag = ((d.agents && d.agents.agents) || []).filter(function (a) { return !a.revoked_at_utc; });
        S.dialogue(x.revoquerIa.replace("…", ""), '<div class="fg" style="margin-top:14px">' + S.champ("ia-choix", x.choisir, ag[0] && ag[0].id, { choix: ag.map(function (a) { return [a.id, esc(a.name)]; }), valeurs: true }) + "</div>",
          [[x.annuler, null, null], [x.revoquer, { danger: true }, function (v) {
            return api("/api/v1/agents/" + encodeURIComponent(lire(v, "ia-choix")), { methode: "DELETE" }).then(function () { apres("ia", "ok", x.revoque); });
          }]], b);
      }
    };
    S.relier(main, actions);
  }

  // Sur téléphone, des fiches remplacent le tableau des personnes : on réécrit la page
  // quand la largeur passe d'un côté à l'autre.
  var largeur = null, rendreLa = null;
  window.addEventListener("resize", function () {
    var t = telephone();
    if (largeur !== null && t !== largeur && rendreLa) { largeur = t; rendreLa(); }
  });
  // Onglet choisi, « Retour » ou lien direct : l'adresse décide, le lien de l'onglet affiché prend le focus.
  window.addEventListener("hashchange", function () {
    var k = location.hash.slice(1);
    if (!rendreLa || (k && ONGLETS.indexOf(k) < 0)) { return; }
    S.fermer(true);
    rendreLa();
    var a = document.querySelector('[data-lang]:not([hidden]) main .sections-comptes a[aria-current="page"]');
    if (a) { a.focus({ preventScroll: true }); }
  });
  Vigie.page({ onglet: "serveur.html", sous: "comptes.html", titre: { fr: "Comptes et droits", en: "Accounts and rights" }, charger: charger, intervalle: 60000,
    contenu: function (lg, d) { largeur = telephone(); return contenu(lg, d); }, brancher: brancher });
})();
