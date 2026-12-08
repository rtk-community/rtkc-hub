// SPDX-License-Identifier: AGPL-3.0-or-later
// Rovers › Comptes NTRIP (routes /api/v1/rover-accounts et /api/v1/rover-access, propres au hub C) :
// entrée du menu, sous-page qui n'ouvre pas la fiche d'une session, mode ouvert par défaut dit
// (comme Centipède), écritures réservées à l'administrateur, corps envoyés, mot de passe tiré
// montré une seule fois, aucun mot de passe ni empreinte affiché, repli « Disponible avec le hub C »
// sur le hub Rust (404), et aucune notion de paiement (service gratuit, décision du propriétaire).
const fs = require('fs'), assert = require('assert'), path = require('path');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');

assert(source.includes("['rovers/appareils', 'Appareils et applications'], ['rovers/comptes', 'Comptes NTRIP']]]"), 'entrée « Comptes NTRIP » du menu Rovers');
assert.match(source, /const ROVERS_SUB = new Set\(\['moderation', 'appareils', 'comptes'\]\);/, 'sous-pages de rovers connues');
assert.match(source, /\$\('#rv-drawer'\) && !ROVERS_SUB\.has\(args\[0\]\)/, '#/rovers/comptes n’ouvre pas la fiche d’une session');
assert.match(source, /if \(args\[0\] === 'comptes'\) return viewRoverAccounts\(view, g\);/, 'page branchée dans viewRovers');

const debut = source.indexOf('/* =========================================================================\n * Comptes NTRIP des rovers');
const fin = source.indexOf('/* =========================================================================\n * Comptes IA');
assert(debut > 0 && fin > debut, 'bloc des comptes NTRIP');
const bloc = source.slice(debut, fin);

// Lecture, repli Rust, mode ouvert par défaut.
assert.match(bloc, /api\('\/rover-accounts' \+ qs\(\{ q: S\.rc\.q, state: S\.rc\.state \}\), \{ quiet: true \}\)/, 'liste avec recherche et état');
assert.match(bloc, /e\.status === 404\s*\n?\s*\? hubCOnly\('rc-rust'/, 'repli « Disponible avec le hub C » sur 404');
assert.match(bloc, /badge\('ouvert à tous', 'good'\)\} Comme sur Centipède : aucun identifiant demandé/, 'mode ouvert par défaut dit');
assert.match(bloc, /tout le réseau reste ouvert comme sur Centipède/, 'en-tête : ouvert par défaut');
assert.match(bloc, /sans redémarrage/, 'application à chaud dite');
assert.match(bloc, /NEAR/, 'effet sur NEAR dit');
assert.match(bloc, /compte de service « hub-services »/, 'services internes : compte de service dit');

// Écritures : administrateur seulement, corps attendus.
assert.match(bloc, /const admin = can\('admin'\);/, 'droits de l’administrateur lus');
for (const f of ['rc-access', 'rc-create', 'rc-edit']) assert(bloc.includes(`SUBMIT['${f}']`), `formulaire ${f}`);
for (const a of ['rc-new', 'rc-open', 'rc-suspend', 'rc-newpw', 'rc-delete']) assert(bloc.includes(`ACT['${a}']`), `action ${a}`);
assert.match(bloc, /api\('\/rover-access', \{ method: 'PUT', body: \{ reserve_all: !!o\.reserve_all, reserved \} \}\)/, 'PUT de l’accès');
assert.match(bloc, /api\('\/rover-accounts', \{ method: 'POST', body \}\)/, 'POST de création');
assert.match(bloc, /method: 'PATCH', body: \{ suspended: on \}/, 'suspension par PATCH');
assert.match(bloc, /method: 'PATCH', body: \{ generate_password: true \}/, 'mot de passe tiré par PATCH');
assert.match(bloc, /method: 'DELETE'/, 'suppression');
assert.match(bloc, /confirmBox\('Réserver tout le réseau aux comptes \?/, 'tout réserver confirmé');
assert.match(bloc, /confirmBox\(`Supprimer le compte/, 'suppression confirmée');
assert.match(bloc, /body\.expires_at = rcEnd\(o\.expires_at\);/, 'date de fin effacée par null en modification');
assert.match(bloc, /rcEnd = \(v\) => \(v \? new Date\(v \+ 'T23:59:59'\)/, 'fin du jour choisi');

// Secrets : mot de passe tiré montré une fois, jamais d'empreinte ni de mot de passe relu.
assert.match(bloc, /if \(r\.password\) showSecret\(/, 'mot de passe tiré montré une fois (création)');
assert.match(bloc, /\['Nouveau mot de passe', r\.password\]/, 'mot de passe tiré montré une fois (changement)');
assert(!/password_hash|\$6\$/.test(bloc), 'aucune empreinte affichée');
assert(!/a\.password\b/.test(bloc), 'aucun mot de passe relu d’un compte');
assert.match(bloc, /type="password" minlength="8" maxlength="128" autocomplete="new-password"/, 'champ de mot de passe');
assert.match(bloc, /caster_reloaded === false/, 'rechargement manqué dit');

// Journal des connexions (U2) : connexions dans la fiche, durée réglable, RGPD.
assert.match(bloc, /api\('\/rover-accounts\/' \+ enc\(id\) \+ '\/connections', \{ quiet: true \}\)/, 'connexions du compte lues');
assert.match(bloc, /rcConnexions\(a\.id\);/, 'connexions chargées à l’ouverture de la fiche');
assert.match(bloc, /<th>Base<\/th><th>Début<\/th><th class="num">Durée<\/th><th class="num">Envoyé<\/th><th>État<\/th>/, 'colonnes des connexions');
assert.match(bloc, /api\('\/rover-access\/journal', \{ quiet: true \}\)/, 'durée du journal lue');
assert.match(bloc, /api\('\/rover-access\/journal', \{ method: 'PUT', body \}\)/, 'durée du journal écrite');
assert(bloc.includes("SUBMIT['rc-journal']"), 'formulaire de la durée');
assert.match(bloc, /body\.days < 8 \|\| body\.days > 365/, 'durée allongée bornée à 8–365 jours');
assert.match(bloc, /confirmBox\('Revenir à 7 jours \? Les connexions plus anciennes seront effacées/, 'retour à 7 jours confirmé, effacement dit');
assert.match(bloc, /politique de confidentialité/, 'rappel de la politique de confidentialité (AGENTS.md § 5)');
assert.match(bloc, /ni adresse ni position/, 'aucune adresse ni position dans le journal, dit');
assert(!/\.ip\b|remote_addr|latitude|\.lat\b/.test(bloc), 'aucune adresse ni position affichée');

// Usage par compte (U3) : CSV tiré du journal, fenêtre = durée du journal.
assert(bloc.includes("ACT['rc-usage']"), 'action d’export de l’usage');
assert.match(bloc, /data-act="rc-usage" data-days="\$\{j\.days\}"/, 'export borné à la durée du journal');
assert.match(bloc, /api\('\/rover-access\/usage\.csv' \+ qs\(\{ days \}\), \{ as: 'blob' \}\)/, 'CSV lu par l’API');
assert.match(bloc, /Math\.min\(730, Math\.max\(1, Number\(el\.dataset\.days\) \|\| 7\)\)/, 'jours bornés à 1–730');

// Totaux d'usage par jour : éteints par défaut, allumés par l'administrateur, éteindre efface.
assert.match(bloc, /api\('\/rover-access\/usage-daily', \{ quiet: true \}\)/, 'réglage des totaux lu');
assert.match(bloc, /api\('\/rover-access\/usage-daily', \{ method: 'PUT', body \}\)/, 'réglage des totaux écrit');
assert(bloc.includes("SUBMIT['rc-totaux']") && /rcTotaux\(g, admin\);/.test(bloc), 'formulaire des totaux branché');
assert.match(bloc, /body\.days < 30 \|\| body\.days > 730/, 'totaux bornés à 30–730 jours');
assert.match(bloc, /confirmBox\('Éteindre les totaux par jour \? Tous les totaux gardés seront effacés/, 'extinction confirmée, effacement dit');
assert.match(bloc, /Garder ces totaux est un choix de l’administrateur : indiquez-le dans la politique de confidentialité/, 'rappel de la politique de confidentialité (totaux)');

// Espace libre-service (U1) : fermé par défaut, ouvert par l’administrateur.
assert.match(bloc, /api\('\/rover-access\/self-service', \{ quiet: true \}\)/, 'réglage du libre-service lu');
assert.match(bloc, /api\('\/rover-access\/self-service', \{ method: 'PUT', body: \{ enabled \} \}\)/, 'réglage du libre-service écrit');
assert(bloc.includes("SUBMIT['rc-libre']") && /rcLibre\(g, admin\);/.test(bloc), 'formulaire du libre-service branché');
const rover = fs.readFileSync(path.join(__dirname, '..', 'crates', 'hub', 'static', 'rover-app.js'), 'utf8');
const roverHtml = fs.readFileSync(path.join(__dirname, '..', 'crates', 'hub', 'static', 'rover.html'), 'utf8');
for (const id of ['moi-nom', 'moi-mdp', 'moi-neuf', 'moi-voir', 'moi-changer', 'moi-etat', 'moi-cx']) assert(roverHtml.includes(`id="${id}"`), `rover : champ ${id}`);
assert.match(rover, /fetch\("\/api\/v1" \+ path, \{\s*method: "POST"/, 'rover : identifiants dans le corps (POST)');
assert.match(rover, /moiAppel\("\/rover-self\/account", moiIdents\(\)\)/, 'rover : voir son compte');
assert.match(rover, /moiAppel\("\/rover-self\/password", \{ \.\.\.moiIdents\(\), new_password: neuf \}\)/, 'rover : changer son mot de passe');
const moi = rover.slice(rover.indexOf('async function moiAppel'), rover.indexOf('function position()'));
assert(!/innerHTML|localStorage|save\(/.test(moi), 'rover : rien gardé, rien posé en HTML brut');

// RGPD et gratuité.
assert.match(bloc, /Aucune position/, 'données gardées dites');
assert(!/paiement|facture|factur|crédit|credit|jeton|token|prix|tarif|€/i.test(bloc.replace(/gratuit/g, '')), 'aucune notion de paiement ni de jeton');
assert.match(bloc, /Le service reste gratuit/, 'gratuité dite');

console.log('comptes NTRIP des rovers : menu, page, mode ouvert, écritures, secrets, journal des connexions, usage CSV, repli et gratuité ok');
