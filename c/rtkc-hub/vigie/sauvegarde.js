// SPDX-License-Identifier: AGPL-3.0-or-later
// Sauvegarde et restauration. L’agent prépare les fichiers et effectue la restauration.
// La page suit la demande courante, y compris après un rechargement. Une coupure
// relance uniquement la lecture du suivi, jamais l’envoi d’une commande.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc, URL_COPIES = "/api/v1/host/backups", TRANCHE = 2 * 1024 * 1024;
  var minuterie, lecture = 0, local = null, incident = null, muet = false;
  var T = {
    fr: {
      titre: "Sauvegarde et restauration", intro: "Conservez une copie du hub pour le remettre en service sur une autre machine.",
      interdit: "Cette page est réservée à l’administrateur.", indisponible: "L’agent de la machine est indisponible.",
      lecture: "Impossible de lire les sauvegardes.", relire: "Réessayer", libre: "Place libre", besoin: "Place nécessaire",
      copier: "Sauvegarder", maintenant: "Sauvegarder maintenant", contenu: "Base de données, comptes, réglages, clés et certificats. Les enregistrements sont exclus.",
      alerte: "Ce fichier contient les mots de passe et les clés du hub. Gardez-le en lieu sûr.",
      prendre: "Télécharger", limite: "Disponible jusqu’au", lire: "Vérifier", choisir: "Choisir un fichier",
      ouvrir: "Restaurer", source: "Choisissez une archive du hub ou vérifiez une copie de nuit dans la liste. Vous pourrez en consulter le contenu avant de confirmer.",
      taille: "Taille maximale", nuits: "Copies de nuit", aucune: "Aucune copie de nuit disponible.",
      note: "Chaque copie contient la base de données de cette nuit. Le hub y ajoute les réglages et les clés actuels pour préparer l’archive.",
      total: "Place totale", date: "Date", version: "Version du hub", bases: "Bases", comptes: "Comptes",
      confirmer: "Restaurer le hub ?", consequence: "Les données et les réglages actuels seront remplacés. Le hub redémarrera et vous devrez peut-être vous reconnecter.",
      attente: "Le hub ne répond plus. Nouvelle tentative automatique…", retour: "Le hub redémarre. Reconnexion en cours…",
      actions: { backup: "Sauvegarde", restore: "Restauration", upload: "Envoi du fichier", preview: "Vérification du fichier", download: "Préparation du téléchargement" },
      etapes: { wait: "En attente de l’agent", database: "Base de données", files: "Fichiers et réglages", check: "Vérification de l’archive",
        ready: "Archive prête", swap: "Remplacement des données", restart: "Redémarrage du hub" },
      autre: "Cette opération a été demandée par un autre administrateur.",
      fini: "Restauration terminée.", verifie: "Archive vérifiée", erreur: "Échec",
      erreurs: {
        busy: "Une opération est déjà en cours. Attendez la fin avant de réessayer.",
        space: "Place insuffisante.", invalid: "Ce fichier est endommagé ou son format est incorrect.",
        incomplete: "L’archive est incomplète.", newer: "L’archive vient d’une version plus récente du hub.",
        large: "Le fichier est trop volumineux.", expired: "Le fichier temporaire a expiré. Préparez-le à nouveau.",
        schema: "Cette copie nécessite une autre version du schéma de la base.",
        tunnel: "Les réglages WireGuard de la machine ne correspondent pas au tunnel de cette copie.",
        restart: "La base a été remplacée. Le redémarrage du hub reste à vérifier.",
        failed: "L’opération a échoué.", interrupted: "L’opération a été interrompue. Vérifiez son état avant de recommencer.",
        unavailable: "L’agent de la machine est indisponible.", forbidden: "Cette opération est réservée à l’administrateur."
      }
    },
    en: {
      titre: "Backup and restore", intro: "Keep a copy of the hub so you can bring it back online on another machine.",
      interdit: "This page is for administrators only.", indisponible: "The host agent is unavailable.",
      lecture: "Could not read the backup list.", relire: "Try again", libre: "Free space", besoin: "Space required",
      copier: "Back up", maintenant: "Back up now", contenu: "Database, accounts, settings, keys and certificates. Recordings are excluded.",
      alerte: "This file contains the hub’s passwords and keys. Keep it in a safe place.",
      prendre: "Download", limite: "Available until", lire: "Check", choisir: "Choose a file",
      ouvrir: "Restore", source: "Choose a hub archive or check a nightly copy from the list. You can review its contents before confirming.",
      taille: "Maximum size", nuits: "Nightly copies", aucune: "No nightly copies available.",
      note: "Each copy contains that night’s database. The hub adds current settings and keys when preparing the archive.",
      total: "Total space", date: "Date", version: "Hub version", bases: "Bases", comptes: "Accounts",
      confirmer: "Restore the hub?", consequence: "Current data and settings will be replaced. The hub will restart and you may need to sign in again.",
      attente: "The hub is not responding. Retrying automatically…", retour: "The hub is restarting. Reconnecting…",
      actions: { backup: "Backup", restore: "Restore", upload: "Uploading file", preview: "Checking file", download: "Preparing download" },
      etapes: { wait: "Waiting for the host agent", database: "Database", files: "Files and settings", check: "Checking the archive",
        ready: "Archive ready", swap: "Replacing data", restart: "Restarting the hub" },
      autre: "Another administrator requested this operation.",
      fini: "Restore complete.", verifie: "Archive checked", erreur: "Failed",
      erreurs: {
        busy: "Another operation is in progress. Wait for it to finish before trying again.",
        space: "Insufficient space.", invalid: "The file is damaged or has the wrong format.",
        incomplete: "The archive is incomplete.", newer: "The archive comes from a newer version of the hub.",
        large: "The file is too large.", expired: "The temporary file has expired. Prepare it again.",
        schema: "This backup requires a different database schema.",
        tunnel: "The machine’s WireGuard settings do not match the tunnel in this backup.",
        restart: "The database was replaced. The hub restart still needs to be checked.",
        failed: "The operation failed.", interrupted: "The operation was interrupted. Check its status before trying again.",
        unavailable: "The host agent is unavailable.", forbidden: "Only an administrator can do this."
      }
    }
  };

  function enCours(t) { return t && (t.state === "pending" || t.state === "running"); }
  function expire(t) { return t && t.state === "done" && t.action !== "restore" && t.expires > 0 && t.expires * 1000 <= Date.now(); }
  function identifiant(id) { return typeof id === "string" && /^[a-f0-9]{32}$/i.test(id); }
  function manque(d) { return Number.isFinite(d.free) && Number.isFinite(d.needed) && d.needed > d.free; }
  function autreCompte(d) {
    return d.task && d.task.actor != null && d.adminId != null && String(d.task.actor) !== String(d.adminId);
  }
  function complete(m) {
    return m && m.date && m.version && Number.isInteger(m.bases) && Number.isInteger(m.comptes);
  }
  function bloquee(d) { return local || muet || !d.available || enCours(d.task) || manque(d) || Vigie.majGel(); }
  function erreur(e) {
    var code = e.corps && (e.corps.error || e.corps.code);
    var cle = Object.hasOwn(T.fr.erreurs, code) ? code :
      ({ 400: "invalid", 403: "forbidden", 409: "busy", 413: "large", 503: "unavailable", 507: "space" })[e.statut] || "failed";
    return { error: cle, free: e.corps && e.corps.free, needed: e.corps && e.corps.needed };
  }
  function direErreur(t, x, lg) {
    var v = Object.hasOwn(t.erreurs, x.error) ? t.erreurs[x.error] : t.erreurs.failed;
    if (x.error === "space") { v += " " + espace(t, x, lg); }
    return S.message("err", v);
  }
  function espace(t, d, lg) {
    return t.libre + " " + S.octets(d.free, lg) + " · " + t.besoin + " " + S.octets(d.needed, lg);
  }
  function progression(t, a) {
    var etat = a.state === "done" ? "succes" : a.state === "failed" ? "echec" : "en_cours";
    var etape = t.etapes[a.step] || t.etapes.wait;
    if (muet) { etape = a.action === "restore" ? t.retour : t.attente; }
    else if (a.state === "done") { etape = a.action === "restore" ? t.fini : a.action === "preview" ? t.verifie : t.etapes.ready; }
    else if (a.state === "failed") { etape = t.erreur + " · " + etape; }
    else if (a.action === "upload") { etape = a.detail; }
    return { titre: t.actions[a.action], etape: etape, pourcent: a.percent, etat: etat };
  }
  function date(v, lg) {
    return S.dateHeure(typeof v === "number" ? new Date(v).toISOString() : v, lg);
  }
  function resume(t, m, lg) {
    return '<div class="sauv-contenu">' + S.cle(t.date, date(m.date, lg)) + S.cle(t.version, esc(m.version || "—")) +
      S.cle(t.bases, S.nb(m.bases, lg)) + S.cle(t.comptes, S.nb(m.comptes, lg)) + "</div>";
  }
  function suivi(lg, d) {
    var t = T[lg], a = local || d.task;
    if (!a) { return ""; }
    if (!local && autreCompte(d) && !enCours(a)) { return S.message("mut", t.autre); }
    if (expire(a)) { return S.message("mut", t.erreurs.expired); }
    var h = S.progression("sauv-progression", progression(t, a));
    if (a.state === "failed") { h += direErreur(t, a, lg); }
    if (a.state === "done" && a.action !== "restore" && identifiant(a.id)) {
      if (a.metadata) { h += resume(t, a.metadata, lg); }
      if (a.action === "preview" && !complete(a.metadata)) { return S.message("err", t.erreurs.incomplete); }
      var fin = a.expires > 0 ? '<small>' + t.limite + " " + date(a.expires * 1000, lg) + "</small>" : "";
      if (a.action === "preview") {
        if (manque(a)) { h += direErreur(t, { error: "space", free: a.free, needed: a.needed }, lg); }
        h += S.rangee(S.bouton(t.ouvrir, { act: "restore", donnee: a.id, plein: true, desactive: !!bloquee(d) || manque(a) }) + fin);
      } else {
        h += S.rangee('<a class="sauv-lien" href="' + URL_COPIES + "/" + a.id + '" download>' +
          S.ico("telecharger", 18, null, 2) + t.prendre + "</a>" + fin);
      }
    }
    return '<section class="p c12 sauv-suivi">' + h + "</section>";
  }
  function liste(lg, d, stop) {
    var t = T[lg], nuits = d.nightly || [], taille = 0;
    var lignes = nuits.map(function (n) {
      taille += n.size;
      var quand = date(n.date, lg);
      function bouton(act, label) {
        return S.bouton(label, { act: act, donnee: n.id, desactive: stop, attrs: ' aria-label="' + label + ' · ' + quand + '"' });
      }
      return '<li><time>' + quand + "</time><span>" + S.octets(n.size, lg) + '</span><div>' +
        bouton("download", t.prendre) + bouton("preview", t.lire) + "</div></li>";
    }).join("");
    return S.panneau("c12", "horloge", t.nuits, t.total + " · " + S.octets(taille, lg),
      lignes ? '<p>' + t.note + '</p><ul class="sauv-nuits">' + lignes + "</ul>" : "<p>" + t.aucune + "</p>");
  }

  function contenu(lg, d) {
    var t = T[lg], titre = S.enTete(t.titre, t.intro, "");
    S.debut();
    if (d.interdit) { return titre + S.message("warn", t.interdit); }
    if (d.illisible) { return titre + S.message("err", t.lecture) + S.rangee(S.bouton(t.relire, { act: "relire" })); }
    var stop = !!bloquee(d), etat = !d.available ? S.message("warn", t.indisponible) : manque(d) ?
      direErreur(t, { error: "space", free: d.free, needed: d.needed }, lg) : S.bilanPage(espace(t, d, lg));
    var copie = S.panneau("c6", "disque", t.copier, "", "<p>" + t.contenu + "</p>" +
      S.rangee(S.bouton(t.maintenant, { act: "backup", plein: true, icone: "plus", desactive: stop })));
    var choix = S.panneau("c6", "relancer", t.ouvrir, "", "<p>" + t.source + '</p><label class="sauv-fichier">' +
      '<span>' + t.choisir + '</span><input type="file" id="sauv-fichier" aria-describedby="sauv-max"' +
      (stop ? " disabled" : "") + '></label><small id="sauv-max">' + t.taille + " · " + S.octets(d.max, lg) + "</small>");
    return titre + '<div class="sauvegarde">' + etat + S.gele(lg) +
      (incident ? direErreur(t, incident, lg) : "") + (muet && !enCours(d.task) ? S.message("warn", t.attente) : "") +
      '<p class="sauv-secret">' + S.ico("attention", 18, null, 2) + t.alerte + '</p><div class="g">' +
      suivi(lg, d) + copie + choix + liste(lg, d, stop) + "</div></div>";
  }
  async function charger(api) {
    var me = await api("/api/v1/me");
    if (!me || me.role !== "admin") { return { interdit: true }; }
    try {
      var d = await api(URL_COPIES);
      muet = false;
      return d ? Object.assign(d, { adminId: me.id }) : { illisible: true };
    } catch (e) {
      if (e instanceof Vigie.Muet) { throw e; }
      return e.statut === 403 ? { interdit: true } : { illisible: true };
    }
  }

  function avancer(o, a) {
    var barre = document.getElementById("sauv-progression");
    if (barre) { S.avancer(barre, progression(T[o.langue()], a)); }
  }
  // Une lecture courte suffit pour suivre l’opération. La coque continue de
  // rafraîchir le compte, les droits et la liste à sa cadence habituelle.
  function programmer(d, o) {
    clearTimeout(minuterie);
    var n = ++lecture;
    if (local || d.interdit || d.illisible) { return; }
    var a = d.task;
    if (enCours(a) || muet) {
      minuterie = setTimeout(async function () {
        try {
          var etat = await o.api(URL_COPIES);
          if (n !== lecture) { return; }
          var ancien = d.task, nouveau = etat.task;
          Object.assign(d, etat);
          if (incident && incident.error === "interrupted" && nouveau && (!ancien || nouveau.id !== ancien.id)) { incident = null; }
          if (!muet && enCours(ancien) && enCours(nouveau) && ancien.id === nouveau.id) {
            nouveau.percent = Math.max(ancien.percent || 0, nouveau.percent || 0);
            avancer(o, nouveau);
            programmer(d, o);
            return;
          }
          muet = false;
        } catch (e) {
          if (n !== lecture) { return; }
          if (e.statut === 403) { d.interdit = true; }
          else { muet = true; }
        }
        o.rendre();
      }, muet ? 3000 : 1000);
    } else if (a && a.state === "done" && a.action !== "restore" && a.expires > 0 && !expire(a)) {
      minuterie = setTimeout(function () {
        if (expire(a) && S.dialogueOuvert()) { S.fermer(true); }
        o.rendre();
      }, Math.min(2147483647, a.expires * 1000 - Date.now() + 50));
    }
  }

  // Les tranches sont envoyées dans l’ordre sans charger l’archive en mémoire.
  // Une réponse perdue ne vaut pas autorisation de réécrire la même tranche.
  async function envoyer(fichier, id, o) {
    for (var debut = 0; debut < fichier.size; debut += TRANCHE) {
      var fin = Math.min(fichier.size, debut + TRANCHE);
      var reponse = await fetch(URL_COPIES + "/" + id + "?offset=" + debut, {
        method: "POST", credentials: "same-origin", cache: "no-store",
        headers: { "Content-Type": "application/octet-stream", Accept: "application/json" }, body: await fichier.slice(debut, fin).arrayBuffer()
      });
      var corps = await reponse.json().catch(function () { return {}; });
      if (!reponse.ok || corps.id !== id) { throw { statut: reponse.status, corps: corps }; }
      local.percent = fin * 100 / fichier.size;
      local.detail = S.octets(fin, o.langue()) + " / " + S.octets(fichier.size, o.langue());
      avancer(o, local);
    }
  }

  async function demander(d, o, action, source, fichier) {
    if (bloquee(d)) { return; }
    var corps = { action: action };
    if (source) { corps.source = source; }
    if (action === "restore") {
      if (!d.task || d.task.id !== source || d.task.action !== "preview" || d.task.state !== "done" || !complete(d.task.metadata) || manque(d.task) || autreCompte(d) || expire(d.task)) {
        incident = { error: "expired" }; o.rendre(); return;
      }
      corps.confirm = true;
    }
    incident = null;
    if (fichier) {
      if (!fichier.size) { incident = { error: "invalid" }; }
      else if (fichier.size > d.max) { incident = { error: "large" }; }
      // Réserver la place du dépôt et de sa copie de travail, comme le fait le service.
      else if (d.needed + 2 * fichier.size > d.free) {
        incident = { error: "space", free: d.free, needed: d.needed + 2 * fichier.size };
      }
      if (incident) { o.rendre(); return; }
      corps.size = fichier.size;
    }
    local = { action: action, state: "pending", step: "wait", percent: 0, detail: "0 / " + S.octets(corps.size, o.langue()) };
    o.rendre();
    try {
      var recu = await o.api(URL_COPIES, { methode: "POST", corps: corps });
      if (!recu || !identifiant(recu.id)) { throw new Error(); }
      if (fichier) { await Vigie.ecriture(function () { return envoyer(fichier, recu.id, o); }); }
      d.task = { id: recu.id, action: fichier ? "preview" : action, state: "pending", percent: 0, step: "wait" };
    } catch (e) {
      if (e instanceof Vigie.Muet || e instanceof TypeError) {
        muet = true;
        incident = { error: "interrupted" };
      } else {
        incident = erreur(e);
        if (e.statut === 401) { o.rafraichir(); }
      }
    } finally { local = null; o.rendre(); }
  }

  function brancher(main, d, o) {
    programmer(d, o);
    if (d.interdit) { return; }
    S.suivre(main, o);
    S.relier(main, {
      relire: o.rafraichir,
      backup: function () { demander(d, o, "backup"); },
      download: function (b, id) { demander(d, o, "download", id); },
      preview: function (b, id) { demander(d, o, "preview", id); },
      restore: function (b, id) {
        var lg = o.langue(), t = T[lg];
        if (expire(d.task)) { o.rendre(); return; }
        S.confirmer(t.confirmer, date(d.task.metadata.date, lg) + " · " + esc(d.task.metadata.version) + "<br>" + t.consequence, t.ouvrir, { danger: true }, function () {
          S.fermer(true);
          demander(d, o, "restore", id);
        }, b);
      }
    });
    var champ = main.querySelector("#sauv-fichier");
    if (champ) {
      champ.addEventListener("change", function () {
        var fichier = champ.files[0];
        champ.value = "";
        if (fichier) { demander(d, o, "upload", null, fichier); }
      });
    }
  }

  Vigie.page({
    onglet: "serveur.html", sous: "sauvegarde.html", titre: { fr: T.fr.titre, en: T.en.titre },
    intervalle: 30000, charger: charger, contenu: contenu, brancher: brancher
  });
})();
