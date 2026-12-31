// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Bases › Appairages. Même balisage aux deux tailles d'écran.
//   GET  /api/v1/pairing/linked               Stations reliées avec leurs noms de base (opérateur)
//   POST /api/v1/bases/{mp}/unlink-station   délier la Station de toutes ses bases (opérateur)
//   GET  /api/v1/pairing                      demandes en attente et décisions des dernières 24 h (opérateur)
//   POST /api/v1/pairing/{id}/accept          accepter les noms indiqués (opérateur)
//   POST /api/v1/pairing/{id}/refuse          refuser, motif facultatif (opérateur)
//   POST /api/v1/pairing/{id}/cancel          annuler une validation automatique (opérateur)
//   GET/PUT /api/v1/pairing/auto              validation automatique (lecture : opérateur ; réglage : administrateur)
//   GET/PUT /api/v1/register/settings         inscription sans compte (lecture : opérateur ; réglage : administrateur)
//   GET/POST /api/v1/station-invitations, DELETE /api/v1/station-invitations/{id}   invitations du parc
// Fonctions reprises (vue « bases/appairages ») : accepter (un nom de base par
// récepteur, créer la base au besoin), refuser avec un motif, décisions des dernières 24 h et
// annulation d'une validation automatique, réglage de la validation automatique, invitations du parc
// (liste par pages, import des lots publics, révocation). Relecture toutes les 10 s, comme avant.
//
// Seule une ancienne Station à remplacer propose encore la saisie de son code.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var MONO = S.MONO, DISP = S.DISP;
  var st = { apres: "", pages: [], remplacer: {}, fichiers: null, envois: {} };
  // Onglets de la page, dans l'adresse (« appairages.html#auto ») : un onglet montre seulement son contenu.
  // « #pa-liees », ancre de la page d'avant, mène aussi à son onglet.
  var ONGLETS = ["demandes", "auto", "decisions", "liees", "invitations"];
  // Partie nommée par un message et son onglet.
  var ANNONCES = { demandes: "demandes", bascule: "auto", auto: "auto", inscription: "auto", decisions: "decisions", liees: "liees", invitations: "invitations" };
  var SCOPES = ["status:read", "telemetry:write", "reference:declare", "metadata:write", "operations:read", "receiver:update"];

  var T = {
    fr: {
      titre: "Appairages", desc:"Vérifiez la Station avant de l’accepter. La base restera en observation jusqu’à réception d’une position cohérente.",
      parties: "Parties des appairages", demandes: "Demandes", auto: "Validation automatique", decisions: "Décisions des dernières 24 h",
      enAttente: "en attente", sansNom: "Station sans nom",
      baseProposee: "Base proposée", basesProposees: "Bases proposées", existante: "base existante", nouvelle: "nouvelle base", aucune: "aucune", dejaReliee: "déjà reliée",
      remplacerToutes: "Remplacer les bases existantes", sansRemplacer: "Sans remplacement, le Hub crée de nouvelles bases avec des noms libres. Les anciennes restent sans Station.",
      melange: function (n) { return "Déjà dans le Hub : " + n + ". Pour créer de nouvelles bases, donnez un autre nom ici. Pour garder les bases existantes, refusez la demande, puis reliez d’abord leurs récepteurs seuls depuis la Station."; },
      melangeEtat: "Une base archivée ou en quarantaine se réactive d’abord dans sa fiche.",
      nomPris: function (n) { return "Rien n’a été accepté : le nom " + n + " est celui d’une base existante."; },
      nRecepteurs: function (n) { return n + " récepteurs"; },
      recepteur: "Récepteur", recepteurs: "Récepteurs", nonIndique: "non indiqué", nonIndiquee: "non indiquée",
      position: "Position approchée", environ: "≈ 1 km", adresse: "Adresse", logiciel: "Logiciel",
      codeLu: "Code lu sur la Station", codeAide: "Tapez le code affiché par la Station : le hub le compare.",
      archivee: "archivée", quarantaine: "en quarantaine", accepter: "Accepter", refuser: "Refuser", annuler: "Annuler",
      active: "active", desactivee: "désactivée",
      autoTexte: function (p) {
        return "Accepter les nouvelles Stations. Le hub ne les cherche pas : il accepte celles qui demandent. La mise en service reste manuelle" +
          (p && p.zone ? " (" + nb(p.zone.radius_km) + " km autour de " + nb(p.zone.lat, 2) + "°, " + nb(p.zone.lon, 2) + "°)" : " (aucune zone : partout)") +
          ", au plus " + nb(p ? p.max_per_day : null) + " bases par jour et " + nb(p ? p.max_per_ip_per_day : null) + " par adresse. Une base existante attend toujours un administrateur.";
      },
      autoInconnu: "Le réglage de la validation automatique n’a pas pu être lu : son état n’est pas connu.",
      interrupteur: function (on) { return "Validation automatique : " + (on ? "activé" : "coupé"); },
      autoOn: function (n) { return "Active : " + n + (n > 1 ? " bases validées" : " base validée") + " automatiquement en 24 h"; },
      autoOff: "Désactivée : chaque demande attend un opérateur",
      vide: "Aucune demande. Vérifiez l’adresse du Hub et le port saisis sur la Station.",
      videAuto: " La validation automatique est active.",
      reserve: "Réservé aux opérateurs et administrateurs", reserveX: "Les demandes d’appairage se voient avec un compte opérateur ou administrateur.",
      illisible: "Les demandes n’ont pas pu être lues. La liste n’est pas vide : elle n’est pas connue.",
      decisionsInconnues: "Les décisions n’ont pas pu être lues.", nbInconnu: "nombre de demandes inconnu",
      tapez: "Tapez le code affiché sur la Station.",
      nomBase: "Nom de la base", nomBaseR: function (p) { return "Récepteur " + p + " → nom de la base"; },
      accepte: "Appairage accepté.",
      liees: "Stations reliées", aucuneLiee: "Aucune Station reliée.", pasLues: "Impossible de lire les Stations reliées.",
      nomConserve: "nom conservé après accord",
      ancienneLiaison: "Station reliée avec l’ancien parcours",
      publicationSeule: "Aucune Station appairée. Cette base publie avec un mot de passe.",
      couperPublication: "Couper la publication", publicationCoupee: "Publication coupée. Le nom et l’historique sont conservés.",
      couperT: function (mp) { return "Couper la publication de " + mp + " ?"; },
      couperX: "Le mot de passe sera retiré et la source déconnectée. La base gardera son nom et son historique.",
      nomFinal: "Nom après accord", nomsFinaux: "Noms après accord",
      nomModifie: "Le nom a changé. Vérifiez le nom proposé avant d’accepter.",
      delier: "Délier", delierT: function (nom) { return "Délier la Station « " + nom + " » ?"; },
      delierX: function (noms) { return "Le hub coupera les accès de cette Station et la publication de " + noms + ". Chaque base gardera son nom et son historique. La Station pourra demander un nouvel appairage."; },
      deliee: "Station déliée. Accès retirés et publication coupée.",
      publicationAttente: "Station déliée et accès retirés. Vérifiez que la publication est bien coupée.",
      liaisonChangee: "La liaison a changé. Vérifiez la Station avant de réessayer.",
      delierIncertain: "Le hub n’a pas confirmé le résultat. Vérifiez la liste des Stations reliées.",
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
      maxAttente: "Demandes en attente, au plus", maxAttenteIp: "Demandes en attente d’une même adresse IP, au plus", maxObserv: "Bases en observation sans accord, au plus",
      partage: "Un même réseau d’adresses prend au plus la moitié des places. Les Stations déjà reliées gardent quelques places de plus ; une Station invitée n’en a pas besoin.",
      insc: "Inscription sans compte", inscOuverte: "ouverte", inscFermee: "fermée", inscEtat: function (on) { return on ? "Ouverte" : "Fermée"; },
      inscTexte: "Allumée, toute personne peut inscrire une base sans compte. Une demande dont aucun flux n’est venu est effacée après le délai.",
      inscInterrupteur: function (on) { return "Inscription sans compte : " + (on ? "activée" : "coupée"); },
      inscJours: "Délai avant effacement (jours)", inscBouton: "Changer le délai", inscOk: "Inscription sans compte ouverte.", inscNon: "Inscription sans compte fermée.", inscDelaiOk: "Délai enregistré.",
      inscInconnu: "Le réglage de l’inscription sans compte n’a pas pu être lu : son état n’est pas connu.",
      zLat: "Zone autorisée : latitude du centre (°, vide : partout)", zLon: "Longitude du centre (°)", zR: "Rayon (km)",
      excl: "Exclusions, une par ligne : début d’adresse IP (203.0.113.), morceau du nom de la Station, ou nom de base",
      enregistrer: "Enregistrer", reserveAdmin: "Réglage réservé aux administrateurs.",
      zoneMal: "Zone : latitude, longitude et rayon, ou les trois vides.", autoActive: "Validation automatique active.", autoCoupee: "Validation automatique désactivée.",
      autoJournal: "Chaque validation automatique est inscrite au journal, signalée par une alerte « validée automatiquement » et peut être annulée dans <a href=\"#decisions\" style=\"color:var(--ink);text-decoration:underline;text-underline-offset:3px\">« Décisions des dernières 24 h »</a>.",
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
      titre: "Pairings", desc:"Check the Station before accepting. Its base stays under observation until a consistent position is received.",
      parties: "Pairing sections", demandes: "Requests", auto: "Automatic approval", decisions: "Decisions of the last 24 h",
      enAttente: "pending", sansNom: "Unnamed Station",
      baseProposee: "Proposed base", basesProposees: "Proposed bases", existante: "existing base", nouvelle: "new base", aucune: "none", dejaReliee: "already linked",
      remplacerToutes: "Replace the existing bases", sansRemplacer: "Without replacement, the Hub creates new bases with available names. The old ones are left without a Station.",
      melange: function (n) { return "Already in the Hub: " + n + ". To create new bases, enter another name here. To keep the existing bases, refuse the request, then link their receivers alone first from the Station."; },
      melangeEtat: "An archived or quarantined base must first be reactivated from its details page.",
      nomPris: function (n) { return "Nothing was accepted: the name " + n + " belongs to an existing base."; },
      nRecepteurs: function (n) { return n + " receivers"; },
      recepteur: "Receiver", recepteurs: "Receivers", nonIndique: "not given", nonIndiquee: "not given",
      position: "Approximate position", environ: "≈ 1 km", adresse: "Address", logiciel: "Software",
      codeLu: "Code read on the Station", codeAide: "Type the code shown by the Station: the hub compares it.",
      archivee: "archived", quarantaine: "quarantined", accepter: "Accept", refuser: "Refuse", annuler: "Cancel",
      active: "on", desactivee: "off",
      autoTexte: function (p) {
        return "Accept new Stations. The hub does not look for them: it accepts those that ask. Putting the base into service is still manual" +
          (p && p.zone ? " (" + nbEn(p.zone.radius_km) + " km around " + nbEn(p.zone.lat, 2) + "°, " + nbEn(p.zone.lon, 2) + "°)" : " (no area: anywhere)") +
          ", at most " + nbEn(p ? p.max_per_day : null) + " bases per day and " + nbEn(p ? p.max_per_ip_per_day : null) + " per address. An existing base always waits for an administrator.";
      },
      autoInconnu: "The automatic approval setting could not be read: its state is unknown.",
      interrupteur: function (on) { return "Automatic approval: " + (on ? "on" : "off"); },
      autoOn: function (n) { return "On: " + n + (n === 1 ? " base" : " bases") + " approved automatically in 24 h"; },
      autoOff: "Off: every request waits for an operator",
      vide: "No requests. Check the Hub address and port entered on the Station.",
      videAuto: " Automatic approval is on.",
      reserve: "Reserved to operators and administrators", reserveX: "Pairing requests are visible with an operator or administrator account.",
      illisible: "Requests could not be read. The list is not empty: it is unknown.",
      decisionsInconnues: "Decisions could not be read.", nbInconnu: "number of requests unknown",
      tapez: "Type the code shown on the Station.",
      nomBase: "Base name", nomBaseR: function (p) { return "Receiver " + p + " → base name"; },
      accepte: "Pairing accepted.",
      liees: "Linked Stations", aucuneLiee: "No linked Stations.", pasLues: "Could not read the linked Stations.",
      nomConserve: "name retained on approval",
      ancienneLiaison: "Station linked using the previous method",
      publicationSeule: "No paired Station. This base publishes with a password.",
      couperPublication: "Stop publishing", publicationCoupee: "Publishing stopped. The name and history were kept.",
      couperT: function (mp) { return "Stop publishing " + mp + "?"; },
      couperX: "The password will be removed and the source disconnected. The base will keep its name and history.",
      nomFinal: "Name after approval", nomsFinaux: "Names after approval",
      nomModifie: "The name has changed. Check the proposed name before accepting.",
      delier: "Unlink", delierT: function (nom) { return "Unlink Station “" + nom + "”?"; },
      delierX: function (noms) { return "The hub will revoke this Station’s access and stop publishing " + noms + ". Each base will keep its name and history. The Station can request pairing again."; },
      deliee: "Station unlinked. Access revoked and publication stopped.",
      publicationAttente: "Station unlinked and access revoked. Check that publication has stopped.",
      liaisonChangee: "The link has changed. Check the Station before trying again.",
      delierIncertain: "The hub did not confirm the result. Check the list of linked Stations.",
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
      maxAttente: "Pending requests, at most", maxAttenteIp: "Pending requests from one IP address, at most", maxObserv: "Bases under observation without approval, at most",
      partage: "One address network takes at most half of the places. Stations already linked keep a few extra places; an invited Station does not need one.",
      insc: "Registration without an account", inscOuverte: "open", inscFermee: "closed", inscEtat: function (on) { return on ? "Open" : "Closed"; },
      inscTexte: "When on, anyone can register a base without an account. A request from which no stream has come is deleted after the delay.",
      inscInterrupteur: function (on) { return "Registration without an account: " + (on ? "on" : "off"); },
      inscJours: "Delay before deletion (days)", inscBouton: "Change the delay", inscOk: "Registration without an account opened.", inscNon: "Registration without an account closed.", inscDelaiOk: "Delay saved.",
      inscInconnu: "The setting for registration without an account could not be read: its state is not known.",
      zLat: "Allowed area: latitude of the centre (°, empty: anywhere)", zLon: "Longitude of the centre (°)", zR: "Radius (km)",
      excl: "Exclusions, one per line: start of an IP address (203.0.113.), part of the Station name, or base name",
      enregistrer: "Save", reserveAdmin: "Setting reserved to administrators.",
      zoneMal: "Area: latitude, longitude and radius, or all three empty.", autoActive: "Automatic approval on.", autoCoupee: "Automatic approval off.",
      autoJournal: "Each automatic approval is logged, reported by an “approved automatically” alert and can be cancelled in <a href=\"#decisions\" style=\"color:var(--ink);text-decoration:underline;text-underline-offset:3px\">“Decisions of the last 24 h”</a>.",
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
  function peutDelier(me) { return me && (me.role === "admin" || me.role === "operator"); }
  function charger(api) {
    var moi = S.lire(api, "/api/v1/me");
    return Promise.all([lire(api, "/api/v1/pairing"), lire(api, "/api/v1/pairing/auto"),
      lire(api, "/api/v1/station-invitations?" + (st.apres ? "after=" + encodeURIComponent(st.apres) + "&" : "") + "limit=100"),
      moi, S.lire(api, "/api/v1/auth/totp"), moi.then(function (me) {
        return peutDelier(me) ? lire(api, "/api/v1/pairing/linked") : null;
      }), moi.then(function (me) {
        return peutDelier(me) ? lire(api, "/api/v1/register/settings") : null;
      })]).then(function (r) {
      return { pairing: r[0], auto: r[1], invitations: r[2], me: r[3], totp: r[4], liees: r[5], inscription: r[6] };
    });
  }
  function ok(x) { return !!x && !x.erreur; }
  function role(d) { return d.me && d.me.role ? d.me.role : ""; }
  function admin(d) { return role(d) === "admin"; }
  // Un propriétaire ou un lecteur n'a que « Demandes », qui dit à qui la page est réservée. Une autre
  // lecture en échec ne retire aucun onglet.
  function ongletsDe(d) {
    return role(d) === "owner" || role(d) === "viewer" || (d.pairing && d.pairing.statut === 403) ? ["demandes"] : ONGLETS;
  }
  function ancre() { return location.hash.replace(/^#(pa-)?/, ""); }
  function onglet(d) { var k = ancre(); return ongletsDe(d).indexOf(k) >= 0 ? k : "demandes"; }
  function cleId(id) { return String(id).replace(/[^A-Za-z0-9_-]/g, "_"); }
  function nomStation(r, x) { return r.name || x.sansNom; }

  // ---- éléments de base
  function pastilleAttente(x) {
    return '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid color-mix(in srgb,var(--warn) 33%,transparent);' +
      'background:color-mix(in srgb,var(--warn) 10%,transparent);color:var(--warnt);font-size:12.500px;font-weight:600;white-space:nowrap">' + S.ico("attention", 14, "var(--warn)", 2) + x.enAttente + "</span>";
  }
  function proposees(r) {
    var pipes = r.pipelines || [], prop = r.proposed || [];
    var noms = prop.slice(0, pipes.length || 1);
    // Le récepteur peut avoir perdu son nom proposé sans perdre sa clé.
    if (!noms.length && (r.existing_bases || []).some(function (b) { return b && b.linked; })) {
      noms = (r.existing_bases || []).map(function (b) { return b && b.linked ? b.mountpoint : ""; });
    }
    return noms;
  }
  // Plusieurs récepteurs : état de chaque nom proposé (existing_bases). Une base déjà liée à la clé du
  // récepteur est retrouvée par le hub ; les autres se remplacent toutes ensemble ou pas du tout.
  function existantes(r) {
    var noms = proposees(r), multi = (r.pipelines || []).length > 1;
    var bases = multi ? noms.map(function (_, i) { return (r.existing_bases || [])[i] || null; }) : [];
    var prises = bases.filter(function (b) { return b && !b.linked; });
    var toutes = prises.length > 0 && noms.length === r.pipelines.length && bases.every(function (b) { return b && b.available && !b.unlinked; });
    return { bases: bases, prises: prises, toutes: toutes, melange: prises.length > 0 && !toutes };
  }
  // Une base arrêtée bloque l'accord tant que son nom est demandé : même règle que le hub, y compris
  // le nom d'origine avant le suffixe pour le récepteur relié. Un autre nom crée une nouvelle base.
  function accordPossible(bloquees, noms) {
    return noms.every(function (nom, i) {
      var n = nom.trim().toLowerCase();
      return /^[a-z0-9_.-]{1,100}$/.test(n) && bloquees.every(function (b) {
        var mp = b.mountpoint.toLowerCase();
        return n !== mp && !(b.linked && b.rang === i && n === mp.replace(/-[0-9]+$/, ""));
      });
    });
  }
  function arretee(b) { return !!b && (b.state === "archived" || b.state === "quarantine"); }
  // Largeur de la carte i sur n : trois par ligne, et la dernière ligne toujours pleine.
  function largeurCarte(i, n) {
    if (n === 1) { return "c12"; }
    return i >= n - (n % 3 === 1 ? 4 : n % 3 === 2 ? 2 : 0) ? "c6" : "c4";
  }
  function carte(r, lg, x, largeur) {
    var pipes = r.pipelines || [], noms = proposees(r), exists = !!r.existing_base, k = cleId(r.id), ex = existantes(r);
    // Un nom gardé après déliaison sera repris sur accord, sans remplacer une autre Station.
    var premiere = (r.existing_bases || [])[0], suggestions = r.suggested_mountpoints || [];
    var bloquees = [];
    (r.existing_bases || []).forEach(function (b, i) {
      if (arretee(b) && b.linked) { bloquees.push({ mountpoint: b.mountpoint, linked: true, rang: i }); }
    });
    var garde = pipes.length <= 1 && premiere && premiere.unlinked && premiere.linked;
    if (pipes.length <= 1 && premiere && premiere.linked) { noms[0] = premiere.mountpoint; }
    var base = pipes.length > 1 ? (noms.map(function (n, i) {
      var b = ex.bases[i];
      return b ? esc(b.mountpoint) + " (" + (b.state === "archived" ? x.archivee : b.state === "quarantine" ? x.quarantaine : b.unlinked && b.linked ? x.nomConserve : b.linked ? x.dejaReliee : x.existante) + ")" : esc(n) || "—";
    }).join(", ") || x.aucune) + " · " + x.nRecepteurs(pipes.length)
      : noms[0] ? esc(noms[0]) + " · " + (garde ? x.nomConserve : exists ? x.existante : x.nouvelle) : x.aucune;
    var etat = premiere && premiere.linked ? premiere.state : r.existing_base;
    var blocage = pipes.length > 1 ? "" : etat === "archived" ? x.archivee : etat === "quarantine" ? x.quarantaine : "";
    if (blocage && !suggestions.length && !bloquees.length && (r.existing_mountpoint || noms[0])) {
      bloquees.push({ mountpoint: r.existing_mountpoint || noms[0], linked: false, rang: 0 });
    }
    var interdit = bloquees.length > 0 || (blocage && !suggestions.length);
    if (blocage) { base += " · " + blocage; }
    var rec = (r.receivers || []).length ? esc(r.receivers.join(", ")) : x.nonIndique;
    var pos = typeof r.lat === "number" && typeof r.lon === "number" ? S.nb(r.lat, lg, 2) + "°, " + S.nb(r.lon, lg, 2) + "° · " + x.environ : x.nonIndiquee;
    var logi = [r.edition, r.version].filter(Boolean).join(" ") || "—";
    var fr = lg === "fr", remplacement = pipes.length > 1 ? ex.toutes : exists && !(premiere && premiere.linked) && !blocage && noms.length === 1;
    var c = remplacement && st.remplacer[r.id];
    var choix = remplacement ? '<label><input type="checkbox" data-pa-remplacer="' + esc(r.id) + '"' +
      (c ? " checked" : "") + '> ' + (pipes.length > 1 ? x.remplacerToutes + "</label>" + texte(x.sansRemplacer) :
        (fr ? "Remplacer la Station de " : "Replace the Station for ") +
      esc(r.existing_mountpoint || noms[0]) + "</label>" + texte(fr ?
        "Sans remplacement, le Hub donne un nom libre à la nouvelle base." :
        "Without replacement, the Hub assigns an available name to the new base.")) :
      ex.melange ? '<div data-pa-melange>' + S.message("warn", esc(x.melange(ex.prises.map(function (b) { return b.mountpoint; }).join(", "))) +
        (ex.prises.some(function (b) { return !b.available; }) ? " " + x.melangeEtat : "")) + "</div>" : "";
    if (c && !r.wait) {
      choix += S.champ("pa-code-" + k, x.codeLu, S.brouillon("pa-code-" + k, ""), { aide: x.codeAide, attrs: ' autocomplete="off" maxlength="12" data-pa-code' });
    }
    // Dans un lot mêlant des bases existantes et nouvelles, l'opérateur
    // doit choisir lui-même les noms libres. Un suffixe n'est qu'une aide.
    var aSaisir = ex.melange ? suggestions.filter(function (_, i) {
      return ex.bases[i] && !ex.bases[i].linked;
    }) : [];
    var finaux = [];
    var champs = (pipes.length > 1 ? pipes : [null]).map(function (p, i) {
      var b = (r.existing_bases || [])[i], id = "pa-mp-" + k + "-" + i;
      var initial = b && (b.linked || c) ? b.mountpoint : (!ex.melange && suggestions[i]) || noms[i] || "";
      var conserve = b && b.linked && !b.unlinked && !arretee(b);
      var valeur = conserve ? initial : c ? (p === null && r.existing_mountpoint || initial) : S.brouillon(id, initial);
      finaux.push(valeur);
      return S.champ(id, p === null ? x.nomBase : x.nomBaseR(esc(p)), valeur,
        { etat: c || conserve ? "" : S.modifie(id, initial), attrs: ' maxlength="100" data-pa-mp' + (c || conserve ? " readonly" : " required") });
    }).join("");
    return '<section class="p ' + largeur + ' demande-station"' + (interdit ? ' data-pa-bloquees="' + esc(JSON.stringify(bloquees)) + '"' : "") + '><div style="display:flex;justify-content:space-between;gap:10px;align-items:center;margin-bottom:12px"><span style="font-family:' + DISP +
      ';font-size:19px;font-weight:600">' + esc(nomStation(r, x)) + "</span>" + pastilleAttente(x) + '</div><div class="demande-corps"><div>' +
      S.cle(pipes.length > 1 ? x.basesProposees : x.baseProposee, base) + S.cle((r.receivers || []).length > 1 ? x.recepteurs : x.recepteur, rec) +
      S.cle(x.position, pos) + S.cle(x.adresse, esc(r.peer_ip || "—")) +
      '<details class="base-pli"><summary>' + (lg === "en" ? "Request details" : "Détails de la demande") + "</summary>" +
      S.cle(x.logiciel, esc(logi)) + S.cle(x.expireLe, esc(S.dateHeure(r.expires_at, lg))) + "</details></div><div>" +
      champs + choix + (aSaisir.length && !interdit ?
        S.cle(fr ? "Suggestions de noms libres" : "Suggested available names", esc(aSaisir.join(", "))) : "") +
      (suggestions.length && !interdit && !ex.melange ?
        S.cle(finaux.length > 1 ? x.nomsFinaux : x.nomFinal, '<span data-pa-finaux>' + esc(finaux.join(", ")) + "</span>") : "") +
      (interdit ? texte((fr ?
        "Réactivez la base archivée ou en quarantaine depuis sa fiche, donnez un autre nom pour créer une nouvelle base, ou refusez la demande." :
        "Reactivate the archived or quarantined base from its details page, enter another name to create a new base, or refuse the request.") + " " +
        bloquees.map(function (b) {
          return '<a href="base.html#' + encodeURIComponent(b.mountpoint) + '/acces">' + esc(b.mountpoint) + "</a>";
        }).join(" · ")) : "") +
      S.rangee(S.bouton(x.accepter, { plein: true, icone: "ok", act: "accepter", donnee: r, attrs: " data-pa-accepter" + (st.envois[r.id] || (interdit && !accordPossible(bloquees, finaux)) ? " disabled" : "") }) + S.bouton(x.refuser, { act: "refuser", donnee: r })) + "</div></div></section>";
  }
  function stationsReliees(d, lg, x) {
    var r = d.liees;
    var stations = ok(r) && Array.isArray(r.stations) ? r.stations : null;
    var corps = !stations ? S.message("warn", x.pasLues) : !stations.length ? texte(x.aucuneLiee) :
      '<ul class="stations-reliees">' + stations.map(function (s) {
        if (!s || !s.station_id || !Array.isArray(s.mountpoints) || !s.mountpoints.length ||
          !s.mountpoints.every(function (mp) { return typeof mp === "string" && /^[A-Za-z0-9_.-]{1,100}$/.test(mp); })) {
          return "<li>" + S.message("warn", x.pasLues) + "</li>";
        }
        var bases = s.mountpoints.map(function (mp) {
          return '<a href="base.html#' + encodeURIComponent(mp) + '/acces">' + esc(mp) + "</a>";
        });
        var seule = s.kind === "password", nom = seule ? x.publicationSeule : s.kind === "legacy" ? x.ancienneLiaison : nomStation(s, x);
        return '<li style="display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:12px;padding:12px 0;border-top:1px solid var(--line)">' +
          '<div style="min-width:0;flex:1 1 190px;overflow-wrap:anywhere"><strong>' + esc(nom) + "</strong><br>" +
          bases.join(" · ") + "</div>" + S.bouton(seule ? x.couperPublication : x.delier, { act: "delier", donnee: s, attrs: " data-pa-delier" }) + "</li>";
      }).join("") + "</ul>";
    return '<section class="p c12" id="pa-liees">' + S.tete("lien", x.liees, stations ? S.nb(stations.length, lg) : "") +
      S.annonce("liees") + corps + "</section>";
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
      champ("pa-max", x.maxJour, num(p.max_per_day), ' type="number" min="1" max="500"') + champ("pa-ip", x.maxIp, num(p.max_per_ip_per_day), ' type="number" min="1" max="10"') +
      champ("pa-att", x.maxAttente, num(p.max_pending), ' type="number" min="10" max="1000"') + champ("pa-attip", x.maxAttenteIp, num(p.max_pending_per_ip), ' type="number" min="1" max="50"') +
      champ("pa-obs", x.maxObserv, num(p.max_observed), ' type="number" min="1" max="500"') +
      champ("pa-lat", x.zLat, num(z.lat), ' inputmode="decimal"') + champ("pa-lon", x.zLon, num(z.lon), ' inputmode="decimal"') +
      champ("pa-r", x.zR, num(z.radius_km), ' type="number" min="1" max="5000"') + "</div>" + texte(x.partage) +
      '<div class="fd ' + m("pa-excl", excl) + '" style="margin-top:12px"><label for="pa-excl">' + x.excl + '</label><textarea id="pa-excl" rows="3" spellcheck="false"' + dis +
      ' style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 14.5px ' + MONO + ';width:100%;box-sizing:border-box;resize:vertical">' +
      esc(v("pa-excl", excl)) + "</textarea></div>" +
      (ro ? texte(x.reserveAdmin) : S.rangee(S.bouton(x.enregistrer, { plein: true, act: "enregistrerAuto" }))));
  }
  function inscription(d, lg, x) {
    var r = d.inscription;
    if (!ok(r)) { return S.vide(lg, "c12", "reglages", x.insc, "inconnu", x.inscInconnu); }
    var on = !!r.enabled, peut = admin(d), jours = String(r.delai_jours);
    return S.panneau("c12", "reglages", x.insc, on ? x.inscOuverte : x.inscFermee, S.annonce("inscription") + texte(x.inscTexte) +
      '<div style="display:flex;align-items:center;gap:12px;margin-bottom:12px">' + S.interrupteur(on, x.inscInterrupteur(on), peut ? { act: "basculerInscription", donnee: r } : null) +
      '<span style="font-size:14px">' + x.inscEtat(on) + "</span></div>" +
      '<div style="max-width:260px">' + S.champ("pa-insc-jours", x.inscJours, S.brouillon("pa-insc-jours", jours), { etat: S.modifie("pa-insc-jours", jours), attrs: (peut ? "" : " disabled") + ' type="number" min="1" max="90"' }) + "</div>" +
      (peut ? S.rangee(S.bouton(x.inscBouton, { plein: true, act: "enregistrerInscription", donnee: r })) : texte(x.reserveAdmin)));
  }
  function invitations(d, lg, x) {
    var inv = d.invitations;
    var corps = texte(x.invitationsX) + S.annonce("invitations");
    if (admin(d)) {
      corps += '<div class="fd"><label for="pa-lots">' + x.lots + '</label><input id="pa-lots" type="file" accept=".json,application/json" multiple aria-describedby="pa-lotsh"><span class="hint" id="pa-lotsh">' +
        x.lotsAide + "</span></div>" + S.rangee(S.bouton(x.importer, { act: "importer", attrs: st.envois.lots ? " disabled" : "" }));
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
      corps += l.length ? '<div style="margin-top:14px">' + tableau([x.station, x.pmCol, x.invCol, x.echeance, x.acces, ""], l, 820) + "</div>" : texte(x.aucuneInvitation);
      corps += S.rangee(S.bouton(x.premiere, { act: "premiere", attrs: st.apres ? "" : " disabled" }) + S.bouton(x.suivante, { act: "suivante", donnee: inv.next, attrs: inv.next ? "" : " disabled" }));
    }
    return S.panneau("c12", "lien", x.invitations, "", corps);
  }

  // Contenu de l'onglet choisi.
  function vue(cur, d, lg, x, liste, pend) {
    var pr = d.pairing;
    if (cur === "auto") { return panneauAuto(d, lg, x) + reglage(d, lg, x) + inscription(d, lg, x); }
    if (cur === "liees") { return stationsReliees(d, lg, x); }
    if (cur === "invitations") { return invitations(d, lg, x); }
    if (pr && pr.statut === 403) { return S.vide(lg, "c12", "lien", x.demandes, "inconnu", x.reserveX, x.reserve); }
    if (!liste) {
      return S.vide(lg, "c12", cur === "decisions" ? "horloge" : "lien", x[cur], "inconnu",
        esc((cur === "decisions" ? x.decisionsInconnues : x.illisible) + (pr && pr.erreur ? " (" + pr.erreur + ")" : "")));
    }
    if (cur === "decisions") { return decisions(liste.filter(function (r) { return r.state !== "pending"; }), lg, x); }
    return (pend.length ? pend.map(function (r, i) { return carte(r, lg, x, largeurCarte(i, pend.length)); }).join("") :
      S.vide(lg, "c12", "lien", x.demandes, "vide", x.vide + (pr.auto_enabled ? x.videAuto : ""))) +
      adresseStation(lg, pr) + observation(lg, pr, x) + details(pend, lg, x);
  }

  function adresseStation(lg, pr) {
    var fr = lg === "fr", u;
    try { u = new URL(pr.station_url); } catch (_) { return ""; }
    if (u.protocol !== "https:" || u.username || u.password) { return ""; }
    var h = u.hostname, local = /^((127|10|0)\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.|\[(::1\]|f[cd]|fe[89ab]))/i.test(h) ||
      /\.(local|lan|internal|home\.arpa|fritz\.box)$/i.test(h) || /^100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7])\./.test(h) || !/[.:]/.test(h);
    return '<p class="c12" style="margin:0;line-height:1.55"><strong>' + (fr ? "Adresse à donner aux Stations" : "Address to give Stations") +
      '</strong> <bdi style="overflow-wrap:anywhere">' + esc(h + ":" + (u.port || "443")) + '</bdi>' + (local ? '<br>' + (fr ?
        "Adresse locale. Une Station distante a besoin d’une adresse joignable depuis son réseau." :
        "Local address. A remote Station needs an address reachable from its network.") :
        "<br>" + (fr ? "Vérifiez que le port " + (u.port || "443") + " est ouvert aux Stations." :
          "Check that port " + (u.port || "443") + " is open to Stations.")) + "</p>";
  }

  function sansPosition(fr, motif) {
    // Motifs de la liste des bases en observation (attente_position).
    if (motif === "position 1005 ou 1006 incohérente") {
      return fr ? "La position RTCM 1005 ou 1006 reçue est incohérente. Vérifiez les coordonnées du récepteur." :
        "The received RTCM 1005 or 1006 position is inconsistent. Check the receiver coordinates.";
    }
    if (motif === "position illisible") {
      return fr ? "Le Hub n’a pas pu lire la position. Réessayez le contrôle." :
        "The Hub could not read the position. Retry the check.";
    }
    if (motif && motif !== "aucune position 1005 ou 1006 récente") {
      return fr ? motif : "Position cannot be used.";
    }
    return fr ? "Pas encore de position reçue dans les deux dernières minutes. La mise en service attend un message RTCM 1005 ou 1006." :
      "A recent RTCM 1005 or 1006 position is required to put this base into service.";
  }

  function observation(lg, pr, x) {
    var fr = lg === "fr", html = "";
    if (pr.rover_access === false) {
      html += '<div class="p c12" role="status" data-pa-acces>' + (fr ?
        "Le contrôle des accès du caster est indisponible pour la base en observation. Un compte ayant toutes les bases peut encore la lire par son nom. Vérifiez le fichier des comptes des rovers." :
        "Caster access control is unavailable for the base under observation. An account with access to all bases may still read it by name. Check the rover accounts file.") + "</div>";
    }
    (pr.observations || []).forEach(function (r) {
      var mp = r.mountpoint, pos = typeof r.lat === "number" && typeof r.lon === "number";
      var ligne = pos ? (fr ? "Position reçue : " : "Received position: ") + S.nb(r.lat, lg, 6) + "°, " + S.nb(r.lon, lg, 6) + "°" :
        sansPosition(fr, r.reason);
      if (typeof r.distance_km === "number") {
        ligne += (fr ? ", à " : ", ") + S.nb(r.distance_km, lg, 3) + (fr ? " km de la position déclarée." : " km from the declared one.");
      }
      var ecarts = [];
      if (typeof r.ppp_m === "number") { ecarts.push("PPP " + S.nb(r.ppp_m, lg, 3) + " m"); }
      if (typeof r.neighbours_m === "number") { ecarts.push((fr ? "Voisines " : "Neighbours ") + S.nb(r.neighbours_m, lg, 3) + " m"); }
      var etat = ecarts.join(" · ") || (fr ? "Position non contrôlée" : "Position not checked");
      if (r.automatic_service) { etat += fr ? " · Accord déjà donné" : " · Already approved"; }
      if (r.reason && pos) { etat += " · " + (fr ? r.reason : (r.distance_km > 5 ? "Distance exceeds 5 km" : "Position cannot be used")); }
      html += S.panneau("c12", "lien", esc(mp), fr ? "Observation" : "Under observation", texte(esc(ligne)) + texte(esc(etat)) +
        S.rangee(S.bouton(fr ? "Mettre en service" : "Put into service", { act: "servir", donnee: mp, attrs: !pos || r.reason ? " disabled" : "" }) +
        S.bouton(x.refuser, { act: "archiver", donnee: mp })));
    });
    (pr.in_service || []).forEach(function (mp) {
      var attend = (pr.near_pending || []).indexOf(mp) >= 0;
      html += S.panneau("c12", "lien", esc(mp), fr ? "En service" : "In service",
        (attend ? texte((fr ? "Pas encore dans NEAR : position à contrôler. On peut la demander par son nom. " : "Not in NEAR yet: position to be checked. It can be requested by name. ") +
          '<a href="base.html?mp=' + encodeURIComponent(mp) + '">' + (fr ? "Contrôler" : "Check") + "</a>") : "") +
        S.bouton(fr ? "Suspendre" : "Suspend", { act: "suspendre", donnee: mp }));
    });
    return html;
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    var pr = d.pairing, liste = ok(pr) && Array.isArray(pr.requests) ? pr.requests : null;
    var pend = liste ? liste.filter(function (r) { return r.state === "pending"; }) : [];
    var LIEN = "flex:none;display:flex;align-items:center;gap:8px;min-height:44px;padding:0 14px;font-size:14px;";
    // Demandes en attente : leur nombre reste sur l'onglet, quel que soit l'onglet ouvert.
    var pastille = function (couleur, txt, titre) {
      return '<span role="img" aria-label="' + titre + '" title="' + titre + '" style="font:600 11.5px ' + MONO + ';padding:1px 7px;border-radius:9px;background:var(' + couleur + ');color:var(--onacc)">' + txt + "</span>";
    };
    var nombre = S.nb(pend.length, lg);
    var compte = pend.length ? pastille("--warn", nombre, nombre + " " + x.enAttente) : liste || (pr && pr.statut === 403) ? "" : pastille("--mut", "?", x.nbInconnu);
    // Mêmes liens que Comptes et droits (« Retour » du navigateur, ouverture à part). Pour le clavier et le
    // lecteur d'écran, ce sont des onglets : un seul arrêt de tabulation, flèches, Début et Fin (brancher).
    var cur = onglet(d), lien = function (k) {
      var on = k === cur;
      return '<a role="tab" id="pa-onglet-' + k + '" href="#' + k + '" aria-controls="pa-contenu" aria-selected="' + on + '" tabindex="' + (on ? "0" : "-1") + '"' + (on ? ' aria-current="page"' : "") + ' style="' + LIEN + (on ? "font-weight:600;color:var(--ink);border-bottom:2px solid var(--ink)" : "font-weight:500;color:var(--mut);border-bottom:2px solid transparent") + '">' + x[k] + (k === "demandes" ? compte : "") + "</a>";
    };
    return S.enTete(x.titre, x.desc, "") +
      (pend.length ? '<div class="bilan-page">' + S.nb(pend.length, lg) +
        (lg === "en" ? (pend.length > 1 ? " pending requests" : " pending request") : (pend.length > 1 ? " demandes en attente" : " demande en attente")) + "</div>" : "") +
      '<nav class="base-onglets sections-comptes" role="tablist" aria-label="' + x.parties + '">' + ongletsDe(d).map(lien).join("") + "</nav>" +
      // Réponse à une action d'un autre onglet : elle se lit ici, au lieu de rester cachée dans le sien.
      Object.keys(ANNONCES).map(function (k) { return k === "demandes" || ANNONCES[k] !== cur ? S.annonce(k) : ""; }).join("") + '<div class="g" role="tabpanel" id="pa-contenu" aria-labelledby="pa-onglet-' + cur + '">' + vue(cur, d, lg, x, liste, pend) + "</div>";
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
    rendreLa = outils.rendre;
    S.suivre(main, outils);
    var fini = function (cle, sorte, txt) { S.annoncer(cle, sorte, txt); return outils.rafraichir(); };
    var erreur = function (e) { return e && e.message ? e.message : String(e); };
    // Au clavier : flèches gauche et droite, Début et Fin ouvrent l'onglet voisin ; Espace ouvre comme Entrée.
    main.querySelector("[role=tablist]").addEventListener("keydown", function (ev) {
      var tous = Array.from(this.querySelectorAll("[role=tab]")), i = tous.indexOf(ev.target), n = tous.length;
      if (i < 0 || ev.altKey || ev.ctrlKey || ev.metaKey || ev.shiftKey) { return; }
      var vers = { ArrowRight: tous[(i + 1) % n], ArrowLeft: tous[(i + n - 1) % n], Home: tous[0], End: tous[n - 1], " ": tous[i] }[ev.key];
      if (!vers) { return; }
      ev.preventDefault();
      vers.focus();
      vers.click();
    });
    // Le lien vers les décisions les montre depuis le haut, même suivi depuis le bas d'un téléphone.
    var decisionsLa = main.querySelector('#pa-contenu a[href="#decisions"]');
    if (decisionsLa) { decisionsLa.addEventListener("click", function () { main.querySelector("[role=tablist]").scrollIntoView({ block: "start" }); }); }
    // Champ modifié puis quitté : son texte est déjà gardé (S.suivre). Il ne retient plus la relecture, sinon une
    // demande arrivée entre-temps ne se verrait pas avant « Enregistrer » ou « Accepter ».
    main.querySelectorAll(".fd input:not([type=file]), .fd textarea").forEach(function (el) {
      el.addEventListener("change", function () { el.defaultValue = el.value; });
    });
    // Fichiers de lots choisis : gardés quand on change d'onglet, comme les champs.
    var lots = main.querySelector("#pa-lots");
    if (lots) {
      if (st.fichiers && !lots.files.length) { lots.files = st.fichiers; }
      lots.addEventListener("change", function () { st.fichiers = lots.files; });
    }
    main.querySelectorAll("[data-pa-remplacer]").forEach(function (c) {
      c.addEventListener("change", function () { st.remplacer[c.getAttribute("data-pa-remplacer")] = c.checked; outils.rendre(); });
    });
    main.querySelectorAll("[data-pa-finaux]").forEach(function (ligne) {
      var champs = Array.from(ligne.closest("section").querySelectorAll("[data-pa-mp]"));
      champs.forEach(function (el) {
        el.addEventListener("input", function () {
          ligne.textContent = champs.map(function (champ) { return champ.value.trim(); }).join(", ");
        });
      });
    });
    main.querySelectorAll("[data-pa-bloquees]").forEach(function (section) {
      var bloquees = JSON.parse(section.getAttribute("data-pa-bloquees"));
      var champs = Array.from(section.querySelectorAll("[data-pa-mp]")), bouton = section.querySelector("[data-pa-accepter]");
      champs.forEach(function (el) {
        el.addEventListener("input", function () {
          bouton.disabled = !accordPossible(bloquees, champs.map(function (champ) { return champ.value; }));
        });
      });
    });
    function etat(b, mp, cible) {
      var envoyer = function () {
        return api("/api/v1/bases/" + encodeURIComponent(mp) + "/state", { methode: "POST", corps: { state: cible } }).then(function () {
          fini("demandes", "ok", mp + " · " + (lg === "fr" ? "État enregistré." : "State saved."));
        });
      };
      if (cible === "active") {
        b.disabled = true;
        envoyer().catch(function (e) { b.disabled = false; fini("demandes", "err", erreur(e)); });
      } else {
        var refus = cible === "archived";
        var mot = refus ? x.refuser : lg === "fr" ? "Suspendre" : "Suspend";
        S.confirmer(mot + " " + esc(mp), refus ? (lg === "fr" ? "La base sera archivée et ses accès retirés." :
          "The base will be archived and its access revoked.") : (lg === "fr" ? "La base sera mise en quarantaine." : "The base will be quarantined."),
          mot, { danger: true }, envoyer, b);
      }
    }
    S.relier(main, {
      reessayer: function () { outils.rafraichir(); },
      delier: function (b, s) {
        var seule = s.kind === "password";
        S.confirmer(esc(seule ? x.couperT(s.mountpoints[0]) : x.delierT(nomStation(s, x))),
          esc(seule ? x.couperX : x.delierX(s.mountpoints.join(", "))), seule ? x.couperPublication : x.delier, { danger: true }, function () {
          return api("/api/v1/bases/" + encodeURIComponent(s.mountpoints[0]) + "/unlink-station", {
            methode: "POST", corps: { station_id: s.station_id }
          }).then(function () { S.annoncer("liees", "ok", seule ? x.publicationCoupee : x.deliee); }, function (e) {
            if (e && e.statut === 502 && e.code === "publication_pending") { S.annoncer("liees", "warn", x.publicationAttente); }
            else if (e instanceof Vigie.Muet) { S.annoncer("liees", "warn", x.delierIncertain); }
            else { S.annoncer("liees", "err", e && e.statut === 409 ? x.liaisonChangee : erreur(e)); }
          });
        }, b);
      },
      servir: function (b, mp) { etat(b, mp, "active"); },
      archiver: function (b, mp) { etat(b, mp, "archived"); },
      suspendre: function (b, mp) { etat(b, mp, "quarantine"); },
      accepter: function (b, r) {
        var section = b.closest("section"), ch = section.querySelector("[data-pa-remplacer]");
        var champs = Array.from(section.querySelectorAll("[data-pa-mp]"));
        var mps = champs.map(function (el) { return el.value.trim(); });
        var vide = champs.find(function (el) { return !el.value.trim(); });
        if (vide) { vide.focus(); vide.reportValidity(); return; }
        var ex = existantes(r), pris = ex.melange && mps.find(function (m) {
          return ex.prises.some(function (b) { return b.mountpoint.toLowerCase() === m.toLowerCase(); });
        });
        if (pris) { fini("demandes", "err", x.nomPris(pris)); return; }
        var corps = { mountpoints: mps, create: true, exact_mountpoints: true };
        if (ch && ch.checked) {
          if (r.wait) { corps.replace_existing = true; corps.create = false; }
          else {
            corps.code = section.querySelector("[data-pa-code]").value.trim();
            if (!corps.code) { S.annoncer("demandes", "err", x.tapez); outils.rendre(); return; }
            corps.create = false;
          }
        }
        b.disabled = st.envois[r.id] = true;
        api("/api/v1/pairing/" + encodeURIComponent(r.id) + "/accept", { methode: "POST", corps: corps }).then(function (res) {
          delete st.envois[r.id];
          S.oublier(champs.map(function (el) { return el.id; }).concat(["pa-code-" + cleId(r.id)]));
          delete st.remplacer[r.id];
          var noms = (res.mountpoints || mps).join(", ");
          fini("demandes", "ok", res.created_base ? (lg === "fr" ?
            "Nouvelle base reliée : " + noms + ". Aucun rover ne la reçoit encore." :
            "New base linked: " + noms + ". No rover receives it yet.") : x.accepte);
        }, function (e) {
          b.disabled = false;
          delete st.envois[r.id];
          if (e && e.code === "mountpoints_changed") {
            S.oublier(champs.map(function (el) { return el.id; }));
            fini("demandes", "err", x.nomModifie);
          } else { fini("demandes", "err", erreur(e)); }
        });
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
      basculerInscription: function (b, r) {
        var on = !r.enabled;
        b.disabled = true;
        api("/api/v1/register/settings", { methode: "PUT", corps: { enabled: on } }).then(function () { fini("inscription", "ok", on ? x.inscOk : x.inscNon); },
          function (e) { fini("inscription", "err", erreur(e)); });
      },
      enregistrerInscription: function (b, r) {
        var el = main.querySelector("#pa-insc-jours");
        b.disabled = true;
        api("/api/v1/register/settings", { methode: "PUT", corps: { enabled: !!r.enabled, delai_jours: Number(el ? el.value : "") } }).then(function () {
          S.oublier(["pa-insc-jours"]);
          fini("inscription", "ok", x.inscDelaiOk);
        }, function (e) { b.disabled = false; fini("inscription", "err", erreur(e)); });
      },
      enregistrerAuto: function (b) {
        var val = function (id) { var el = main.querySelector("#" + id); return el ? String(el.value).trim() : ""; };
        var zs = [val("pa-lat"), val("pa-lon"), val("pa-r")], zone = zs.some(Boolean) ? { lat: Number(zs[0].replace(",", ".")), lon: Number(zs[1].replace(",", ".")), radius_km: Number(zs[2].replace(",", ".")) } : null;
        if (zone && !(zs.every(Boolean) && [zone.lat, zone.lon, zone.radius_km].every(isFinite))) { fini("auto", "err", x.zoneMal); return; }
        var corps = { enabled: !!(d.auto.policy || {}).enabled, max_per_day: Number(val("pa-max")), max_per_ip_per_day: Number(val("pa-ip")),
          max_pending: Number(val("pa-att")), max_pending_per_ip: Number(val("pa-attip")), max_observed: Number(val("pa-obs")), zone: zone,
          exclusions: val("pa-excl").split("\n").map(function (s) { return s.trim(); }).filter(Boolean) };
        b.disabled = true;
        api("/api/v1/pairing/auto", { methode: "PUT", corps: corps }).then(function () {
          S.oublier(["pa-max", "pa-ip", "pa-att", "pa-attip", "pa-obs", "pa-lat", "pa-lon", "pa-r", "pa-excl"]);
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
        b.disabled = st.envois.lots = true;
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
        }).then(function () { st.envois.lots = false; st.fichiers = null; fini("invitations", "ok", x.lotsFaits(envoyes, lots.length)); },
          function (e) { b.disabled = st.envois.lots = false; fini("invitations", "err", envoyes || lots.length ? x.lotsCoupe(envoyes, erreur(e)) : erreur(e)); });
      }
    });
  }

  // Onglet choisi, « Retour » ou lien direct : l'adresse décide, l'onglet affiché prend le focus.
  var rendreLa = null;
  window.addEventListener("hashchange", function () {
    if (!rendreLa) { return; }
    // Fenêtre dont l'action est déjà partie au hub : elle reste ouverte jusqu'à la réponse, qui s'y lit.
    if (document.querySelector("[data-lang]:not([hidden]) .voile .pied button:disabled")) { rendreLa(); return; }
    S.fermer(true);
    rendreLa();
    var a = document.querySelector('[data-lang]:not([hidden]) main [role=tab][aria-selected=true]');
    if (a) { a.focus({ preventScroll: true }); }
  });
  Vigie.page({
    onglet: "bases.html", sous: "appairages.html", titre: { fr: "Appairages", en: "Pairings" }, intervalle: 10000,
    charger: charger, contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
