// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Bases › Decipede. Ordinateur : tableaux ; téléphone : lignes ; données du hub (routes déjà servies par
// le Rust et le C) :
//   GET  /api/v1/decipede/network        état du réseau (jamais le jeton), caster annoncé, manifeste (opérateur)
//   POST /api/v1/decipede/network        créer ou renouveler le jeton (administrateur) ; adresse montrée une fois
//   GET  /api/v1/decipede/seen           stations vues, non associées (opérateur)
//   DELETE /api/v1/decipede/seen/{id}    oublier une station vue (opérateur)
//   GET  /api/v1/bases?limit=2000        bases Decipede (decipede_id, decipede_served) et bases à associer
//   PATCH /api/v1/bases/{mp}             associer (decipede_id) ou dissocier (decipede_id vide)
// Fonctions reprises (vue « bases/decipede ») : jeton de réseau (adresse de
// configuration montrée une seule fois), associer, oublier, dissocier, lien vers la fiche de la base,
// manifeste de firmware publié ou absent. Relecture toutes les 20 s, comme avant.
// Sans champ « decipede » dans /api/v1/me, le hub ne propose pas cette configuration : la page le dit et
// montre comment brancher une Decipede en NTRIP ordinaire.
/* global Vigie, Systeme, VigieMenus */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc, MONO = S.MONO;
  var MQ = window.matchMedia("(max-width: 899.98px)");
  var rendreLa = null;
  MQ.addEventListener("change", function () { if (rendreLa) { rendreLa(); } });
  var choix = {};

  // Icônes des panneaux de base (generateur : réseau, œil, antenne).
  var IC = {
    reseau: '<circle cx="12" cy="12" r="3"/><circle cx="4.500" cy="5" r="1.800"/><circle cx="19.500" cy="5" r="1.800"/><circle cx="4.500" cy="19" r="1.800"/><circle cx="19.500" cy="19" r="1.800"/><path d="m6 6.300 3.700 3.500M18 6.300l-3.700 3.500M6 17.700l3.700-3.500M18 17.700l-3.700-3.500"/>',
    antenne: '<path d="M12 21V11"/><circle cx="12" cy="9" r="2"/><path d="M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13"/><path d="M8 21h8"/>'
  };
  function icone(nom) {
    return '<svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + IC[nom] + "</svg>";
  }
  function tete(ic, titre, droite) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' + ic +
      '</span><h2 style="margin:0;font-family:' + S.DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + titre + "</h2>" +
      (droite !== "" ? '<span style="margin-left:auto;font-family:' + MONO + ';font-size:12px;color:var(--mut);text-align:right">' + droite + "</span>" : "") + "</div>";
  }

  var T = {
    fr: {
      titre: "Decipede", desc: "Les stations Decipede : le hub leur sert leur configuration, reçoit leur télémétrie et publie leurs mises à jour.",
      renouveler: "Créer ou renouveler le jeton de réseau", reseau: "Réseau Decipede", jeton: "Jeton de réseau", caster: "Caster annoncé", ancien: "Ancien jeton",
      cree: function (c, r) { return "créé le " + c + (r ? ", renouvelé le " + r : ""); }, aucunJeton: "aucun : à créer",
      valable: function (h) { return "valable encore " + h + " h"; }, expire: "plus valable", aucun: "aucun",
      note: function (h) { return "Au renouvellement, l’ancien jeton reste valable " + h + " h ; la nouvelle adresse de configuration n’est affichée qu’une fois."; },
      vues: "Stations vues, non associées", idMat: "Identifiant matériel", premiere: "Première vue", derniere: "Dernière vue", adresse: "Adresse", tentatives: "Tentatives", associerA: "Associer à",
      baseAssocier: "Base à associer", associer: "Associer", aucuneBaseLibre: "aucune base locale libre",
      vueTel: function (q, ip, n) { return "vue " + q + " · " + ip + " · " + n + (n > 1 ? " tentatives" : " tentative"); },
      bases: "Bases Decipede", base: "Base", ident: "Identifiant", etat: "État", servie: "Dernière configuration servie", dissocier: "Dissocier",
      servieTxt: function (q, g, m) { return q + " · référence n° " + g + (m ? " · mode " + m : ""); }, jamais: "jamais servie",
      position: "Position", provisoire: "position provisoire", controlee: "position contrôlée",
      raisons: {
        no_reference: "La base est en relevé : le hub n’a pas encore de position.",
        not_checked: "La base est en relevé : sa position vient d’un relevé automatique, juste à quelques mètres. Adoptez une moyenne PPP ou un levé, ou saisissez une position connue.",
        antenna_height: "La base est en relevé : sa position est celle du repère au sol, et la hauteur d’antenne manque ou n’est pas sûre. Donnez la hauteur."
      },
      attente: "Pas encore reçu par la station : elle l’applique à sa prochaine demande de configuration.",
      etats: { validation: "en validation", active: "active", degraded: "dégradée", quarantine: "quarantaine", archived: "archivée" },
      aujourdhui: "aujourd’hui", hier: "hier",
      videVues: "Aucune station en attente. Une station Decipede qui se présente avec le bon jeton de réseau apparaît ici ; associez-la à une base.",
      videBases: "Aucune base Decipede. Associez une station vue à une base locale.",
      illisible: function (q) { return q + " n’ont pas pu être lues : la valeur n’est pas connue."; },
      reseauIllisible: "L’état du réseau Decipede n’a pas pu être lu.",
      reserve: "Réservé aux opérateurs et administrateurs", reserveX: "Les stations Decipede se voient avec un compte opérateur ou administrateur.",
      // dialogues et messages
      dlgRenouveler: "Créer ou renouveler le jeton de réseau Decipede ?",
      renouvelerX: function (h) { return "L’ancien jeton restera valable " + h + " h ; la nouvelle adresse de configuration (CONFIG_URL) ne sera affichée qu’une fois."; },
      creer: "Créer ou renouveler", annuler: "Annuler", fermer: "Fermer", adresseUneFois: "Adresse de configuration du réseau Decipede", configUrl: "CONFIG_URL",
      noteHub: "À mettre dans provision/device.env (CONFIG_URL) du firmware Decipede, avec l’autorité de certification du hub dans provision/ca.pem (GET /api/v1/station-ca) : le hub ne sert les stations Decipede qu’en HTTPS. Elle n’est plus jamais montrée.",
      renouvele: function (h) { return "Jeton renouvelé : l’ancien reste valable " + h + " h. L’adresse de configuration n’a été montrée qu’une fois."; }, creeFait: "Jeton créé. L’adresse de configuration n’a été montrée qu’une fois.",
      choisir: "Choisissez une base.", associee: function (id, mp) { return "Station " + id + " associée à " + mp + "."; },
      dlgAssocier: function (id) { return "Associer la station " + id; },
      dlgDissocier: function (mp) { return "Dissocier la station de « " + mp + " » ?"; }, dissocierX: "Elle ne recevra plus de configuration du hub.",
      dissociee: function (mp) { return "Station dissociée de " + mp + "."; },
      oublier: "Oublier", oubliee: function (id) { return "Station " + id + " oubliée."; },
      garde: "Ce jeton continue de marcher et peut être renouvelé.",
      pasEncore: "La configuration et la télémétrie des Decipede par le hub ne sont pas encore proposées.", brancher: "Brancher une Decipede",
      enBase: "En base", enBaseX: "Comme une base NTRIP ordinaire. Créez la base sur le hub, puis donnez l’adresse du caster, le point de montage et les identifiants à la Decipede par la configuration signée de son propre réseau.",
      enRover: "En rover", enRoverX: "Comme un rover NTRIP ordinaire : adresse du caster, point de montage et, si la base en demande un, compte NTRIP.",
      versBases: "Ouvrir la liste des bases", versComptes: "Ouvrir les comptes NTRIP",
      // partie ajoutée
      gerer: "Stations vues : oublier", gererX: "Oublier une station la retire de la liste ; elle y revient si elle se présente de nouveau avec le jeton.",
      fiches: "Bases Decipede : fiches", ficheX: "Ouvrir la fiche de la base", firmware: "Firmware et configuration",
      manifeste: "Manifeste de firmware", publie: "publié (dossier HUB_DECIPEDE_DIR)", absent: "absent (dossier HUB_DECIPEDE_DIR)", nonConfigure: "sans objet : aucun jeton de réseau",
      provision: "Après la création du jeton, mettez l’adresse de configuration rendue dans provision/device.env (CONFIG_URL) du firmware ; le hub ne sert les stations qu’en HTTPS."
    },
    en: {
      titre: "Decipede", desc: "Decipede stations: the hub serves their configuration, receives their telemetry and publishes their updates.",
      renouveler: "Create or renew the network token", reseau: "Decipede network", jeton: "Network token", caster: "Announced caster", ancien: "Old token",
      cree: function (c, r) { return "created " + c + (r ? ", renewed " + r : ""); }, aucunJeton: "none: to be created",
      valable: function (h) { return "valid for another " + h + " h"; }, expire: "no longer valid", aucun: "none",
      note: function (h) { return "On renewal, the old token stays valid for " + h + " h; the new configuration address is shown only once."; },
      vues: "Stations seen, not associated", idMat: "Hardware ID", premiere: "First seen", derniere: "Last seen", adresse: "Address", tentatives: "Attempts", associerA: "Associate with",
      baseAssocier: "Base to associate", associer: "Associate", aucuneBaseLibre: "no free local base",
      vueTel: function (q, ip, n) { return "seen " + q + " · " + ip + " · " + n + (n === 1 ? " attempt" : " attempts"); },
      bases: "Decipede bases", base: "Base", ident: "Identifier", etat: "Status", servie: "Last configuration served", dissocier: "Dissociate",
      servieTxt: function (q, g, m) { return q + " · reference no. " + g + (m ? " · mode " + m : ""); }, jamais: "never served",
      position: "Position", provisoire: "provisional position", controlee: "checked position",
      raisons: {
        no_reference: "The base is surveying: the hub has no position yet.",
        not_checked: "The base is surveying: its position comes from an automatic survey, good to a few metres. Adopt a PPP mean or a survey, or enter a known position.",
        antenna_height: "The base is surveying: its position is the ground marker, and the antenna height is missing or uncertain. Enter the height."
      },
      attente: "Not received by the station yet: it applies this the next time it asks for its configuration.",
      etats: { validation: "under validation", active: "active", degraded: "degraded", quarantine: "quarantine", archived: "archived" },
      aujourdhui: "today", hier: "yesterday",
      videVues: "No station waiting. A Decipede station that shows up with the right network token appears here; associate it with a base.",
      videBases: "No Decipede base. Associate a seen station with a local base.",
      illisible: function (q) { return q + " could not be read: the value is unknown."; },
      reseauIllisible: "The state of the Decipede network could not be read.",
      reserve: "Reserved to operators and administrators", reserveX: "Decipede stations are visible with an operator or administrator account.",
      dlgRenouveler: "Create or renew the Decipede network token?",
      renouvelerX: function (h) { return "The old token will stay valid for " + h + " h; the new configuration address (CONFIG_URL) will be shown only once."; },
      creer: "Create or renew", annuler: "Cancel", fermer: "Close", adresseUneFois: "Configuration address of the Decipede network", configUrl: "CONFIG_URL",
      noteHub: "Put it in provision/device.env (CONFIG_URL) of the Decipede firmware, with the hub’s certificate authority in provision/ca.pem (GET /api/v1/station-ca): the hub serves Decipede stations over HTTPS only. It is never shown again.",
      renouvele: function (h) { return "Token renewed: the old one stays valid for " + h + " h. The configuration address was shown only once."; }, creeFait: "Token created. The configuration address was shown only once.",
      choisir: "Choose a base.", associee: function (id, mp) { return "Station " + id + " associated with " + mp + "."; },
      dlgAssocier: function (id) { return "Associate station " + id; },
      dlgDissocier: function (mp) { return "Dissociate the station from “" + mp + "”?"; }, dissocierX: "It will no longer receive configuration from the hub.",
      dissociee: function (mp) { return "Station dissociated from " + mp + "."; },
      oublier: "Forget", oubliee: function (id) { return "Station " + id + " forgotten."; },
      garde: "This token keeps working and can be renewed.",
      pasEncore: "Configuration and telemetry of Decipede units by the hub are not offered yet.", brancher: "Connect a Decipede",
      enBase: "As a base", enBaseX: "Like any NTRIP base. Create the base on the hub, then give the caster address, mountpoint and credentials to the Decipede through the signed configuration of its own network.",
      enRover: "As a rover", enRoverX: "Like any NTRIP rover: caster address, mountpoint and, if the base requires one, an NTRIP account.",
      versBases: "Open the list of bases", versComptes: "Open the NTRIP accounts",
      gerer: "Seen stations: forget", gererX: "Forgetting a station removes it from the list; it comes back if it shows up again with the token.",
      fiches: "Decipede bases: pages", ficheX: "Open the base page", firmware: "Firmware and configuration",
      manifeste: "Firmware manifest", publie: "published (HUB_DECIPEDE_DIR folder)", absent: "missing (HUB_DECIPEDE_DIR folder)", nonConfigure: "not applicable: no network token",
      provision: "After creating the token, put the returned configuration address in provision/device.env (CONFIG_URL) of the firmware; the hub serves stations over HTTPS only."
    }
  };
  var GRACE_H = 48; // délai de l'ancien jeton : celui du hub quand rien n'est demandé (decipede::network_create)

  function charger(api) {
    return Promise.all([S.lireEtat(api, "/api/v1/decipede/network"), S.lireEtat(api, "/api/v1/decipede/seen"), S.lireEtat(api, "/api/v1/bases?limit=2000"),
      S.lire(api, "/api/v1/me")]).then(function (r) {
      if (r[3] && typeof VigieMenus !== "undefined") { VigieMenus.reseau(r[3]); } // le menu suit le jeton
      return { reseau: r[0], vues: r[1], bases: r[2], me: r[3] };
    });
  }
  function propose(d) { return !d.me || !!d.me.decipede; }
  function creation(d) { return !!(d.me && d.me.decipede && d.me.decipede.creation); }
  function ok(x) { return !!x && !x.erreur; }
  function role(d) { return d.me && d.me.role ? d.me.role : ""; }
  function admin(d) { return role(d) === "admin"; }
  function operateur(d) { return role(d) === "admin" || role(d) === "operator"; }
  function listeBases(d) { var b = d.bases; return Array.isArray(b) ? b : b && Array.isArray(b.items) ? b.items : null; }

  function jourHeure(iso, lg) {
    var t = Date.parse(iso);
    if (!isFinite(t)) { return "—"; }
    var d = new Date(t), now = new Date(), x = T[lg];
    var hier = new Date(now.getFullYear(), now.getMonth(), now.getDate() - 1);
    var jour = d.toDateString() === now.toDateString() ? x.aujourdhui : d.toDateString() === hier.toDateString() ? x.hier : S.jourMois(d, lg);
    return jour + " " + S.hm(d);
  }
  function jour(iso, lg) { var t = Date.parse(iso); return isFinite(t) ? S.jourMois(new Date(t), lg) : "—"; }

  function panneauReseau(d, lg, x) {
    var r = d.reseau, corps;
    if (r && r.statut === 403) { return S.vide(lg, "c5", "lien", x.reseau, "inconnu", x.reserveX, x.reserve); }
    if (!ok(r)) { return S.vide(lg, "c5", "lien", x.reseau, "inconnu", esc(x.reseauIllisible + (r && r.erreur ? " (" + r.erreur + ")" : ""))); }
    var hote = esc((r.ntrip_server || "—") + ":" + (r.ntrip_port === undefined ? "—" : r.ntrip_port));
    if (r.configured) {
      var reste = Date.parse(r.previous_valid_until);
      var anc = r.previous_valid_until === null || r.previous_valid_until === undefined ? x.aucun
        : isFinite(reste) && reste > Date.now() ? x.valable(Math.ceil((reste - Date.now()) / 3600000)) : x.expire;
      var renouv = r.rotated_at && r.rotated_at !== r.created_at ? jour(r.rotated_at, lg) : null;
      corps = S.cle(x.jeton, esc(x.cree(jour(r.created_at, lg), renouv))) + S.cle(x.caster, hote) + S.cle(x.ancien, esc(anc));
    } else {
      corps = S.cle(x.jeton, x.aucunJeton) + S.cle(x.caster, hote) + S.cle(x.ancien, x.aucun);
    }
    return '<section class="p c5">' + tete(icone("reseau"), x.reseau, "") + corps +
      '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.note(GRACE_H) + "</p>" + (admin(d) && r.configured && !creation(d) ? '<p style="margin:8px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.garde + "</p>" : "") +
      S.annonce("reseau") + "</section>";
  }
  // Configuration par le hub pas encore proposée : comment brancher une Decipede sans elle.
  function pasEncore(x) {
    function voie(titre, texte, href, lien) {
      return '<h3 style="margin:16px 0 4px;font-size:15px">' + titre + '</h3><p style="margin:0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + texte +
        '</p><p style="margin:6px 0 0;font-size:13.5px"><a href="' + href + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + lien + "</a></p>";
    }
    return S.enTete(x.titre, x.pasEncore, "") + '<div class="g"><section class="p c12">' + tete(icone("antenne"), x.brancher, "") +
      voie(x.enBase, x.enBaseX, "bases.html", x.versBases) + voie(x.enRover, x.enRoverX, "rovers-comptes.html", x.versComptes) + "</section></div>";
  }
  function selectBases(libres, x, id, val) {
    return '<select aria-label="' + x.baseAssocier + '"' + (id ? ' data-dc-choix="' + esc(id) + '"' : "") + ' style="height:40px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);padding:0 10px">' +
      (libres.length ? libres.map(function (b) { return "<option" + (b === val ? " selected" : "") + ">" + esc(b) + "</option>"; }).join("") : '<option value="">' + x.aucuneBaseLibre + "</option>") + "</select>";
  }
  function panneauVues(d, lg, x, libres) {
    var v = d.vues;
    if (v && v.statut === 403) { return S.vide(lg, "c7", "oeil", x.vues, "inconnu", x.reserveX, x.reserve); }
    if (!Array.isArray(v)) { return S.vide(lg, "c7", "oeil", x.vues, "inconnu", esc(x.illisible(x.vues) + (v && v.erreur ? " (" + v.erreur + ")" : ""))); }
    if (!v.length) { return S.vide(lg, "c7", "oeil", x.vues, "vide", x.videVues).replace(/<\/section>$/, S.annonce("vues") + "</section>"); }
    var op = operateur(d), corps;
    if (!MQ.matches) {
      corps = '<div class="tbl"><table style="min-width:800px"><thead><tr><th>' + x.idMat + "</th><th>" + x.premiere + "</th><th>" + x.derniere + "</th><th>" + x.adresse + "</th><th>" + x.tentatives + "</th>" +
        (op ? "<th>" + x.associerA + "</th>" : "") + "</tr></thead><tbody>" + v.map(function (s) {
        return '<tr><td class="m">' + esc(s.hardware_id) + "</td><td>" + esc(jourHeure(s.first_seen_at, lg)) + "</td><td>" + esc(S.quand(s.last_seen_at, lg)) + '</td><td class="m">' + esc(s.last_ip || "—") +
          '</td><td class="m">' + S.nb(s.hits, lg) + "</td>" + (op ? '<td><div style="display:flex;gap:8px;align-items:center">' + selectBases(libres, x, s.hardware_id, choix[s.hardware_id]) +
          S.bouton(x.associer, { act: "associer", donnee: s }) + "</div></td>" : "") + "</tr>";
      }).join("") + "</tbody></table></div>";
    } else {
      corps = v.map(function (s) {
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center">' +
          '<span style="font-weight:600;min-width:0"><span style="font-family:' + MONO + '">' + esc(s.hardware_id) + "</span></span>" + (op ? S.bouton(x.associer, { act: "associerTel", donnee: s }) : "") +
          '</span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' + esc(x.premiere + " · " + jourHeure(s.first_seen_at, lg)) + "<br>" + esc(x.vueTel(S.quand(s.last_seen_at, lg), s.last_ip || "—", s.hits)) + "</span></div>";
      }).join("");
    }
    return '<section class="p c7">' + tete(S.ico("oeil", 18, null, 1.7), x.vues, S.nb(v.length, lg)) + corps + S.annonce("vues") + "</section>";
  }
  function etatBase(b, x) {
    var s = b.state, t = esc(x.etats[s] || s || "—");
    return S.etat(s === "active" ? "ok" : s === "validation" || s === "degraded" ? "warn" : "err", t);
  }
  function servie(b, lg, x) {
    var s = b.decipede_served;
    return s ? x.servieTxt(jourHeure(s.served_at, lg), S.nb(s.reference_generation, lg), s.base_mode || "") : x.jamais;
  }
  // Ce que le hub donne à la base (decipede_position) : position contrôlée, ou relevé et sa raison.
  function position(b, x) {
    var p = b.decipede_position, s = b.decipede_served;
    if (!p) { return ""; }
    var fixe = p.mode === "fixed", dit = fixe ? "" : x.raisons[p.reason] || "";
    if (s && s.base_mode && s.base_mode !== p.mode) { dit += (dit ? " " : "") + x.attente; }
    return S.etat(fixe ? "ok" : "warn", x[fixe ? "controlee" : "provisoire"]) +
      (dit ? '<span style="display:block;max-width:44ch;margin-top:4px;font-size:12.5px;line-height:1.45;color:var(--mut);white-space:normal">' + esc(dit) + "</span>" : "");
  }
  function panneauBases(d, lg, x, dc) {
    if (dc === null) { return S.vide(lg, "c12", "lien", x.bases, "inconnu", esc(x.illisible(x.bases) + (d.bases && d.bases.erreur ? " (" + d.bases.erreur + ")" : ""))); }
    if (!dc.length) { return S.vide(lg, "c12", "lien", x.bases, "vide", x.videBases).replace(/<\/section>$/, S.annonce("bases") + "</section>"); }
    var op = operateur(d), corps, pos = dc.some(function (b) { return b.decipede_position; });
    if (!MQ.matches) {
      corps = '<div class="tbl"><table style="min-width:760px"><thead><tr><th>' + x.base + "</th><th>" + x.ident + "</th><th>" + x.etat + "</th><th>" + x.servie + "</th>" + (pos ? "<th>" + x.position + "</th>" : "") + (op ? "<th></th>" : "") +
        "</tr></thead><tbody>" + dc.map(function (b) {
        return '<tr><td class="m">' + esc(b.mountpoint) + '</td><td class="m">' + esc(b.decipede_id) + "</td><td>" + etatBase(b, x) + "</td><td>" + esc(servie(b, lg, x)) + "</td>" + (pos ? "<td>" + position(b, x) + "</td>" : "") +
          (op ? "<td>" + S.bouton(x.dissocier, { act: "dissocier", donnee: b }) + "</td>" : "") + "</tr>";
      }).join("") + "</tbody></table></div>";
    } else {
      corps = dc.map(function (b) {
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center">' +
          '<span style="font-weight:600;min-width:0"><span style="font-family:' + MONO + '">' + esc(b.mountpoint) + "</span></span>" + etatBase(b, x) +
          '</span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' + esc(b.decipede_id + " · " + servie(b, lg, x)) + "</span>" + (pos ? "<div>" + position(b, x) + "</div>" : "") + "</div>";
      }).join("");
    }
    return '<section class="p c12">' + tete(icone("antenne"), x.bases, S.nb(dc.length, lg)) + corps + S.annonce("bases") + "</section>";
  }

  // ---- partie ajoutée : oublier, fiches (et dissocier au téléphone), firmware
  function ligne(gauche, droite) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:center;flex-wrap:wrap;padding:9px 0;border-top:1px solid var(--line)">' + gauche + droite + "</div>";
  }
  function ajouts(d, lg, x, dc) {
    var out = "", op = operateur(d);
    if (op && Array.isArray(d.vues) && d.vues.length) {
      out += S.panneau("c6", "oeil", x.gerer, "", '<p style="margin:0 0 8px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.gererX + "</p>" +
        d.vues.map(function (s) { return ligne('<span style="font-family:' + MONO + '">' + esc(s.hardware_id) + "</span>", S.bouton(x.oublier, { act: "oublier", donnee: s })); }).join(""));
    }
    if (dc && dc.length) {
      out += S.panneau("c6", "lien", x.fiches, "", dc.map(function (b) {
        return ligne('<a href="base.html#' + encodeURIComponent(b.mountpoint) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px;font-family:' + MONO + '" aria-label="' +
          esc(x.ficheX + " " + b.mountpoint) + '">' + esc(b.mountpoint) + "</a>", op && MQ.matches ? S.bouton(x.dissocier, { act: "dissocier", donnee: b }) : "");
      }).join(""));
    }
    if (ok(d.reseau)) {
      out += S.panneau("c12", "telecharger", x.firmware, "", S.cle(x.manifeste, d.reseau.configured ? (d.reseau.firmware_manifest ? x.publie : x.absent) : x.nonConfigure) +
        '<p style="margin:12px 0 0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.provision + "</p>");
    }
    return out;
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    if (!propose(d)) { return pasEncore(x); }
    var toutes = listeBases(d);
    var dc = toutes ? toutes.filter(function (b) { return b.decipede_id; }) : null;
    var libres = toutes ? toutes.filter(function (b) { return b.origin === "local" && !b.decipede_id; }).map(function (b) { return b.mountpoint; }) : [];
    var bouton = admin(d) ? S.bouton(x.renouveler, { icone: "relancer", act: "renouveler" }) : "";
    var bilan = Array.isArray(d.vues) && d.vues.length ? '<div class="bilan-page">' + x.vues + " · " + S.nb(d.vues.length, lg) + "</div>" : "";
    return S.enTete(x.titre, x.desc, bouton) + bilan + '<div class="g decipede-panneaux">' + panneauVues(d, lg, x, libres) + panneauReseau(d, lg, x) + panneauBases(d, lg, x, dc) + "</div>" +
      S.ajouts(ajouts(d, lg, x, dc));
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    rendreLa = outils.rendre;
    S.suivre(main, outils);
    var fini = function (cle, sorte, txt) { S.annoncer(cle, sorte, txt); return outils.rafraichir(); };
    var erreur = function (e) { return e && e.message ? e.message : String(e); };
    var toutes = listeBases(d) || [];
    var libres = toutes.filter(function (b) { return b.origin === "local" && !b.decipede_id; }).map(function (b) { return b.mountpoint; });
    main.querySelectorAll("[data-dc-choix]").forEach(function (sel) {
      sel.addEventListener("change", function () { choix[sel.getAttribute("data-dc-choix")] = sel.value; });
    });
    var associer = function (s, mp) {
      if (!mp) { return Promise.reject(new Error(x.choisir)); }
      return api("/api/v1/bases/" + encodeURIComponent(mp), { methode: "PATCH", corps: { decipede_id: s.hardware_id } }).then(function () {
        delete choix[s.hardware_id];
        S.annoncer("bases", "ok", x.associee(s.hardware_id, mp));
      });
    };
    S.relier(main, {
      reessayer: function () { outils.rafraichir(); },
      renouveler: function (b) {
        S.confirmer(esc(x.dlgRenouveler), esc(x.renouvelerX(GRACE_H)), x.creer, { plein: true }, function () {
          return api("/api/v1/decipede/network", { methode: "POST", corps: {} }).then(function (r) {
            // Adresse montrée une seule fois, dans une fenêtre (jamais dans la page ni relue au hub).
            setTimeout(function () {
              S.dialogue(esc(x.adresseUneFois), '<div class="fd"><label for="dc-url">' + x.configUrl + '</label><input id="dc-url" readonly value="' + esc(r && r.config_url ? r.config_url : "") + '"></div><p>' +
                esc(x.noteHub) + "</p>", [[x.fermer, { plein: true }, null]], b);
            }, 0);
            S.annoncer("reseau", "ok", r && r.rotated ? x.renouvele(r.grace_h) : x.creeFait);
          });
        }, b);
      },
      associer: function (b, s) {
        var sel = main.querySelector('[data-dc-choix="' + CSS.escape(s.hardware_id) + '"]');
        b.disabled = true;
        associer(s, sel ? sel.value : "").then(function () { outils.rafraichir(); }, function (e) { b.disabled = false; fini("vues", "err", erreur(e)); });
      },
      associerTel: function (b, s) {
        S.dialogue(esc(x.dlgAssocier(s.hardware_id)), S.champ("dc-base", x.baseAssocier, libres[0] || "", { choix: libres.length ? libres.map(function (m) { return [m, esc(m)]; }) : [["", x.aucuneBaseLibre]], valeurs: true }),
          [[x.annuler, null, null], [x.associer, { plein: true }, function (v) { return associer(s, v.querySelector("#dc-base").value); }]], b);
      },
      dissocier: function (b, base) {
        S.confirmer(esc(x.dlgDissocier(base.mountpoint)), esc(x.dissocierX), x.dissocier, { danger: true }, function () {
          return api("/api/v1/bases/" + encodeURIComponent(base.mountpoint), { methode: "PATCH", corps: { decipede_id: "" } }).then(function () { S.annoncer("bases", "ok", x.dissociee(base.mountpoint)); });
        }, b);
      },
      oublier: function (b, s) {
        b.disabled = true;
        api("/api/v1/decipede/seen/" + encodeURIComponent(s.hardware_id), { methode: "DELETE" }).then(function () { fini("vues", "ok", x.oubliee(s.hardware_id)); },
          function (e) { b.disabled = false; fini("vues", "err", erreur(e)); });
      }
    });
  }

  Vigie.page({
    onglet: "bases.html", sous: "decipede.html", titre: { fr: "Decipede", en: "Decipede" }, intervalle: 20000,
    charger: charger, contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
