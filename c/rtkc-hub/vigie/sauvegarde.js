// SPDX-License-Identifier: AGPL-3.0-or-later
// Sauvegarde et restauration. L’agent prépare les fichiers et effectue la restauration.
// La page suit la demande courante, y compris après un rechargement. Une coupure
// relance uniquement la lecture du suivi, jamais l’envoi d’une commande.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc, URL_COPIES = "/api/v1/host/backups", TRANCHE = 2 * 1024 * 1024;
  var avecMesures = false;
  var minuterie, lecture = 0, local = null, incident = null, muet = false;
  var avance, animation, dateCopie, suivreAction = false, ancreVue = false;
  var RESTAURATION = "rtkc.restauration", TELECHARGER = "rtkc.telecharger", demandeFichier;
  var DOC = "https://github.com/rtk-community/rtkc-hub/blob/main/docs/exploitation.md#sauvegarde-chiffrée-locale-et-distante-jalon-10";
  var T = {
    fr: {
      titre: "Sauvegarde et restauration", intro: "Conservez une copie du hub pour le remettre en service sur une autre machine.",
      interdit: "Cette page est réservée à l’administrateur.", indisponible: "Le hub ne peut pas faire de sauvegarde pour le moment. Le service de la machine ne répond pas. Réessayez dans 5 minutes.",
      preparation: "Le service de sauvegarde se prépare. Patientez quelques minutes.", mfa: "Activez la double authentification dans votre compte pour accéder aux sauvegardes.",
      lecture: "Impossible de lire les sauvegardes.", relire: "Réessayer", place: function (libre, besoin) { return "Il reste " + libre + ". Une sauvegarde demande " + besoin + "."; },
      placeRequise: function (libre, besoin) { return "Il reste " + libre + ". Cette opération demande " + besoin + "."; },
      copier: "Sauvegarder", maintenant: "Sauvegarder sur mon ordinateur", contenu: "Comptes, bases, positions, réglages, clés, certificats, journaux et rapports quotidiens. Les enregistrements sont exclus.",
      optionMesures: "Inclure les mesures détaillées de qualité et du ciel", effetMesures: "Ce choix inclut aussi les résumés horaires. Le fichier sera plus volumineux. Ce choix vaut pour cette copie.",
      mesures: "Qualité et ciel", avec: "Avec mesures détaillées", sans: "Sans mesures détaillées", inconnu: "Détail inconnu",
      avertirMesures: "Les mesures de qualité et du ciel et leurs résumés horaires ne seront pas restaurés. La collecte reprendra après le redémarrage.",
      alerte: "Le fichier de sauvegarde contient les mots de passe et les clés du hub. Gardez-le en lieu sûr, ailleurs que sur cette machine.",
      conseil: "Téléchargez une sauvegarde et rangez-la sur un autre appareil.", doc: "Automatiser la copie hors de la machine",
      derniere: "Dernière sauvegarde téléchargée", jamais: "Aucun téléchargement complet enregistré.",
      recu: "Le dernier téléchargement complet date de moins de 30 jours.", rappel: "Téléchargez une nouvelle copie au moins tous les 30 jours.",
      secours: "Si le téléchargement ne démarre pas, utilisez ce lien.",
      nuitOk: "Copie de nuit réussie", nuitEchec: "La copie de nuit a échoué", nuitAbsente: "Aucune copie de nuit enregistrée.",
      nuitInconnue: "État de la copie de nuit inconnu.", nuitDesactivee: "La copie chiffrée de nuit n’est pas configurée.",
      causes: { destination: "Vérifiez la destination de la copie distante.", chiffrement: "Vérifiez les clés de chiffrement.",
        dossier: "Vérifiez que le dossier de sauvegarde est accessible.", base: "La base de données n’a pas pu être copiée.",
        reglage: "Vérifiez les réglages de la copie automatique.", autre: "Consultez le journal de la copie de nuit sur la machine." },
      omis: "Fichiers laissés de côté", services: "Services à vérifier après la restauration", suite: "Toujours en cours",
      niveau: "Cette copie vient d’une version antérieure. Elle sera mise à niveau.", avantMaj: "Avant la mise à jour du ", avantRestauration: "Avant la restauration du ",
      prendre: "Télécharger", limite: "Disponible jusqu’au", lire: "Restaurer cette copie", choisir: "Choisir un fichier",
      ouvrir: "Restaurer", source: "Choisissez un fichier de sauvegarde, ou une copie de nuit dans la liste. Vous verrez son contenu avant de confirmer.",
      taille: "Taille maximale", nuits: "Copies disponibles sur la machine", aucune: "Aucune copie disponible.",
      note: "Les copies de nuit et d’avant mise à jour utilisent les réglages et les clés actuels.",
      anciens: "avec les réglages de cette date", actuels: "avec les réglages actuels",
      total: "Place totale", date: "Date", version: "Version du hub", bases: "Bases", comptes: "Comptes",
      confirmer: "Restaurer le hub ?", consequence: "Les données et les réglages actuels seront remplacés. Le hub redémarrera. Vous devrez vous reconnecter avec un compte de cette sauvegarde.",
      attente: "Le hub ne répond plus. Nouvelle tentative automatique…", retour: "Le hub redémarre. Reconnexion en cours…",
      actions: { backup: "Sauvegarde", restore: "Restauration", upload: "Envoi du fichier", preview: "Vérification du fichier", download: "Préparation du téléchargement" },
      etapes: { wait: "En attente de la machine", database: "Base de données", files: "Fichiers et réglages", check: "Vérification de l’archive",
        ready: "Archive prête", swap: "Remplacement des données", restart: "Redémarrage du hub" },
      autre: "Cette opération a été demandée par un autre administrateur.",
      fini: "Restauration terminée.", verifie: "Archive vérifiée", erreur: "Échec",
      erreurs: {
        busy: "Une opération est déjà en cours. Attendez la fin avant de réessayer.",
        space: "Place insuffisante.", invalid: "Ce fichier est endommagé ou son format est incorrect.",
        incomplete: "L’archive est incomplète.", newer: "L’archive vient d’une version plus récente du hub. Mettez le hub à jour avant de restaurer cette copie.",
        large: "Le fichier est trop volumineux.", expired: "Le fichier temporaire a expiré. Préparez-le à nouveau.",
        rolled_back: "Le hub est revenu à son état précédent. Vérifiez la sauvegarde avant de réessayer.",
        setting: "Vérifiez ce réglage du hub avant de réessayer.",
        tunnel: "Cette sauvegarde utilise un réseau privé (VPN) réglé autrement sur cette machine. Rien n’a été changé.",
        restart: "Les données sont restaurées, mais le hub n’a pas confirmé son redémarrage. Attendez 5 minutes puis rechargez la page.",
        failed: "L’opération n’a pas abouti. Vos données n’ont pas été modifiées. Réessayez.", interrupted: "L’opération a été interrompue. Vérifiez son état avant de recommencer.",
        unavailable: "Le service de la machine ne répond pas. Réessayez dans 5 minutes.", forbidden: "Cette opération est réservée à l’administrateur."
      }
    },
    en: {
      titre: "Backup and restore", intro: "Keep a copy of the hub so you can bring it back online on another machine.",
      interdit: "This page is for administrators only.", indisponible: "The hub cannot make a backup right now. The service on the machine is not responding. Try again in 5 minutes.",
      preparation: "The backup service is starting. Wait a few minutes.", mfa: "Enable two-factor authentication in your account to access backups.",
      lecture: "Could not read the backup list.", relire: "Try again", place: function (libre, besoin) { return libre + " free. A backup needs " + besoin + "."; },
      placeRequise: function (libre, besoin) { return libre + " free. This operation needs " + besoin + "."; },
      copier: "Back up", maintenant: "Back up to my computer", contenu: "Accounts, bases, positions, settings, keys, certificates, logs and daily reports. Recordings are excluded.",
      optionMesures: "Include detailed quality and sky measurements", effetMesures: "This also includes hourly summaries and increases the file size. Your choice applies to this backup only.",
      mesures: "Quality and sky", avec: "With detailed measurements", sans: "Without detailed measurements", inconnu: "Details unknown",
      avertirMesures: "Past quality and sky measurements and their hourly summaries will not be restored. Collection will resume after restart.",
      alerte: "The backup file contains the hub’s passwords and keys. Keep it safe, somewhere other than this machine.",
      conseil: "Download a backup and store it on a different device.", doc: "Automate off-site backups",
      derniere: "Last backup downloaded", jamais: "No completed downloads recorded.",
      recu: "The last completed download was less than 30 days ago.", rappel: "Download a fresh copy at least every 30 days.",
      secours: "If the download does not start, use this link.",
      nuitOk: "Nightly copy successful", nuitEchec: "The nightly copy failed", nuitAbsente: "No nightly copy recorded.",
      nuitInconnue: "Nightly copy status unknown.", nuitDesactivee: "Encrypted nightly backups are not configured.",
      causes: { destination: "Check the remote backup destination.", chiffrement: "Check the encryption keys.",
        dossier: "Check that the backup folder is accessible.", base: "The database could not be copied.",
        reglage: "Check automatic backup settings.", autre: "Check the nightly backup log on the machine." },
      omis: "Files left out", services: "Services to check after the restore", suite: "Still in progress",
      niveau: "This copy is from an earlier version. It will be upgraded.", avantMaj: "Before the update on ", avantRestauration: "Before the restore on ",
      prendre: "Download", limite: "Available until", lire: "Restore this copy", choisir: "Choose a file",
      ouvrir: "Restore", source: "Choose a backup file, or a nightly copy from the list. You will see its contents before confirming.",
      taille: "Maximum size", nuits: "Copies available on the machine", aucune: "No copies available.",
      note: "Nightly and pre-update copies use current settings and keys.",
      anciens: "with the settings saved at that time", actuels: "with current settings",
      total: "Total space", date: "Date", version: "Hub version", bases: "Bases", comptes: "Accounts",
      confirmer: "Restore the hub?", consequence: "Current data and settings will be replaced. The hub will restart. You will need to sign in again with an account from this backup.",
      attente: "The hub is not responding. Retrying automatically…", retour: "The hub is restarting. Reconnecting…",
      actions: { backup: "Backup", restore: "Restore", upload: "Uploading file", preview: "Checking file", download: "Preparing download" },
      etapes: { wait: "Waiting for the machine", database: "Database", files: "Files and settings", check: "Checking the archive",
        ready: "Archive ready", swap: "Replacing data", restart: "Restarting the hub" },
      autre: "Another administrator requested this operation.",
      fini: "Restore complete.", verifie: "Archive checked", erreur: "Failed",
      erreurs: {
        busy: "Another operation is in progress. Wait for it to finish before trying again.",
        space: "Insufficient space.", invalid: "The file is damaged or has the wrong format.",
        incomplete: "The archive is incomplete.", newer: "The archive comes from a newer version of the hub. Update the hub before restoring this backup.",
        large: "The file is too large.", expired: "The temporary file has expired. Prepare it again.",
        rolled_back: "The hub returned to its previous state. Check the backup before trying again.",
        setting: "Check this hub setting before trying again.",
        tunnel: "This backup uses a private network (VPN) that is set up differently on this machine. Nothing was changed.",
        restart: "The data was restored, but the hub has not confirmed its restart. Wait 5 minutes, then reload the page.",
        failed: "The operation did not complete. Your data was not changed. Try again.", interrupted: "The operation was interrupted. Check its status before trying again.",
        unavailable: "The service on the machine is not responding. Try again in 5 minutes.", forbidden: "Only an administrator can do this."
      }
    }
  };

  function enCours(t) { return t && (t.state === "pending" || t.state === "running"); }
  // Passé le délai, le hub rend « failed » et « expired », mais l’étape reste « ready » : la copie avait réussi.
  function expire(t) {
    return t && t.action !== "restore" && ((t.state === "failed" && t.error === "expired" && t.step === "ready") ||
      (t.state === "done" && t.expires > 0 && t.expires * 1000 <= Date.now()));
  }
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
    var code = e.corps && (e.corps.code || e.corps.error);
    if (code === "mfa_enrolment_required") { return { mfa: true }; }
    var cle = Object.hasOwn(T.fr.erreurs, code) ? code :
      ({ 400: "invalid", 403: "forbidden", 409: "busy", 413: "large", 503: "unavailable", 507: "space" })[e.statut] || "failed";
    return { error: cle, free: e.corps && e.corps.free, needed: e.corps && e.corps.needed };
  }
  function direErreur(t, x, lg) {
    var v = Object.hasOwn(t.erreurs, x.error) ? t.erreurs[x.error] : t.erreurs.failed;
    if (x.mfa) { return S.message("warn", '<a href="compte.html">' + t.mfa + "</a>"); }
    if (x.error === "space") { v += " " + espace(t, x, lg, true); }
    if (x.setting && /^[A-Z][A-Z0-9_]*$/.test(x.setting)) { v += " " + esc(x.setting); }
    if (x.action === "restore" && (x.step === "swap" || x.step === "restart") && x.error === "failed") {
      v = t.erreurs.interrupted;
    }
    return S.message("err", v);
  }
  function espace(t, d, lg, operation) {
    if (!Number.isFinite(d.free) || !Number.isFinite(d.needed)) { return ""; }
    return (operation ? t.placeRequise : t.place)(S.octets(d.free, lg), S.octets(d.needed, lg));
  }
  // Avance estimée : ne franchir le seuil suivant que sur confirmation de la machine.
  function position(a) {
    var p = Number(a.percent) || 0, maintenant = Date.now();
    if (!enCours(a) || a.action === "upload") { return { part: p }; }
    var cle = [a.id, a.action, a.step].join("/");
    if (!avance || avance.cle !== cle) {
      avance = { cle: cle, depuis: maintenant, depart: p, part: p };
    }
    var seuils = a.action === "restore" ? { wait: 10, check: 25, database: 65, swap: 94, restart: 100 } :
      { wait: 10, database: 50, files: 82, check: 100 };
    var plafond = seuils[a.step] || p;
    var s = Math.max(0, (maintenant - avance.depuis) / 1000);
    if (!muet) {
      var estimation = avance.depart + Math.floor((plafond - avance.depart) * s / (s + 30));
      avance.part = Math.max(avance.part, p, Math.min(plafond - 1, estimation));
    }
    return { part: avance.part, long: s >= 60 };
  }
  function progression(t, a) {
    var etat = a.state === "done" ? "succes" : a.state === "failed" ? "echec" : "en_cours";
    var etape = t.etapes[a.step] || t.etapes.wait;
    if (muet) { etape = a.action === "restore" ? t.retour : t.attente; }
    else if (a.state === "done") { etape = a.action === "restore" ? t.fini : a.action === "preview" ? t.verifie : t.etapes.ready; }
    else if (a.state === "failed") { etape = t.erreur + " · " + etape; }
    else if (a.action === "upload") { etape = a.detail; }
    var p = position(a);
    if (p.long && !muet) { etape += " · " + t.suite; }
    return { titre: t.actions[a.action], etape: etape, pourcent: p.part, etat: etat };
  }
  function date(v, lg) {
    return S.dateHeure(typeof v === "number" ? new Date(v).toISOString() : v, lg);
  }
  function raisonNuit(t, b) {
    // Ne jamais recopier dans la page une erreur brute de l’hôte (chemin, destination…).
    var motif = b.reason || b.error || "";
    if (/space|place|espace/i.test(motif)) { return t.erreurs.space; }
    if (/rclone|envoi vers|BACKUP_REMOTE/.test(motif)) { return t.causes.destination; }
    if (/chiffrement|age absent/.test(motif)) { return t.causes.chiffrement; }
    if (/dossier|disque|mont(?:age|é)|support|impossible à écrire/i.test(motif)) { return t.causes.dossier; }
    if (/copie de la base/.test(motif)) { return t.causes.base; }
    if (/BACKUP_/.test(motif)) { return t.causes.reglage; }
    return t.causes.autre;
  }
  function bilanCopies(d, lg) {
    var t = T[lg], b = d.nuit, nuit = t.nuitInconnue, genre = "mut";
    if (b === null) { nuit = t.nuitAbsente; }
    else if (b && b.configured === false) { nuit = t.nuitDesactivee; }
    else if (b && typeof b.ok === "boolean") {
      nuit = (b.ok ? t.nuitOk : t.nuitEchec) + (b.at_utc ? " · " + date(b.at_utc, lg) : "");
      genre = b.ok ? "ok" : "warn";
      if (!b.ok) { nuit += ". " + raisonNuit(t, b); }
    }
    var age = Date.now() - Date.parse(d.last_download_utc);
    var recente = age >= 0 && age < 30 * 86400000;
    var derniere = Number.isFinite(age) ? date(d.last_download_utc, lg) : t.jamais;
    return S.message(genre, nuit) + '<p><strong>' + t.derniere + "</strong> · " + derniere +
      "<br>" + (recente ? t.recu : t.rappel) + ' ' + t.conseil + ' <a href="' + DOC + '" target="_blank" rel="noopener noreferrer">' + t.doc + "</a></p>";
  }
  function avertir(noms, libelle) {
    return Array.isArray(noms) && noms.length ? S.message("warn", libelle + " · " + esc(noms.join(", "))) : "";
  }
  function mesures(t, m) {
    return m.measurements === true ? t.avec : m.measurements === false ? t.sans : t.inconnu;
  }
  function resume(t, m, lg) {
    return '<div class="sauv-contenu">' + S.cle(t.date, date(m.date, lg)) + S.cle(t.version, esc(m.version || "—")) +
      S.cle(t.bases, S.nb(m.bases, lg)) + S.cle(t.comptes, S.nb(m.comptes, lg)) +
      S.cle(t.mesures, mesures(t, m)) + "</div>";
  }
  function suivi(lg, d) {
    var t = T[lg], a = local || d.task;
    if (!a) { return ""; }
    if (!local && autreCompte(d) && !enCours(a) && a.action !== "restore") { return S.message("mut", t.autre); }
    if (expire(a)) { return S.message("mut", t.erreurs.expired); }
    var h = S.progression("sauv-progression", progression(t, a));
    if (a.state === "failed") { h += direErreur(t, a, lg); }
    h += avertir(a.services, t.services) + avertir(a.skipped, t.omis);
    if (a.state === "done" && a.action !== "restore" && identifiant(a.id)) {
      if (a.metadata) { h += resume(t, a.metadata, lg); }
      if (a.action === "preview" && !complete(a.metadata)) { return S.message("err", t.erreurs.incomplete); }
      var fin = a.expires > 0 ? '<small>' + t.limite + " " + date(a.expires * 1000, lg) + "</small>" : "";
      if (a.action === "preview") {
        if (a.upgrade || a.metadata.upgrade) { h += S.message("mut", t.niveau); }
        if (manque(a)) { h += direErreur(t, { error: "space", free: a.free, needed: a.needed }, lg); }
        h += S.rangee(S.bouton(t.ouvrir, { act: "restore", donnee: a.id, plein: true, desactive: !!bloquee(d) || manque(a) }) + fin);
      } else {
        h += '<p>' + t.secours + "</p>" + S.rangee('<a class="sauv-lien" id="sauv-telecharger" href="' + URL_COPIES + "/" + a.id + '" download>' +
          S.ico("telecharger", 18, null, 2) + t.prendre + "</a>" + fin);
      }
    }
    return '<section class="p c12 sauv-suivi" tabindex="-1" aria-label="' + esc(t.actions[a.action]) + '">' + h + "</section>";
  }
  function liste(lg, d, stop) {
    var t = T[lg], nuits = d.nightly || [], taille = 0;
    var lignes = nuits.map(function (n) {
      taille += n.size;
      var quand = (n.kind === "before_update" ? t.avantMaj : n.kind === "before_restore" ? t.avantRestauration : "") + date(n.date, lg);
      if (n.kind === "before_restore") { quand += " · " + (n.settings ? t.anciens : t.actuels); }
      function bouton(act, label) {
        return S.bouton(label, { act: act, donnee: n.id, desactive: stop, attrs: ' aria-label="' + label + ' · ' + quand + '"' });
      }
      return '<li><time>' + quand + "</time><span>" + mesures(t, n) + " · " + S.octets(n.size, lg) + '</span><div>' +
        bouton("download", t.prendre) + bouton("preview", t.lire) + "</div></li>";
    }).join("");
    return S.panneau("c12", "horloge", t.nuits, t.total + " · " + S.octets(taille, lg),
      lignes ? '<p>' + t.note + '</p><ul class="sauv-nuits">' + lignes + "</ul>" : "<p>" + t.aucune + "</p>");
  }

  // Ces constats restent dans cet onglet. Aucun rapprochement par nom avec les archives du serveur.
  var reprises = [], lectureReprises = 0, lectureInvalide = false;
  var textesReprise = {
    fr: {
      titre: "Exercices de restauration", ouvrir: "Comparer des bilans JSON",
      note: "Sélectionnez jusqu’à 30 bilans du banc isolé. Lecture locale uniquement. Ces déclarations ne certifient aucune copie de production. Vérifiez le SHA-256.",
      conseil: "Copie la plus récente avec reprise constatée sur le banc", aucune: "Aucune reprise complète constatée.",
      invalide: "Sélection invalide ou ambiguë. Utilisez un bilan par copie, de 8 Kio maximum.",
      copie: "Copie créée", controle: "Intégrité contrôlée", base: "Base restaurée et Hub joignable",
      mobile: "Premier mobile servi", partiel: "Reprise partielle, corrections non constatées",
      age: "Âge des données au début de l’essai", version: "Version du dépôt", essai: "Essai du",
      temps: "Délais depuis le démarrage de la machine de remplacement, images déjà construites."
    },
    en: {
      titre: "Recovery drills", ouvrir: "Compare JSON reports",
      note: "Select up to 30 isolated drill reports. Files stay in this tab. The reports do not certify production backups. Check the SHA-256.",
      conseil: "Newest copy with recovery observed in a drill", aucune: "No complete recovery observed.",
      invalide: "Invalid or ambiguous selection. Use one report per copy, up to 8 KiB each.",
      copie: "Copy created", controle: "Integrity checked", base: "Database restored and Hub online",
      mobile: "First rover served", partiel: "Partial recovery, corrections not observed",
      age: "Data age at start of drill", version: "Repository version", essai: "Drill on",
      temps: "Times from replacement machine startup with prebuilt images."
    }
  };

  function verifierReprise(x) {
    function delai(v) { return Number.isFinite(v) && v >= 0 && v < 1e9; }
    return x && x.format === "rtkc-exercice-1" && Object.keys(x).length === 9 &&
      typeof x.copie === "string" && /^hub-\d{8}-\d{4}\.sql\.gz$/.test(x.copie) &&
      typeof x.sha256 === "string" && /^[0-9a-f]{64}$/.test(x.sha256) &&
      typeof x.version === "string" && /^\d+\.\d+\.\d+(?:[-+][\w.-]+)?$/.test(x.version) && x.version.length < 50 &&
      Number.isSafeInteger(x.donnees_s) && x.donnees_s > 0 && Number.isSafeInteger(x.exercice_s) &&
      x.exercice_s >= x.donnees_s && x.exercice_s < 1e11 && typeof x.integrite === "boolean" &&
      (x.restauration_s === null || (x.integrite && delai(x.restauration_s))) &&
      (x.corrections_s === null || (x.restauration_s !== null && delai(x.corrections_s) && x.corrections_s >= x.restauration_s));
  }

  // Une durée se lit en jours, heures et minutes ; sous la minute, au dixième de seconde.
  function dureeReprise(s, lg) {
    var j = lg === "fr" ? " j " : " d ", m = Math.floor(s / 60);
    if (s < 60) { return s.toLocaleString(lg === "fr" ? "fr-FR" : "en-GB", { maximumFractionDigits: 1 }) + " s"; }
    if (s < 3600) { return m + " min " + Math.floor(s % 60) + " s"; }
    if (s < 86400) { return Math.floor(s / 3600) + " h " + (m % 60) + " min"; }
    return Math.floor(s / 86400) + j + Math.floor(s % 86400 / 3600) + " h";
  }

  function resultatsReprise(lg) {
    var t = textesReprise[lg];
    if (lectureInvalide) { return S.message("warn", t.invalide); }
    if (!reprises.length) { return ""; }
    var choisie = reprises.find(function (x) { return x.corrections_s !== null; });
    return "<p><strong>" + (choisie ? t.conseil + " · " + esc(choisie.copie) : t.aucune) + "</strong></p><p>" + t.temps +
      "</p><ol>" + reprises.map(function (x) {
        return "<li><strong>" + esc(x.copie) + "</strong> · " + t.version + " " + esc(x.version) + "<br>" +
          t.essai + " " + date(x.exercice_s * 1000, lg) + " · " + t.age + " " + dureeReprise(x.exercice_s - x.donnees_s, lg) + "<br>" +
          t.copie + (x.integrite ? " · " + t.controle : "") +
          (x.restauration_s === null ? "" : " · " + t.base + " " + dureeReprise(x.restauration_s, lg) + " · " +
            (x.corrections_s === null ? t.partiel : t.mobile + " " + dureeReprise(x.corrections_s, lg))) +
          "<details><summary>SHA-256</summary><code>" + x.sha256.match(/.{16}/g).join("<wbr>") + "</code></details></li>";
      }).join("") + "</ol>";
  }

  function exercices(lg) {
    var t = textesReprise[lg];
    return S.panneau("c12", "horloge", t.titre, "", "<p>" + t.note +
      '</p><label class="sauv-fichier"><span>' + t.ouvrir +
      '</span><input id="sauv-bilans" type="file" multiple accept=".json,application/json"></label>' +
      '<div id="sauv-resultats" aria-live="polite">' + resultatsReprise(lg) + "</div>");
  }

  function lireReprises(main, lg) {
    var champ = main.querySelector("#sauv-bilans");
    if (!champ) { return; }
    champ.addEventListener("change", async function () {
      var fichiers = Array.from(champ.files), numero = ++lectureReprises;
      champ.value = "";
      reprises = []; lectureInvalide = false;
      main.querySelector("#sauv-resultats").textContent = "";
      try {
        if (fichiers.length > 30 || fichiers.some(function (f) { return f.size > 8192; })) { throw Error(); }
        var lus = await Promise.all(fichiers.map(async function (f) { return JSON.parse(await f.text()); }));
        if (numero !== lectureReprises) { return; }
        if (!lus.every(verifierReprise) || new Set(lus.map(function (x) { return x.copie; })).size !== lus.length) { throw Error(); }
        reprises = lus.sort(function (a, b) { return b.donnees_s - a.donnees_s; });
      } catch (_) {
        if (numero !== lectureReprises) { return; }
        lectureInvalide = true;
      }
      var zone = main.querySelector("#sauv-resultats");
      if (zone) { zone.innerHTML = resultatsReprise(lg); }
    });
  }

  function contenu(lg, d) {
    var t = T[lg], titre = S.enTete(t.titre, t.intro, "");
    S.debut();
    if (d.interdit) { return titre + (d.mfa ? direErreur(t, d, lg) : S.message("warn", t.interdit)); }
    if (d.illisible) { return titre + S.message("err", t.lecture) + S.rangee(S.bouton(t.relire, { act: "relire" })); }
    var stop = !!bloquee(d), etat = !d.available ? S.message("warn", d.at ? t.indisponible : t.preparation) : manque(d) ?
      direErreur(t, { error: "space", free: d.free, needed: d.needed }, lg) : S.bilanPage(espace(t, d, lg));
    var copie = S.panneau("c6", "disque", t.copier, "", "<p>" + t.contenu + "</p>" +
      '<label class="sauv-option"><input id="sauv-mesures" type="checkbox" aria-describedby="sauv-effet"' +
      (avecMesures ? " checked" : "") + (stop ? " disabled" : "") + '><span>' + t.optionMesures + "</span></label>" +
      '<small id="sauv-effet">' + t.effetMesures + "</small>" +
      S.rangee(S.bouton(t.maintenant, { act: "backup", plein: true, icone: "plus", desactive: stop, attrs: ' id="sauv-ordinateur"' })));
    var choix = S.panneau("c6", "relancer", t.ouvrir, "", "<p>" + t.source + '</p><label class="sauv-fichier">' +
      '<span>' + t.choisir + '</span><input type="file" id="sauv-fichier" aria-describedby="sauv-max"' +
      (stop ? " disabled" : "") + '></label><small id="sauv-max">' + t.taille + " · " + S.octets(d.max, lg) + "</small>");
    return titre + '<div class="sauvegarde">' + bilanCopies(d, lg) + etat + S.gele(lg) +
      (incident ? direErreur(t, incident, lg) : "") + (muet && !enCours(d.task) ? S.message("warn", t.attente) : "") +
      '<p class="sauv-secret">' + S.ico("attention", 18, null, 2) + t.alerte + '</p><div class="g">' +
      suivi(lg, d) + copie + choix + liste(lg, d, stop) + exercices(lg) + "</div></div>";
  }
  async function charger(api) {
    var me = await api("/api/v1/me");
    if (!me || me.role !== "admin") { return { interdit: true }; }
    try {
      var reponses = await Promise.all([api(URL_COPIES), api("/api/v1/host").catch(function () { return null; })]);
      var d = reponses[0], h = reponses[1];
      muet = false;
      return d ? Object.assign(d, { adminId: me.id, nuit: h && !h.stale ? h.state?.inventory?.backup : undefined }) : { illisible: true };
    } catch (e) {
      if (e instanceof Vigie.Muet) { throw e; }
      return e.statut === 403 ? { interdit: true, mfa: e.code === "mfa_enrolment_required" } : { illisible: true };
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
    clearInterval(animation);
    var n = ++lecture;
    if (local || d.interdit || d.illisible) { return; }
    var a = d.task;
    if (enCours(a)) { animation = setInterval(function () { avancer(o, d.task); }, 1000); }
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
          if (e.statut === 403) { d.interdit = true; d.mfa = e.code === "mfa_enrolment_required"; }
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

  // Seul l’onglet à l’origine de la demande déclenche le téléchargement,
  // une seule fois. La date de réception complète vient toujours du hub.
  function memoriser(cle, valeur) {
    try {
      if (valeur) { sessionStorage.setItem(cle, valeur); } else { sessionStorage.removeItem(cle); }
    } catch (e) { /* navigation avec stockage désactivé */ }
  }
  function fichierAttendu(id) {
    demandeFichier = id;
    memoriser(TELECHARGER, id);
  }
  function centrer(element) {
    if (!element) { return; }
    element.focus({ preventScroll: true });
    element.scrollIntoView({ block: "center", behavior: "instant" });
  }
  function suite(main, d, o) {
    var a = local || d.task, panneau = main.querySelector(".sauv-suivi");
    var lien = panneau && panneau.querySelector("a[download]");
    if (lien) {
      lien.addEventListener("click", function () {
        // Le clic peut être bloqué ou le transfert interrompu. Interroger le hub
        // une fois, puis laisser la relecture habituelle suivre les gros fichiers.
        var n = lecture;
        clearTimeout(dateCopie);
        dateCopie = setTimeout(async function () {
          if (n !== lecture) { return; }
          var r = await o.api(URL_COPIES).catch(function () { return null; });
          if (n === lecture && r && r.last_download_utc && r.last_download_utc !== d.last_download_utc) {
            d.last_download_utc = r.last_download_utc;
            o.rendre();
          }
        }, 2000);
      });
    }
    if (suivreAction) {
      var fini = incident || !enCours(a);
      var cible = fini && panneau ? lien || panneau.querySelector("button:enabled") : null;
      if (incident) {
        cible = main.querySelector(".sauvegarde > [role=alert]");
        if (cible) { cible.tabIndex = -1; }
      }
      centrer(cible || panneau);
      if (fini) { suivreAction = false; }
    } else if (!ancreVue && location.hash === "#sauv-ordinateur") {
      ancreVue = true;
      centrer(main.querySelector("#sauv-ordinateur"));
    }
    if (local || !a || enCours(a)) { return; }
    if (a.action === "restore") { memoriser(RESTAURATION, null); }
    if (demandeFichier === undefined) {
      try { demandeFichier = sessionStorage.getItem(TELECHARGER); } catch (e) { demandeFichier = null; }
    }
    if (demandeFichier && demandeFichier === a.id) {
      fichierAttendu(null);
      if (lien && !autreCompte(d) && !expire(a) && (a.action === "backup" || a.action === "download")) { lien.click(); }
    }
  }

  async function demander(d, o, action, source, fichier) {
    if (bloquee(d)) { return; }
    var corps = { action: action };
    if (action === "backup" && avecMesures) { corps.measurements = true; }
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
    suivreAction = true;
    avance = null;
    fichierAttendu(null);
    if (action === "restore") { memoriser(RESTAURATION, String(Date.now())); }
    local = { action: action, state: "pending", step: "wait", percent: 0, detail: "0 / " + S.octets(corps.size, o.langue()) };
    o.rendre();
    try {
      var recu = await o.api(URL_COPIES, { methode: "POST", corps: corps });
      if (!recu || !identifiant(recu.id)) { throw new Error(); }
      if (action === "backup") { avecMesures = false; }
      if (action === "backup" || action === "download") { fichierAttendu(recu.id); }
      if (fichier) { await Vigie.ecriture(function () { return envoyer(fichier, recu.id, o); }); }
      d.task = { id: recu.id, action: fichier ? "preview" : action, state: "pending", percent: 0, step: "wait" };
    } catch (e) {
      if (e instanceof Vigie.Muet || e instanceof TypeError) {
        muet = true;
        incident = { error: "interrupted" };
      } else {
        incident = erreur(e);
        if (action === "restore" && e.statut && e.statut !== 401) { memoriser(RESTAURATION, null); }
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
        var meta = d.task.metadata, detail = mesures(t, meta);
        if (meta.measurements === false) { detail += ". " + t.avertirMesures; }
        S.confirmer(t.confirmer, date(meta.date, lg) + " · " + esc(meta.version) + "<br>" + detail +
          "<br>" + t.consequence, t.ouvrir, { danger: true }, function () {
          S.fermer(true);
          demander(d, o, "restore", id);
        }, b);
      }
    });
    suite(main, d, o);
    lireReprises(main, o.langue());
    var option = main.querySelector("#sauv-mesures");
    if (option) { option.addEventListener("change", function () { avecMesures = option.checked; }); }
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
