// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Rovers › Appareils et applications. Données du hub :
//   GET/POST /api/v1/rover/devices, DELETE /api/v1/rover/devices/{id}   appareils reconnus (jeton rv1)
//   GET/POST /api/v1/rover-apps, DELETE /api/v1/rover-apps/{id}[?with_devices=true]
//                                                                       applications de flotte (opérateur)
//   POST /api/v1/rover-messages                                         message aux rovers (opérateur)
//   GET /api/v1/rover-messages/history, DELETE /api/v1/rover-messages/{id}
//                                    retrait d'un message (propre au hub C ; réglage éteint par défaut)
//   GET /api/v1/rover/devices/details, GET /api/v1/rover-apps/details,
//   PUT /api/v1/rover-apps/{id}/description   propriétaire, description (propres au
//                                    hub C ; absents du hub Rust : 404, colonnes simplement moins riches)
// Fonctions reprises (vue « rovers/appareils ») : message (gravité, cible :
// tous ou servis par des bases), applications (création avec jeton affiché une fois, révocation avec
// ou sans ses appareils), appareils (révocation). En plus : ajouter un appareil.
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc;
  var st = { message: null, role: "", appareils: [], apps: [], dernier: null, saisi: null, publie: null, publieApres: 0, lectures: 0 };

  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  function operateur() { return st.role === "admin" || st.role === "operator"; }
  function masque(pre, id) { return pre + ".••••" + esc(String(id || "").slice(-3)); }

  function charger(api) {
    var n = ++st.lectures; // numéro de cette lecture : celles commencées après un envoi le contiennent
    return lire(api, "/api/v1/me").then(function (me) {
      st.role = me && me.role ? me.role : "";
      var op = operateur();
      return Promise.all([lire(api, "/api/v1/rover/devices"), op ? lire(api, "/api/v1/rover-apps") : Promise.resolve(null),
        op ? lire(api, "/api/v1/rover-messages/history") : Promise.resolve(null), lire(api, "/api/v1/rover/devices/details"),
        op ? lire(api, "/api/v1/rover-apps/details") : Promise.resolve(null)]);
    }).then(function (r) {
      var devices = r[0] && Array.isArray(r[0].devices) ? r[0].devices : null, apps = r[1] && Array.isArray(r[1].apps) ? r[1].apps : null;
      var dd = {}, ad = {};
      (r[3] && Array.isArray(r[3].devices) ? r[3].devices : []).forEach(function (x) { dd[x.id] = x; });
      (r[4] && Array.isArray(r[4].apps) ? r[4].apps : []).forEach(function (x) { ad[x.id] = x; });
      (devices || []).forEach(function (x) { var e = dd[x.id]; if (e) { x.owner = e.owner; } });
      (apps || []).forEach(function (a) { var e = ad[a.id]; if (e && e.description) { a.description = e.description; } });
      return { devices: devices, erreurDevices: r[0] && r[0].erreur, apps: apps, histo: r[2] && !r[2].erreur ? r[2] : null, lecture: n };
    });
  }

  function contenu(lg, d) {
    var D = VR.bureau(), op = operateur(), plus = "";
    var head = VR.pageHead(L(lg, "Appareils et applications", "Devices and apps"),
      L(lg, "Les rovers reconnus par le hub et les applications de flotte. Chaque appareil a son propre identifiant NTRIP, révocable à tout moment.",
        "Rovers known to the hub and fleet apps. Each device has its own NTRIP credentials, revocable at any time."),
      st.role !== "viewer" ? VR.btn(L(lg, "Ajouter un appareil", "Add a device"), "plus", true, ' data-ap="ajouter"') : "");
    var noms = {};
    (d.apps || []).forEach(function (a) { noms[a.id] = a.name; });
    // Appareils reconnus.
    var cd;
    st.appareils = d.devices || [];
    if (!d.devices) { cd = VR.videInconnu(L(lg, "La liste des appareils n’a pas pu être lue.", "The device list could not be read."), lg); }
    else if (!d.devices.length) { cd = VR.videVide(L(lg, "Chaque appareil reconnu", "Each known device"), L(lg, "dès qu’un appareil sera ajouté, ici ou par une application de flotte", "as soon as a device is added, here or by a fleet app"), lg); }
    else {
      var rows = d.devices.map(function (x, i) {
        var proprio = x.app_id ? esc(noms[x.app_id] || L(lg, "application ", "app ") + x.app_id) : x.owner ? esc(x.owner) : L(lg, "compte du hub", "hub account");
        var etat = x.revoked_at_utc ? L(lg, "révoqué", "revoked") : VR.pill("ok", L(lg, "actif", "active") + (x.open_sessions > 0 ? " · " + x.open_sessions + " session" + (x.open_sessions > 1 ? "s" : "") : ""));
        var b = !x.revoked_at_utc && st.role !== "viewer" ? VR.btn(L(lg, "Révoquer", "Revoke"), null, false, ' data-ap="revoquer" data-i="' + i + '"') : "";
        var nom = esc(x.name || x.id), venue = x.last_used_at_utc ? VR.depuis(x.last_used_at_utc, lg) : L(lg, "jamais", "never");
        if (D) {
          return "<tr><td>" + nom + '</td><td class="m">' + masque("rv1", x.id) + "</td><td>" + proprio + '</td><td class="m">' + venue + "</td><td>" + etat + "</td><td>" + b + "</td></tr>";
        }
        // Téléphone : pas de bouton dans les lignes ; la révocation se choisit sous ses panneaux.
        return VR.prow(nom, etat, masque("rv1", x.id) + " · " + proprio + " · " + venue);
      });
      cd = D ? VR.tbl([L(lg, "Appareil", "Device"), L(lg, "Jeton", "Token"), L(lg, "Propriétaire", "Owner"), L(lg, "Dernière venue", "Last seen"), L(lg, "État", "Status"), ""], rows, 820) : rows.join("");
    }
    var actifs = (d.devices || []).filter(function (x) { return !x.revoked_at_utc; }).length;
    if (d.devices) {
      var pleine = (d.apps || []).find(function (a) {
        return !a.revoked_at_utc && a.max_devices > 0 && a.active_devices >= a.max_devices;
      });
      var bilan = L(lg, "Appareils actifs", "Active devices") + " · " + VR.nb(actifs, lg);
      if (pleine) { bilan += " · " + esc(pleine.name) + L(lg, " a atteint sa limite d’appareils.", " has reached its device limit."); }
      head += VR.bilan(bilan, pleine ? "warn" : actifs ? "ok" : "");
    }
    var corps = [VR.card("user", L(lg, "Appareils reconnus", "Recognised devices"), d.devices ? VR.nb(actifs, lg) : "", cd, "c12")];
    st.aRevoquer = (d.devices || []).map(function (x, i) { return [x, i]; }).filter(function (y) { return !y[0].revoked_at_utc; });
    if (!D && st.role !== "viewer" && st.aRevoquer.length) {
      plus += VR.card("stop", L(lg, "Révoquer un appareil", "Revoke a device"), "", '<div class="fg"><div style="display:flex;gap:10px;align-items:flex-end;flex-wrap:wrap"><div style="flex:1 1 260px;min-width:0">' +
        VR.champ("ap-dev", L(lg, "Appareil", "Device"), VR.choix("ap-dev", [L(lg, "Choisir un appareil…", "Choose a device…")].concat(st.aRevoquer.map(function (y) { return esc(y[0].name || y[0].id); })))) +
        "</div>" + VR.btn(L(lg, "Révoquer", "Revoke"), null, false, ' data-ap="revoquer-choisi"') + "</div></div>", "c12");
    }
    // Applications de flotte.
    var ca;
    st.apps = d.apps || [];
    if (!op) { ca = VR.vide("inconnu", L(lg, "Réservé aux opérateurs", "Operators only"), L(lg, "Les applications de flotte se voient avec un compte opérateur ou administrateur.", "Fleet apps are visible with an operator or administrator account."), null, lg); }
    else if (!d.apps) { ca = VR.videInconnu(L(lg, "La liste des applications n’a pas pu être lue.", "The app list could not be read."), lg); }
    else {
      ca = d.apps.length ? d.apps.map(function (a) {
        var nom = esc(a.name) + (a.description ? " · " + esc(a.description) : "");
        return VR.kv(nom, masque("ra1", a.id) + " · " + (a.revoked_at_utc ? L(lg, "révoquée", "revoked") : VR.nb(a.active_devices, lg) + " rovers · " + VR.nb(a.active_devices, lg) + "/" + VR.nb(a.max_devices, lg) + L(lg, " appareils · ", " devices · ") + VR.nb(a.quota_per_min, lg) + L(lg, " req./min", " req/min")));
      }).join("") : VR.videVide(L(lg, "Chaque application de flotte", "Each fleet app"), L(lg, "dès la première créée", "from the first one created"), lg);
      ca += VR.note(L(lg, "Une application de flotte voit seulement ses propres rovers.", "A fleet app only sees its own rovers."));
    }
    corps.push(VR.card("chip", L(lg, "Applications de flotte", "Fleet apps"), d.apps ? VR.nb(d.apps.length, lg) : "", ca, "c6"));
    // Message aux rovers.
    var cm;
    var actuel = d.histo && d.histo.enabled && Array.isArray(d.histo.messages) ? d.histo.messages.filter(function (m) { return !m.withdrawn_at_utc; })[0] : null;
    st.dernier = actuel || null;
    if (!op) { cm = VR.vide("inconnu", L(lg, "Réservé aux opérateurs", "Operators only"), L(lg, "Un message aux rovers s’envoie avec un compte opérateur ou administrateur.", "A message to rovers is sent with an operator or administrator account."), null, lg); }
    else {
      // Message tout juste publié : montré tant qu'aucun historique lu après l'envoi n'est arrivé (le
      // rendu qui suit la fermeture du résultat se fait avec les données d'avant l'envoi).
      if (st.publie !== null && d.histo && d.histo.enabled && d.lecture > st.publieApres) { st.publie = null; }
      var valeur = st.saisi !== null ? st.saisi : st.publie !== null ? st.publie : actuel ? actuel.message : "";
      cm = '<div class="fd"><label for="msgr">' + L(lg, "Message", "Message") + '</label><input id="msgr" value="' + esc(valeur) + '"></div>' +
        '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.btn(L(lg, "Publier le message", "Publish the message"), "check", true, ' data-ap="publier"') +
        VR.btn(L(lg, "Retirer", "Remove"), null, false, ' data-ap="retirer"') + "</div>";
    }
    corps.push(VR.card("bell", L(lg, "Message aux rovers", "Message to rovers"), L(lg, "affiché dans les applications compatibles", "shown in compatible apps"), cm, "c6"));
    // Gestion des applications (ajout) : sous ses panneaux.
    if (op && d.apps) {
      st.appsActives = d.apps.filter(function (a) { return !a.revoked_at_utc; });
      var g = d.apps.map(function (a) {
        return VR.kv(esc(a.name), a.revoked_at_utc ? L(lg, "révoquée ", "revoked ") + VR.quand(a.revoked_at_utc, lg) :
          VR.nb(a.active_devices, lg) + "/" + VR.nb(a.max_devices, lg) + L(lg, " appareils · ", " devices · ") + VR.nb(a.quota_per_min, lg) + L(lg, " req./min", " req/min"));
      }).join("");
      g += '<div class="fg" style="margin-top:14px">' + (st.appsActives.length ? '<div style="display:flex;gap:10px;align-items:flex-end;flex-wrap:wrap"><div style="flex:1 1 260px;min-width:0">' +
        VR.champ("ap-app", L(lg, "Décrire ou révoquer une application", "Describe or revoke an app"), VR.choix("ap-app", [L(lg, "Choisir une application…", "Choose an app…")].concat(st.appsActives.map(function (a) { return esc(a.name); })))) +
        "</div>" + VR.btn(L(lg, "Décrire", "Describe"), null, false, ' data-ap="app-decrire"') + VR.btn(L(lg, "Révoquer", "Revoke"), null, false, ' data-ap="app-revoquer"') + "</div>" : "") +
        "<div>" + VR.btn(L(lg, "Nouvelle application", "New app"), "plus", false, ' data-ap="app-nouvelle"') + "</div></div>";
      plus += VR.card("sliders", L(lg, "Gérer les applications de flotte", "Manage fleet apps"), "", g, "c12");
    }
    return head + VR.recent(st) + '<div class="g">' + corps.join("") + "</div>" + VR.ajouts(plus);
  }

  // ---- fenêtres
  function secret(titre, lignes, aide, lg) {
    VR.ouvrir('<h2 id="dlgT">' + titre + "</h2><p>" + aide + '</p><div class="fg" style="margin-top:14px">' + lignes.map(function (l, i) {
      return VR.champ("ap-s" + i, l[0], '<input id="ap-s' + i + '" readonly value="' + esc(l[1]) + '" style="font-family:\'IBM Plex Mono\',ui-monospace,monospace">');
    }).join("") + '</div><div class="pied">' + VR.btn(L(lg, "J’ai noté, fermer", "Noted, close"), null, true, " data-fermer") + "</div>", function (dlg) {
      dlg.querySelectorAll("input[readonly]").forEach(function (i) { i.addEventListener("focus", function () { i.select(); }); });
    });
  }
  function ajouter(o, lg) {
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Ajouter un appareil", "Add a device") + "</h2><p>" +
      L(lg, "Le hub crée un jeton d’appareil et un identifiant NTRIP propres à cet appareil. Ils ne s’affichent qu’une fois.", "The hub creates a device token and an NTRIP login for this device. They are shown only once.") +
      '</p><div class="fg" style="margin-top:14px">' + VR.champ("ap-nom", L(lg, "Nom de l’appareil", "Device name"), '<input id="ap-nom" maxlength="64" required>') +
      (st.role === "admin" ? VR.champ("ap-proprio", L(lg, "Propriétaire (compte du hub)", "Owner (hub account)"), '<input id="ap-proprio" maxlength="64" autocomplete="off" aria-describedby="ap-proprioh">',
        L(lg, "Laisser vide : l’appareil est à votre compte.", "Leave empty: the device belongs to your account.")) : "") +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Ajouter", "Add"), null, true, " data-ok") + "</div>", function (dlg) {
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var n = dlg.querySelector("#ap-nom").value.trim(), err = dlg.querySelector(".err"), bt = this;
        if (!n) { err.hidden = false; err.textContent = L(lg, "Nom requis.", "Name required."); return; }
        bt.disabled = true;
        var pr = dlg.querySelector("#ap-proprio"), corps = { name: n };
        if (pr && pr.value.trim()) { corps.owner = pr.value.trim(); }
        o.api("/api/v1/rover/devices", { methode: "POST", corps: corps }).then(function (r) {
          var nt = r.ntrip || {};
          secret(L(lg, "Appareil « ", "Device “") + esc(r.name) + L(lg, " » ajouté", "” added"), [[L(lg, "Jeton de l’appareil", "Device token"), r.token || ""],
            [L(lg, "Utilisateur NTRIP", "NTRIP user"), nt.user || ""], [L(lg, "Mot de passe NTRIP", "NTRIP password"), nt.password || ""]],
            L(lg, "Notez-les maintenant : le hub ne les garde pas et ne pourra plus les afficher.", "Write them down now: the hub does not keep them and cannot show them again."), lg);
          o.rafraichir();
        }, function (e) { bt.disabled = false; err.hidden = false; err.textContent = VR.erreur(e, lg); });
      });
    });
  }
  function nouvelleApp(o, lg) {
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Nouvelle application de flotte", "New fleet app") + "</h2><p>" +
      L(lg, "Le jeton d’application sert seulement à créer, lister et révoquer les appareils de l’application ; il ne lit aucune session.", "The app token only creates, lists and revokes the app’s devices; it reads no session.") +
      '</p><div class="fg" style="margin-top:14px">' + VR.champ("ap-anom", L(lg, "Nom", "Name"), '<input id="ap-anom" maxlength="64" required>') +
      VR.champ("ap-quota", L(lg, "Requêtes par minute (1 à 600)", "Requests per minute (1 to 600)"), '<input id="ap-quota" inputmode="numeric" value="60">') +
      VR.champ("ap-max", L(lg, "Appareils actifs au plus (1 à 10 000)", "Active devices at most (1 to 10,000)"), '<input id="ap-max" inputmode="numeric" value="500">') +
      VR.champ("ap-desc", L(lg, "Description (facultative, 120 caractères au plus)", "Description (optional, 120 characters at most)"), '<input id="ap-desc">') +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Créer", "Create"), null, true, " data-ok") + "</div>", function (dlg) {
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var n = dlg.querySelector("#ap-anom").value.trim(), q = parseInt(dlg.querySelector("#ap-quota").value, 10), m = parseInt(dlg.querySelector("#ap-max").value, 10);
        var err = dlg.querySelector(".err"), bt = this;
        var ds = dlg.querySelector("#ap-desc").value.trim();
        var faux = !n ? L(lg, "Nom requis.", "Name required.") : Array.from(ds).length > 120 ? L(lg, "Description de 120 caractères au plus.", "Description of 120 characters at most.") : !(q >= 1 && q <= 600) ? L(lg, "Quota de 1 à 600.", "Quota from 1 to 600.") : !(m >= 1 && m <= 10000) ? L(lg, "Appareils de 1 à 10 000.", "Devices from 1 to 10,000.") : "";
        if (faux) { err.hidden = false; err.textContent = faux; return; }
        bt.disabled = true;
        var corps = { name: n, quota_per_min: q, max_devices: m };
        if (ds) { corps.description = ds; }
        o.api("/api/v1/rover-apps", { methode: "POST", corps: corps }).then(function (r) {
          secret(L(lg, "Application « ", "App “") + esc(r.name) + L(lg, " » créée", "” created"), [[L(lg, "Jeton d’application", "App token"), r.token || ""]],
            L(lg, "À remettre au développeur par un canal sûr ; jamais dans une adresse web ni un dépôt. Il ne s’affichera plus.", "Give it to the developer through a safe channel; never in a web address or a repository. It will not be shown again."), lg);
          o.rafraichir();
        }, function (e) { bt.disabled = false; err.hidden = false; err.textContent = VR.erreur(e, lg); });
      });
    });
  }
  function decrire(o, lg, ap) {
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Description de « ", "Description of “") + esc(ap.name) + L(lg, " »", "”") + "</h2><p>" +
      L(lg, "Texte court montré aux opérateurs à côté du nom de l’application. Vide : la description est effacée.", "Short text shown to operators next to the app name. Empty: the description is cleared.") +
      '</p><div class="fg" style="margin-top:14px">' + VR.champ("ap-ddesc", L(lg, "Description (120 caractères au plus)", "Description (120 characters at most)"), '<input id="ap-ddesc" value="' + esc(ap.description || "") + '">') +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Enregistrer", "Save"), null, true, " data-ok") + "</div>", function (dlg) {
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var t = dlg.querySelector("#ap-ddesc").value.trim(), err = dlg.querySelector(".err"), bt = this;
        if (Array.from(t).length > 120) { err.hidden = false; err.textContent = L(lg, "Description de 120 caractères au plus.", "Description of 120 characters at most."); return; }
        bt.disabled = true;
        o.api("/api/v1/rover-apps/" + encodeURIComponent(ap.id) + "/description", { methode: "PUT", corps: { description: t || null } }).then(function () {
          VR.fermer();
          st.message = VR.msg("ok", t ? L(lg, "Description enregistrée.", "Description saved.") : L(lg, "Description effacée.", "Description cleared."));
          o.rafraichir();
        }, function (e) { bt.disabled = false; err.hidden = false; err.textContent = VR.erreur(e, lg); });
      });
    });
  }
  function publier(o, lg, texte) {
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Publier le message", "Publish the message") + "</h2><p>« " + esc(texte) + " »</p>" + '<div class="fg" style="margin-top:14px">' +
      VR.champ("ap-grav", L(lg, "Gravité", "Severity"), '<select id="ap-grav"><option>' + L(lg, "information", "information") + "</option><option>" + L(lg, "avertissement", "warning") + "</option><option>" + L(lg, "critique", "critical") + "</option></select>") +
      VR.champ("ap-cible", L(lg, "Destinataires", "Recipients"), '<select id="ap-cible"><option>' + L(lg, "tous les appareils reconnus", "all known devices") + "</option><option>" + L(lg, "les appareils servis par ces bases", "devices served by these bases") + "</option></select>") +
      VR.champ("ap-bases", L(lg, "Bases (séparées par des virgules)", "Bases (comma-separated)"), '<input id="ap-bases" aria-describedby="ap-basesh">', L(lg, "Pour « servis par ces bases » seulement. La position des rovers ne sert jamais à cibler.", "For “served by these bases” only. Rover positions are never used for targeting.")) +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Envoyer", "Send"), null, true, " data-ok") + "</div>", function (dlg) {
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var err = dlg.querySelector(".err"), bt = this;
        var corps = { message: texte, severity: ["info", "warning", "critical"][dlg.querySelector("#ap-grav").selectedIndex] };
        if (dlg.querySelector("#ap-cible").selectedIndex === 0) { corps.all = true; }
        else {
          corps.mountpoints = dlg.querySelector("#ap-bases").value.split(",").map(function (x) { return x.trim(); }).filter(Boolean);
          if (!corps.mountpoints.length) { err.hidden = false; err.textContent = L(lg, "Indiquez au moins une base.", "Give at least one base."); return; }
        }
        bt.disabled = true;
        o.api("/api/v1/rover-messages", { methode: "POST", corps: corps }).then(function (r) {
          st.saisi = null;
          st.publie = texte;
          st.publieApres = st.lectures;
          VR.ouvrir(VR.resultat(true, L(lg, "Message publié", "Message published"), L(lg, "Envoyé à ", "Sent to ") + VR.nb(r.sent_to || 0, lg) + L(lg, " appareil" + (r.sent_to > 1 ? "s" : ""), " device" + (r.sent_to === 1 ? "" : "s")) + ".", lg));
          o.rafraichir();
        }, function (e) { bt.disabled = false; err.hidden = false; err.textContent = VR.erreur(e, lg); });
      });
    });
  }

  function brancher(main, d, o) {
    VR.rattacher();
    VR.surFermeture(o.rendre);
    var lg = o.langue();
    var champ = main.querySelector("#msgr");
    if (champ) { champ.addEventListener("input", function () { st.saisi = champ.value; }); }
    VR.lier(main, "data-ap", function (a, i) {
      (function () {
        if (a === "ajouter") { ajouter(o, lg); }
        if (a === "app-nouvelle") { nouvelleApp(o, lg); }
        if (a === "revoquer-choisi") {
          var y = st.aRevoquer[main.querySelector("#ap-dev").selectedIndex - 1];
          if (!y) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord l’appareil à révoquer.", "Choose the device to revoke first.")); o.rendre(); return; }
          a = "revoquer"; i = y[1];
        }
        if (a === "revoquer") {
          var x = st.appareils[i];
          if (!x) { return; }
          VR.confirmer(L(lg, "Révoquer l’appareil « ", "Revoke the device “") + esc(x.name || x.id) + L(lg, " » ?", "”?"),
            L(lg, "Identifiant ", "Id ") + esc(x.id) + L(lg, ". Son jeton sera refusé et ses sessions par la passerelle fermées.", ". Its token will be refused and its gateway sessions closed."), L(lg, "Révoquer", "Revoke"), lg, true).then(function (ok) {
            if (!ok) { return; }
            o.api("/api/v1/rover/devices/" + encodeURIComponent(x.id), { methode: "DELETE" }).then(function () {
              st.message = VR.msg("ok", L(lg, "Appareil révoqué.", "Device revoked.")); o.rafraichir();
            }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
          });
        }
        if (a === "app-decrire") {
          var apd = st.appsActives[main.querySelector("#ap-app").selectedIndex - 1];
          if (!apd) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord l’application à décrire.", "Choose the app to describe first.")); o.rendre(); return; }
          decrire(o, lg, apd);
        }
        if (a === "app-revoquer") {
          var ap = st.appsActives[main.querySelector("#ap-app").selectedIndex - 1];
          if (!ap) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord l’application à révoquer.", "Choose the app to revoke first.")); o.rendre(); return; }
          VR.confirmer(L(lg, "Révoquer l’application « ", "Revoke the app “") + esc(ap.name) + L(lg, " » ?", "”?"), L(lg, "Son jeton sera refusé.", "Its token will be refused."), L(lg, "Révoquer", "Revoke"), lg, true).then(function (ok) {
            if (!ok) { return; }
            var n = Number(ap.active_devices) || 0;
            return (n > 0 ? VR.confirmer(L(lg, "Révoquer aussi ses appareils ?", "Also revoke its devices?"),
              L(lg, "Ses " + n + " appareil" + (n > 1 ? "s" : "") + " actif" + (n > 1 ? "s" : "") + " seront révoqués aussi (jeton perdu ou compromis).", "Its " + n + " active device" + (n > 1 ? "s" : "") + " will be revoked too (lost or compromised token)."),
              L(lg, "Révoquer les appareils", "Revoke the devices"), lg, true) : Promise.resolve(false)).then(function (avec) {
              return o.api("/api/v1/rover-apps/" + encodeURIComponent(ap.id) + (avec ? "?with_devices=true" : ""), { methode: "DELETE" }).then(function (r) {
                st.message = VR.msg("ok", L(lg, "Application révoquée", "App revoked") + (r && r.devices_revoked ? L(lg, ", et " + r.devices_revoked + " appareil(s)", ", and " + r.devices_revoked + " device(s)") : "") + ".");
                o.rafraichir();
              }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
            });
          });
        }
        if (a === "publier") {
          var t = (main.querySelector("#msgr") || {}).value || "";
          t = t.trim();
          if (!t) { st.message = VR.msg("warn", L(lg, "Écrivez d’abord le message.", "Write the message first.")); o.rendre(); return; }
          if (t.length > 500) { st.message = VR.msg("warn", L(lg, "Message trop long : 500 caractères au plus.", "Message too long: 500 characters at most.")); o.rendre(); return; }
          publier(o, lg, t);
        }
        if (a === "retirer") {
          if (!d.histo || !d.histo.enabled) {
            st.message = VR.msg("warn", L(lg, "Pour retirer un message, allumez d’abord « Retrait des messages aux rovers » (", "To withdraw a message, first turn on “Withdrawal of messages to rovers” (") +
              '<a href="' + VR.reglages() + '" style="color:var(--ink)">' + L(lg, "Système › Données", "System › Data") + "</a>" +
              L(lg, ") : le hub garde alors chaque message envoyé.", "): the hub then keeps each message sent."));
            o.rendre(); return;
          }
          var m = st.dernier;
          if (!m) { st.message = VR.msg("warn", L(lg, "Aucun message en cours à retirer.", "No current message to withdraw.")); o.rendre(); return; }
          VR.confirmer(L(lg, "Retirer le message ?", "Withdraw the message?"), "« " + esc(m.message) + " »", L(lg, "Retirer", "Withdraw"), lg, true).then(function (ok) {
            if (!ok) { return; }
            o.api("/api/v1/rover-messages/" + Number(m.id), { methode: "DELETE" }).then(function (r) {
              st.saisi = "";
              st.publie = null;
              st.message = VR.msg("ok", L(lg, "Message retiré", "Message withdrawn") + (r && typeof r.withdrawn_to === "number" ? L(lg, " (avis envoyé à " + r.withdrawn_to + " appareil(s))", " (notice sent to " + r.withdrawn_to + " device(s))") : "") + ".");
              o.rafraichir();
            }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
          });
        }
      })();
    });
  }

  Vigie.page({
    onglet: "rovers.html", sous: "appareils.html", titre: { fr: "Appareils et applications", en: "Devices and apps" }, intervalle: 30000,
    charger: VR.dernierSeul(charger), contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
