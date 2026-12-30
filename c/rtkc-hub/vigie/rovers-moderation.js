// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Rovers › Modération. Données du hub :
//   GET /api/v1/moderation/flags?open=true&limit=200 (ou sans open : tous)   signalements
//   POST /api/v1/moderation/flags/{id}/ack                                    acquitter (opérateur)
//   GET/POST /api/v1/moderation/blocks, DELETE /api/v1/moderation/blocks/{id} blocages d'adresses
//   GET /api/v1/moderation/bans, POST /api/v1/moderation/bans/{id}/lift       bannissements du caster
//   GET /api/v1/moderation/journal?limit=200                                  journal de modération
//   POST /api/v1/rovers/{id}/drop                                             couper une session
//   GET /api/v1/rovers, /api/v1/rovers/motion                                 zone, milieu et type
// Fonctions reprises (vue « rovers/moderation ») : ouverts ou tous,
// acquitter, couper, bloquer ou limiter une adresse (préfixe, quota, durée, motif, couper les
// sessions), lever un blocage, journal.
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc;
  var st = { tous: false, milieu: "", type: "", zone: ["", "", ""], ordreMil: [], ordreType: [], chemins: [], lignes: [], blocs: [], regles: [], message: null, role: "" };
  var SANS_LIMITE = 2147483647; // quota d'une adresse sans limite, tapé « -1 » dans la page
  // Contrôles du hub (rovers.c, poller.c) : chacun peut être coupé par un opérateur (GET et PUT
  // /api/v1/moderation/controls, propres au hub C ; allumés par défaut) ; aucun ne coupe un rover.
  var REGLES = [
    ["saut_position", "Saut de position impossible", "Impossible position jump", "rover signalé (position falsifiée ou récepteur défaillant), jamais coupé", "rover flagged (forged position or faulty receiver), never cut"],
    ["gga_invalides", "GGA rejetées en nombre", "Many rejected GGA", "au moins 5, et plus que les valides : rover signalé", "at least 5, and more than valid ones: rover flagged"],
    ["gga_absente", "Base virtuelle demandée sans GGA", "Virtual base requested without GGA", "signalé après 30 s : aucune base ne peut lui être servie", "flagged after 30 s: no base can be served"],
    ["gga_trop_frequente", "Plus de 2 GGA par seconde", "More than 2 GGA per second", "simple remarque, rien n’est coupé", "just a note, nothing is cut"],
    ["hors_couverture", "Trop loin de la base servie", "Too far from the base served", "signalé au-delà de la distance réglée sur le hub", "flagged beyond the distance set on the hub"],
    ["position_fixe", "Position figée ou saisie", "Frozen or typed position", "simple remarque, rien n’est coupé", "just a note, nothing is cut"],
    ["sessions_multiples", "Trop de sessions depuis une adresse", "Too many sessions from one address", "signalé au-delà du nombre réglé sur le hub", "flagged beyond the number set on the hub"],
    ["reconnexions", "Reconnexions en boucle", "Reconnection loop", "signalé au-delà du nombre réglé sur 10 min", "flagged beyond the number set over 10 min"]
  ];
  var ACTIONS = { couper: ["session coupée", "session cut"], bloquer: ["blocage", "block"], limiter: ["limitation", "limit"], debloquer: ["levée de blocage", "block lifted"], exempter: ["adresse sans limite", "address without limit"],
    lever_bannissement: ["bannissement levé", "ban lifted"], acquitter: ["acquittement", "acknowledgement"],
    rovers_mouvement_on: ["Mouvement des rovers allumé", "Rover motion turned on"], rovers_mouvement_off: ["Mouvement des rovers éteint", "Rover motion turned off"],
    rovers_agl_on: ["Hauteur au-dessus du sol allumée", "Height above ground turned on"], rovers_agl_off: ["Hauteur au-dessus du sol éteinte", "Height above ground turned off"],
    rovers_types_regles: ["Règles de type changées", "Type rules changed"],
    rover_messages_retrait_on: ["Retrait des messages aux rovers allumé", "Withdrawal of rover messages turned on"], rover_messages_retrait_off: ["Retrait des messages aux rovers éteint", "Withdrawal of rover messages turned off"],
    rover_message_withdrawn: ["Message aux rovers retiré", "Rover message withdrawn"],
    rover_app_description: ["Description d’application changée", "App description changed"] };
  function nomRegle(code, lg) {
    for (var i = 0; i < REGLES.length; i++) { if (REGLES[i][0] === code) { return L(lg, REGLES[i][1], REGLES[i][2]); } }
    return esc(code);
  }
  // Cibles internes des réglages (clés de la table settings) : pas montrées.
  var CLES = /^rovers:|^rover-messages|^rover_messages/;

  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  function operateur() { return st.role === "admin" || st.role === "operator"; }
  // Préfixe proposé pour une adresse : /24 en IPv4, /48 en IPv6.
  function prefixe(ip) {
    if (!ip) { return ""; }
    var m = /^(\d+\.\d+\.\d+)\.\d+$/.exec(ip);
    if (m) { return m[1] + ".0/24"; }
    if (ip.indexOf(":") >= 0) { var g = ip.split("::")[0].split(":").slice(0, 3); while (g.length < 3) { g.push("0"); } return g.join(":") + "::/48"; }
    return ip;
  }

  function charger(api) {
    return Promise.all([lire(api, "/api/v1/moderation/flags?" + (st.tous ? "" : "open=true&") + "limit=200"), lire(api, "/api/v1/moderation/blocks"),
      lire(api, "/api/v1/moderation/journal?limit=200"), lire(api, "/api/v1/rovers"), lire(api, "/api/v1/rovers/motion"), lire(api, "/api/v1/me"),
      lire(api, "/api/v1/moderation/controls"), lire(api, "/api/v1/moderation/bans")]).then(function (r) {
      var liste = Array.isArray(r[3]) ? r[3] : [];
      st.role = r[5] && r[5].role ? r[5].role : "";
      var pts = liste.filter(function (s) { return typeof s.lat === "number" && typeof s.lon === "number"; }).map(function (s) { return [s.lat, s.lon]; });
      return VR.chargerZones(pts).then(function () {
        return { flags: Array.isArray(r[0]) ? r[0] : null, erreurFlags: r[0] && r[0].erreur, refuse: VR.refuse(r[0] && r[0].erreur), blocks: Array.isArray(r[1]) ? r[1] : null, journal: Array.isArray(r[2]) ? r[2] : null,
          rovers: VR.reunir(liste, r[4] && !r[4].erreur ? r[4] : null), controles: controles(r[6]),
          bans: r[7] && Array.isArray(r[7].bans) ? r[7] : null };
      });
    });
  }

  // État des contrôles : {code: allumé} ; null si la lecture a échoué.
  function controles(r) {
    if (!r || !Array.isArray(r.controls)) { return null; }
    var m = Object.create(null);
    r.controls.forEach(function (c) {
      if (c && typeof c.code === "string" && typeof c.enabled === "boolean") { m[c.code] = c.enabled; }
    });
    return m;
  }

  // Un signalement réuni à sa session (si elle est encore là) : zone, milieu, type.
  function lignes(d) {
    var par = {};
    d.rovers.forEach(function (r) { par[r.id] = r; });
    return d.flags.map(function (f) {
      var r = f.session_id !== null && f.session_id !== undefined ? par[f.session_id] : null;
      return { f: f, r: r, milieu: r ? r.milieu : "inconnu", kind: r ? r.kind : "inconnu", label: r ? r.label : "Inconnu", zone: r ? r.zone : null, pos: r ? r.pos : false,
        ip: f.ip || (r && r.s.ip) || "", live: !!(r || f.live) && f.session_id !== null && f.session_id !== undefined };
    });
  }
  function nomLigne(x, lg) {
    var f = x.f;
    if (f.session_id === null || f.session_id === undefined) { return L(lg, "inconnu", "unknown"); }
    return esc(f.software || f.user_agent || (x.r && x.r.nom) || L(lg, "session n° ", "session no. ") + f.session_id);
  }
  function zoneLigne(x, lg) {
    if (!x.r) { return "—"; }
    return VR.texteZone(x.r, lg);
  }
  function teinte(f) { return f.level === "info" ? "warn" : "err"; }

  function contenu(lg, d) {
    var D = VR.bureau(), op = operateur();
    var head = VR.pageHead(L(lg, "Modération des rovers", "Rover moderation"),
      L(lg, "Les sessions qui posent problème, par zone et par type. Vous pouvez couper une session, ou bloquer ou limiter un groupe d’adresses ; tout est inscrit au journal.",
        "Sessions causing trouble, by zone and type. You can cut a session, or block or limit a group of addresses; everything is logged."), "");
    var corps = [];
    if (!d.flags) {
      corps.push(VR.card("warn", L(lg, "Signalements", "Reports"), "", d.refuse ? VR.videReserve(L(lg, "Les signalements", "Reports"), lg) : VR.videInconnu(L(lg, "Les signalements n’ont pas pu être lus.", "Flags could not be read."), lg), "c12"));
      st.lignes = [];
    } else {
      var tous = lignes(d);
      // Filtrer : zone, milieu, type ; et, en plus, ouverts ou tous.
      var rz = tous.filter(function (x) { return x.r ? VR.dansZone(x.r, st.zone) : !st.zone[0]; });
      var fz = VR.filZone(st.zone, tous.filter(function (x) { return x.r; }).map(function (x) { return x.r; }), lg);
      st.chemins = fz.chemins;
      var cm = VR.compte(rz, function (x) { return x.milieu; });
      st.ordreMil = ["", "terre", "mer", "air", "inconnu"];
      var mil = VR.chiprow(st.ordreMil.map(function (m) { return ["", m ? L(lg, VR.MILIEU[m][0], VR.MILIEU[m][1]) : L(lg, "Tous", "All"), VR.nb(m ? cm[m] || 0 : rz.length, lg), st.milieu === m]; }), L(lg, "Milieu", "Setting"), D);
      var rm = rz.filter(function (x) { return !st.milieu || x.milieu === st.milieu; });
      var types = VR.typesPresents(rz), ct = VR.compte(rz, function (x) { return x.kind; });
      st.ordreType = types.map(function (t) { return t[0]; });
      var typ = VR.chiprow(types.map(function (t) { return [VR.gicon(t[0], t[2]), esc(VR.libelle(t[0], t[1], lg)), VR.nb(ct[t[0]] || 0, lg), st.type === t[0]]; }), L(lg, "Type", "Type"), D);
      corps.push(VR.card("search", L(lg, "Filtrer", "Filter"), "", VR.frow(L(lg, "Zone", "Zone"), fz.html, D) + VR.frow(L(lg, "Milieu", "Setting"), mil, D) +
        VR.frow(L(lg, "Type", "Type"), typ, D), "c12"));
      var vus = rm.filter(function (x) { return !st.type || x.kind === st.type; });
      st.lignes = vus;
      var rows = vus.map(function (x, i) {
        var f = x.f, ouvert = !f.closed_at, pre = prefixe(x.ip), b = [];
        if (op && ouvert) {
          b.push(VR.btn(L(lg, "Couper", "Cut"), null, false, ' data-md="couper" data-i="' + i + '"'), VR.btn(L(lg, "Limiter", "Limit"), null, false, ' data-md="limiter" data-i="' + i + '"'),
            VR.btn(L(lg, "Bloquer", "Block"), null, false, ' data-md="bloquer" data-i="' + i + '"'));
        }
        var etat = f.closed_at ? L(lg, " (fermé)", " (closed)") : f.acked_at ? L(lg, " (acquitté", " (acknowledged") + (f.acked_by ? L(lg, " par ", " by ") + esc(f.acked_by) : "") + ")" : "";
        var msg = esc(f.message || f.code) + etat;
        var typeTxt = VR.tword(x.kind, x.milieu, x.label, null, lg);
        if (D) {
          return '<tr><td style="white-space:normal">' + VR.pill(teinte(f), msg) + '</td><td class="m">' + nomLigne(x, lg) + "</td><td>" + typeTxt + "</td><td>" + zoneLigne(x, lg) +
            '</td><td class="m">' + esc(pre || "—") + "</td><td>" + (b.length ? VR.smallBtns(b) : "") + "</td></tr>";
        }
        return VR.prow(VR.pill(teinte(f), msg, true), "", nomLigne(x, lg) + " · " + esc(VR.libelle(x.kind, x.label, lg)) + " · " + zoneLigne(x, lg) + " · " + esc(pre || "—"));
      });
      var corpsS;
      if (!d.flags.length) {
        corpsS = VR.videVide(L(lg, "Chaque signalement", "Each flag"), L(lg, "dès que le hub repèrera une session qui pose problème", "as soon as the hub spots a session that causes trouble"), lg);
      } else if (!vus.length) {
        corpsS = VR.vide("vide", L(lg, "Aucun signalement ne correspond", "No flag matches"), L(lg, "Élargissez la zone, le milieu ou le type.", "Widen the zone, setting or type."), null, lg);
      } else {
        corpsS = D ? VR.tbl([L(lg, "Signalement", "Report"), L(lg, "Rover ou compte", "Rover or account"), L(lg, "Type", "Type"), L(lg, "Zone", "Zone"), L(lg, "Adresses", "Addresses"), ""], rows, 1240) : rows.join("");
      }
      corps.push(VR.card("warn", L(lg, "Signalements", "Reports"), String(vus.length), corpsS, "c12"));
    }
    // Le hub fournit déjà les valeurs par défaut. Seuls les contrôles effectivement
    // lus figurent dans la liste des actions, dans le même ordre que sur la page.
    st.regles = [];
    var regles = REGLES.map(function (r) {
      var t = L(lg, r[1], r[2]), on = d.controles && d.controles[r[0]];
      var etat = '<span data-regle-inconnue="' + r[0] + '">' + L(lg, "État inconnu", "Unknown state") + "</span>";
      if (typeof on === "boolean") {
        st.regles.push({ code: r[0], on: on });
        etat = VR.interrupteur(on, t, lg, op ? ' data-md="regle" data-i="' + (st.regles.length - 1) + '"' : "");
      }
      return '<div style="display:flex;justify-content:space-between;gap:14px;align-items:center;padding:11px 0;border-top:1px solid var(--line)"><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">' + t +
        '</span><span style="font-size:12.5px;color:var(--mut)">' + L(lg, r[3], r[4]) + "</span></span>" + etat + "</div>";
    }).join("");
    corps.push(VR.card("check", L(lg, "Règles automatiques", "Automatic rules"), VR.newBadge(lg), regles, "c6"));
    // Adresses bloquées ou limitées.
    var cb;
    st.blocs = d.blocks || [];
    if (!d.blocks && d.refuse) { cb = VR.videReserve(L(lg, "Les blocages", "Blocks"), lg); }
    else if (!d.blocks) { cb = VR.videInconnu(L(lg, "La liste des blocages n’a pas pu être lue.", "The block list could not be read."), lg); }
    else if (!d.blocks.length) { cb = VR.videVide(L(lg, "Chaque adresse bloquée ou limitée", "Each blocked or limited address"), L(lg, "dès le premier blocage", "from the first block"), lg); }
    else {
      cb = d.blocks.map(function (b, i) {
        var t = b.quota === SANS_LIMITE ? L(lg, "sans limite, jamais bannie", "no limit, never banned") : b.quota > 0 ? L(lg, "limité à " + b.quota + " session" + (b.quota > 1 ? "s" : ""), "limited to " + b.quota + " session" + (b.quota > 1 ? "s" : "")) : L(lg, "bloqué", "blocked");
        if (!b.active) { t = b.lifted_at ? L(lg, "levé ", "lifted ") + VR.quand(b.lifted_at, lg) : L(lg, "expiré", "expired"); }
        t += " · " + VR.quand(b.created_at, lg) + (b.created_by ? " · " + esc(b.created_by) : "");
        if (b.active && b.expires_at) { t += L(lg, " · jusqu’au ", " · until ") + VR.quand(b.expires_at, lg); }
        return VR.kv(esc(b.prefix), t);
      }).join("");
    }
    cb += VR.note(L(lg, "Le blocage le plus large possible est /16 en IPv4 et /32 en IPv6.", "The widest possible block is /16 in IPv4 and /32 in IPv6."));
    corps.push(VR.card("stop", L(lg, "Adresses bloquées ou limitées", "Blocked or limited addresses"), L(lg, "écrit dans la liste de blocage du caster", "written to the caster blocklist"), cb, "c6"));
    // Bannissements en cours du caster (mots de passe faux répétés) : ils finissent tout seuls.
    var cn;
    st.bans = d.bans ? d.bans.bans : [];
    if (!d.bans && d.refuse) { cn = VR.videReserve(L(lg, "Les bannissements", "Bans"), lg); }
    else if (!d.bans) { cn = VR.videInconnu(L(lg, "Le caster n’a pas donné la liste des bannissements.", "The caster did not return the list of bans."), lg); }
    else if (!st.bans.length) { cn = VR.videVide(L(lg, "Chaque adresse ou compte écarté après des mots de passe faux", "Each address or account set aside after wrong passwords"), L(lg, "dès le premier", "from the first one"), lg); }
    else {
      cn = st.bans.map(function (b) {
        return VR.kv(nomBan(b, lg), L(lg, "encore ", "still ") + VR.duree(b.seconds, lg) + (b.count > 1 ? L(lg, " · " + b.count + "e fois", " · " + b.count + " times") : ""));
      }).join("") + (d.bans.total > st.bans.length ? VR.note(L(lg, st.bans.length + " montrés sur " + d.bans.total + " : les adresses et les comptes les plus récents.", st.bans.length + " shown of " + d.bans.total + ": the most recent addresses and accounts.")) : "");
    }
    cn += VR.note(L(lg, "Cinq mots de passe faux en une minute écartent le compte en cause depuis cette adresse, sans gêner ses voisins. L’adresse entière n’est bannie qu’après un grand nombre d’échecs. Pour qu’une adresse ne soit jamais limitée ni bannie, utilisez « Bloquer des adresses » avec -1 session permise.",
      "Five wrong passwords within a minute set the account aside from that address, without affecting its neighbours. The whole address is banned only after many failures. To make an address never limited nor banned, use “Block addresses” with -1 sessions allowed."));
    corps.push(VR.card("lock", L(lg, "Écartés après des mots de passe faux", "Set aside after wrong passwords"), L(lg, "en ce moment, vu par le caster", "right now, as seen by the caster"), cn, "c12"));
    // Journal.
    var cj;
    if (!d.journal && d.refuse) { cj = VR.videReserve(L(lg, "Le journal de modération", "The moderation log"), lg); }
    else if (!d.journal) { cj = VR.videInconnu(L(lg, "Le journal n’a pas pu être lu.", "The log could not be read."), lg); }
    else if (!d.journal.length) { cj = VR.videVide(L(lg, "Chaque action de modération", "Each moderation action"), L(lg, "dès la première", "from the first one"), lg); }
    else {
      cj = d.journal.map(function (j) {
        var cible = esc(j.target || ""), motif = j.reason ? " (" + esc(j.reason) + ")" : "", t, k = "mut";
        if (j.action === "couper") { t = L(lg, "Session de " + cible + " coupée", cible + " session cut"); }
        else if (j.action === "bloquer") { t = L(lg, cible + " bloqué", cible + " blocked"); k = "warn"; }
        else if (j.action === "limiter") { t = L(lg, cible + " limité", cible + " limited"); k = "warn"; }
        else if (j.action === "exempter") { t = L(lg, cible + " sans limite", cible + " without limit"); }
        else if (j.action === "lever_bannissement") { t = L(lg, "Bannissement levé pour " + cible, "Ban lifted for " + cible); k = "ok"; }
        else if (j.action === "debloquer") { t = L(lg, "Blocage de " + cible + " levé", "Block on " + cible + " lifted"); k = "ok"; }
        else if (j.action === "controle_off") { t = L(lg, "Règle « " + nomRegle(j.target, lg) + " » coupée", "Rule “" + nomRegle(j.target, lg) + "” turned off"); k = "warn"; }
        else if (j.action === "controle_on") { t = L(lg, "Règle « " + nomRegle(j.target, lg) + " » rallumée", "Rule “" + nomRegle(j.target, lg) + "” turned back on"); k = "ok"; }
        else if (j.action === "register_open") { t = L(lg, "Inscription sans compte ouverte", "Registration without an account opened"); k = "warn"; }
        else if (j.action === "register_closed") { t = L(lg, "Inscription sans compte fermée", "Registration without an account closed"); k = "ok"; }
        else if (j.action === "acquitter") { t = L(lg, "Signalement acquitté : " + cible, "Flag acknowledged: " + cible); k = "ok"; }
        else { t = esc(ACTIONS[j.action] ? L(lg, ACTIONS[j.action][0], ACTIONS[j.action][1]) : j.action) + (cible && !CLES.test(j.target) ? " : " + cible : ""); }
        var att = j.details && j.details.caster_pending ? L(lg, " Caster pas encore à jour à ce moment-là.", " Caster not yet up to date at that time.") : "";
        return VR.evrow(VR.quand(j.at, lg), t + motif + "." + att, k, j.actor ? esc(j.actor) : L(lg, "automatique", "automatic"));
      }).join("");
    }
    corps.push(VR.card("clock", L(lg, "Journal", "Log"), "", cj, "c12"));
    // Fonctions ajoutées : sous ses panneaux.
    var fl = (d.flags || []).filter(function (f) { return !f.closed_at && !f.acked_at; });
    st.aAcquitter = fl;
    st.aLever = (d.blocks || []).filter(function (b) { return b.active; });
    var autres = VR.champ("md-vue", L(lg, "Signalements montrés", "Reports shown"), VR.choix("md-vue", [L(lg, "Ouverts", "Open"), L(lg, "Tous, fermés compris", "All, closed included")]));
    if (op && !D && st.lignes.length) {
      // Téléphone : pas de boutons dans les lignes ; on choisit le signalement ici.
      autres += '<div style="display:flex;gap:10px;align-items:flex-end;flex-wrap:wrap"><div style="flex:1 1 260px;min-width:0">' +
        VR.champ("md-sig", L(lg, "Agir sur un signalement", "Act on a report"), VR.choix("md-sig", [L(lg, "Choisir un signalement…", "Choose a report…")].concat(st.lignes.map(function (x) {
          return esc(x.f.message || x.f.code) + " · " + nomLigne(x, lg); })))) + "</div>" +
        VR.smallBtns([VR.btn(L(lg, "Couper", "Cut"), null, false, ' data-md="couper"'), VR.btn(L(lg, "Limiter", "Limit"), null, false, ' data-md="limiter"'), VR.btn(L(lg, "Bloquer", "Block"), null, false, ' data-md="bloquer"')]) + "</div>";
    }
    if (op) {
      autres += ligneAction("md-ack", L(lg, "Acquitter un signalement (pris en main)", "Acknowledge a report (being handled)"), [L(lg, "Choisir un signalement…", "Choose a report…")].concat(fl.map(function (f) {
        return esc(f.message || f.code) + " · " + esc(f.user_agent || f.ip || "—"); })), L(lg, "Acquitter", "Acknowledge"), "ack") +
        ligneAction("md-lever", L(lg, "Lever un blocage", "Lift a block"), [L(lg, "Choisir un blocage…", "Choose a block…")].concat(st.aLever.map(function (b) {
          return esc(b.prefix) + (b.reason ? " · " + esc(b.reason) : ""); })), L(lg, "Lever", "Lift"), "lever") +
        (st.bans.length ? ligneAction("md-ban", L(lg, "Lever un bannissement", "Lift a ban"), [L(lg, "Choisir une ligne…", "Choose a line…")].concat(st.bans.map(function (b) {
          return nomBan(b, lg); })), L(lg, "Lever le bannissement", "Lift the ban"), "deban") : "") +
        '<div>' + VR.btn(L(lg, "Bloquer des adresses", "Block addresses"), "lock", false, ' data-md="bloquer-libre"') + "</div>";
      if (st.regles.length) {
        autres += ligneAction("md-regle", L(lg, "Couper ou rallumer une règle automatique", "Turn an automatic rule off or back on"), [L(lg, "Choisir une règle…", "Choose a rule…")].concat(st.regles.map(function (x) {
          return nomRegle(x.code, lg) + " · " + (x.on ? L(lg, "activée", "on") : L(lg, "coupée", "off")); })), L(lg, "Couper ou rallumer", "Turn off or on"), "regle");
      }
    }
    if (st.regles.length < REGLES.length && !d.refuse) {
      autres += VR.note(L(lg, "Les règles dont l’état est inconnu ne peuvent pas être modifiées.", "Rules with an unknown state cannot be changed."));
    }
    var plus = VR.card("sliders", L(lg, "Autres actions", "Other actions"), "", '<div class="fg">' + autres + "</div>" +
      VR.note(L(lg, "Une règle coupée ne signale plus rien et ses signalements ouverts sont fermés ; c’est inscrit au journal. Aucune règle ne coupe un rover toute seule : c’est vous qui coupez, limitez ou bloquez.", "A rule turned off flags nothing more and its open reports are closed; this is written to the log. No rule cuts a rover on its own: you cut, limit or block.")), "c12");
    if (d.flags) {
      var ouverts = d.flags.filter(function (x) { return !x.closed_at; }).length;
      head += VR.bilan(L(lg, "Signalements ouverts dans cette liste", "Open reports in this list") + " · " + VR.nb(ouverts, lg) +
        " · " + L(lg, "À acquitter", "To acknowledge") + " · " + VR.nb(fl.length, lg), fl.length ? "warn" : "");
    }
    return head + VR.recent(st) + '<div class="g">' + corps.join("") + "</div>" + VR.ajouts(plus);
  }

  // « 192.0.2.7 (adresse entière) », « 192.0.2.7 · rover alice ». Un nom inconnu du caster n'est pas donné.
  function nomBan(b, lg) {
    if (b.kind !== "account") { return esc(b.ip) + L(lg, " (adresse entière)", " (whole address)"); }
    var role = b.role === "source" ? L(lg, "base", "base") : b.role === "admin" ? L(lg, "administration", "administration") : L(lg, "rover", "rover");
    return esc(b.ip) + " · " + role + " " + (b.account ? esc(b.account) : L(lg, "(compte inconnu)", "(unknown account)"));
  }

  // Champ de choix et son bouton, côte à côte.
  function ligneAction(id, label, opts, bouton, act) {
    return '<div style="display:flex;gap:10px;align-items:flex-end;flex-wrap:wrap"><div style="flex:1 1 260px;min-width:0">' + VR.champ(id, label, VR.choix(id, opts)) + "</div>" +
      VR.btn(bouton, null, false, ' data-md="' + act + '"') + "</div>";
  }

  // ---- fenêtres
  function bloquer(o, lg, pre, quota, ip) {
    var limite = quota > 0;
    VR.ouvrir('<h2 id="dlgT">' + (limite ? L(lg, "Limiter des adresses", "Limit addresses") : L(lg, "Bloquer des adresses", "Block addresses")) + "</h2><p>" +
      L(lg, "Écrit dans la liste de blocage du caster et inscrit au journal.", "Written to the caster’s block list and to the log.") + (ip ? L(lg, " Adresse vue : ", " Address seen: ") + esc(ip) + "." : "") +
      L(lg, " Le blocage ou la limite s’applique à toutes les adresses du préfixe choisi.", " The block or limit applies to every address in the selected prefix.") +
      '</p><div class="fg" style="margin-top:14px">' +
      VR.champ("md-pre", L(lg, "Adresse ou préfixe", "Address or prefix"), '<input id="md-pre" value="' + esc(pre || "") + '" required aria-describedby="md-preh">', L(lg, "Ex. 192.0.2.7 ou 192.0.2.0/24 ; /16 au plus large en IPv4, /32 en IPv6.", "E.g. 192.0.2.7 or 192.0.2.0/24; /16 at widest in IPv4, /32 in IPv6.")) +
      VR.champ("md-quota", L(lg, "Sessions permises (0 : bloqué, -1 : sans limite)", "Sessions allowed (0: blocked, -1: no limit)"), '<input id="md-quota" value="' + (quota || 0) + '">') +
      VR.champ("md-h", L(lg, "Durée en heures (vide : sans fin)", "Duration in hours (empty: no end)"), '<input id="md-h" inputmode="numeric" value="">') +
      VR.champ("md-motif", L(lg, "Motif", "Reason"), '<input id="md-motif" maxlength="300" required>') +
      '<label style="display:flex;gap:10px;align-items:center;font-size:14px"><input type="checkbox" id="md-drop" checked> ' + L(lg, "Couper aussi les sessions en cours de ces adresses (blocage seulement)", "Also cut current sessions from these addresses (block only)") + "</label>" +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") +
      VR.btn(L(lg, "Valider", "Confirm"), null, true, " data-ok") + "</div>", function (dlg) {
      var quotaSaisi = dlg.querySelector("#md-quota"), couperSessions = dlg.querySelector("#md-drop");
      function portee() {
        var blocage = parseInt(quotaSaisi.value, 10) === 0;
        couperSessions.closest("label").hidden = !blocage;
        dlg.querySelector("[data-ok]").classList.toggle("rv-coupure", blocage && couperSessions.checked);
      }
      quotaSaisi.addEventListener("input", portee);
      couperSessions.addEventListener("change", portee);
      portee();
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var err = dlg.querySelector(".err"), p = dlg.querySelector("#md-pre").value.trim(), m = dlg.querySelector("#md-motif").value.trim();
        var q = parseInt(dlg.querySelector("#md-quota").value, 10), hs = dlg.querySelector("#md-h").value.trim(), h = hs ? parseInt(hs, 10) : null;
        var faux = !p ? L(lg, "Adresse requise.", "Address required.") : !m ? L(lg, "Motif requis.", "Reason required.") : !(q >= -1) ? L(lg, "Nombre de sessions invalide.", "Invalid number of sessions.") : hs && !(h > 0) ? L(lg, "Durée invalide.", "Invalid duration.") : "";
        if (faux) { err.hidden = false; err.textContent = faux; return; }
        var corps = { prefix: p, reason: m, quota: q < 0 ? SANS_LIMITE : q, drop_sessions: q === 0 && dlg.querySelector("#md-drop").checked };
        if (h) { corps.hours = h; }
        this.disabled = true;
        o.api("/api/v1/moderation/blocks", { methode: "POST", corps: corps }).then(function (r) {
          var n = r.dropped_sessions && r.dropped_sessions.length;
          VR.ouvrir(VR.resultat(r.caster_pending ? "warn" : true, q < 0 ? L(lg, "Adresses sans limite", "Addresses without limit") : q > 0 ? L(lg, "Adresses limitées", "Addresses limited") : L(lg, "Adresses bloquées", "Addresses blocked"),
            esc(r.prefix) + (r.caster_pending ? " : " + VR.attenteCaster(lg, r) : (r.reloaded ? L(lg, " : liste du caster rechargée", ": caster list reloaded") : L(lg, " : le caster relira la liste à son prochain rechargement", ": the caster will read the list at its next reload")) +
            (n ? L(lg, " ; sessions coupées : ", "; sessions cut: ") + n : "") + "."), lg));
          o.rafraichir();
        }, function (e) {
          var b = dlg.querySelector("[data-ok]");
          b.disabled = false; err.hidden = false;
          err.textContent = VR.erreur(e, lg);
        });
      });
    });
  }
  function couper(o, lg, x) {
    var id = x.f.session_id;
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Couper la session n° ", "Cut session no. ") + esc(id) + " ?</h2><p>" + nomLigne(x, lg) + ". " +
      L(lg, "Le rover peut se reconnecter aussitôt ; pour l’en empêcher, bloquez ses adresses.", "The rover can reconnect at once; to prevent it, block its addresses.") + '</p><div class="fg" style="margin-top:14px">' +
      VR.champ("md-cmotif", L(lg, "Motif (inscrit au journal)", "Reason (written to the log)"), '<input id="md-cmotif" maxlength="300" required value="' + esc(x.f.message || "") + '">') +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Couper la session", "Cut the session"), null, true, ' data-ok class="rv-coupure"') + "</div>", function (dlg) {
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var m = dlg.querySelector("#md-cmotif").value.trim(), err = dlg.querySelector(".err");
        if (!m) { err.hidden = false; err.textContent = L(lg, "Motif requis.", "Reason required."); return; }
        this.disabled = true;
        o.api("/api/v1/rovers/" + encodeURIComponent(id) + "/drop", { methode: "POST", corps: { reason: m } }).then(function (r) {
          var res = r && r.result && typeof r.result === "object" ? r.result.result : r && r.result, ok = Number(res) > 0;
          VR.ouvrir(VR.resultat(ok, ok ? L(lg, "Session coupée", "Session cut") : L(lg, "Session introuvable au caster", "Session not found by the caster"),
            ok ? L(lg, "La coupure est inscrite au journal.", "The cut is written to the log.") : L(lg, "Le caster n’a pas trouvé cette session (déjà terminée ?).", "The caster did not find this session (already ended?)."), lg));
          o.rafraichir();
        }, function (e) { VR.ouvrir(VR.resultat(false, L(lg, "La session n’est pas coupée", "The session is not cut"), VR.erreur(e, lg), lg)); });
      });
    });
  }

  function brancher(main, d, o) {
    VR.rattacher();
    VR.surFermeture(o.rendre);
    var lg = o.langue();
    var groupes = main.querySelectorAll('[role="group"]');
    var choix = function (g, f) { if (g) { g.querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); f(i); }); }); } };
    choix(groupes[0], function (i) { st.milieu = st.ordreMil[i] === st.milieu ? "" : st.ordreMil[i]; o.rendre(); });
    choix(groupes[1], function (i) { st.type = st.ordreType[i] === st.type ? "" : st.ordreType[i]; o.rendre(); });
    var vue = main.querySelector("#md-vue");
    if (vue) { vue.selectedIndex = st.tous ? 1 : 0; vue.addEventListener("change", function () { var t = vue.selectedIndex === 1; if (t !== st.tous) { st.tous = t; o.rafraichir(); } }); }
    var nav = main.querySelector("nav[aria-label]");
    if (nav) { nav.querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); st.zone = st.chemins[i].slice(); o.rendre(); }); }); }
    VR.lier(main, "data-md", function (a, idx, b) {
      (function () {
        var sg = main.querySelector("#md-sig");
        var x = idx === null ? (sg ? st.lignes[sg.selectedIndex - 1] : null) : st.lignes[idx];
        if (idx === null && sg && !x && (a === "couper" || a === "limiter" || a === "bloquer")) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord le signalement.", "Choose the report first.")); o.rendre(); return; }
        if (a === "bloquer-libre") { bloquer(o, lg, "", 0, ""); return; }
        if (a === "lever") {
          var bl = st.aLever[main.querySelector("#md-lever").selectedIndex - 1];
          if (!bl) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord le blocage à lever.", "Choose the block to lift first.")); o.rendre(); return; }
          VR.confirmer(L(lg, "Lever le blocage de ", "Lift the block on ") + esc(bl.prefix) + " ?", L(lg, "Les adresses pourront de nouveau se connecter. C’est inscrit au journal.", "The addresses will be able to connect again. This is written to the log."), L(lg, "Lever", "Lift"), lg).then(function (ok) {
            if (!ok) { return; }
            o.api("/api/v1/moderation/blocks/" + Number(bl.id), { methode: "DELETE" }).then(function (r) {
              st.message = r && r.caster_pending ? VR.msg("warn", L(lg, "Blocage levé : ", "Block lifted: ") + esc(bl.prefix) + ". " + VR.attenteCaster(lg, r))
                : VR.msg("ok", L(lg, "Blocage levé : ", "Block lifted: ") + esc(bl.prefix) + "."); o.rafraichir();
            }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
          });
          return;
        }
        if (a === "deban") {
          var bn = st.bans[main.querySelector("#md-ban").selectedIndex - 1];
          if (!bn) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord la ligne à lever.", "Choose the line to lift first.")); o.rendre(); return; }
          b.disabled = true;
          o.api("/api/v1/moderation/bans/" + Number(bn.id) + "/lift", { methode: "POST", corps: { kind: bn.kind } }).then(function () {
            st.message = VR.msg("ok", L(lg, "Bannissement levé : ", "Ban lifted: ") + nomBan(bn, lg) + "."); o.rafraichir();
          }, function (e) {
            st.message = e && e.statut === 404 ? VR.msg("ok", L(lg, "Ce bannissement était déjà fini.", "This ban was already over.")) : VR.msg("err", VR.erreur(e, lg)); o.rafraichir();
          });
          return;
        }
        if (a === "regle") {
          var rg = idx !== null ? st.regles[idx] : st.regles[main.querySelector("#md-regle").selectedIndex - 1];
          if (!rg) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord la règle.", "Choose the rule first.")); o.rendre(); return; }
          var nom = nomRegle(rg.code, lg);
          VR.confirmer(rg.on ? L(lg, "Couper la règle « " + nom + " » ?", "Turn off the rule “" + nom + "”?") : L(lg, "Rallumer la règle « " + nom + " » ?", "Turn the rule “" + nom + "” back on?"),
            rg.on ? L(lg, "Le hub ne lèvera plus ce signalement et fermera ceux qui sont ouverts. C’est inscrit au journal.", "The hub will no longer raise this report and will close the open ones. This is written to the log.")
              : L(lg, "Le hub lèvera de nouveau ce signalement. C’est inscrit au journal.", "The hub will raise this report again. This is written to the log."),
            rg.on ? L(lg, "Couper", "Turn off") : L(lg, "Rallumer", "Turn on"), lg, rg.on).then(function (ok) {
            if (!ok) { return; }
            o.api("/api/v1/moderation/controls/" + encodeURIComponent(rg.code), { methode: "PUT", corps: { enabled: !rg.on } }).then(function (r) {
              st.message = r && r.enabled === false ? VR.msg("ok", L(lg, "Règle coupée : ", "Rule turned off: ") + nom + (r.closed_flags ? L(lg, " (" + r.closed_flags + " signalement(s) fermé(s))", " (" + r.closed_flags + " report(s) closed)") : "") + ".")
                : VR.msg("ok", L(lg, "Règle rallumée : ", "Rule turned back on: ") + nom + ".");
              o.rafraichir();
            }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
          });
          return;
        }
        if (a === "ack") {
          var fa = st.aAcquitter[main.querySelector("#md-ack").selectedIndex - 1];
          if (!fa) { st.message = VR.msg("warn", L(lg, "Choisissez d’abord le signalement à acquitter.", "Choose the report to acknowledge first.")); o.rendre(); return; }
          b.disabled = true;
          o.api("/api/v1/moderation/flags/" + Number(fa.id) + "/ack", { methode: "POST" }).then(function () {
            st.message = VR.msg("ok", L(lg, "Signalement acquitté.", "Flag acknowledged.")); o.rafraichir();
          }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
          return;
        }
        if (!x) { return; }
        if (a === "couper") {
          if (!x.live) { st.message = VR.msg("warn", L(lg, "Ce rover n’a plus de session en cours : rien à couper. Limitez ou bloquez son adresse si besoin.", "This rover has no session in progress: nothing to cut. Limit or block its address if needed.")); o.rendre(); return; }
          couper(o, lg, x);
        }
        if ((a === "limiter" || a === "bloquer") && !prefixe(x.ip)) { st.message = VR.msg("warn", L(lg, "Adresse inconnue pour ce signalement : utilisez « Bloquer des adresses » plus bas.", "Unknown address for this report: use “Block addresses” below.")); o.rendre(); return; }
        if (a === "limiter") { bloquer(o, lg, prefixe(x.ip), 2, x.ip); }
        if (a === "bloquer") { bloquer(o, lg, prefixe(x.ip), 0, x.ip); }
      })();
    });
  }

  Vigie.page({
    onglet: "rovers.html", sous: "rovers-moderation.html", titre: { fr: "Modération des rovers", en: "Rover moderation" }, intervalle: 30000,
    charger: VR.dernierSeul(charger), contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
