// SPDX-License-Identifier: AGPL-3.0-or-later
// Modération des bases. Un seul lieu de réglage des seuils de surveillance.
/* global Vigie, VB, VR */
(function () {
  "use strict";
  var T = {
    fr: {
      titre: "Modération des bases",
      phrase: "Les bases qui attendent une décision de votre part, et ce que le hub fait seul.",
      etatsMin: { validation: "en validation", active: "active", degraded: "dégradée", quarantine: "quarantaine", archived: "archivée", regarder: "à regarder" },
      situations: { roof: "Toit", ground_mast: "Mât au sol", pylon: "Pylône", coast: "Littoral ou port", mountain: "Montagne", offshore: "En mer", mobile: "Mobile (navire)" },
      situationsCourt: { roof: "Toit", ground_mast: "Mât au sol", pylon: "Pylône", coast: "Littoral", mountain: "Montagne", offshore: "En mer", mobile: "Mobile" },
      auto: "automatique",
      equipe: "équipe du réseau",
      active: "activé",
      coupee: "coupé",
      regleInconnue: "État inconnu",
      raisons: { silent: "muette 30 min", moved: "position déplacée", restored: "revenue", corrected: "position corrigée", archive: "", manual: "" },
      couper: "Couper",
      incertT: "Dire « ne peut pas juger » au lieu de « conforme » quand les positions ne suffisent pas",
      incertX: function (n, p) { return "Aucune position assez précise, moins de " + n + " solutions, ou solutions partagées autour du seuil (" + p + " % pour conclure). Aucune action automatique sur ces bases."; },
      incertConfT: function (on) { return on ? "Couper « ne peut pas juger » ?" : "Activer « ne peut pas juger » ?"; },
      incertConfX: function (on) { return on ? "Ces bases seront de nouveau dites « conformes ». Le diagnostic suit au prochain passage de la surveillance. C’est inscrit au journal." : "Une base sans assez de positions ne sera plus dite « conforme ». Le diagnostic suit au prochain passage de la surveillance. C’est inscrit au journal."; },
      incertOk: function (on) { return on ? "« Ne peut pas juger » activé." : "« Ne peut pas juger » coupé."; },
      incertActiver: "Activer",
      incertAdmin: "Ce réglage est réservé à l’administrateur.",
      incertaines: "Bases que le hub ne peut pas juger",
      incertainesT: ["Base", "Raison", "Depuis", "Propriétaire"],
      aucunProprio: "aucun",
      indices: "Indices",
      netVerdicts: { moved: "déplacée", ambiguous: "ambiguë", stable: "stable" },
      reserveT: "Réservé à l’équipe du réseau",
      reserveX: "La modération des bases (états, règles automatiques, surveillance) est faite par les opérateurs et les administrateurs du hub. L’état de votre base est sur la page Bases.",
      reserveLien: "Voir mes bases"
    },
    en: {
      titre: "Base moderation",
      phrase: "The bases waiting for a decision from you, and what the hub does on its own.",
      etatsMin: { validation: "pending", active: "active", degraded: "degraded", quarantine: "quarantine", archived: "archived", regarder: "to check" },
      situations: { roof: "Roof", ground_mast: "Ground mast", pylon: "Pylon", coast: "Coast or harbour", mountain: "Mountain", offshore: "At sea", mobile: "Mobile (ship)" },
      situationsCourt: { roof: "Roof", ground_mast: "Ground mast", pylon: "Pylon", coast: "Coast", mountain: "Mountain", offshore: "At sea", mobile: "Mobile" },
      auto: "automatic",
      equipe: "network team",
      active: "on",
      coupee: "off",
      regleInconnue: "Unknown state",
      raisons: { silent: "silent 30 min", moved: "position moved", restored: "came back", corrected: "position corrected", archive: "", manual: "" },
      couper: "Turn off",
      incertT: "Say “cannot judge” instead of “compliant” when positions are not enough",
      incertX: function (n, p) { return "No position accurate enough, fewer than " + n + " solutions, or solutions split around the threshold (" + p + " % needed to conclude). No automatic action on these bases."; },
      incertConfT: function (on) { return on ? "Turn off “cannot judge”?" : "Turn on “cannot judge”?"; },
      incertConfX: function (on) { return on ? "These bases will be reported “compliant” again. The diagnosis follows at the next monitoring pass. This is written to the log." : "A base without enough positions will no longer be reported “compliant”. The diagnosis follows at the next monitoring pass. This is written to the log."; },
      incertOk: function (on) { return on ? "“Cannot judge” turned on." : "“Cannot judge” turned off."; },
      incertActiver: "Turn on",
      incertAdmin: "This setting is reserved for the administrator.",
      incertaines: "Bases the hub cannot judge",
      incertainesT: ["Base", "Reason", "Since", "Owner"],
      aucunProprio: "none",
      indices: "Evidence",
      netVerdicts: { moved: "moved", ambiguous: "ambiguous", stable: "stable" },
      reserveT: "Reserved to the network team",
      reserveX: "Base moderation (statuses, automatic rules, monitoring) is done by the hub operators and administrators. The status of your base is on the Bases page.",
      reserveLien: "See my bases"
    }
  };
  var CODES = ["muette", "deplacee", "hors_plaque", "altitude", "mobile", "mer"];
  var CTX = { main: null, d: null, outils: null };
  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function rendre() { if (CTX.outils) { CTX.outils.rendre(); } }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e && e.message ? e.message : String(e) }; });
  }
  function num(v) { return v === null || v === undefined || v === "" ? null : isFinite(Number(v)) ? Number(v) : null; }
  function operateur(me) { return !!me && (me.role === "admin" || me.role === "operator"); }
  function esc(s) { return VB.esc(s); }

  function silence(b) {
    var date=Date.parse(b.last_seen_at);
    return Number.isFinite(date)?Math.max(0,(Date.now()-date)/1000):null;
  }
  function recepteurs(b) {
    var n=b.state==="quarantine"?0:b.clients_now;
    if (!Number.isInteger(n)||n<0) {return tr("rovers : inconnu","rovers: unknown");}
    if (!n) {return tr("aucun rover ne la reçoit","no rover receives it");}
    if (n===1) {return tr("1 rover la reçoit","1 rover receives it");}
    return VB.nb(n,0,lg())+tr(" rovers la reçoivent"," rovers receive it");
  }
  function auteur(by, t) {
    if (!by) { return ""; }
    if (by === "operator") { return t.equipe; }
    if (by === "watch" || by === "regles" || by === "hub") { return t.auto; }
    return esc(by);
  }
  function interrupteur(on, label, t) {
    if (typeof on !== "boolean") { return '<span data-regle-inconnue>' + t.regleInconnue + "</span>"; }
    var nom = esc(label) + (lg() === "en" ? ": " : " : ") + (on ? t.active : t.coupee);
    return '<span role="img" class="interrupteur gd" data-on="'+on+'" aria-label="'+nom+'"><span></span></span>';

  }
  function etatRegles(d) {
    // Le hub applique déjà les valeurs par défaut avant de renvoyer toutes les règles.
    // Une réponse absente ou partielle ne permet pas de déduire leur état.
    var on = {};
    if (d.regles && Array.isArray(d.regles.rules)) {
      d.regles.rules.forEach(function (r) {
        if (r && CODES.indexOf(r.code) !== -1 && typeof r.enabled === "boolean") { on[r.code] = r.enabled; }
      });
    }
    return on;
  }
  function indices(e, t, l) {
    if (!e) { return ""; }
    var r = [];
    if (num(e.ppp_n) > 0) { r.push((e.pos_source || "?") + " : " + VB.nb(num(e.ppp_n), 0, l) + " sol., " + VB.nb(num(e.ppp_dh_med), 3, l) + " m (H) / " + VB.nb(num(e.ppp_du_med), 3, l) + " m (V)"); }
    if (num(e.pos1005_dev_m) !== null) { r.push("RTCM 1005 : " + VB.nb(num(e.pos1005_dev_m), 2, l) + " m"); }
    if (num(e.reconnects_1h) > 0) { r.push(VB.nb(num(e.reconnects_1h), 0, l) + (lg() === "en" ? " connections in 1 h" : " connexions en 1 h")); }
    if (num(e.latency_ms) !== null) { r.push((lg() === "en" ? "latency " : "latence ") + VB.nb(num(e.latency_ms), 0, l) + " ms"); }
    if (num(e.crc_ratio) !== null) { r.push("CRC " + VB.nb(num(e.crc_ratio) * 100, 2, l) + " %"); }
    if (num(e.sats) !== null) { r.push(VB.nb(num(e.sats), 0, l) + " sat."); }
    if (num(e.silent_s) !== null) { r.push((lg() === "en" ? "last data " : "dernière donnée ") + VB.duree(num(e.silent_s), l)); }
    return r.length ? '<span style="display:block;font-size:12.5px;color:var(--mut)">' + t.indices + " : " + esc(r.join(" · ")) + "</span>" : "";
  }
  // Diagnostic dans la langue affichée : code et paramètres joints par le hub (?codes=1), traduits
  // par vigie/messages.js ; sans code, code inconnu ou catalogue absent : le texte du hub.
  function raison(w, l) {
    var M = window.VigieMessages, x = w.summary || "";
    return window.VigieCauses.sansCause(M && w.summary_code ? M.texte(x, w.summary_code, w.summary_params, l) : x);
  }
  // Bases « ne peut pas juger » : ni conformes ni en anomalie ; bloc absent s'il n'y en a aucune.
  function incertaines(t, d, l) {
    var a = d.watchListe.filter(function (w) { return w.verdict === "uncertain"; });
    if (!a.length) { return ""; }
    return '<section class="p c12" data-incertaines>' + VB.tete("eye", t.incertaines, tr("ne peut pas juger ","cannot judge ") + VB.nb(a.length, 0, l)) + VB.tableau(t.incertainesT, a.slice(0,12).map(function (w) {
      return '<tr><td class="m">' + esc(w.mountpoint) + "<br>" + (t.etatsMin[w.state] || esc(w.state)) + '</td><td style="white-space:normal">' + esc(raison(w, l)) + indices(w.evidence, t, l) + "</td><td>" + VB.quand(w.since, l, true) +
        "</td><td>" + (w.owner ? esc(w.owner) : t.aucunProprio) + "</td></tr>";
    }), 720) + "</section>";
  }
  function decal(v, l) { return num(v) === null ? "—" : VB.nb(num(v) * 100, 1, l) + " cm"; }
  var IC = {
    dep: '<path d="M7 21V9M4 21h6M4.500 7a3.500 3.500 0 0 1 5 0"/><path d="M12 14h8M17 10.500 20.500 14 17 17.500"/>', val: '<path d="M9 5H6a1.500 1.500 0 0 0-1.500 1.500v13A1.500 1.500 0 0 0 6 21h12a1.500 1.500 0 0 0 1.500-1.500v-13A1.500 1.500 0 0 0 18 5h-3"/><rect x="9" y="3" width="6" height="4" rx="1"/><path d="m8.500 14 2.500 2.500 4.500-5"/>',
    mer: '<path d="M3 17c1.500 1.500 3 1.500 4.500 0s3-1.500 4.500 0 3 1.500 4.500 0 3-1.500 4.500 0M5 13l1-3h12l1 3M12 10V4M12 5l5 2.500-5 1.500"/>', alt: '<path d="M3 20h18M4.500 20 11 8l3.500 6 2-3 4 9"/><path d="M4 11V4M2 6l2-2 2 2"/>',
    mvt: '<path d="M3 12h4l2-5 4 10 2-5h6"/>', res: '<path d="M5 12.500a10 10 0 0 1 14 0M8 15.500a6 6 0 0 1 8 0"/><path d="M12 19v.3M4 4l16 16"/>', quar: VR.I.coupe, muet: '<path d="M4 9v6h4l5 4V5L8 9zM17 9.500l4 5M21 9.500l-4 5"/>',
    juge: VR.I.inconnu, mail: '<rect x="3" y="5.500" width="18" height="13" rx="2"/><path d="m4 7 8 6 8-6"/>', cible: '<circle cx="12" cy="12" r="8"/><circle cx="12" cy="12" r="2.500"/><path d="M12 2v4M12 18v4M2 12h4M18 12h4"/>', oeil: '<path d="M2.500 12S6 5.500 12 5.500 21.500 12 21.500 12 18 18.500 12 18.500 2.500 12 2.500 12z"/><circle cx="12" cy="12" r="2.800"/>'
  };
  var questions = {
    "quarantaine": [
      "Mettre X en quarantaine ? La base sort de la liste et sa connexion est coupée. Un rover qui la demande par son nom n’a plus de corrections ; un rover servi par NEAR passe sur une autre base, s’il y en a une, et sa position peut sauter. Rien n’est effacé.",
      "Quarantine X? The base leaves the list and its connection is cut. A rover asking for it by name gets no corrections; a rover served by NEAR moves to another base, if there is one, and its position may jump. Nothing is erased.",
      "Mettre en quarantaine",
      "Quarantine"
    ],
    "adopter": [
      "Adopter la position mesurée de X ? À faire seulement si l’antenne est de nouveau solidement fixée. La position calculée avec les voisines devient la référence du hub : les rovers servis par un relais du hub seront décalés d’autant. Corrigez aussi la position dans la station, puis remettez la base en service si elle est coupée. Ce changement ne se défait pas d’un clic.",
      "Adopt the measured position of X? Do this only if the antenna is firmly fixed again. The position computed with the neighbours becomes the hub’s reference: rovers served by a hub relay will shift by that amount. Fix the position in the station too, then put the base back in service if it is cut. This change cannot be undone in one click.",
      "Changer la position",
      "Change the position"
    ],
    "remettre": [
      "Remettre X en service ? La base revient dans la liste des rovers.",
      "Put X back in service? The base returns to the rovers’ list.",
      "Remettre en service",
      "Back in service"
    ],
    "encore": [
      "Tant que l’écart reste, le hub la signalera encore, et pourra la dégrader ou la couper de nouveau, selon votre réglage.",
      "While the offset remains, the hub will flag it again, and may degrade or cut it again, depending on your setting.",
      ""
    ],
    "near": [
      "NEAR ne la donnera pas tant que sa position n’est pas de nouveau stable depuis une heure.",
      "NEAR will not give it until its position has been stable again for one hour.",
      ""
    ],
    "jamais": [
      "Elle n’a jamais été validée : elle repasse par « À valider ».",
      "It was never validated: it goes back to “To validate”.",
      ""
    ],
    "degrader": [
      "Dégrader X ? La base continue de diffuser, avec un avertissement dans le hub.",
      "Degrade X? The base keeps broadcasting, with a warning in the hub.",
      "Dégrader",
      "Degrade"
    ],
    "valider": [
      "Valider X ? La base passe « en service ». Elle était déjà dans la liste des rovers : pour eux, rien ne change.",
      "Validate X? The base becomes “in service”. It was already in the rovers’ list: nothing changes for them.",
      "Valider",
      "Validate"
    ],
    "archiver": [
      "Archiver X ? La base sort de la liste, sa connexion est coupée et le hub ne la surveille plus. Ses alertes ouvertes sont closes. On peut la remettre plus tard.",
      "Archive X? The base leaves the list, its connection is cut and the hub no longer monitors it. Its open alerts are closed. It can be put back later.",
      "Archiver",
      "Archive"
    ],
    "refuser": [
      "Refuser X ? Refuser archive la base.",
      "Refuse X? Refusing archives the base.",
      "Refuser",
      "Refuse"
    ],
    "retour": [
      "Remettre X à valider ? La base continue de diffuser et attend votre décision.",
      "Set X back to validate? The base keeps broadcasting and waits for your decision.",
      "Confirmer",
      "Confirm"
    ],
    "fixe": [
      "X est une plateforme fixe ? Sa situation devient « en mer ». Elle passe ensuite dans « À valider ».",
      "Is X a fixed platform? Its setting becomes “at sea”. It then moves to “To validate”.",
      "Confirmer",
      "Confirm"
    ],
    "navire": [
      "X est sur un navire ? Sa situation devient « mobile ». Si la règle « Base sur un navire » est allumée, elle ne sert jamais au VBS ni à Ginan. Elle passe ensuite dans « À valider ».",
      "Is X on a ship? Its setting becomes “mobile”. If the “Base on a ship” rule is on, it is never used by VBS or Ginan. It then moves to “To validate”.",
      "Confirmer",
      "Confirm"
    ],
    "prevenir": [
      "Prévenir le propriétaire de X ? Un courriel part au propriétaire, C. Un par heure au plus.",
      "Tell the owner of X? An email goes to the owner, C. At most one per hour.",
      "Envoyer",
      "Send"
    ],
    "vu": [
      "Ranger X ? L’alerte est marquée comme vue et la base quitte cette liste. Elle revient s’il y a une nouvelle alerte.",
      "Set X aside? The alert is marked as seen and the base leaves this list. It returns if there is a new alert.",
      "J’ai vu",
      "Seen"
    ],
    "mouvement": [
      "Ranger X ? La base quitte cette liste. Elle revient si elle bouge nettement plus vite, ou dans 120 jours.",
      "Set X aside? The base leaves this list. It returns if it moves clearly faster, or in 120 days.",
      "J’ai vu",
      "Seen"
    ],
    "aligner": [
      "Changer la position de toutes les bases ? La position de chaque base que le calcul sait placer est remplacée d’un coup, même celle d’une base stable. Les rovers servis par un relais du hub seront décalés. À faire une seule fois, sur un réseau sain. Cela ne se défait pas.",
      "Change the position of all bases? The position of every base the calculation can place is replaced at once, even for a stable base. Rovers served by a hub relay will shift. Do it once only, on a healthy network. This cannot be undone.",
      "Changer toutes les positions",
      "Change all positions"
    ],
    "action-cut": [
      "Laisser le hub couper une base ? Au-delà de N cm d’écart, la base sera coupée sans vous demander. Ses rovers perdront ses corrections, ou passeront sur une autre base.",
      "Let the hub cut a base? Beyond an N cm offset, the base will be cut without asking you. Its rovers will lose its corrections, or move to another base.",
      "Allumer",
      "Turn on"
    ],
    "auto_correct": [
      "Laisser le hub changer une position ? Après N h de mesures stables, le hub remplacera la position et remettra la base en service, sans vous demander. Les rovers servis par un relais du hub qui la diffuse seront décalés d’autant.",
      "Let the hub change a position? After N h of steady measurements, the hub will replace the position and put the base back in service, without asking you. Rovers served by a hub relay that broadcasts it will shift by that amount.",
      "Allumer",
      "Turn on"
    ],
    "arret": [
      "Ne plus surveiller les antennes ? Une antenne déplacée ne sera plus vue : ses rovers garderont une position fausse. Liaisons et altitudes ne seront plus contrôlées non plus.",
      "Stop watching antennas? A moved antenna will no longer be seen: its rovers will keep a wrong position. Links and altitudes will no longer be checked either.",
      "Éteindre",
      "Turn off"
    ],
    "mobile": [
      "Laisser le VBS utiliser les navires ? Une base qui bouge pourra fausser la position des rovers servis par le VBS, et les calculs de Ginan.",
      "Let VBS use ships? A moving base may distort the position of rovers served by VBS, and Ginan’s results.",
      "Éteindre",
      "Turn off"
    ],
    "seuils": [
      "Changer les seuils ? Ils servent dès le prochain contrôle, pour toutes les bases. Un seuil plus bas signale plus de bases ; avec « Couper », il en coupe plus.",
      "Change the limits? They apply from the next check, to every base. A lower limit flags more bases; with “Cut”, it cuts more.",
      "Enregistrer",
      "Save"
    ],
    "conseil": [
      "Remplacer votre réglage ? Aujourd’hui, le hub a le droit de couper seul une base déplacée. Avec les règles conseillées, il la passera en « dégradée » sans la couper.",
      "Replace your setting? Today the hub may cut a moved base by itself. With the recommended rules, it will set it to “degraded” without cutting it.",
      "Allumer les règles",
      "Turn on the rules"
    ]
  };
  var st = {reprises:new Map(),avance:location.hash==="#bm-regles",filtre:"", recherche:"", pays:"", situation:"", ouverts:new Set(), page:0, sil:3, changements:6,
    confirmation:null, attente:false, message:"", erreur:"", saisies:{}, derniere:"", historique:null, suite:null};
  var ordre = ["dep","quar","mer","val","alt","res","mvt","autre"];
  var actionsEtat = {quarantaine:"quarantine",retour:"validation",valider:"active",degrader:"degraded",refuser:"archived",archiver:"archived"};
  function tr(fr,en) {return lg()==="en"?en:fr;}
  function noms() {
    return {dep:tr("Antenne déplacée","Antenna moved"),quar:tr("En quarantaine","In quarantine"),
      mer:tr("En mer","At sea"),val:tr("À valider","To validate"),alt:tr("Altitude douteuse","Doubtful altitude"),
      res:tr("Liaison instable","Unstable link"),mvt:tr("Bouge autrement","Moves differently"),
      autre:tr("Autre alerte","Other alert"),muet:tr("Muette","Silent"),ok:tr("Rien à signaler","Nothing to report")};
  }
  async function charger(api) {
    var me = await api("/api/v1/me");
    if (me.role==="owner") { return {me:me,reserve:true}; }
    var muettes=0, lectures=0, panne, erreurs=[], d={me:me,bases:[],erreurs:erreurs};
    async function get(url) {
      lectures++;
      var r;
      try { r = await lire(api,"/api/v1/"+url); }
      catch (e) { if (!(e instanceof Vigie.Muet)) { throw e; } muettes++; panne=e; }
      if (!r || r.erreur) {erreurs.push(url.split("?")[0]);return null;}
      return r;
    }
    async function bases() {
      for (var page=0;page<5;page++) {
        var doc=await get("bases?limit=2000&offset="+(page*2000));
        if (!doc || !Array.isArray(doc.items)) {if(doc){erreurs.push('bases');}return;}
        d.bases.push.apply(d.bases,doc.items);
        d.total=doc.total;
        if (d.bases.length>=doc.total || doc.items.length<2000) {break;}
      }
      if (d.bases.length<d.total) {erreurs.push("bases");}
    }
    var r=await Promise.all([bases(),get("bases-extras"),get("alerts?open=true&limit=2000&codes=1"),
      get("watch"),get("watch/bases?codes=1&limit=5000"),get("network"),get("moderation/base-rules"),
      get("watch/uncertainty"),get("overview"),get("bases-settings")]);
    if (muettes===lectures) { throw panne; }
    d.watch=r[3]; d.config=r[3]?.config; d.watchListe=r[4]||[]; d.reseau=r[5]; d.regles=r[6]; d.incert=r[7];
    if(d.regles && Object.keys(etatRegles(d)).length!==6) {erreurs.push("moderation/base-rules");}
    if(d.watch && !d.config) {erreurs.push("watch");}
    d.compte=r[8]?.bases_by_state; d.courriel=r[9]?r[9].notify_owner===true:null;
    d.alertes=r[2]||[];
    if (d.watchListe.length===5000 && d.bases.length>5000) {erreurs.push("watch/bases");}
    if (d.alertes.length===2000) {erreurs.push("alerts");}
    if (!erreurs.length) {st.derniere=new Date().toLocaleTimeString([],{hour:"2-digit",minute:"2-digit"});}
    function index(liste){return new Map((liste||[]).map(function(x){return [x.mountpoint,x];}));}
    var extras=index(r[1]?.items), suivi=index(r[4]), reseau=index(r[5]?.stations);
    var alertes=new Map(), constats=new Map();
    d.alertes.forEach(function(a){
      if (!a.mountpoint || a.key?.startsWith("base:state:")) {return;}
      if (!alertes.has(a.mountpoint)) {alertes.set(a.mountpoint,[]);}
      alertes.get(a.mountpoint).push(a);
    });
    (d.regles?.findings||[]).forEach(function(f){
      if (!constats.has(f.mountpoint)) {constats.set(f.mountpoint,Object.create(null));}
      constats.get(f.mountpoint)[f.code]=f;
    });
    d.lignes=new Map();
    d.bases.forEach(function(b){
      if (b.state==="archived") {return;}
      var mp=b.mountpoint, w=suivi.get(mp)||{}, f=constats.get(mp)||{}, e=extras.get(mp)||{};
      var a=alertes.get(mp)||[], lien=w.verdict==="network"||w.verdict==="equipment";
      var ll=a.filter(function(v){return v.key==="watch:network:"+mp||v.key==="watch:equipment:"+mp;});
      var autres=a.filter(function(v){
        if (lien&&(v.key==="watch:network:"+mp||v.key==="watch:equipment:"+mp)) {return false;}
        if (v.key==="watch:moved:"+mp&&w.verdict==="moved") {return false;}
        return true;
      });
      var reste=function(v){return !v.acked_at;};
      var coupe=b.state==="quarantine", val=b.state==="validation", muet=!!f.muette||w.verdict==="silent";
      var motifs=[];
      if (w.verdict==="moved"&&!f.altitude) {motifs.push("dep");}
      if (coupe&&!f.altitude) {motifs.push("quar");}
      if (f.mer) {motifs.push("mer");}
      if (val&&!f.mer&&!f.altitude) {motifs.push("val");}
      if (f.altitude) {motifs.push("alt");}
      if (lien&&(!ll.length||ll.some(reste))) {motifs.push("res");}
      if (f.hors_plaque&&!f.hors_plaque.seen_at) {motifs.push("mvt");}
      if (autres.some(reste)||(!motifs.length&&!a.length&&b.state==="degraded"&&!muet)) {motifs.push("autre");}
      var k=muet&&!coupe&&!val&&!f.mer?"muet":motifs[0]||"ok";
      var pays=e.country?.name||b.country||"", lieu=[b.identifier!==mp?b.identifier:"",pays].filter(Boolean).join(" · ");
      if (!coupe) { st.reprises.delete(mp); }
      d.lignes.set(mp,{reprise:st.reprises.get(mp),b:b,mp:mp,k:k,lieu:lieu,pays:pays,sit:e.situation||"",w:w,f:f,n:reseau.get(mp),a:a,
        motifs:motifs,depuis:silence(b),acquitter:(k==="res"?ll:autres).filter(reste)});
    });
    return d;
  }
  function bouton(nom,act,mp,extra,style) {
    // Le rouge (« dg ») est réservé à la confirmation : jamais sur un bouton au repos.
    return '<button type="button" class="lb '+(style||"")+'" data-op="'+esc(act)+'" data-mp="'+esc(mp||"")+'" '+(extra||"")+'><span>'+esc(nom)+'</span></button>';
  }
  function action(a,x,style) {
    if(a==="prevenir" && (x.b.owner_id===null || x.b.owner_id===undefined && !x.w.owner)) { return ""; }
    var noms={quarantaine:tr("Quarantaine","Quarantine"),valider:tr("Valider","Validate"),fixe:tr("Plateforme fixe","Fixed platform"),
      navire:tr("Navire","Ship"),remettre:tr("Remettre en service","Back in service"),retour:tr("Remettre à valider","Back to validation"),
      adopter:tr("Adopter la position","Adopt position"),archiver:tr("Archiver","Archive"),refuser:tr("Refuser","Refuse"),
      prevenir:tr("Prévenir le propriétaire","Tell the owner"),degrader:tr("Dégrader","Degrade"),
      vu:tr("J’ai vu","Seen"),mouvement:tr("J’ai vu","Seen")};
    return bouton(noms[a],a,x.mp,a==="prevenir"&&!CTX.d.courriel?"disabled":"",style);
  }
  function proprietaire(x) {
    return x.w.owner||(x.b.owner_id!=null?tr("compte n° ","account no. ")+x.b.owner_id:tr("sans propriétaire","no owner"));
  }
  function commandes(x,op) {
    var a=function(k,style){return op?action(k,x,style):"";}, coupe=x.b.state==="quarantine";
    var lien=function(txt,style){return '<a class="lb '+(style||"")+'" href="base.html#'+encodeURIComponent(x.mp)+'">'+txt+'</a>';};
    var retour=a(x.reprise==="validation"?"retour":"remettre",x.k==="quar"?"p1":"");
    switch(x.k) {
    case "dep": return (coupe?"":a("quarantaine","p1"))+(op&&x.n?.identifiable&&x.n.verdict!=="stable"?a("adopter",coupe?"p1":""):
      lien(tr("Voir la position","See the position"),coupe||!op?"p1":""))+(coupe?retour:"");
    case "quar": return op?retour+a("archiver"):lien(tr("Ouvrir la fiche","Open details"),"p1");
    case "mer": return a("fixe","p1")+a("navire","p1");
    case "val": return a("valider","p1")+a("refuser");
    case "alt": return lien(tr("Corriger dans la fiche","Fix on its page"),"p1")+(coupe?retour:a("quarantaine"));
    case "mvt": return lien(tr("Voir le mouvement","See the movement"),"p1")+a("mouvement");
    case "muet":return a("prevenir")+(x.depuis>2592000?a("archiver"):"");
    case "autre": return lien(tr("Ouvrir la fiche","Open details"),"p1")+(x.acquitter.length?a("vu"):"");
    case "res":
      if (CTX.d.courriel && x.b.owner_id!=null) {return a("prevenir","p1")+(x.acquitter.length?a("vu"):"");}
      return (x.acquitter.length&&op?a("vu","p1"):lien(tr("Voir la liaison","Check the link"),"p1"))+a("prevenir");
    default:return "";
    }
  }
  function jauge(val,seuil,unite) {
    if (!Number.isFinite(val) || !Number.isFinite(seuil) || seuil<=0) {return "";}
    var max=Math.max(seuil*2,val), repere=seuil/max*100;
    return '<span class="jg"><i style="width:'+val/max*100+'%"></i><u style="left:'+repere+
      '%"></u><em style="left:'+repere+'%">'+tr("seuil ","limit ")+VB.nb(seuil,0,lg())+' '+unite+'</em></span>';
  }
  function mesure(x,d) {
    var w=x.w, f=x.f, e=w.evidence||{}, r=esc(raison(w,lg()));
    var nb=function(v,n){return Number.isFinite(v)?VB.nb(v,n||0,lg()):"?";};
    if (x.k==="dep" && w.confidence>=0.8) {
      var vals=[e.ppp_dh_med,e.ppp_du_med].filter(Number.isFinite).map(Math.abs);
      if (!vals.length) {return r;}
      var cm=100*Math.max(...vals), source=({ppp:"PPP",rtk:"RTK",network:tr("le réseau","the network")})[e.pos_source];
      return "<strong>"+nb(cm)+" cm</strong>"+tr(" d’écart avec sa position déclarée"," from its declared position")+
        "<small>"+(typeof source==="string"?tr("Mesuré par ","Measured by ")+source+", ":"")+nb(e.ppp_n)+
        tr(" solutions, confiance "," solutions, confidence ")+nb(w.confidence*100)+" %</small>"+jauge(cm,100*d.config?.move_warn_m,"cm");
    }
    if (x.k==="quar") {
      var dec=d.regles?.decisions?.[x.mp];
      return (dec?.by==="operator"?tr("Coupée par l’équipe","Cut by the team"):
        ["watch","regles","hub"].includes(dec?.by)?tr("Coupée par le hub","Cut by the hub"):tr("Coupée","Cut"))+
        (dec?.at?"<small>"+tr("Depuis ","Since ")+VB.quand(dec.at,lg())+"</small>":"");
    }
    if (x.k==="mer") {return tr("Sa position tombe en mer<small>Est-elle fixe, ou sur un navire ?</small>",
      "Its position is at sea<small>Is it fixed or on a ship?</small>");}
    if (x.k==="val") {return tr("Nouvelle base, jamais vérifiée","New base, never checked")+"<small>Score · "+nb(x.b.health_score)+" / 100</small>";}
    if (x.k==="alt") {
      var alt=f.altitude, ecart=Number.isFinite(alt.declared_m)&&Number.isFinite(alt.measured_m)?Math.abs(alt.declared_m-alt.measured_m):null;
      return tr("Déclarée à ","Declared at ")+"<strong>"+nb(alt.declared_m)+"</strong>"+tr(" m, mesurée à "," m, measured at ")+"<strong>"+nb(alt.measured_m)+"</strong>"+
        tr(" m<small>Sans doute une erreur de saisie</small>"," m<small>Probably a typing error</small>")+jauge(ecart,d.regles?.thresholds?.altitude_m,"m");
    }
    if (x.k==="mvt") {
      var vitesse=f.hors_plaque.deviation_mm_yr;
      return tr("Bouge de ","Moves ")+"<strong>"+nb(vitesse,1)+"</strong>"+tr(" mm par an autrement que ses voisines"," mm per year differently from its neighbours")+
        tr("<small>Mesuré sur 120 jours. Peut-être un glissement de terrain</small>","<small>Measured over 120 days. Possible landslide</small>")+
        jauge(Number.isFinite(vitesse)?Math.abs(vitesse):null,5,tr("mm/an","mm/year"));
    }
    if (x.k==="muet") {return (x.depuis===null?tr("Durée inconnue","Unknown duration"):
      tr("Muette depuis ","Silent for ")+"<strong>"+(x.depuis<60?tr("moins d’une minute","less than a minute"):VB.duree(x.depuis,lg()))+"</strong>")+" · "+(f.muette?tr("Dégradée par le hub","Degraded by the hub"):
      tr("Le hub n’a pas changé son état.","The hub has not changed its state."));}
    if (x.k==="autre") {return esc(x.acquitter[0]?.message||"");}
    if (x.k==="res"||x.k==="dep") {return r;}
    return "";
  }
  // « near » (réponse du hub) manque quand rien n’écarte la base ; une base coupée ou relayée n’y a pas de place.
  function placeNear(b) {
    var n=b.near||{}, r=[];
    if (n.reserved) {r.push(tr("Réservée","Reserved"));}
    if (n.pending) {r.push(tr("Pas encore dans NEAR : position à contrôler","Not in NEAR yet: position to be checked"));}
    else if (n.excluded) {r.push(tr("Retirée par l’équipe","Removed by the team")+(n.reason?tr(" : ",": ")+esc(n.reason):""));}
    if (n.moved_at) {r.push(tr("Antenne déplacée","Antenna moved"));}
    if (r.length) {return r.join(" · ");}
    return b.origin!=="local"||b.state==="quarantine"?"—":tr("Servie par NEAR","Served by NEAR");
  }
  function ligne(x,d,op) {
    var b=x.b,m=x.mp,k=x.k,t=T[lg()],o=st.ouverts.has(m),e=esc(m),near=b.near||{};
    var etat={active:tr("En service","In service"),degraded:tr("Dégradée, diffuse encore","Degraded, still broadcasting"),
      validation:tr("Diffuse déjà","Already broadcasting"),quarantine:tr("Coupée","Cut")};
    var so=VB.scoreSansObjet(b,lg(),null);
    var score=so?'<span data-score="sans-objet">'+so.court+' · '+so.detail+(so.dernier?" · "+so.dernier:"")+"</span>":b.health_score==null?tr("non mesuré","not measured"):esc(b.health_score)+" / 100";
    var plus=b.state==="validation"?["valider","refuser","quarantaine"]:b.state==="active"?["degrader","quarantaine","archiver","retour"]:
      b.state==="degraded"?["remettre","quarantaine","archiver","retour"]:x.reprise==="validation"?["retour","archiver"]:["remettre","archiver","retour"];
    if (!(x.depuis>2592000) && k==="muet") {plus=plus.filter(function(a){return a!=="archiver";});}
    var nonControle=k==="ok" && x.w.verdict==="ok" && !x.w.evidence?.ppp_n ? tr("Position non contrôlée","Position not checked") : "";
    var infos=[[tr("Propriétaire","Owner"),esc(proprietaire(x))],[tr("Score de santé","Health score"),score],
      [tr("État","State"),etat[b.state]||"?"],[tr("Dernière donnée","Last data"),b.last_seen_at?VB.quand(b.last_seen_at,lg()):"?"],
      [tr("Motifs","Reasons"),(x.f.mobile?tr("Base mobile : ni VBS ni Ginan · ","Mobile base: neither VBS nor Ginan · "):"")+esc(x.motifs.map(function(z){return noms()[z];}).join(" · ")||noms()[k])],
      [tr("Indices","Evidence"),nonControle||mesure(x,d)||"?"],["NEAR",placeNear(b)]];
    var decision=d.regles?.decisions?.[m];
    var depuis=x.w.since||decision?.at, cible=decision?.to||decision?.state;
    infos.push(["Situation",esc(t.situationsCourt[x.sit]||"—")],
      [tr("Depuis","Since"),depuis?VB.quand(depuis,lg()):"—"],
      [tr("Décidé par","Decided by"),decision?(auteur(decision.by,t)||"—")+
        (Object.hasOwn(t.etatsMin,cible)?" · "+esc(t.etatsMin[cible]):""):"—"],
      [tr("Alertes ouvertes","Open alerts"),d.erreurs.includes("alerts")?"?":VB.nb(x.a.length,0,lg())]);
    if (x.w.evidence) {
      infos.push([tr("Mesures","Measurements"),indices(x.w.evidence,t,lg())||"—"]);
    }
    var detail=!o?"":'<div class="dt"><dl>'+infos.map(function(i){
      return '<div><dt>'+i[0]+'</dt><dd>'+i[1]+'</dd></div>';
    }).join("")+'</dl>'+
      x.a.slice(0,12).map(function(a){return '<p>'+esc(window.VigieCauses.sansCause(a.message))+'</p>';}).join("")+
      '<div class="aa"><a class="lb" href="base.html#'+encodeURIComponent(m)+'">'+tr("Ouvrir la fiche","Open details")+'</a>'+
      (op?plus.map(function(a){return action(a,x);}).join("")+action("prevenir",x):"")+'</div></div>';
    if (k==="muet") {
      return '<li class="m-muet" data-verdict="'+esc(x.w.verdict||"")+'"><span class="mi pt nul">'+VR.ico(IC.muet,{taille:18})+
        '</span><div class="qui"><a href="base.html#'+encodeURIComponent(m)+'">'+e+'</a><small>'+esc(x.lieu)+'</small></div>'+
        '<span>'+mesure(x,d)+'</span><div class="bt">'+commandes(x,op)+
        '<button class="chv" type="button" data-op="detail" data-mp="'+e+'" aria-label="'+tr("Détail","Details")+' '+e+
        '" aria-expanded="'+o+'"><span class="ch"></span></button></div>'+confirmation(m)+detail+'</li>';
    }
    return '<li class="m-'+k+'" data-verdict="'+esc(x.w.verdict||"")+'"><div class="lg1"><span class="mi">'+VR.ico(IC[k]||VR.I.alerte,{taille:24})+
      '</span><div class="qui"><a href="base.html#'+encodeURIComponent(m)+'">'+e+'</a><small>'+esc(x.lieu)+'</small></div>'+
      '<div class="mo"><b>'+noms()[k]+'</b><span>'+(nonControle||mesure(x,d))+'</span></div><div class="ef">'+
      VR.point(b.state==="active"?"ok":b.state==="quarantine"?"err":b.state==="validation"?"mut":"warn",etat[b.state]||"?")+
      '<span>'+recepteurs(b)+'</span>'+
      (near.moved_at?'<span>'+tr("Hors de NEAR : antenne déplacée","Out of NEAR: antenna moved")+"</span>":"")+
      '</div><div class="bt">'+commandes(x,op)+'</div>'+
      '<button class="chv" type="button" data-op="detail" data-mp="'+e+'" aria-label="'+tr("Détail","Details")+' '+e+
      '" aria-expanded="'+o+'"><span class="ch"></span></button></div>'+confirmation(m)+detail+'</li>';
  }
  var bornes={move_warn_m:[0.5,500,100],move_crit_m:[1,5000,100],sustain_min:[1,1440,1],correct_after_h:[0.5,720,1]};
  function seuils(d) {
    var r = {}, valeurs={};
    st.champ=null;
    for (var k of Object.keys(bornes)) {
      var b=bornes[k], texte=String(st.saisies[k]??d.config[k]*b[2]).trim().replace(",",".");
      var v=/^\d+(?:\.\d+)?$/.test(texte)?Number(texte):NaN;
      if (!(v>=b[0]&&v<=b[1]) || (k==="sustain_min"&&!Number.isInteger(v))) {
        st.champ=k;
        throw Error(tr("De "+b[0]+" à "+b[1]+".","From "+b[0]+" to "+b[1]+"."));
      }
      valeurs[k]=Number((v/b[2]).toFixed(9));
      if (Object.hasOwn(st.saisies,k)&&valeurs[k]!==d.config[k]) {r[k]=valeurs[k];}
    }
    if (valeurs.move_crit_m<=valeurs.move_warn_m) {
      st.champ="move_crit_m";
      throw Error(tr("Le seuil pour couper doit dépasser celui pour avertir.","The limit to cut must exceed the limit to warn."));
    }
    return r;
  }
  function annonce(zone) {
    if (st.confirmation || st.zone!==zone || !(st.message||st.erreur)) {return "";}
    var erreur=!!st.erreur;
    return '<div class="'+(erreur?"avis":"fait")+'" id="vb-annonce" role="'+(erreur?"alert":"status")+'">'+
      VR.ico(erreur?VR.I.alerte:VR.I.coche,{taille:20})+'<span>'+esc(st.erreur||st.message)+'</span>'+
      (!erreur&&st.undo?bouton(tr("Défaire","Undo"),"undo"):"")+'</div>';
  }
  function regles(d,op) {
    var cfg=d.config||{}, etats=etatRegles(d), t=T[lg()], md=d.regles?.moved_action, born=d.regles?.thresholds||{};
    var complet=!!d.config && Object.keys(etats).length===6, besoin=Object.keys(etats).some(function(k){return !etats[k];});
    var initial=besoin && d.regles.rules.every(function(v){return v.updated_at==null;});
    function ligneR(k,nom,aide,ic) {
      var inc=k==="incertain", base=CODES.includes(k), on=inc?d.incert?.enabled:base?etats[k]:cfg[k];
      var actu=op && (!inc||d.me.role==="admin");
      var attrs=' id="bw-'+k+'" data-op="'+(inc?k:base?"regle":"watch")+'" data-cle="'+k+'"';
      var controle=typeof on!=="boolean"||!actu?interrupteur(on,nom,t):
        '<input type="checkbox" class="interrupteur" role="switch" aria-label="'+esc(nom)+(lg()==="en"?": ":" : ")+(on?t.active:t.coupee)+'" aria-checked="'+on+'"'+attrs+(on?" checked":"")+'>';
      return '<div class="ru m-'+({muette:"res",notify_owner:"val",auto_restore:"bon",incertain:"alt"}[k]||ic)+'"><span class="mi pt'+(on===true?"":" nul")+'">'+VR.ico(IC[ic]||VR.I.alerte,{taille:19})+'</span><span><b>'+
        esc(nom)+'</b><small>'+esc(aide||"")+'</small>'+(inc&&!actu?'<small id="bw-incertain-admin">'+t.incertAdmin+'</small>':"")+
        '</span><label class="sw">'+(typeof on==="boolean"?"<b>"+(on?tr("Allumé","On"):tr("Éteint","Off"))+"</b>":"")+controle+'</label>'+(k==="enabled"?choix:"")+'</div>';
    }
    function champ(k,lib) {
      var val=Number.isFinite(cfg[k])?Number((cfg[k]*bornes[k][2]).toFixed(7)):"";
      return '<label>'+lib+'<input id="bw-'+k+'" data-seuil="'+k+'" inputmode="decimal" value="'+
        esc(d.config?st.saisies[k]??val:"")+'"'+(!op||!d.config?" disabled":"")+'></label>';
    }
    var choix="";
    if (cfg.enabled) {
      var aides=[tr("la base reste en service","the base stays in service"),
        tr("elle diffuse encore, avec un avertissement","it still broadcasts, with a warning"),
        tr("en quarantaine au-delà de ","in quarantine above ")+decal(cfg.move_crit_m,lg())+tr(", dégradée avant",", degraded below")];
      choix='<fieldset class="sui chx"><legend>'+tr("Si l’antenne bouge","If the antenna moves")+'</legend>'+
        ["notify","degrade","cut"].map(function(k,i){
          var label=[tr("Prévenir","Notify"),tr("Dégrader","Degrade"),tr("Couper","Cut")][i];
          return '<label><input type="radio" name="bm-action" data-op="action-'+k+'"'+(md===k?" checked":"")+
            (!op||!md?" disabled":"")+'><span>'+label+'<small>'+aides[i]+'</small></span></label>';
        }).join("")+'</fieldset>';
      if (!md || md==="custom") {choix+='<p class="sui nt">'+(!md?tr("Action inconnue","Unknown action"):
        tr("Réglage particulier. Le hub coupe au-delà du seuil sans dégrader avant.","Custom setting. The hub cuts above the threshold without degrading first."))+'</p>';}
      choix+='<p class="sui nt">'+tr("Dans les trois cas, NEAR ne donne plus une base dont l’antenne a bougé.","In all three cases, NEAR no longer gives a base whose antenna has moved.")+"</p>";
    }
    var ic=d.incert||{};
    return '<section class="p c7" id="bm-regles">'+VR.tete("reglages",tr("Ce que le hub fait seul","What the hub does by itself"))+
      annonce("regles")+(op && (initial||st.reste||!complet)?bouton(st.reste?tr("Réessayer","Retry"):tr("Allumer les règles conseillées","Turn on the recommended rules"),
        "conseil","",complet?"":"disabled","p1")+(cfg.enabled===false?tr(" Allume aussi la surveillance."," Turns monitoring on too."):""):"")+
      '<div class="bm-cols"><div><h3 class="gr">'+tr("Il agit","It acts")+'</h3>'+
      ligneR("muette",tr("Base muette depuis ","Base silent for ")+(born.silent_min??"?")+" min",tr("Dégradée jusqu’à son retour.","Degraded until it returns."),"muet")+
      ligneR("enabled",tr("Surveiller les antennes et les liaisons","Watch antennas and links"),
        cfg.enabled===false?tr("Éteint : plus aucune antenne n’est contrôlée","Off: no antenna is checked any more"):
          tr("Si elle bouge de plus de ","If it moves by more than ")+decal(cfg.move_warn_m,lg())+tr(" pendant "," for ")+(cfg.sustain_min??"—")+" min","dep")+
      ligneR("mobile",tr("Base sur un navire","Base on a ship"),tr("Écartée du VBS et de Ginan.","Excluded from VBS and Ginan."),"mer")+
      '</div><div><h3 class="gr">'+tr("Il signale","It flags in the list")+'</h3>'+ligneR("altitude",noms().alt,tr("Plus de ","More than ")+(born.altitude_m??"—")+tr(" m entre la valeur déclarée et la mesure"," m between declared and measured height"),"alt")+
      ligneR("hors_plaque",tr("Bouge autrement que ses voisines","Moves differently from its neighbours"),tr("Plus de 5 mm par an, sur 120 jours","Over 5 mm per year, over 120 days"),"mvt")+
      ligneR("mer",tr("Base en mer non déclarée","Undeclared base at sea"),tr("Ne peut pas être validée avant votre réponse","Cannot be approved until you reply"),"mer")+
      '<h3 class="gr">'+tr("Il prévient","It notifies")+'</h3>'+ligneR("notify_owner",tr("Alertes au propriétaire","Alerts to the owner"),tr("Envoi automatique des alertes de sa base","Automatically send alerts about their base"),"mail")+
      '</div></div><details class="plus" id="bm-avance"'+(st.avance?" open":"")+'><summary>'+tr("Avancé","Advanced")+'<span>'+tr("seuils, retour, correction de position","limits, return, position correction")+'</span></summary><div class="bm-seuils">'+
      champ("move_warn_m",tr("Avertir (cm)","Warn (cm)"))+champ("move_crit_m",tr("Couper (cm)","Cut (cm)"))+
      champ("sustain_min",tr("Pendant (min)","For (min)"))+champ("correct_after_h",tr("Après (heures)","After (hours)"))+'</div>'+
      annonce("seuils")+(op?bouton(tr("Enregistrer les seuils","Save limits"),"seuils","",d.config?"":"disabled"):"")+
      ligneR("auto_restore",tr("Remettre en service quand la position est de nouveau bonne","Restore when the position is correct again"),tr("Seulement si c’est le hub qui l’avait dégradée","Only if the hub had downgraded it"),"dep")+
      ligneR("auto_correct",tr("Adopter seul la nouvelle position","Automatically adopt the new position"),
        (cfg.correct_after_h??"?")+tr(" h. Sans effet avec Prévenir."," h. No effect with Notify."),"dep")+
      ligneR("incertain",t.incertT,ic.min_share==null?"?":t.incertX(ic.min_solutions,VB.nb(ic.min_share*100,0,lg())),"juge")+
      '</details>'+confirmation("")+'</section>';
  }
  function historique(d) {
    var r=d.regles?(st.historique||d.regles.history||[]):[], t=T[lg()];
    return '<section class="p" id="bm-historique">'+VR.tete("horloge",tr("Derniers changements","Latest changes"))+
      (!d.regles?VR.inconnu(lg(),tr("Historique indisponible.","History unavailable.")):!r.length?tr("Aucun changement.","No changes."):"")+
      '<ul class="hi">'+r.slice(0,st.changements).map(function(e){
        var motif=Object.hasOwn(t.raisons,e.reason)?t.raisons[e.reason]:e.reason?tr("Motif inconnu","Unknown reason"):"";
        var k=({active:"bon",validation:"val",degraded:"res",quarantine:"dep",archived:"autre"})[e.to]||"autre";
        var nature={moved:IC.dep,silent:IC.muet,restored:VR.I.coche,corrected:IC.cible,archive:IC.quar};
        var par=e.by==="operator"?tr("par l’équipe","by the team"):["watch","regles","hub"].includes(e.by)?tr("par le hub","by the hub"):auteur(e.by,t);
        return '<li class="m-'+esc(k)+'"><span style="color:var(--n)">'+VR.ico((Object.hasOwn(nature,e.reason)?nature[e.reason]:IC[k])||VR.I.base,{taille:19})+'</span><span><b>'+
          esc(e.mountpoint)+'</b> '+esc((t.etatsMin[e.from]?t.etatsMin[e.from]+" → ":"")+(t.etatsMin[e.to]||tr("État inconnu","Unknown state")))+(motif?" · "+esc(motif):"")+
          "</span><small>"+par+" · "+VB.quand(e.at,lg())+"</small></li>";
      }).join("")+'</ul>'+(r.length>st.changements||(st.historique?st.suite:d.regles?.history_next)?
        '<div class="pied">'+bouton(tr("Afficher la suite","Show more"),"suite-h")+'</div>':"")+'</section>';
  }
  function ensemble(d,op) {
    var t=T[lg()], stats=d.compte, stations=(d.reseau?.stations||[]).slice();
    stations.sort(function(a,b){return Number(a.verdict==="stable")-Number(b.verdict==="stable");});
    var deplacees=stations.filter(function(n){return n.verdict==="moved";}).length;
    var verifiees=stations.length && stations.every(function(n){return n.verdict==="stable";});
    var verdict=!d.reseau?tr("inconnu","unknown"):deplacees===1?tr("1 base a bougé","1 base moved"):deplacees?VB.nb(deplacees,0,lg())+tr(" bases ont bougé"," bases moved"):
      verifiees?tr("aucune base n’a bougé","no base moved"):tr("non contrôlées","not checked");
    var visibles=stations.filter(function(n,i){return i<12 || n.verdict!=="stable";});
    var total=stats?Object.entries(stats).reduce(function(n,p){return p[0]==="archived"?n:n+p[1];},0):null;
    var effectifs=Array.from(d.lignes.values());
    var mer=effectifs.filter(function(x){return x.b.state==="validation" && (x.f.mer || x.sit==="offshore");}).length;
    var muettes=effectifs.filter(function(x){return x.b.state==="degraded" && (x.f.muette || x.w.verdict==="silent");}).length;
    function pl(n) {return Number.isFinite(n)&&n<2?"":"s";}
    var nomsEtat={active:tr("en service","in service"),validation:tr("à valider","to validate"),degraded:tr("dégradée"+pl(stats?.degraded),"degraded"),
      quarantine:tr("en quarantaine","quarantined"),archived:tr("archivée"+pl(stats?.archived)+", hors du total","archived, excluded from total")};
    var ordre=Object.keys(nomsEtat);
    return '<section class="p" id="bm-ensemble">'+VR.tete("base",tr("Toutes les bases","All bases"),total===null?"?":VB.nb(total,0,lg()))+
      '<div class="rep" aria-hidden="true">'+ordre.map(function(k){
        var n=stats?.[k];
        return k!=="archived"&&n>0?'<i class="'+k+'" style="flex:'+n+'"></i>':"";
      }).join("")+'</div><ul class="rl">'+ordre.map(function(k){
        var n=stats?VB.nb(stats[k]||0,0,lg()):"?";
        var precision=k==="validation"?tr(" en mer"," at sea"):k==="degraded"?tr(" muette"+pl(muettes)," silent"):"";
        return '<li><i class="'+k+'"></i><a href="bases.html"><b>'+n+'</b> '+nomsEtat[k]+"</a>"+
          (precision?"<small>"+tr("dont ","including ")+(d.erreurs.length?"?":VB.nb(k==="validation"?mer:muettes,0,lg()))+precision+"</small>":"")+"</li>";
      }).join("")+"</ul>"+
      '<details class="plus" id="bm-reseau"'+(st.voisines?" open":"")+'><summary>'+tr("Contrôle entre voisines","Check between neighbours")+'<span>'+
      verdict+'</span></summary><p class="nt">'+tr("Les liaisons RTK entre les bases permettent de repérer celle qui a bougé.",
        "RTK links between bases help identify which one moved.")+
      (Number.isFinite(d.reseau?.window_min)?tr(" Fenêtre de "," Window of ")+VB.nb(d.reseau.window_min,0,lg())+" min.":"")+'</p><ul class="vo">'+
      visibles.map(function(n){
        var x=d.lignes.get(n.mountpoint), etat=Object.hasOwn(t.netVerdicts,n.verdict)?t.netVerdicts[n.verdict]:tr("non contrôlée","not checked");
        return '<li data-station><span><b>'+esc(n.mountpoint)+'</b> '+etat+'<small>'+
          tr("est ","east ")+decal(n.de,lg())+tr(" · nord "," · north ")+decal(n.dn,lg())+tr(" · haut "," · up ")+decal(n.du,lg())+
          " · "+(Number.isInteger(n.n_links)?VB.nb(n.n_links,0,lg()):"—")+(n.n_links===1?tr(" liaison"," link"):tr(" liaisons"," links"))+'</small></span>'+
          (op&&x&&n.identifiable&&n.verdict!=="stable"?action("adopter",x):"")+'</li>';
      }).join("")+'</ul>'+(stations.length>visibles.length?'<p>'+tr("et ","and ")+VB.nb(stations.length-visibles.length,0,lg())+
        tr(" autres stables"," other stable bases")+"</p>":"")+
      (st.origine?.reseau?confirmation(st.confirmation?.mp,true):"")+
      (op&&stations.some(function(n){return n.identifiable;})?bouton(tr("Aligner toutes les positions sur ce calcul","Align all positions to this calculation"),"aligner"):"")+
      incertaines(t,d,lg())+'</details></section>';
  }
  function contenu(l,d) {
    var t=T[l],op=operateur(d.me);
    if (CTX.d && (CTX.d.me?.role!==d.me?.role || CTX.d.me?.id!==d.me?.id)) {
      st.reprises.clear();st.confirmation=null;st.message="";st.erreur="";st.zone=null;st.champ=null;st.undo=null;st.reste=null;st.historique=null;st.saisies={};
    }
    CTX.d=d;VB.reg();
    if (d.reserve) {return VB.ph(t.titre,t.phrase,"")+'<section class="p">'+VB.vide("eteint",t.reserveT,t.reserveX,VB.actionVide("bases.html","antenna",t.reserveLien))+"</section>";}
    var h=VR.ph(t.titre,t.phrase)+'<div class="g bm">';
    if(!op) {h+='<p class="nt c12">'+tr("Lecture seule","Read only")+'</p>';}
    var tous=Array.from(d.lignes.values()),sils=[], actifs=[], compte={}, part=d.erreurs.length>0;
    tous.forEach(function(x){
      if (x.k==="muet") {sils.push(x);} else if(x.k!=="ok"){actifs.push(x);compte[x.k]=(compte[x.k]||0)+1;}
    });
    if(part) {
      var lectures={"bases":tr("Les bases","Bases"),"bases-extras":tr("Les fiches","Details"),"alerts":tr("Les alertes","Alerts"),
        "watch":tr("La surveillance","Monitoring"),"watch/bases":tr("La surveillance des bases","Base monitoring"),
        "moderation/base-rules":tr("Les règles","Rules"),"watch/uncertainty":tr("Les incertitudes","Uncertainty"),
        "network":tr("Le contrôle entre voisines","Check between neighbours"),"overview":tr("Le bilan","Overview"),
        "bases-settings":tr("Les réglages des bases","Base settings")};
      h+='<p class="avis c12" role="alert">'+VR.ico(VR.I.alerte,{taille:22})+'<span><b>'+tr("Lecture incomplète","Incomplete reading")+
        '</b> · '+d.erreurs.map(function(v){return lectures[v];}).join(", ")+". "+
        tr("Des bases à traiter peuvent manquer dans cette liste.","Some bases needing attention may be missing.")+
        tr(" Dernière lecture complète à "," Last complete reading at ")+(st.derniere||"—")+'</span>'+
        bouton(tr("Réessayer","Retry"),"relire")+"</p>";
    }
    var near=d.alertes.find(function(a){return a.key==="near:antennes";});
    if (near) {h+='<div class="c12" role="alert">'+esc(near.message)+'</div>';}
    // Mode démonstration : les bases fictives des autres pages n’arrivent pas ici ; ne pas dire « aucune base ».
    if(!tous.length&&!part&&Vigie.demo()) {h+='<section class="p c12">'+VB.vide("vide",tr("Rien à modérer en mode démonstration","Nothing to moderate in demo mode"),
      tr("Les bases montrées ailleurs sont fictives : elles n’ont ni statut à changer ni règle. La première vraie base paraîtra ici.","The bases shown elsewhere are made up: they have no status to change and no rule. The first real base will show here."))+"</section>";}
    else if(!tous.length&&!part) {h+='<section class="p c12 neuf">'+VR.ico(VR.I.plus,{taille:56})+'<h2>'+tr("Aucune base pour l’instant","No bases yet")+'</h2><p>'+
      tr("Votre première base apparaîtra ici, à valider. Elle diffuse déjà en attendant.","Your first base will appear here for approval. It already broadcasts while it waits.")+'</p><a class="gros" href="acces-stations.html">'+tr("Relier une base","Connect a base")+"</a></section>";}
    else {
      var n=matchMedia("(max-width:640px)").matches?5:tous.length>200?8:12;
      var liste=(st.recherche.trim()?tous:actifs).filter(function(x){
        return (!st.filtre||st.filtre===x.k)&&(!st.pays||st.pays===x.pays)&&(!st.situation||st.situation===x.sit)&&
          (x.mp+" "+x.lieu).toLowerCase().includes(st.recherche.trim().toLowerCase());
      }).sort(function(a,b){return ordre.indexOf(a.k)-ordre.indexOf(b.k)||Number(a.b.state==="quarantine")-Number(b.b.state==="quarantine")||a.mp.localeCompare(b.mp);});
      var besoins={dep:"watch/bases",res:"watch/bases",mer:"moderation/base-rules",alt:"moderation/base-rules",
        mvt:"moderation/base-rules",quar:"bases",val:"bases",autre:"alerts"};
      function manque(k) {return d.erreurs.includes(besoins[k]) || d.erreurs.includes("bases");}
      function puce(k,nom,nb) {
        return '<button type="button" class="m-'+k+'" data-op="filtre-'+k+'" aria-pressed="'+(st.filtre===k)+'">'+
          (k?VR.ico(IC[k]||VR.I.alerte,{taille:18}):"")+nom+' <b'+(nb==="?"?' aria-label="'+tr("inconnu","unknown")+'"':"")+'>'+nb+'</b></button>';
      }
      function select(champ,k,label) {
        return '<label>'+label+'<select id="bm-'+champ+'"><option value="">—</option>'+
          Array.from(new Set(tous.map(function(x){return x[k];}))).filter(Boolean).sort().map(function(v){
            return '<option value="'+esc(v)+'"'+(v===st[champ]?" selected":"")+'>'+esc(k==="sit"?t.situations[v]||t.regleInconnue:v)+'</option>';}).join("")+'</select></label>';
      }
      h+='<section class="p c12 mdt-liste"><div class="cap"><h2>'+(part?tr("Au moins ","At least "):"")+(actifs.length===0&&!part?tr("Aucune base à traiter","No bases to handle"):
          actifs.length===1?tr("1 base à traiter","1 base to handle"):VB.nb(actifs.length,0,lg())+tr(" bases à traiter"," bases to handle"))+
        '</h2>'+(actifs.length>1?'<span>'+tr("la plus urgente en premier","most urgent first")+"</span>":"")+'</div>'+annonce("liste")+'<div class="pmot">'+puce("",tr("Toutes","All"),actifs.length+(part?"+":""))+ordre.filter(function(k){return compte[k]||manque(k);}).map(function(k){
          return puce(k,noms()[k],manque(k)?"?":compte[k]);}).join("")+'</div><div class="outils">'+
        '<label>'+tr("Chercher une base, même sans problème","Find a base, even without a problem")+'<input type="search" id="bm-recherche" placeholder="'+tr("Nom ou lieu","Name or place")+'" value="'+esc(st.recherche)+'"></label>'+
        (tous.length>200?"":'<details class="bm-filtres"'+(st.pays||st.situation?" open":"")+'><summary>'+tr("Zone et situation","Region and setting")+"</summary>")+
        select("pays","pays",tr("Zone","Region"))+select("situation","sit","Situation")+(tous.length>200?"":"</details>")+'</div>';
      if (!liste.length) {
        var filtre=st.recherche.trim()||st.filtre||st.pays||st.situation;
        h+=filtre?'<p>'+tr("Aucune base ne correspond.","No base matches.")+'</p>':
          !actifs.length&&!part&&d.config?.enabled?'<div class="fini">'+VR.ico(VR.I.coche,{taille:24})+
          tr("Rien à traiter. Dernière lecture à ","Nothing to handle. Last reading at ")+st.derniere+'</div>':
          '<p>'+tr("Rien à traiter parmi ce qui est contrôlé.","Nothing to handle among what is checked.")+'</p>';
      }
      h+='<ul class="at">'+liste.slice(0,n+st.page).map(function(x){return ligne(x,d,op);}).join("")+'</ul>'+
        (liste.length>n+st.page?'<div class="pied"><span>'+VB.nb(n+st.page,0,lg())+tr(" sur "," of ")+VB.nb(liste.length,0,lg())+
          '</span>'+bouton(tr("Afficher la suite","Show more"),"suite")+'</div>':"")+
        (d.courriel===false&&op?'<p class="nt cou">'+VR.ico(IC.mail,{taille:19})+
          '<span>'+tr("Courriel au propriétaire indisponible.","Owner email unavailable.")+' <a href="systeme-donnees.html">'+
          tr("L’allumer dans Système","Turn it on in System")+'</a></span></p>':"")+'</section>';
      sils=sils.filter(function(x){return (!st.situation||x.sit===st.situation)&&(!st.pays||x.pays===st.pays);});
      sils.sort(function(a,b){return (b.depuis||0)-(a.depuis||0);});
      if(!st.recherche.trim()&&(sils.length||part)) {h+='<section class="p c12">'+VR.tete("horloge",part?tr("Bases muettes","Silent bases"):sils.length===1?tr("1 base muette","1 silent base"):sils.length+tr(" bases muettes"," silent bases"),
        part?tr("total inconnu","unknown total"):sils.filter(function(x){return x.depuis>2592000;}).length+tr(" depuis plus de 30 j"," for more than 30 days"))+
        (part?VR.inconnu(lg(),tr("La liste peut être incomplète.","The list may be incomplete.")):"")+
        '<p class="nt">'+(sils.some(function(x){return x.f.muette;})?
          tr("Rien à faire pour les bases que le hub a passées en « dégradée ». ","No action needed for bases downgraded by the hub. "):"")+
        tr("Une base silencieuse peut revenir seule. Après 30 jours, vous pouvez l’archiver.","A silent base may come back on its own. After 30 days you can archive it.")+'</p><ul class="at mut3">'+sils.slice(0,st.sil).map(function(x){return ligne(x,d,op);}).join("")+'</ul>'+
        (sils.length?'<div class="pied"><span>'+tr("Les plus anciennes d’abord","Oldest first")+" · "+
          VB.nb(Math.min(sils.length,st.sil),0,lg())+tr(" sur "," of ")+(part?"?":VB.nb(sils.length,0,lg()))+'</span>'+
          (sils.length>st.sil?bouton(tr("Afficher la suite","Show more"),"suite-s"):"")+'</div>':"")+'</section>';}
    }
    return h+regles(d,op)+'<div class="c5 dr">'+historique(d)+(tous.length?ensemble(d,op):"")+"</div></div>";
  }
  function confirmation(mp,reseau) {
    var p=st.confirmation;
    if (!p || !!st.origine?.reseau!==!!reseau || p.mp!==mp) {return "";}
    var lignes=p.texte, question=lignes.indexOf("?")+1;
    return '<div class="ap" role="group" aria-labelledby="bm-question"><h3 tabindex="-1" id="bm-question">'+VR.ico(IC.oeil,{taille:22})+esc(lignes.slice(0,question))+
      '</h3>'+(p.faits?'<ul class="faits">'+p.faits.split(" · ").map(function(f,i){
        return '<li'+(!i&&p.impact?' class="mal"':"")+'>'+esc(f).replace(/\d+(?:[\u00a0\u202f.,]\d+)*/g,"<b>$&</b>")+"</li>";
      }).join("")+"</ul>":"")+'<p class="nt">'+esc(lignes.slice(question))+'</p>'+
      (p.a==="prevenir"?'<label>Message<textarea id="bm-message">'+esc(p.mail)+'</textarea></label>':"")+
      (st.erreur?'<p role="alert">'+esc(st.erreur)+'</p>':"")+
      '<div class="act">'+bouton(tr("Annuler","Cancel"),"annuler")+bouton(p.ok,"oui","",st.attente?"disabled":"",["refuser","archiver","quarantaine","action-cut","aligner","arret","adopter","mobile","auto_correct"].includes(p.a)||p.a==="incertain"&&!p.corps.enabled?"p1 dg":"p1")+'</div></div>';
  }
  function proposer(a,x,cle,corps) {
    var t=T[lg()], mp=x?.mp||"", d=CTX.d, cfg=d.config||{}, texte=questions[a]||[], n=x?.n;
    var p={mp:mp,a:a,cle:cle,corps:corps,texte:texte[lg()==="en"?1:0]||"",ok:texte[lg()==="en"?3:2]||tr("Confirmer","Confirm")};
    if (x) {
      p.alertes=x.acquitter.map(function(v){return v.id;});
      p.impact=x.b.state!=="quarantine" && x.b.clients_now>0;
      p.faits=recepteurs(x.b);
      if (a==="adopter") {
        // Écart montré, renvoyé avec la demande : le hub refuse s'il a changé.
        p.ecart=n&&{expected_de:n.de,expected_dn:n.dn,expected_du:n.du};
        p.faits+=" · "+tr("à plat ","horizontal ")+(Number.isFinite(n?.de)&&Number.isFinite(n?.dn)?decal(Math.hypot(n.de,n.dn),lg()):"?")+
          tr(" · hauteur "," · height ")+(Number.isFinite(n?.du)?decal(Math.abs(n.du),lg()):"?");
      }
      if (a==="remettre") {
        if (x.w.verdict==="moved") {p.texte+=" "+tr(...questions.encore);}
        if (x.b.near?.moved_at) {p.texte+=" "+tr(...questions.near);}
      }
      if (a==="prevenir") {
        p.texte=p.texte.replace(/\bC\b/,function(){return proprietaire(x);});
        p.mail=mp+" · "+noms()[x.k]+" · "+raison(x.w,lg());
      }
      if (a==="degrader") {p.texte+=x.b.near?.moved_at?tr(" NEAR ne la donne plus, car son antenne a bougé."," NEAR no longer gives it because its antenna has moved."):
        !x.b.near?tr(" NEAR peut encore la donner."," NEAR may still give it."):"";}
      if (a==="valider") {p.faits+=" · Score "+(x.b.health_score??"?")+" / 100";}
      if (a==="refuser") {p.texte+=" "+tr(...questions.archiver).split("?")[1];}
      if (a==="retour"&&x.b.state==="quarantine") {p.texte+=tr(" Elle diffuse de nouveau."," It broadcasts again.");}
    }
    if(a==="incertain") {
      p.texte=t.incertConfT(d.incert.enabled)+" "+t.incertConfX(d.incert.enabled);
      p.ok=d.incert.enabled?t.couper:t.incertActiver;
    }
    if(a==="regle"&&!p.texte) {p.texte=tr("Changer cette règle ? ","Change this rule? ")+cle;}
    p.texte=p.texte.replace(/\bX\b/g,function(){return mp;}).replace(/\bN\b/g,String(a==="auto_correct"?cfg.correct_after_h:Math.round(cfg.move_crit_m*10000)/100));
    st.confirmation=p;st.erreur="";st.message="";rendre();
    CTX.main.querySelector("#bm-question")?.focus();
  }
  async function executer(p) {
    if (st.attente || !operateur(CTX.d.me)) {return;}
    st.attente=true;st.erreur="";st.message="";
    var api=CTX.outils.api, mp=p.mp, a=p.a, x=CTX.d.lignes.get(mp), racine="/api/v1/bases/"+encodeURIComponent(mp);
    var depart=x?.b.state, cible=actionsEtat[a], annulation=st.undo;
    var dit=tr("Enregistré.","Saved.");
    function envoyer(route,methode,corps) {return api("/api/v1/"+route,{methode:methode,corps:corps});}
    function regle(k,on){return envoyer("moderation/base-rules/"+k,"PUT",{enabled:on});}
    function choix(mode){return envoyer("moderation/moved-action","PUT",{action:mode});}
    try {
      if (a==="undo") {cible=annulation.etat;}
      if (a==="remettre") {
        var evenement=await api(racine+"/events?limit=1");
        cible=evenement.resume_state||"active";
        if (cible==="validation") {
          x.reprise=cible;st.reprises.set(mp,cible);
          proposer("retour",x);
          st.confirmation.texte+=" "+tr(...questions.jamais);
          rendre();return;
        }
      }
      if (cible) {
        if (cible==="archived") {await api(racine,{methode:"DELETE"});}
        else {await api(racine+"/state",{methode:"POST",corps:{state:cible}});}
        dit=mp+tr(" : enregistré, ",": saved, ")+(T[lg()].etatsMin[cible]||cible)+".";
      } else if (a==="fixe"||a==="navire") {
        await api(racine+"/situation",{methode:"PUT",corps:{situation:a==="fixe"?"offshore":"mobile"}});
      } else if (a==="prevenir") {
        var msg=p.mail.trim();
        if (!msg || new TextEncoder().encode(msg).length>2000) {throw Error(tr("Message de 1 à 2 000 octets.","Message of 1 to 2,000 bytes."));}
        var reponse=await api(racine+"/notify-owner",{methode:"POST",corps:{message:msg}});
        if (reponse.status!=="sent") {throw Error(tr("Le courriel n’est pas parti.","The email was not sent."));}
        dit=tr("Courriel envoyé.","Email sent.");
      } else if (a==="vu") {
        for (var al of p.alertes) {await envoyer("alerts/"+encodeURIComponent(al)+"/ack","POST");}
      } else if (a==="mouvement") {
        await envoyer("moderation/bases/"+encodeURIComponent(mp)+"/motion-seen","POST");
      } else if (a==="aligner"||a==="adopter") {
        if (mp&&!(p.ecart&&Object.values(p.ecart).every(Number.isFinite))) {throw Error(tr("Écart inconnu : rien n’est changé.","Unknown offset: nothing is changed."));}
        var rep=await envoyer("network/adopt","POST",mp?Object.assign({mountpoints:[mp]},p.ecart):{});
        var refus=(rep.refused||[]).map(function(v){return v.mountpoint||v;}).join(", ");
        if (!rep.adopted) {throw Error(tr("Aucune position changée. Le calcul date de plus de 10 minutes ou ne sait pas placer cette base.",
          "No position changed. The calculation is over 10 minutes old or cannot place this base.")+" "+refus);}
        dit+=tr(" Positions adoptées "," Positions adopted ")+rep.adopted+(refus?tr(" · Référence au repère au sol : "," · Ground marker reference: ")+refus:"");
      } else if (a==="conseil") {
        var faits=[];
        while(st.reste.length) {
          var k=st.reste[0];
          if (k==="deplacee") {await choix("degrade");}
          else if (k==="enabled") {await envoyer("watch","PATCH",{enabled:true});}
          else {await regle(k,true);}
          faits.push(st.reste.shift());
        }
        st.reste=null;
      } else if (a==="incertain") {
        var v=await envoyer("watch/uncertainty","PUT",p.corps);
        dit=T[lg()].incertOk(v.enabled);
      } else if (a==="regle"||a==="mobile") {await regle(p.cle,p.corps.enabled);}
      else if (a.startsWith("action-")) {await choix(a.slice(7));}
      else if (["seuils","watch","auto_correct","arret"].includes(a)) {
        await envoyer("watch","PATCH",p.corps);
        if (a==="seuils") {st.saisies={};}
      } else {throw Error(tr("Action indisponible","Action unavailable"));}
      st.undo=(a==="degrader"||a==="quarantaine"&&!(depart==="degraded"&&x.f.muette))?{mp:mp,etat:depart}:null;
      st.message=dit;st.confirmation=null;st.historique=null;st.changements=6;
      CTX.outils.rafraichir();
    } catch(e) {
      st.erreur=e.statut?VB.refus(e,lg()):e.message;
      if (a==="conseil") {
        st.erreur+=tr(" · Allumées "," · Enabled ")+faits.join(", ");
        st.confirmation=null;CTX.outils.rafraichir();
      }
      // Le refus reste dit dans la question ; la page relue montrera le nouvel écart à la prochaine demande.
      else if (a==="adopter"&&e.statut===409) {CTX.outils.rafraichir();}
      st.attente=false;rendre();
      // Le bouton validé vient de disparaître du DOM. Échap doit rester utilisable après un refus.
      if (st.confirmation) { CTX.main.querySelector("#bm-question")?.focus(); }
    } finally {st.attente=false;}
  }
  function brancher(main,d,outils) {
    CTX.main=main;CTX.outils=outils;
    if (d.reserve) {st.confirmation=null;return;}
    VR.brancherReessayer(main,outils);
    var q=main.querySelector("#bm-recherche");
    if (st.champ && st.erreur && !st.confirmation) {
      var champ=main.querySelector("#bw-"+st.champ);
      if (champ) {champ.setAttribute("aria-invalid","true");champ.setAttribute("aria-describedby","vb-annonce");champ.focus();}
    }
    if (st.confirmation && st.confirmation.mp && !main.querySelector("#bm-question")) {
      main.querySelector(".bm")?.insertAdjacentHTML("afterbegin",confirmation(st.confirmation.mp));
    }
    if (q) {q.oninput=function(){
      var pos=q.selectionStart;st.recherche=q.value;st.filtre="";st.page=0;rendre();
      var el=main.querySelector("#bm-recherche");el.focus();el.setSelectionRange(pos,pos);
    };}
    ["pays","situation"].forEach(function(k){
      var el=main.querySelector("#bm-"+k);
      if(el){el.onchange=function(){st[k]=el.value;st.page=0;rendre();};}
    });
    [["avance","avance"],["reseau","voisines"]].forEach(function(entree){
      var el=main.querySelector("#bm-"+entree[0]);
      if(el){el.ontoggle=function(){st[entree[1]]=el.open;};}
    });
    main.querySelectorAll("[data-seuil]").forEach(function(el){el.oninput=function(){st.saisies[el.dataset.seuil]=el.value;};});
    var mail=main.querySelector("#bm-message");
    if (mail) {mail.oninput=function(){st.confirmation.mail=mail.value;};}
    function annuler(){
      var act=st.origine;
      if(st.confirmation?.a==="conseil"){st.reste=null;}
      st.confirmation=null;st.erreur="";rendre();
      Array.from(main.querySelectorAll("[data-op]")).find(function(b){
        return b.dataset.op===act?.op && b.dataset.mp===act.mp && b.dataset.cle===act.cle && !!b.closest("#bm-reseau")===act.reseau;
      })?.focus();
    }
    main.onkeydown=function(e){
      if(e.key==="Escape"&&st.confirmation&&!st.attente){e.preventDefault();annuler();}
    };
    main.querySelectorAll("[data-op]").forEach(function(el){
      if(el.type==="checkbox"){el.onkeydown=function(e){if(e.key==="Enter"){e.preventDefault();el.click();}};}
      el.onclick=async function(e){
        var a=el.dataset.op, mp=el.dataset.mp||"", k=el.dataset.cle, x=d.lignes.get(mp);
        if (el.type==="checkbox" || el.type==="radio") {e.preventDefault();}
        if(st.attente) {return;}
        try {
          if (a==="annuler") {annuler();return;}
          if (a==="oui" && st.confirmation) {
            el.disabled=true;
            try {await executer(st.confirmation);} finally {el.disabled=false;}
            return;
          }
          if(st.confirmation){main.querySelector("#bm-question")?.focus();return;}
          st.origine={op:a,mp:el.dataset.mp,cle:k,reseau:!!el.closest("#bm-reseau")};
          if (!a.startsWith("filtre-") && !["detail","relire","suite","suite-s","suite-h"].includes(a)) {
            st.zone=a==="seuils"?"seuils":el.closest("#bm-regles")?"regles":"liste";
            st.champ=null;
          }
          if (a==="detail") {
            if (st.ouverts.has(mp)) {st.ouverts.delete(mp);}
            else {
              if (x.b.state==="quarantine") {x.reprise=(await outils.api("/api/v1/bases/"+encodeURIComponent(mp)+"/events?limit=1")).resume_state;st.reprises.set(mp,x.reprise);}
              st.ouverts.add(mp);
            }
          } else if (a==="relire") {outils.rafraichir();return;}
          else if (a.startsWith("filtre-")) {st.filtre=a.slice(7);st.page=0;}
          else if (a==="suite") {st.page+=matchMedia("(max-width:640px)").matches?5:d.lignes.size>200?8:12;}
          else if (a==="suite-s") {st.sil+=12;}
          else if (a==="suite-h") {
            var liste=st.historique||d.regles.history, suite=st.historique?st.suite:d.regles.history_next;
            if (st.changements>=liste.length&&suite) {
              var r=await outils.api("/api/v1/moderation/base-rules/history?before="+encodeURIComponent(suite));
              st.historique=liste.concat(r.items);st.suite=r.next;
            }
            st.changements+=6;
          } else if (operateur(d.me)) {
            var corps;
            if(a==="undo"){await executer({a:a,mp:st.undo.mp});return;}
            if(a==="regle"||a==="watch") {
              var on=!(a==="regle"?etatRegles(d):d.config)[k];
              corps=a==="regle"?{enabled:on}:{[k]:on};
              if(k==="enabled"&&!on){a="arret";}
              else if(k==="mobile"&&!on){a="mobile";}
              else if(k==="auto_correct"&&on){a="auto_correct";}
              else {await executer({a:a,cle:k,corps:corps,mp:""});return;}
            } else if (a==="incertain") {corps={enabled:!d.incert.enabled};}
            else if (a==="action-notify"||a==="action-degrade") {await executer({a:a,mp:""});return;}
            else if (a==="seuils") {
              corps=seuils(d);
              if (!Object.keys(corps).length) {st.erreur="";st.message=tr("Rien à enregistrer.","Nothing to save.");rendre();return;}
            } else if (a==="conseil") {
              if (!st.reste) {
                st.reste=["muette","mobile","altitude","hors_plaque","mer"].filter(function(z){return !etatRegles(d)[z];}).concat("deplacee");
                if (!d.config.enabled) {st.reste.push("enabled");}
              }
              if (!d.config.auto_quarantine) {await executer({a:a,mp:""});return;}
            }
            proposer(a,x,k,corps);return;
          }
          rendre();
        } catch(err) {
          if (!st.champ) {st.zone=el.closest("#bm-regles")?"regles":"liste";}
          st.erreur=err.statut?VB.refus(err,lg()):err.message;rendre();}
      };
    });
  }
  Vigie.page({
    attente: function(l) { return '<h1>'+T[l].titre+'</h1><p>'+(l==="en"?"Loading bases…":"Chargement des bases…")+'</p>'; },
    onglet: "bases.html", sous: "bases-moderation.html", titre: { fr: "Modération des bases", en: "Base moderation" }, intervalle: 30000,
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
