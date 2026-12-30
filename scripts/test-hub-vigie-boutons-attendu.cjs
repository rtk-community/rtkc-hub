// SPDX-License-Identifier: AGPL-3.0-or-later
// Action attendue de chaque bouton des pages reliées par S.relier (scripts/test-hub-vigie-boutons.cjs),
// écrite d'après le libellé du bouton et le code de la page, jamais d'après un relevé.
// Clé : libellé visible (ou nom accessible des boutons icônes) ; « libellé#rang » pour un libellé répété
// (rang 1, 2… dans l'ordre de la page). Valeur :
//   dlg  : titre de la fenêtre ouverte par le clic (expression) ; sans dlg, aucune fenêtre ne doit s'ouvrir ;
//   req  : « MÉTHODE /route » de chaque écriture demandée, par le clic ou par le bouton principal de la
//          fenêtre (expression) ; sans req, aucune écriture ; corps : fonction(corps) → vrai ;
//   msg  : message montré par la page (expression) ; rien : ni fenêtre, ni écriture, ni message ;
//   h2   : premier titre de partie après le clic (expression) ;
//   dansDlg : la fenêtre reste ouverte après son bouton d'action, avec ce message ;
//   muet : attente différente quand le hub est muet (les lectures que fait l'action échouent alors).
'use strict';
const demande = (action) => (c) => !!c && c.action === action;
const INTERCEPTEE = /écriture interceptée par l'essai/;
// Coupure d'une publication : la liaison montrée par la page est nommée, rien d'autre n'est envoyé.
const liaison = (c) => !!c && Object.keys(c).length === 1 && /^[0-9a-f]{64}$/.test(c.station_id);

module.exports = {
  'mises-a-jour.html': {
    'Mettre à jour': { dlg: /^Installer la version 9\.0\.1 du hub \?$/, req: /^POST \/api\/v1\/host\/request$/, corps: demande('hub-update@v9.0.1') },
    'Rechercher': { req: /^POST \/api\/v1\/host\/release\/search$/, msg: INTERCEPTEE },
    'Proposer aussi les versions candidates (rc)': { req: /^PUT \/api\/v1\/host\/release$/, corps: (c) => c && c.candidates === true, msg: INTERCEPTEE },
    'Mettre à jour le hub': { dlg: /^Mettre à jour le hub \?$/, req: /^POST \/api\/v1\/host\/request$/, corps: demande('hub-update') },
    'Mettre à jour le système': { dlg: /^Installer les mises à jour du système maintenant \?$/, req: /^POST \/api\/v1\/host\/request$/, corps: demande('upgrade') },
    'Annuler la demande': { req: /^DELETE \/api\/v1\/host\/request$/, msg: INTERCEPTEE },
    'Compte rendu': { dlg: /^Compte rendu$/ },
    'Publier une version…': { dlg: /^Publier une version pour les Stations$/ },
    'Changer de clé…': { dlg: /^Changer la clé de publication du hub \?$/, req: /^POST \/api\/v1\/updates\/signing-key\/rotate$/ }
  },
  'sauvegarde.html': {
    'Sauvegarder sur mon ordinateur': { req: /^POST \/api\/v1\/host\/backups$/,
      corps: (c) => c && c.action === 'backup' && Object.keys(c).length === 1 },
    'Télécharger · 18 nov. 2026 03:15': { req: /^POST \/api\/v1\/host\/backups$/,
      corps: (c) => c && c.action === 'download' && c.source === '20261118-0315' && Object.keys(c).length === 2 },
    'Restaurer cette copie · 18 nov. 2026 03:15': { req: /^POST \/api\/v1\/host\/backups$/,
      corps: (c) => c && c.action === 'preview' && c.source === '20261118-0315' && Object.keys(c).length === 2 },
    'Restaurer': { dlg: /^Restaurer le hub \?$/, req: /^POST \/api\/v1\/host\/backups$/,
      corps: (c) => c && c.action === 'restore' && c.source === 'f'.repeat(32) && c.confirm === true && Object.keys(c).length === 3 }
  },
  'serveur.html': {
    'Voir le rapport…': { dlg: /^Rapport technique$/ },
    'Signaler un problème': { dlg: /^Signaler un problème$/ },
    'Redémarrer…': { dlg: /^Redémarrer la machine \?$/, req: /^POST \/api\/v1\/host\/request$/, corps: demande('reboot') },
    'Nettoyer…': { dlg: /^Nettoyer la machine \?$/, req: /^POST \/api\/v1\/host\/request$/, corps: demande('prune') },
    'Annuler': { req: /^DELETE \/api\/v1\/host\/request$/, msg: INTERCEPTEE },
    'Voir le compte rendu': { dlg: /^Compte rendu$/ }
  },
  'pages-publiques.html': {
    'Enregistrer': { req: /^PUT \/api\/v1\/branding\/name$/, msg: INTERCEPTEE },
    'Bloquer le contenu imprévu': { req: /^PUT \/api\/v1\/security\/csp$/, msg: INTERCEPTEE }
  },
  'secours.html#etat': {
    'Contrôle local de bascule…': { msg: /Contrôleur local indisponible/, muet: { msg: /Le hub ne répond pas.+[Aa]ucune commande envoyée/ } },
    'Déclarer la fenêtre': { req: /^POST \/api\/v1\/maintenance\/windows$/, msg: INTERCEPTEE },
    'Enregistrer': { req: /^PUT \/api\/v1\/bascule\/controle$/, msg: INTERCEPTEE },
    'Remettre les choix recommandés': { rien: true }
  },
  'appairages.html': {
    'Accepter#1': { req: /^POST \/api\/v1\/pairing\/pr1\.essaiA\/accept$/, msg: INTERCEPTEE, corps: (c) => c && c.mountpoints[0] === 'ESSA1' && c.create === true && c.exact_mountpoints === true && !('code' in c) && !c.replace_existing },
    'Refuser#1': { dlg: /Refuser « Station essai A »/, req: /^POST \/api\/v1\/pairing\/pr1\.essaiA\/refuse$/ },
    'Accepter#2': { req: /^POST \/api\/v1\/pairing\/pr1\.essaiB\/accept$/, msg: INTERCEPTEE, corps: (c) => c && c.mountpoints[0] === 'ESSB1' && c.create === true && c.exact_mountpoints === true && !('code' in c) && !c.replace_existing },
    'Refuser#2': { dlg: /Refuser « Station essai B »/, req: /^POST \/api\/v1\/pairing\/pr1\.essaiB\/refuse$/ },
    // ESSC1 est déjà une base publiant avec un mot de passe : la page propose le nom libre que le hub a
    // annoncé, et l'accord porte sur ce nom précis.
    'Accepter#3': { req: /^POST \/api\/v1\/pairing\/pr1\.essaiC\/accept$/, msg: INTERCEPTEE, corps: (c) => c && c.mountpoints[0] === 'ESSC1-2' && c.create === true && c.exact_mountpoints === true && !('code' in c) && !c.replace_existing },
    'Refuser#3': { dlg: /Refuser « Station essai C »/, req: /^POST \/api\/v1\/pairing\/pr1\.essaiC\/refuse$/ },
    'Accepter#4': { req: /^POST \/api\/v1\/pairing\/pr1\.essaiE\/accept$/, msg: INTERCEPTEE, corps: (c) => c && c.mountpoints[0] === 'ESSE1' && c.mountpoints[1] === 'esse2' && c.create === true && c.exact_mountpoints === true && !('code' in c) && !c.replace_existing },
    'Refuser#4': { dlg: /Refuser « Station essai E »/, req: /^POST \/api\/v1\/pairing\/pr1\.essaiE\/refuse$/ },
    'Accepter#5': { req: /^POST \/api\/v1\/pairing\/pr1\.essaiF\/accept$/, msg: INTERCEPTEE, corps: (c) => c && c.mountpoints[0] === 'ESSE1' && c.mountpoints[1] === 'ESSF2' && c.create === true && c.exact_mountpoints === true && !('code' in c) && !c.replace_existing },
    'Refuser#5': { dlg: /Refuser « Station essai F »/, req: /^POST \/api\/v1\/pairing\/pr1\.essaiF\/refuse$/ }
  },
  'appairages.html#auto': {
    'Enregistrer': { req: /^PUT \/api\/v1\/pairing\/auto$/, msg: INTERCEPTEE },
    'Validation automatique : coupé': { dlg: /^Allumer la validation automatique \?$/, req: /^PUT \/api\/v1\/pairing\/auto$/, corps: (c) => c && c.enabled === true },
    'Validation automatique : activé': { req: /^PUT \/api\/v1\/pairing\/auto$/, corps: (c) => c && c.enabled === false, msg: INTERCEPTEE },
    'Inscription sans compte : coupée': { req: /^PUT \/api\/v1\/register\/settings$/, corps: (c) => c && c.enabled === true, msg: INTERCEPTEE },
    'Inscription sans compte : activée': { req: /^PUT \/api\/v1\/register\/settings$/, corps: (c) => c && c.enabled === false, msg: INTERCEPTEE },
    'Changer le délai': { req: /^PUT \/api\/v1\/register\/settings$/, corps: (c) => c && c.delai_jours === 7, msg: INTERCEPTEE }
  },
  'appairages.html#decisions': {
    'Annuler la validation': { dlg: /Annuler la validation automatique de « Station essai D »/, req: /^POST \/api\/v1\/pairing\/pr1\.essaiD\/cancel$/ }
  },
  'appairages.html#liees': {
    'Couper la publication#1': { dlg: /^Couper la publication de DCB1 \?$/, req: /^POST \/api\/v1\/bases\/DCB1\/unlink-station$/, corps: liaison },
    'Couper la publication#2': { dlg: /^Couper la publication de ESSC1 \?$/, req: /^POST \/api\/v1\/bases\/ESSC1\/unlink-station$/, corps: liaison }
  },
  'appairages.html#invitations': {
    'Importer les lots': { msg: /Choisissez au moins un fichier de lot/ },
    // Pages des invitations : simple relecture (GET), rien d'écrit.
    'Première page': { rien: true },
    'Suivante': { rien: true }
  },
  'casters-publics.html': {
    'Ajouter un caster': { dlg: /^Ajouter un caster public$/, req: /^POST \/api\/v1\/public-casters$/ },
    // Les bases du caster sont lues avant d'ouvrir la fenêtre : hub muet, rien ne s'ouvre.
    'Gérer': { dlg: /^caster\.essai\.invalid$/, req: /^POST \/api\/v1\/public-casters\/pc_[^/]+\/members$/, muet: { rien: true } },
    'Vérifier l’accès à essai.invalid': { dlg: /^Vérifier l’accès en lecture auprès du fournisseur \?$/, req: /^POST \/api\/v1\/dns-credentials\/dns_[^/]+\/check$/ },
    'Supprimer l’accès à essai.invalid': { dlg: /^Supprimer cet accès DNS \?$/, req: /^POST \/api\/v1\/dns-credentials\/dns_[^/]+\/remove$/ },
    'Ajouter un accès DNS…': { dlg: /^Ajouter un accès DNS$/, req: /^POST \/api\/v1\/dns-credentials$/ }
  },
  'comptes.html': {
    'Inviter une personne': { dlg: /^Inviter une personne$/ },
    'Modifier admin': { dlg: /^Modifier admin$/ },
    'Modifier opessai': { dlg: /^Modifier opessai$/ },
    'Lui rappeler': { req: /^POST \/api\/v1\/users\/2\/remind$/, msg: INTERCEPTEE },
    'Changer le mot de passe': { dlg: /^Changer le mot de passe$/ },
    'Déconnecter les autres appareils': { req: /^DELETE \/api\/v1\/me\/sessions\/[^/]+$/, msg: INTERCEPTEE },
    'Double vérification…': { dlg: /^Double vérification$/, req: /^POST \/api\/v1\/auth\/totp\/setup$/ },
    'Mes notifications…': { dlg: /^Mes notifications$/, req: /^PATCH \/api\/v1\/me\/channels$/ }
  },
  'comptes.html#roles': { 'Inviter une personne': { dlg: /^Inviter une personne$/ } },
  // Comptes des IA extérieures et propositions : page « Assistant IA » (ancien onglet « Comptes IA »).
  'agents.html#exterieures': {
    // Carte « Ce qui est gardé » : durée gardée du texte des demandes.
    'Enregistrer': { req: /^PUT \/api\/v1\/ai\/requests\/settings$/, msg: INTERCEPTEE },
    'Refuser': { req: /^POST \/api\/v1\/agent\/proposals\/\d+\/reject$/, msg: INTERCEPTEE },
    'Marquer comme lue': { req: /^POST \/api\/v1\/agent\/proposals\/\d+\/approve$/, msg: INTERCEPTEE },
    'Nouveau compte IA': { dlg: /^Nouveau compte IA$/, req: /^POST \/api\/v1\/agents$/ },
    'Révoquer un compte IA…': { dlg: /^Révoquer un compte IA$/, req: /^DELETE \/api\/v1\/agents\/[^/]+$/ }
  },
  'comptes.html#appareils': {
    'Inviter une personne': { dlg: /^Inviter une personne$/ },
    'Déconnecter : ordinateur (127.0.0.1)': { req: /^DELETE \/api\/v1\/me\/sessions\/[^/]+$/, msg: INTERCEPTEE },
    'Déconnecter les autres appareils': { req: /^DELETE \/api\/v1\/me\/sessions\/[^/]+$/, msg: INTERCEPTEE }
  },
  'decipede.html': {
    'Créer ou renouveler le jeton de réseau': { dlg: /^Créer ou renouveler le jeton de réseau Decipede \?$/, req: /^POST \/api\/v1\/decipede\/network$/ },
    'Associer': { req: /^PATCH \/api\/v1\/bases\/DCB1$/, msg: INTERCEPTEE },
    'Oublier': { req: /^DELETE \/api\/v1\/decipede\/seen\/a1b2c3d4e5f60708$/, msg: INTERCEPTEE }
  },
  'disques.html': {},
  'dns-repartition.html': {
    'Enregistrer': { req: /^PUT \/api\/v1\/dns\/repartition\/settings$/, msg: INTERCEPTEE },
    'Revenir au défaut': { req: /^PUT \/api\/v1\/dns\/repartition\/settings$/, msg: INTERCEPTEE },
    'Ajouter un groupe': { dlg: /^Nouveau groupe$/, req: /^PUT \/api\/v1\/dns\/repartition\/settings$/ }
  },
  'ginan.html': {
    'Lecture du flux : éteint': { req: /^PUT \/api\/v1\/ssr\/ginan\/observation\/settings$/, corps: (c) => c.enabled === true, msg: INTERCEPTEE },
    'Enregistrer': { dlg: /^Enregistrer ce budget pour Ginan \?$/, req: /^POST \/api\/v1\/host\/resources$/,
      corps: (c) => c.cpus === 2 && c.memory_mib === Math.round(4e9 / 1048576) && c.confirmed === true },
    'Appliquer à Ginan…': { msg: /Contrôleur de maintenance indisponible/ }
  },
  'secours.html': {
    'Question suivante': { h2: /copie des données vers la machine de secours/ }
  },
  'systeme-donnees.html': {
    // Rien de changé : « Enregistrer » n'envoie rien.
    'Enregistrer': { rien: true }
  },
  'textes-legaux.html': {
    'Voir comme un utilisateur': { dlg: /^Mentions légales$/ },
    'Publier': { msg: /Publication possible quand les 7 cases seront remplies/ },
    'Enregistrer le brouillon': { msg: /Cases enregistrées/ },
    'Modifier le texte…': { dlg: /^Texte du document$/, req: /^PUT \/api\/v1\/legal\/mentions$/ }
  },
  // Réseau › Météo et ionosphère, hub neuf (tout éteint, adresse du serveur météo inclus déjà remplie) : un interrupteur prêt envoie SON
  // réglage ; un interrupteur pas prêt (adresse à donner, ou ionosphère à allumer d'abord) n'envoie rien et le dit.
  // L'interrupteur d'ensemble ouvre d'abord une fenêtre ; « Allumer » envoie les réglages l'un après l'autre
  // (ici le premier est intercepté : la page s'arrête là, et n'écrit que sur les trois parties prêtes).
  'meteo.html': {
    'Météo et ionosphère : éteint': { dlg: /^Allumer « Météo et ionosphère » \?$/, req: /^PUT \/api\/v1\/meteo\/(sources|iono|sinex-tro)\/settings$/, corps: (c) => !!c && c.enabled === true,
      // Le hub est relu avant l'envoi : muet, rien ne part et la fenêtre reste ouverte pour le dire.
      muet: { dlg: /^Allumer « Météo et ionosphère » \?$/, dansDlg: /rien n’a été envoyé. Réessayez dans un instant/ } },
    'Open-Meteo : éteint': { dlg: /^Allumer Open-Meteo \?$/, req: /^PUT \/api\/v1\/meteo\/sources\/settings$/, corps: (c) => !!c && c.enabled === true && c.active_modules.join() === 'open-meteo' },
    'Agitation mesurée par vos bases (ROTI) : éteint': { req: /^PUT \/api\/v1\/meteo\/iono\/settings$/, corps: (c) => !!c && c.enabled === true && c.kp_enabled === false, msg: INTERCEPTEE },
    'Indice Kp de la NOAA : éteint': { msg: /L’indice Kp suit la mesure de l’ionosphère : allumez-la d’abord/ },
    'Export SINEX-TRO : éteint': { req: /^PUT \/api\/v1\/meteo\/sinex-tro\/settings$/, corps: (c) => !!c && c.enabled === true, msg: INTERCEPTEE },
    'Comparaison avec l’EPN : éteint': { msg: /La comparaison EPN n’est pas prête : donnez d’abord son adresse/ }
  }
};
