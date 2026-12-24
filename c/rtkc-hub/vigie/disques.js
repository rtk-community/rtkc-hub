// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Déplacement SSD » : données du hub :
//   GET /api/v1/host?detail=c (avec « transport », propre au hub C ; relevé de l'agent de la machine : disques, type, santé SMART, volumes, place
//   des données du hub), POST /api/v1/host/storage {command: status | preview | apply} (contrôleur
//   de stockage : données déplaçables, SSD de destination, plan, application confirmée).
// Rien n'est inventé : une valeur absente du relevé est écrite « inconnue ».
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var T = {
    fr: {
      titre: "Disques et déplacement des données", desc: "Les disques de la machine du hub et leur santé. Les données importantes ne devraient pas rester sur une carte SD : on peut les déplacer vers un SSD.",
      disques: "Disques", disque: "Disque", usage: "Usage", rempli: "Rempli", sante: "Santé (SMART)", remarque: "Remarque",
      genre: { SD: "Carte SD", SSD: "SSD", HDD: "Disque dur", unknown: "Disque" }, nvme: " (NVMe)", usb: " · USB",
      donnees: { local_database_volume: "base de données du hub", archives: "enregistrements" }, et: " et ", systeme: "système seulement", typeInc: "type inconnu", inconnu: "inconnu", inconnue: "inconnue",
      smart: { passed: "bonne", warning: "à surveiller", failed: "défaut" }, santeDe: function (t) { return "santé " + t; },
      critique: "plein à 95 % ou plus", alerte: "plus de 90 % : à libérer", seuils: "alerte à 90 %, critique à 95 %", pasSsd: "pas un SSD confirmé",
      sdSsd: "données sur carte SD alors qu’un SSD est disponible",
      sansReleve: "Les disques n’ont pas pu être relevés sur la machine. La valeur n’est pas zéro : elle n’est pas connue.",
      disquesVide: "Chaque disque et sa santé apparaîtront ici au prochain relevé de l’agent de la machine.",
      deplacer: "Déplacer les données vers un autre disque",
      phrase: function (ds, tg) { return "Données déplaçables : " + ds + ". " + (tg ? "Destination possible : " + tg + "." : "Aucun SSD de destination trouvé."); },
      indispo: "Le contrôleur de stockage n’est pas disponible sur cette machine, ou une vérification est nécessaire : aucun déplacement possible pour l’instant.",
      pasSsdT: function (d) { return "Le disque de " + d + " n’est pas un SSD confirmé"; }, pasSsdX: "Il convient pour les archives, pas pour la base de données.",
      quoi: "Données à déplacer", vers: "Disque de destination", libre: function (o) { return o + " libres"; },
      preparer: "Préparer le déplacement", preparerDe: { archives: "Préparer le déplacement des archives", local_database_volume: "Préparer le déplacement de la base de données" }, confirmerQ: "Déplacer ces données ?",
      confirmerTxt: function (f, o) { return f + " fichier(s), " + o + ". Les écritures sont arrêtées pendant l’opération ; une copie vérifiée précède la bascule et l’original est gardé."; },
      deplacerB: "Déplacer", fait: "Déplacement vérifié ; l’original est gardé.", incertain: "Résultat incertain : consultez l’état sans relancer.", refuse: "Préparation refusée ou contrôleur indisponible."
    },
    en: {
      titre: "Disks and data relocation", desc: "The hub machine's disks and their health. Important data should not stay on an SD card: it can be moved to an SSD.",
      disques: "Disks", disque: "Disk", usage: "Use", rempli: "Full", sante: "Health (SMART)", remarque: "Note",
      genre: { SD: "SD card", SSD: "SSD", HDD: "Hard disk", unknown: "Disk" }, nvme: " (NVMe)", usb: " · USB",
      donnees: { local_database_volume: "hub database", archives: "recordings" }, et: " and ", systeme: "system only", typeInc: "unknown type", inconnu: "unknown", inconnue: "unknown",
      smart: { passed: "good", warning: "to watch", failed: "failure" }, santeDe: function (t) { return "health " + t; },
      critique: "95 % full or more", alerte: "over 90 %: free some space", seuils: "warning at 90 %, critical at 95 %", pasSsd: "not a confirmed SSD",
      sdSsd: "data on an SD card although an SSD is available",
      sansReleve: "Disks could not be read on the machine. The value is not zero: it is unknown.",
      disquesVide: "Each disk and its health will appear here at the next machine agent report.",
      deplacer: "Move data to another disk",
      phrase: function (ds, tg) { return "Data that can be moved: " + ds + ". " + (tg ? "Possible destination: " + tg + "." : "No destination SSD found."); },
      indispo: "The storage controller is not available on this machine, or a check is needed: no move possible for now.",
      pasSsdT: function (d) { return "The " + d + " disk is not a confirmed SSD"; }, pasSsdX: "Fine for archives, not for the database.",
      quoi: "Data to move", vers: "Destination disk", libre: function (o) { return o + " free"; },
      preparer: "Prepare the move", preparerDe: { archives: "Prepare moving the archives", local_database_volume: "Prepare moving the database" }, confirmerQ: "Move this data?",
      confirmerTxt: function (f, o) { return f + " file(s), " + o + ". Writes stop during the operation; a verified copy comes before the switch and the original is kept."; },
      deplacerB: "Move", fait: "Move verified; the original is kept.", incertain: "Uncertain result: check the state without retrying.", refuse: "Preparation refused or controller unavailable."
    }
  };
  function admin(d) { return d.me && d.me.role === "admin"; }
  function nomDisque(k, x, lg) {
    return (x.genre[k.kind] || x.genre.unknown) + (k.size_bytes ? " " + S.octets(k.size_bytes, lg) : "") + (k.kind === "SSD" && (k.transport === "nvme" || /nvme/.test(k.device || "")) ? x.nvme : "") +
      (k.transport === "usb" ? x.usb : ""); // transport : relevé par l'agent du hub C (sysfs)
  }

  function contenu(lg, d) {
    var x = T[lg], esc = Vigie.esc, h = d.host || {}, sto = h.last && h.last.data && h.last.data.storage;
    S.debut();
    var tel = telephone();
    var disks = (sto && sto.available && sto.disks) || [];
    var places = (sto && sto.placements) || [];
    var ssd = disks.some(function (k) { return k.kind === "SSD"; });
    var lignes = disks.map(function (k) {
      var ici = places.filter(function (p) { return p.device === k.device; });
      var vols = k.volumes || [];
      var usage = ici.length ? ici.map(function (p) { return x.donnees[p.data] || p.data; }).join(x.et) : vols.some(function (v) { return v.mount === "/"; }) ? x.systeme : k.kind !== "SSD" && k.kind !== "SD" && k.kind !== "HDD" ? x.typeInc : vols.length ? vols.map(function (v) { return v.mount; }).join(", ") : "—";
      var pcts = vols.map(function (v) { return v.used_pct; }).filter(function (v) { return v !== null && v !== undefined; });
      var plein = pcts.length ? S.nb(Math.round(Math.max.apply(null, pcts)), lg) + " %" : x.inconnu;
      var alerte = vols.some(function (v) { return v.alert === "critical"; }) ? "critical" : vols.some(function (v) { return v.alert === "warning"; }) ? "warning" : null;
      // Repère de santé : à surveiller dès 80 % de remplissage, seuil de la suggestion « Disque » du hub (src/host.c).
      var charge = alerte || (pcts.length && Math.max.apply(null, pcts) >= 80);
      var sante = x.smart[k.smart] ? S.etat(k.smart === "passed" ? (charge ? "warn" : "ok") : k.smart === "warning" ? "warn" : "err", x.smart[k.smart]) : x.inconnue;
      var rem = alerte === "critical" ? x.critique : alerte === "warning" ? x.alerte : k.kind === "SD" && ssd && ici.length ? x.sdSsd : k.kind !== "SSD" && k.kind !== "SD" ? x.pasSsd : ici.length ? x.seuils : "—";
      if (tel) {
        // Téléphone : une fiche par disque (nom et remplissage, puis usage et santé).
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center"><span style="font-weight:600;min-width:0">' +
          esc(nomDisque(k, x, lg)) + '</span><span style="font-family:' + S.MONO + '">' + plein + '</span></span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' +
          esc(usage) + " · " + x.santeDe(x.smart[k.smart] || x.inconnue) + (rem !== "—" && rem !== x.seuils && rem !== x.pasSsd ? " · " + rem : "") + "</span></div>";
      }
      return "<tr><td>" + esc(nomDisque(k, x, lg)) + "</td><td>" + esc(usage) + '</td><td class="m">' + plein + "</td><td>" + sante + '</td><td style="white-space:normal">' + rem + "</td></tr>";
    }).join("");
    var table = disks.length && tel ? lignes : '<div class="tbl"><table style="min-width:800px"><thead><tr><th>' + x.disque + "</th><th>" + x.usage + "</th><th>" + x.rempli + "</th><th>" + x.sante + "</th><th>" + x.remarque +
      "</th></tr></thead><tbody>" + lignes + "</tbody></table></div>";
    var st = d.statut, c = "";
    if (st && st.available) {
      var ds = (st.datasets || []).map(function (e) { return [e.id, esc(x.donnees[e.id] || e.id)]; });
      var tg = (st.targets || []).map(function (e) { return [e.id, esc(e.id + (e.free_bytes ? " · " + x.libre(S.octets(e.free_bytes, lg)) : ""))]; });
      c += '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + x.phrase(ds.map(function (e) { return e[1]; }).join(", ") || "—", tg.map(function (e) { return e[1]; }).join(", ")) + "</p>";
      disks.filter(function (k) { return k.kind !== "SSD" && k.kind !== "SD"; }).slice(0, 1).forEach(function (k) {
        c += S.suggestion("warn", esc(x.pasSsdT(k.size_bytes ? S.octets(k.size_bytes, lg) : x.inconnue)), x.pasSsdX);
      });
      if (admin(d) && ds.length && tg.length) {
        // Un choix unique n'a pas besoin de liste : le bouton nomme ce qui sera déplacé.
        var listes = (ds.length > 1 ? S.champ("dq-quoi", x.quoi, S.brouillon("dq-quoi", ds[0][0]), { choix: ds, valeurs: true }) : "") +
          (tg.length > 1 ? S.champ("dq-vers", x.vers, S.brouillon("dq-vers", tg[0][0]), { choix: tg, valeurs: true }) : "");
        c += (listes ? '<div class="fg fg2" style="margin-top:14px">' + listes + "</div>" : "") +
          S.rangee(S.bouton(ds.length === 1 && x.preparerDe[ds[0][0]] || x.preparer, { icone: "fleche", maj: true, act: "preparer", donnee: { quoi: ds[0][0], vers: tg[0][0] } })) + S.gele(lg);
      }
    } else {
      c += S.message("warn", x.indispo);
    }
    // États sans donnée (systeme-etats-vides.html) : relevé pas encore reçu (vide), relevé illisible (inconnu).
    var panneau = disks.length ? S.panneau("c12", "disque", x.disques, String(disks.length), table)
      : d.host && !(sto && sto.available === false) ? S.vide(lg, "c12", "disque", x.disques, "vide", x.disquesVide) : S.vide(lg, "c12", "disque", x.disques, "inconnu", x.sansReleve);
    return S.enTete(x.titre, x.desc, "") + '<div class="g">' + panneau +
      '<section class="p c12">' + S.tete("relancer", x.deplacer) + c + S.annonce("deplacer") + "</section></div>";
  }

  function charger(api) {
    return api("/api/v1/me").then(function (me) {
      var st = me.role === "admin" ? api("/api/v1/host/storage", { methode: "POST", corps: { command: "status" } }).catch(function (e) {
        if (e instanceof Vigie.Muet) { throw e; }
        return null;
      }) : null;
      return Promise.all([S.lire(api, "/api/v1/host?detail=c"), st]).then(function (r) { return { me: me, host: r[0], statut: r[1] }; });
    });
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    rendreLa = outils.rendre;
    S.suivre(main, outils);
    S.relier(main, {
      reessayer: function () { outils.rafraichir(); },
      preparer: function (b, v) {
        var q = main.querySelector("#dq-quoi"), c = main.querySelector("#dq-vers");
        var quoi = q ? q.value : v.quoi, vers = c ? c.value : v.vers;
        b.disabled = true;
        api("/api/v1/host/storage", { methode: "POST", corps: { command: "preview", dataset: quoi, target: vers } }).then(function (p) {
          b.disabled = false;
          S.confirmer(x.confirmerQ, Vigie.esc(x.confirmerTxt(S.nb(p.files, lg), S.octets(p.bytes, lg))), x.deplacerB, { danger: true }, function () {
            // Jamais relancé après une réponse perdue : le résultat se lit dans l'état.
            return api("/api/v1/host/storage", { methode: "POST", corps: { command: "apply", plan_token: p.plan_token, confirmed: true } }).then(function (r) {
              S.annoncer("deplacer", r && r.phase === "applied" && r.original_retained ? "ok" : "warn", r && r.phase === "applied" && r.original_retained ? x.fait : x.incertain);
              outils.rafraichir();
            }, function (e) { S.annoncer("deplacer", "warn", e.statut === 409 ? e.message : x.incertain); outils.rafraichir(); });
          }, b);
        }, function () { b.disabled = false; S.annoncer("deplacer", "err", x.refuse); outils.rendre(); });
      }
    });
  }

  // Sur téléphone, des fiches remplacent le tableau : on réécrit la page quand la
  // largeur passe d'un côté à l'autre.
  function telephone() { return window.matchMedia("(max-width: 700px)").matches; }
  var largeur = null, rendreLa = null;
  window.addEventListener("resize", function () {
    var t = telephone();
    if (largeur !== null && t !== largeur && rendreLa) { largeur = t; rendreLa(); }
  });
  Vigie.page({ onglet: "serveur.html", sous: "disques.html", titre: { fr: "Déplacement SSD", en: "SSD relocation" }, charger: charger, intervalle: 60000,
    contenu: function (lg, d) { largeur = telephone(); return contenu(lg, d); }, brancher: brancher });
})();
