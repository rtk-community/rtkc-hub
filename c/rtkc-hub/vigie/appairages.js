// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Bases › Appairages. Même balisage aux deux tailles d'écran ; données du hub (routes déjà servies
// par le Rust et le C, contrat 20) :
//   GET  /api/v1/pairing                      demandes en attente et décisions des dernières 24 h (opérateur)
//   POST /api/v1/pairing/{id}/accept          accepter, avec le code tapé (opérateur, double authentification)
//   POST /api/v1/pairing/{id}/refuse          refuser, motif facultatif (opérateur)
//   POST /api/v1/pairing/{id}/cancel          annuler une validation automatique (opérateur)
//   GET/PUT /api/v1/pairing/auto              validation automatique (lecture : opérateur ; réglage : administrateur)
//   GET/POST /api/v1/station-invitations, DELETE /api/v1/station-invitations/{id}   invitations du parc
// Fonctions reprises (vue « bases/appairages ») : accepter (un nom de base par
// récepteur, créer la base au besoin), refuser avec un motif, décisions des dernières 24 h et
// annulation d'une validation automatique, réglage de la validation automatique, invitations du parc
// (liste par pages, import des lots publics, révocation). Relecture toutes les 10 s, comme avant.
//
// Le code de la demande n'est jamais montré ici (contrat 20, § 20.5) : l'opérateur tape celui que
// la Station affiche et le hub le compare. Le balisage prévoit sa place,
// mais : la case dit « à lire sur la Station ».
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var MONO = S.MONO, DISP = S.DISP;
  var st = { apres: "", pages: [], creer: {} };
  var SCOPES = ["status:read", "telemetry:write", "reference:declare", "metadata:write", "operations:read", "receiver:update"];

  var T = {
    fr: {
      titre: "Appairages", desc: "Les Stations qui demandent à être reliées au hub. Tapez le code affiché par la Station : le hub le compare à celui de la demande, puis la relie.",
      parties: "Parties des appairages", demandes: "Demandes", auto: "Validation automatique", decisions: "Décisions des dernières 24 h",
      enAttente: "en attente", sansNom: "Station sans nom",
      baseProposee: "Base proposée", basesProposees: "Bases proposées", existante: "base existante", nouvelle: "nouvelle base", aucune: "aucune",
      nRecepteurs: function (n) { return n + " récepteurs, un seul code"; },
      recepteur: "Récepteur", recepteurs: "Récepteurs", nonIndique: "non indiqué", nonIndiquee: "non indiquée",
      position: "Position approchée", environ: "≈ 1 km", adresse: "Adresse", logiciel: "Logiciel",
      codeDemande: "Code de la demande", codeCache: "sur la Station",
      codeLu: "Code lu sur la Station", codeAide: "Tapez le code affiché par la Station : le hub le compare.",
      creer1: "Créer la base si elle n’existe pas", creerN: "Créer les bases si elles n’existent pas",
      archivee: "archivée", quarantaine: "en quarantaine", accepter: "Accepter", refuser: "Refuser", annuler: "Annuler",
      active: "active", desactivee: "désactivée",
      autoTexte: function (p) {
        return "Un « robot » peut accepter sans attendre une <b>nouvelle</b> base qui remplit tous les critères : nom libre, aucune exclusion, position dans la zone autorisée" +
          (p && p.zone ? " (" + nb(p.zone.radius_km) + " km autour de " + nb(p.zone.lat, 2) + "°, " + nb(p.zone.lon, 2) + "°)" : " (aucune zone : partout)") +
          ", au plus " + nb(p ? p.max_per_day : null) + " bases par jour et " + nb(p ? p.max_per_ip_per_day : null) + " par adresse. Une base existante attend toujours un administrateur.";
      },
      autoInconnu: "Le réglage de la validation automatique n’a pas pu être lu : son état n’est pas connu.",
      interrupteur: function (on) { return "Validation automatique : " + (on ? "activé" : "coupé"); },
      autoOn: function (n) { return "Active : " + n + (n > 1 ? " bases validées" : " base validée") + " automatiquement en 24 h"; },
      autoOff: "Désactivée : chaque demande attend un opérateur",
      vide: "Aucune demande en attente. Quand une Station demande à être reliée (bouton « Relier la station au hub »), sa demande apparaît ici sans recharger la page.",
      videAuto: " La validation automatique est active.",
      reserve: "Réservé aux opérateurs et administrateurs", reserveX: "Les demandes d’appairage se voient avec un compte opérateur ou administrateur.",
      illisible: "Les demandes n’ont pas pu être lues. La liste n’est pas vide : elle n’est pas connue.",
      tapez: "Tapez le code affiché sur la Station.",
      dlgAccepter: function (n) { return "Accepter « " + n + " »"; },
      nomBase: "Nom de la base", nomBaseR: function (p) { return "Récepteur " + p + " → nom de la base"; },
      expire: function (q) { return "La demande expire " + q + "."; },
      remis: "Les identifiants de publication sont créés par le hub et remis à la Station par la liaison chiffrée : rien à recopier.",
      pasAuto: function (r) { return "Pas de validation automatique : " + r + "."; },
      accepte: "Appairage accepté.", accepteBases: function (n, l) { return "Appairage accepté : " + (n > 1 ? "bases " : "base ") + l + " (en validation)."; },
      dlgRefuser: function (n) { return "Refuser « " + n + " »"; },
      motif: "Motif du refus (la Station l’affiche)", motifAide: "Facultatif, 300 caractères au plus.",
      refuseX: "La Station ne sera pas reliée au hub.", refuse: "Demande refusée.",
      // partie ajoutée
      enCours: "Demandes en attente : détails", station: "Station", expireLe: "Expire", recepteursCol: "Récepteurs", autoCol: "Validation automatique",
      pasAutoCourt: "non : ", tableauDecisions: "Décisions des dernières 24 h", base: "Base", decision: "Décision", par: "Par", quand: "Quand",
      creee: "créée", valideeAuto: "validée automatiquement", parAuto: "validation automatique",
      etats: { accepted: "acceptée, en cours de liaison", done: "reliée", refused: "refusée", expired: "expirée", opened: "ouverte", cancelled: "annulée par la Station" },
      annulerAuto: "Annuler la validation", aucuneDecision: "Aucune décision ces dernières 24 h.",
      dlgAnnuler: function (n) { return "Annuler la validation automatique de « " + n + " »"; },
      annulerX: "Son accès au hub est révoqué, la base créée pour elle est archivée, et la Station affiche « refusée : validation automatique annulée par l’administrateur ».",
      annule: "Validation annulée : accès révoqué.",
      reglage: "Limites de la validation automatique", limitesOk: "Limites enregistrées.",
      allumerQ: "Allumer la validation automatique ?", allumer: "Allumer",
      allumerX: function (p) { return "Une nouvelle base qui remplit tous les critères sera acceptée sans attendre personne, au plus " + nb(p.max_per_day) + " par jour" + (p.zone ? "" : ", où qu’elle soit (aucune zone réglée)") + ". Vous pourrez annuler chaque validation."; },
      maxJour: "Bases validées automatiquement par jour, au plus", maxIp: "Depuis une même adresse IP, par jour, au plus",
      zLat: "Zone autorisée : latitude du centre (°, vide : partout)", zLon: "Longitude du centre (°)", zR: "Rayon (km)",
      excl: "Exclusions, une par ligne : début d’adresse IP (203.0.113.), morceau du nom de la Station, ou nom de base",
      enregistrer: "Enregistrer", reserveAdmin: "Réglage réservé aux administrateurs.",
      zoneMal: "Zone : latitude, longitude et rayon, ou les trois vides.", autoActive: "Validation automatique active.", autoCoupee: "Validation automatique désactivée.",
      autoJournal: "Chaque validation automatique est inscrite au journal, signalée par une alerte « validée automatiquement » et peut être annulée dans « Décisions des dernières 24 h ».",
      invitations: "Invitations du parc", invitationsX: "Une invitation par Station. Les accès déjà créés se gèrent dans la fiche de la base.",
      pmCol: "Point de montage", invCol: "Invitation", echeance: "Échéance", acces: "Accès", gerer: "Gérer les accès de la base",
      invEtats: { issued: "À installer", claimed: "Confirmation attendue", confirmed: "Appairée", revoked: "Révoquée", expired: "Expirée" },
      revoquer: "Révoquer l’invitation", aucuneInvitation: "Aucune invitation sur cette page.", premiere: "Première page", suivante: "Suivante",
      dlgRevoquer: "Révoquer cette invitation", revoquerX: "Elle ne pourra plus servir ; un accès déjà créé doit être révoqué séparément.", revoquee: "Invitation révoquée.",
      lots: "Lots publics préparés hors ligne", lotsAide: "Sélectionnez uniquement les fichiers batch-*.json, jamais les invitations privées ni complete.json. Au plus 100 fichiers de 100 invitations.",
      importer: "Importer les lots", aucunFichier: "Choisissez au moins un fichier de lot.", tropGros: "Lots trop nombreux ou trop volumineux.",
      lotInvalide: "Lot public invalide.", lotDouble: "Lot dupliqué.", stationDouble: "Station dupliquée dans la sélection.",
      lotsFaits: function (n, t) { return "Lots enregistrés : " + n + " / " + t + "."; },
      lotsCoupe: function (n, m) { return "Import interrompu (" + m + "). Lots enregistrés : " + n + ". Vous pouvez reprendre avec les mêmes lots ; les lots déjà enregistrés ne sont pas dupliqués."; },
      invInconnu: "Les invitations n’ont pas pu être lues."
    },
    en: {
      titre: "Pairings", desc: "Stations asking to be linked to the hub. Type the code shown by the Station: the hub compares it with the request’s, then links it.",
      parties: "Pairing sections", demandes: "Requests", auto: "Automatic approval", decisions: "Decisions of the last 24 h",
      enAttente: "pending", sansNom: "Unnamed Station",
      baseProposee: "Proposed base", basesProposees: "Proposed bases", existante: "existing base", nouvelle: "new base", aucune: "none",
      nRecepteurs: function (n) { return n + " receivers, one code"; },
      recepteur: "Receiver", recepteurs: "Receivers", nonIndique: "not given", nonIndiquee: "not given",
      position: "Approximate position", environ: "≈ 1 km", adresse: "Address", logiciel: "Software",
      codeDemande: "Request code", codeCache: "on the Station",
      codeLu: "Code read on the Station", codeAide: "Type the code shown by the Station: the hub compares it.",
      creer1: "Create the base if it does not exist", creerN: "Create the bases if they do not exist",
      archivee: "archived", quarantaine: "quarantined", accepter: "Accept", refuser: "Refuse", annuler: "Cancel",
      active: "on", desactivee: "off",
      autoTexte: function (p) {
        return "A “robot” can accept without waiting a <b>new</b> base that meets every criterion: free name, no exclusion, position in the allowed area" +
          (p && p.zone ? " (" + nbEn(p.zone.radius_km) + " km around " + nbEn(p.zone.lat, 2) + "°, " + nbEn(p.zone.lon, 2) + "°)" : " (no area: anywhere)") +
          ", at most " + nbEn(p ? p.max_per_day : null) + " bases per day and " + nbEn(p ? p.max_per_ip_per_day : null) + " per address. An existing base always waits for an administrator.";
      },
      autoInconnu: "The automatic approval setting could not be read: its state is unknown.",
      interrupteur: function (on) { return "Automatic approval: " + (on ? "on" : "off"); },
      autoOn: function (n) { return "On: " + n + (n === 1 ? " base" : " bases") + " approved automatically in 24 h"; },
      autoOff: "Off: every request waits for an operator",
      vide: "No pending request. When a Station asks to be linked (“Link the station to the hub” button), its request appears here without reloading the page.",
      videAuto: " Automatic approval is on.",
      reserve: "Reserved to operators and administrators", reserveX: "Pairing requests are visible with an operator or administrator account.",
      illisible: "Requests could not be read. The list is not empty: it is unknown.",
      tapez: "Type the code shown on the Station.",
      dlgAccepter: function (n) { return "Accept “" + n + "”"; },
      nomBase: "Base name", nomBaseR: function (p) { return "Receiver " + p + " → base name"; },
      expire: function (q) { return "The request expires " + q + "."; },
      remis: "Publishing credentials are created by the hub and handed to the Station over the encrypted link: nothing to copy.",
      pasAuto: function (r) { return "No automatic approval: " + r + "."; },
      accepte: "Pairing accepted.", accepteBases: function (n, l) { return "Pairing accepted: " + (n > 1 ? "bases " : "base ") + l + " (pending validation)."; },
      dlgRefuser: function (n) { return "Refuse “" + n + "”"; },
      motif: "Reason for refusal (shown by the Station)", motifAide: "Optional, 300 characters at most.",
      refuseX: "The Station will not be linked to the hub.", refuse: "Request refused.",
      enCours: "Pending requests: details", station: "Station", expireLe: "Expires", recepteursCol: "Receivers", autoCol: "Automatic approval",
      pasAutoCourt: "no: ", tableauDecisions: "Decisions of the last 24 h", base: "Base", decision: "Decision", par: "By", quand: "When",
      creee: "created", valideeAuto: "approved automatically", parAuto: "automatic approval",
      etats: { accepted: "accepted, linking", done: "linked", refused: "refused", expired: "expired", opened: "opened", cancelled: "cancelled by the Station" },
      annulerAuto: "Cancel the approval", aucuneDecision: "No decision in the last 24 h.",
      dlgAnnuler: function (n) { return "Cancel the automatic approval of “" + n + "”"; },
      annulerX: "Its access to the hub is revoked, the base created for it is archived, and the Station shows “refused: automatic approval cancelled by the administrator”.",
      annule: "Approval cancelled: access revoked.",
      reglage: "Automatic approval limits", limitesOk: "Limits saved.",
      allumerQ: "Turn automatic approval on?", allumer: "Turn on",
      allumerX: function (p) { return "A new base that meets every criterion will be accepted without waiting for anyone, at most " + nbEn(p.max_per_day) + " per day" + (p.zone ? "" : ", wherever it is (no area set)") + ". You can cancel each approval."; },
      maxJour: "Bases approved automatically per day, at most", maxIp: "From one IP address, per day, at most",
      zLat: "Allowed area: latitude of the centre (°, empty: anywhere)", zLon: "Longitude of the centre (°)", zR: "Radius (km)",
      excl: "Exclusions, one per line: start of an IP address (203.0.113.), part of the Station name, or base name",
      enregistrer: "Save", reserveAdmin: "Setting reserved to administrators.",
      zoneMal: "Area: latitude, longitude and radius, or all three empty.", autoActive: "Automatic approval on.", autoCoupee: "Automatic approval off.",
      autoJournal: "Each automatic approval is logged, reported by an “approved automatically” alert and can be cancelled in “Decisions of the last 24 h”.",
      invitations: "Fleet invitations", invitationsX: "One invitation per Station. Access already created is managed on the base page.",
      pmCol: "Mountpoint", invCol: "Invitation", echeance: "Due", acces: "Access", gerer: "Manage the base’s access",
      invEtats: { issued: "To install", claimed: "Awaiting confirmation", confirmed: "Paired", revoked: "Revoked", expired: "Expired" },
      revoquer: "Revoke the invitation", aucuneInvitation: "No invitation on this page.", premiere: "First page", suivante: "Next",
      dlgRevoquer: "Revoke this invitation", revoquerX: "It can no longer be used; access already created must be revoked separately.", revoquee: "Invitation revoked.",
      lots: "Public batches prepared offline", lotsAide: "Select only the batch-*.json files, never the private invitations nor complete.json. At most 100 files of 100 invitations.",
      importer: "Import the batches", aucunFichier: "Choose at least one batch file.", tropGros: "Too many or too large batches.",
      lotInvalide: "Invalid public batch.", lotDouble: "Duplicate batch.", stationDouble: "Duplicate Station in the selection.",
      lotsFaits: function (n, t) { return "Batches saved: " + n + " / " + t + "."; },
      lotsCoupe: function (n, m) { return "Import interrupted (" + m + "). Batches saved: " + n + ". You can resume with the same batches; batches already saved are not duplicated."; },
      invInconnu: "Invitations could not be read."
    }
  };
  function nb(v, dec) { return S.nb(v, "fr", dec); }
  function nbEn(v, dec) { return S.nb(v, "en", dec); }

  function lire(api, chemin) { return S.lireEtat(api, chemin); }
  function charger(api) {
    return Promise.all([lire(api, "/api/v1/pairing"), lire(api, "/api/v1/pairing/auto"),
      lire(api, "/api/v1/station-invitations?" + (st.apres ? "after=" + encodeURIComponent(st.apres) + "&" : "") + "limit=100"),
      S.lire(api, "/api/v1/me")]).then(function (r) {
      return { pairing: r[0], auto: r[1], invitations: r[2], me: r[3] };
    });
  }
  function ok(x) { return !!x && !x.erreur; }
  function role(d) { return d.me && d.me.role ? d.me.role : ""; }
  function admin(d) { return role(d) === "admin"; }
  function cleId(id) { return String(id).replace(/[^A-Za-z0-9_-]/g, "_"); }
  function nomStation(r, x) { return r.name || x.sansNom; }

  // ---- éléments de base
  function pastilleAttente(x) {
    return '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid color-mix(in srgb,var(--warn) 33%,transparent);' +
      'background:color-mix(in srgb,var(--warn) 10%,transparent);color:var(--warnt);font-size:12.500px;font-weight:600;white-space:nowrap">' + S.ico("attention", 14, "var(--warn)", 2) + x.enAttente + "</span>";
  }
  function proposees(r) {
    var pipes = r.pipelines || [], prop = r.proposed || [];
    return pipes.length > 1 ? prop.slice(0, pipes.length) : prop.slice(0, 1);
  }
  function carte(r, lg, x) {
    var pipes = r.pipelines || [], noms = proposees(r), exists = !!r.existing_base, k = cleId(r.id);
    var base = pipes.length > 1 ? esc(noms.join(", ")) + " · " + x.nRecepteurs(pipes.length)
      : noms[0] ? esc(noms[0]) + " · " + (exists ? x.existante : x.nouvelle) : x.aucune;
    var blocage = r.existing_base === "archived" ? x.archivee : r.existing_base === "quarantine" ? x.quarantaine : "";
    if (blocage) { base += " · " + blocage; }
    var rec = (r.receivers || []).length ? esc(r.receivers.join(", ")) : x.nonIndique;
    var pos = typeof r.lat === "number" && typeof r.lon === "number" ? S.nb(r.lat, lg, 2) + "°, " + S.nb(r.lon, lg, 2) + "° · " + x.environ : x.nonIndiquee;
    var logi = [r.edition, r.version].filter(Boolean).join(" ") || "—";
    var creer = Object.prototype.hasOwnProperty.call(st.creer, r.id) ? st.creer[r.id] : true;
    var idc = "pa-code-" + k;
    return '<section class="p c4"><div style="display:flex;justify-content:space-between;gap:10px;align-items:center;margin-bottom:12px"><span style="font-family:' + DISP +
      ';font-size:19px;font-weight:600">' + esc(nomStation(r, x)) + "</span>" + pastilleAttente(x) + "</div>" +
      S.cle(pipes.length > 1 ? x.basesProposees : x.baseProposee, base) + S.cle((r.receivers || []).length > 1 ? x.recepteurs : x.recepteur, rec) +
      S.cle(x.position, pos) + S.cle(x.adresse, esc(r.peer_ip || "—")) + S.cle(x.logiciel, esc(logi)) +
      '<div style="margin:16px 0 6px;font-size:12.5px;color:var(--mut)">' + x.codeDemande + '</div><div style="font:600 28px ' + MONO + ';letter-spacing:.08em">' + x.codeCache + "</div>" +
      S.champ(idc, x.codeLu, S.brouillon(idc, ""), { aide: x.codeAide, etat: S.modifie(idc, ""), attrs: ' autocomplete="off" maxlength="12" data-pa-code="' + esc(r.id) + '"' }) +
      '<label style="display:flex;gap:10px;align-items:center;margin-top:10px;font-size:13.5px;color:var(--ink2)"><input type="checkbox"' + (creer ? " checked" : "") +
      ' data-pa-creer="' + esc(r.id) + '" style="width:18px;height:18px">' + (pipes.length > 1 ? x.creerN : x.creer1) + "</label>" +
      S.rangee(S.bouton(x.accepter, { plein: true, icone: "ok", act: "accepter", donnee: r, attrs: blocage ? " disabled" : "" }) + S.bouton(x.refuser, { act: "refuser", donnee: r })) + "</section>";
  }
  function panneauAuto(d, lg, x) {
    var a = d.auto;
    if (!ok(a)) {
      return S.vide(lg, "c12", "reglages", x.auto, "inconnu", x.autoInconnu);
    }
    var p = a.policy || {}, on = !!p.enabled;
    return S.panneau("c12", "reglages", x.auto, on ? x.active : x.desactivee, S.annonce("bascule") +
      '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + x.autoTexte(p) + "</p>" +
      '<div style="display:flex;align-items:center;gap:12px">' + S.interrupteur(on, x.interrupteur(on), a.can_edit ? { act: "basculerAuto", donnee: a } : null) + '<span style="font-size:14px">' +
      (on ? x.autoOn(a.auto_today || 0) : x.autoOff) + "</span></div>");
  }

  // ---- partie ajoutée (fonctions ajoutées)
  function tableau(entetes, lignes, largeur) {
    return '<div class="tbl"><table style="min-width:' + (largeur || 640) + 'px"><thead><tr>' + entetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function texte(t) { return '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + t + "</p>"; }
  function details(pend, lg, x) {
    if (!pend.length) { return ""; }
    var l = pend.map(function (r) {
      var why = r.auto_checks && Array.isArray(r.auto_checks.reasons) ? r.auto_checks.reasons : null;
      return '<tr><td>' + esc(nomStation(r, x)) + '</td><td>' + esc(S.dateHeure(r.expires_at, lg)) + '</td><td class="m">' +
        esc((r.pipelines || []).length > 1 ? r.pipelines.join(", ") : (r.receivers || []).join(", ") || "—") + '</td><td style="white-space:normal">' +
        (why ? esc(x.pasAutoCourt + why.join(" ; ")) : "—") + "</td></tr>";
    });
    return S.panneau("c12", "horloge", x.enCours, S.nb(pend.length, lg), tableau([x.station, x.expireLe, x.recepteursCol, x.autoCol], l, 720));
  }
  function decisions(recent, lg, x) {
    var l = recent.map(function (r) {
      var auto = r.decided_how === "auto" && (r.state === "accepted" || r.state === "done" || r.state === "expired");
      var etat = auto && r.state !== "expired" ? x.valideeAuto : x.etats[r.state] || r.state;
      var sorte = r.state === "done" || r.state === "accepted" ? "ok" : r.state === "refused" ? "err" : "mut";
      return '<tr><td>' + esc(nomStation(r, x)) + '<div style="font-family:' + MONO + ';font-size:12px;color:var(--mut)">' + esc(r.peer_ip || "") + "</div></td>" +
        '<td class="m">' + (r.mountpoint ? '<a href="base.html#' + encodeURIComponent(r.mountpoint) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + esc(r.mountpoint) + "</a>" : "—") +
        (r.created_base ? " (" + x.creee + ")" : "") + '</td><td style="white-space:normal">' + S.etat(sorte, esc(etat)) +
        (r.reason ? '<div style="font-size:12.5px;color:var(--mut)">' + esc(r.reason) + "</div>" : "") + "</td><td>" + esc(auto ? x.parAuto : r.decided_by || "—") +
        "</td><td>" + esc(S.quand(r.decided_at || r.created_at, lg)) + "</td><td>" + (auto ? S.bouton(x.annulerAuto, { act: "annulerAuto", donnee: r }) : "") + "</td></tr>";
    });
    return S.panneau("c12", "horloge", x.tableauDecisions, S.nb(recent.length, lg), S.annonce("decisions") +
      (l.length ? tableau([x.station, x.base, x.decision, x.par, x.quand, ""], l, 760) : texte(x.aucuneDecision)));
  }
  function reglage(d, lg, x) {
    if (!ok(d.auto)) { return ""; }
    var p = d.auto.policy || {}, z = p.zone || {}, ro = !d.auto.can_edit, dis = ro ? " disabled" : "";
    var v = function (id, val) { return S.brouillon(id, val); };
    var m = function (id, val) { return S.modifie(id, val); };
    var num = function (n) { return typeof n === "number" && isFinite(n) ? String(n) : ""; };
    var champ = function (id, lib, val, attrs) { return S.champ(id, lib, v(id, val), { etat: m(id, val), attrs: dis + (attrs || "") }); };
    var excl = (p.exclusions || []).join("\n");
    return S.panneau("c12", "reglages", x.reglage, p.enabled ? x.active : x.desactivee, S.annonce("auto") + texte(x.autoJournal) +
      '<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px">' +
      champ("pa-max", x.maxJour, num(p.max_per_day), ' type="number" min="1" max="50"') + champ("pa-ip", x.maxIp, num(p.max_per_ip_per_day), ' type="number" min="1" max="10"') +
      champ("pa-lat", x.zLat, num(z.lat), ' inputmode="decimal"') + champ("pa-lon", x.zLon, num(z.lon), ' inputmode="decimal"') +
      champ("pa-r", x.zR, num(z.radius_km), ' type="number" min="1" max="5000"') + "</div>" +
      '<div class="fd ' + m("pa-excl", excl) + '" style="margin-top:12px"><label for="pa-excl">' + x.excl + '</label><textarea id="pa-excl" rows="3" spellcheck="false"' + dis +
      ' style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 14.5px ' + MONO + ';width:100%;box-sizing:border-box;resize:vertical">' +
      esc(v("pa-excl", excl)) + "</textarea></div>" +
      (ro ? texte(x.reserveAdmin) : S.rangee(S.bouton(x.enregistrer, { plein: true, act: "enregistrerAuto" }))));
  }
  function invitations(d, lg, x) {
    var inv = d.invitations;
    if (inv === null) { return ""; }
    var corps = texte(x.invitationsX) + S.annonce("invitations");
    if (admin(d)) {
      corps += '<div class="fd"><label for="pa-lots">' + x.lots + '</label><input id="pa-lots" type="file" accept=".json,application/json" multiple aria-describedby="pa-lotsh"><span class="hint" id="pa-lotsh">' +
        x.lotsAide + "</span></div>" + S.rangee(S.bouton(x.importer, { act: "importer" }));
    }
    if (!ok(inv)) {
      corps += S.message("err", esc(x.invInconnu + (inv && inv.erreur ? " (" + inv.erreur + ")" : "")));
    } else {
      var l = (inv.invitations || []).map(function (i) {
        return '<tr><td class="m">' + esc(i.station_id) + '</td><td class="m">' + esc(i.mountpoint) + "</td><td>" + esc(x.invEtats[i.state] || i.state) + "</td><td>" +
          esc(S.dateHeure(i.expires_at, lg)) + '</td><td><a href="base.html#' + encodeURIComponent(i.mountpoint) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + x.gerer + "</a>" +
          (i.token_id ? '<div style="font-family:' + MONO + ';font-size:12px;color:var(--mut)">' + esc(i.token_id) + "</div>" : "") + "</td><td>" +
          (admin(d) && (i.state === "issued" || i.state === "expired") ? S.bouton(x.revoquer, { act: "revoquer", donnee: i }) : "") + "</td></tr>";
      });
      corps += l.length ? tableau([x.station, x.pmCol, x.invCol, x.echeance, x.acces, ""], l, 820) : texte(x.aucuneInvitation);
      corps += S.rangee(S.bouton(x.premiere, { act: "premiere", attrs: st.apres ? "" : " disabled" }) + S.bouton(x.suivante, { act: "suivante", donnee: inv.next, attrs: inv.next ? "" : " disabled" }));
    }
    return S.panneau("c12", "lien", x.invitations, "", corps);
  }

  function adresseStation(lg, pr) {
    var fr = lg === "fr", u;
    try { u = new URL(pr.station_url); } catch (_) { return ""; }
    if (u.protocol !== "https:" || u.username || u.password) { return ""; }
    var h = u.hostname, local = /^((127|10|0)\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.|\[(::1\]|f[cd]|fe[89ab]))/i.test(h) ||
      /\.(local|lan|internal)$/i.test(h) || !/[.:]/.test(h);
    return '<p><strong>' + (fr ? "Adresse à donner aux Stations" : "Address to give Stations") +
      '</strong> <bdi>' + esc(u.host) + '</bdi>' + (local ? '<br>' + (fr ?
        "Adresse locale. Une Station distante a besoin d’une adresse joignable depuis son réseau." :
        "Local address. A remote Station needs an address reachable from its network.") : "") + "</p>";
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    var pr = d.pairing, liste = ok(pr) && Array.isArray(pr.requests) ? pr.requests : null;
    var pend = liste ? liste.filter(function (r) { return r.state === "pending"; }) : [];
    var recent = liste ? liste.filter(function (r) { return r.state !== "pending"; }) : [];
    var LIEN = "flex:none;display:flex;align-items:center;gap:8px;min-height:44px;padding:0 14px;font-size:14px;";
    var lien = function (txt, on, extra) {
      return '<a href="#"' + (on ? ' aria-current="page"' : "") + ' style="' + LIEN + (on ? "font-weight:600;color:var(--ink);border-bottom:2px solid var(--ink)" : "font-weight:500;color:var(--mut);border-bottom:2px solid transparent") + '">' + txt + (extra || "") + "</a>";
    };
    var compte = pend.length ? '<span style="font:600 11.5px ' + MONO + ';padding:1px 7px;border-radius:9px;background:var(--warn);color:var(--onacc)">' + S.nb(pend.length, lg) + "</span>" : "";
    var g;
    if (pr && pr.statut === 403) {
      g = S.vide(lg, "c12", "lien", x.demandes, "inconnu", x.reserveX, x.reserve);
    } else if (!liste) {
      g = S.vide(lg, "c12", "lien", x.demandes, "inconnu", esc(x.illisible + (pr && pr.erreur ? " (" + pr.erreur + ")" : "")));
    } else {
      g = (pend.length ? pend.map(function (r) { return carte(r, lg, x); }).join("") : S.vide(lg, "c12", "lien", x.demandes, "vide", x.vide + (pr.auto_enabled ? x.videAuto : ""))) +
        panneauAuto(d, lg, x);
    }
    var aj = liste ? details(pend, lg, x) + decisions(recent, lg, x) + reglage(d, lg, x) + invitations(d, lg, x) : "";
    return S.enTete(x.titre, x.desc, "") + (liste ? adresseStation(lg, pr) : "") +
      '<nav aria-label="' + x.parties + '" style="display:flex;gap:4px;overflow-x:auto;scrollbar-width:none;border-bottom:1px solid var(--line)">' +
      lien(x.demandes, true, compte) + lien(x.auto) + lien(x.decisions) + "</nav>" + S.annonce("demandes") +
      '<div class="g">' + g + "</div>" + S.ajouts(aj);
  }

  // ---- lots d'invitations : liste fermée des clés (aucune invitation privée ni clé envoyée par erreur)
  function lot(texteLot) {
    var b = JSON.parse(texteLot);
    var cles = function (v, attendues) {
      return v && typeof v === "object" && !Array.isArray(v) && Object.keys(v).length === attendues.length && attendues.every(function (k) { return Object.prototype.hasOwnProperty.call(v, k); });
    };
    var ident = function (v) { return typeof v === "string" && /^[A-Za-z0-9_-]{1,80}$/.test(v); };
    if (!cles(b, ["id", "entries"]) || !ident(b.id) || !Array.isArray(b.entries) || !b.entries.length || b.entries.length > 100) { throw new Error("lot"); }
    var vues = {};
    b.entries.forEach(function (e) {
      if (!cles(e, ["id", "station_id", "mountpoint", "secret_sha256", "scopes", "expires_at"]) || !ident(e.id) || !ident(e.station_id) || typeof e.mountpoint !== "string" ||
        !e.mountpoint.length || e.mountpoint.length > 128 || typeof e.secret_sha256 !== "string" || !/^[a-f0-9]{64}$/.test(e.secret_sha256) || !Array.isArray(e.scopes) ||
        !e.scopes.length || e.scopes.some(function (s) { return SCOPES.indexOf(s) < 0; }) || e.scopes.some(function (s, i) { return e.scopes.indexOf(s) !== i; }) ||
        typeof e.expires_at !== "string" || !isFinite(Date.parse(e.expires_at)) || vues[e.station_id]) { throw new Error("lot"); }
      vues[e.station_id] = true;
    });
    return b;
  }
  function lireFichier(f) {
    return new Promise(function (ok_, ko) { var r = new FileReader(); r.onload = function () { ok_(String(r.result)); }; r.onerror = function () { ko(r.error); }; r.readAsText(f); });
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    S.suivre(main, outils);
    var fini = function (cle, sorte, txt) { S.annoncer(cle, sorte, txt); return outils.rafraichir(); };
    var erreur = function (e) { return e && e.message ? e.message : String(e); };
    // Parties de la page : elles sont présentées comme des onglets ; ici, chacun mène à sa partie.
    var nav = main.querySelectorAll("nav a"), cibles = [".g > section:first-child", ".g > section.c12:last-child", ".g ~ .g > section:nth-last-child(3), .g ~ .g > section:first-child"];
    nav.forEach(function (a, i) {
      a.addEventListener("click", function (ev) {
        ev.preventDefault();
        var c = null;
        if (i === 2) { c = main.querySelector('[data-pa-partie="decisions"]'); }
        if (!c) { c = main.querySelector(cibles[i]); }
        nav.forEach(function (b) { b.removeAttribute("aria-current"); b.style.fontWeight = "500"; b.style.color = "var(--mut)"; b.style.borderBottomColor = "transparent"; });
        a.setAttribute("aria-current", "page"); a.style.fontWeight = "600"; a.style.color = "var(--ink)"; a.style.borderBottomColor = "var(--ink)";
        if (c) { c.scrollIntoView({ behavior: "smooth", block: "start" }); }
      });
    });
    // Partie « Décisions » : repérée par son titre (le balisage du panneau reste celui).
    main.querySelectorAll(".g ~ .g h2").forEach(function (h) { if (h.textContent === x.tableauDecisions) { h.closest("section").setAttribute("data-pa-partie", "decisions"); } });
    main.querySelectorAll("[data-pa-creer]").forEach(function (c) {
      c.addEventListener("change", function () { st.creer[c.getAttribute("data-pa-creer")] = c.checked; });
    });
    var codeDe = function (r) { var el = main.querySelector('[data-pa-code="' + CSS.escape(r.id) + '"]'); return el ? el.value.trim() : ""; };
    var creerDe = function (r) { var el = main.querySelector('[data-pa-creer="' + CSS.escape(r.id) + '"]'); return el ? el.checked : true; };
    S.relier(main, {
      accepter: function (b, r) {
        var code = codeDe(r), creer = creerDe(r);
        if (!code) { S.annoncer("demandes", "err", x.tapez); outils.rendre(); return; }
        var pipes = r.pipelines || [], noms = proposees(r), why = r.auto_checks && Array.isArray(r.auto_checks.reasons) ? r.auto_checks.reasons : null;
        var champs = (pipes.length > 1 ? pipes : [null]).map(function (p, i) {
          return S.champ("pa-mp-" + i, p === null ? x.nomBase : x.nomBaseR(esc(p)), noms[i] || "", { attrs: ' maxlength="100" required' });
        }).join("");
        S.dialogue(esc(x.dlgAccepter(nomStation(r, x))), champs + "<p>" + esc(x.expire(S.quand(r.expires_at, lg) === "—" ? "—" : S.dateHeure(r.expires_at, lg))) + " " + esc(x.remis) + "</p>" +
          (why ? "<p>" + esc(x.pasAuto(why.join(" ; "))) + "</p>" : ""), [[x.annuler, null, null], [x.accepter, { plein: true, icone: "ok" }, function (v) {
          var mps = Array.prototype.map.call(v.querySelectorAll("[id^=pa-mp-]"), function (el) { return el.value.trim(); });
          return api("/api/v1/pairing/" + encodeURIComponent(r.id) + "/accept", { methode: "POST", corps: { mountpoints: mps, code: code, create: creer } }).then(function (res) {
            S.oublier(["pa-code-" + cleId(r.id)]);
            var n = (res && res.mountpoints) || mps;
            S.annoncer("demandes", "ok", res && res.created_base ? x.accepteBases(n.length, n.join(", ")) : x.accepte);
          });
        }]], b);
      },
      refuser: function (b, r) {
        S.dialogue(esc(x.dlgRefuser(nomStation(r, x))), S.champ("pa-motif", x.motif, "", { aide: x.motifAide, attrs: ' maxlength="300"' }) + "<p>" + esc(x.refuseX) + "</p>",
          [[x.annuler, null, null], [x.refuser, { danger: true }, function (v) {
            var motif = v.querySelector("#pa-motif").value.trim();
            return api("/api/v1/pairing/" + encodeURIComponent(r.id) + "/refuse", { methode: "POST", corps: motif ? { reason: motif } : {} }).then(function () {
              S.annoncer("demandes", "ok", x.refuse);
            });
          }]], b);
      },
      annulerAuto: function (b, r) {
        S.confirmer(esc(x.dlgAnnuler(nomStation(r, x))), esc(x.annulerX), x.annulerAuto, { danger: true }, function () {
          return api("/api/v1/pairing/" + encodeURIComponent(r.id) + "/cancel", { methode: "POST", corps: {} }).then(function () { S.annoncer("decisions", "ok", x.annule); });
        }, b);
      },
      // Interrupteur : agit tout de suite avec les limites déjà enregistrées ; allumer demande confirmation,
      // car des bases seront ensuite acceptées sans personne.
      basculerAuto: function (b, a) {
        var p = a.policy || {}, on = !p.enabled;
        var envoyer = function () {
          return api("/api/v1/pairing/auto", { methode: "PUT", corps: { enabled: on, max_per_day: p.max_per_day, max_per_ip_per_day: p.max_per_ip_per_day, zone: p.zone || null, exclusions: p.exclusions || [] } })
            .then(function () { fini("bascule", "ok", on ? x.autoActive : x.autoCoupee); });
        };
        if (on) { S.confirmer(x.allumerQ, x.allumerX(p), x.allumer, { plein: true }, envoyer, b); return; }
        b.disabled = true;
        envoyer().catch(function (e) { fini("bascule", "err", erreur(e)); });
      },
      enregistrerAuto: function (b) {
        var val = function (id) { var el = main.querySelector("#" + id); return el ? String(el.value).trim() : ""; };
        var zs = [val("pa-lat"), val("pa-lon"), val("pa-r")], zone = zs.some(Boolean) ? { lat: Number(zs[0].replace(",", ".")), lon: Number(zs[1].replace(",", ".")), radius_km: Number(zs[2].replace(",", ".")) } : null;
        if (zone && !(zs.every(Boolean) && [zone.lat, zone.lon, zone.radius_km].every(isFinite))) { fini("auto", "err", x.zoneMal); return; }
        var corps = { enabled: !!(d.auto.policy || {}).enabled, max_per_day: Number(val("pa-max")) || 3, max_per_ip_per_day: Number(val("pa-ip")) || 1, zone: zone,
          exclusions: val("pa-excl").split("\n").map(function (s) { return s.trim(); }).filter(Boolean) };
        b.disabled = true;
        api("/api/v1/pairing/auto", { methode: "PUT", corps: corps }).then(function () {
          S.oublier(["pa-max", "pa-ip", "pa-lat", "pa-lon", "pa-r", "pa-excl"]);
          fini("auto", "ok", x.limitesOk);
        }, function (e) { b.disabled = false; fini("auto", "err", erreur(e)); });
      },
      revoquer: function (b, i) {
        S.confirmer(esc(x.dlgRevoquer), esc(x.revoquerX), x.revoquer, { danger: true }, function () {
          return api("/api/v1/station-invitations/" + encodeURIComponent(i.id), { methode: "DELETE" }).then(function () { S.annoncer("invitations", "ok", x.revoquee); });
        }, b);
      },
      premiere: function () { st.apres = ""; st.pages = []; outils.rafraichir(); },
      suivante: function (b, next) { if (!next) { return; } st.pages.push(st.apres); st.apres = next; outils.rafraichir(); },
      importer: function (b) {
        var el = main.querySelector("#pa-lots"), files = el && el.files ? Array.prototype.slice.call(el.files) : [];
        if (!files.length) { fini("invitations", "err", x.aucunFichier); return; }
        if (files.length > 100 || files.some(function (f) { return f.size > 131072; }) || files.reduce(function (n, f) { return n + f.size; }, 0) > 10 * 1024 * 1024) { fini("invitations", "err", x.tropGros); return; }
        b.disabled = true;
        var envoyes = 0, lots = [];
        Promise.all(files.map(lireFichier)).then(function (textes) {
          var ids = {}, stations = {};
          textes.forEach(function (t) {
            var l;
            try { l = lot(t); } catch (e) { throw new Error(x.lotInvalide); }
            if (ids[l.id]) { throw new Error(x.lotDouble); }
            ids[l.id] = true;
            l.entries.forEach(function (e) { if (stations[e.station_id]) { throw new Error(x.stationDouble); } stations[e.station_id] = true; });
            lots.push(l);
          });
          // Toute la sélection est vérifiée avant le premier envoi ; chaque lot reste atomique.
          return lots.reduce(function (p, l) {
            return p.then(function () { return api("/api/v1/station-invitations", { methode: "POST", corps: l }).then(function () { envoyes++; }); });
          }, Promise.resolve());
        }).then(function () { fini("invitations", "ok", x.lotsFaits(envoyes, lots.length)); },
          function (e) { b.disabled = false; fini("invitations", "err", envoyes || lots.length ? x.lotsCoupe(envoyes, erreur(e)) : erreur(e)); });
      }
    });
  }

  Vigie.page({
    onglet: "bases.html", sous: "appairages.html", titre: { fr: "Appairages", en: "Pairings" }, intervalle: 10000,
    charger: charger, contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
