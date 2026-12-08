// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Sessions. Page remplie avec les données du hub :
//   GET /api/v1/overview        nombre de sessions ouvertes par genre (puces « Toutes », « Rovers »…) ;
//   GET /api/v1/sessions?active=true   sessions ouvertes (tableau, liste au téléphone) ;
//   GET /api/v1/sessions?active=false  dernières sessions terminées (panneau « Historique », montré
//                                      seulement s'il y en a : ajout, fait avec le tableau) ;
//   DELETE /api/v1/sessions/{caster_id} « Couper » (opérateur ou administrateur, après confirmation).
// Fonctions reprises (#/sessions) : sessions en cours, historique, filtre par genre,
// coupure. Pas de filtre texte : les puces filtrent
// par genre.
/* global Vigie, VR */
(function () {
  "use strict";
  var LIMITE = 500;
  var GENRES = { client: "rovers", source: "sources", source_fetcher: "sources", vbs_upstream: "sources", hub: "internes", vbsd: "internes" };
  var TXT = {
    fr: {
      titre: "Sessions", phrase: "Les connexions ouvertes sur le caster en ce moment, et l’historique : rovers, sources (bases) et abonnements internes du hub.",
      puces: { toutes: "Toutes", rovers: "Rovers", sources: "Sources", internes: "Internes" },
      genre: { rovers: "rover", sources: "source", internes: "interne" },
      ouvertes: "Sessions ouvertes", historique: "Historique", sur: function (a, b) { return a + " sur " + b; },
      cols: ["Type", "Nom", "Point de montage", "Adresse", "Durée", "Volume", ""], colsH: ["Type", "Nom", "Point de montage", "Adresse", "Fin", "Durée", "Volume"],
      local: "local", couper: "Couper",
      confirmer: function (q) { return "Couper la session " + q + " ? Le client pourra se reconnecter."; },
      coupee: "Session coupée.", introuvable: "Le caster n’a pas trouvé cette session (déjà terminée ?).", echec: "La session n’a pas été coupée : ",
      vide: "Chaque connexion au caster apparaîtra ici dès que le premier rover se connectera.",
      videFiltre: "Aucune session ouverte de ce genre en ce moment.",
      inconnu: "La liste des sessions n’a pas pu être lue."
    },
    en: {
      titre: "Sessions", phrase: "Connections open on the caster right now, and the history: rovers, sources (bases) and the hub's internal subscriptions.",
      puces: { toutes: "All", rovers: "Rovers", sources: "Sources", internes: "Internal" },
      genre: { rovers: "rover", sources: "source", internes: "internal" },
      ouvertes: "Open sessions", historique: "History", sur: function (a, b) { return a + " of " + b; },
      cols: ["Type", "Name", "Mountpoint", "Address", "Duration", "Volume", ""], colsH: ["Type", "Name", "Mountpoint", "Address", "Ended", "Duration", "Volume"],
      local: "local", couper: "Cut",
      confirmer: function (q) { return "Cut the session " + q + "? The client can reconnect."; },
      coupee: "Session cut.", introuvable: "The caster did not find this session (already ended?).", echec: "The session was not cut: ",
      vide: "Each connection to the caster will appear here as soon as the first rover connects.",
      videFiltre: "No open session of this kind right now.",
      inconnu: "The list of sessions could not be read."
    }
  };
  var filtre = "toutes";
  var affiches = [];
  var PUCES = ["toutes", "rovers", "sources", "internes"];
  var message = null;

  function genre(s) { return GENRES[s.kind] || "rovers"; }
  // Nom : rover → logiciel annoncé ; source → son point de montage ; interne → service du hub.
  function nom(s) {
    var g = genre(s), ua = typeof s.user_agent === "string" ? s.user_agent : "";
    if (g === "sources") { return s.mountpoint || "—"; }
    if (g === "internes") {
      var m = /Hub-internal\/?([^\s]*)/.exec(ua);
      if (m) { return m[1] || "hub"; }
      return s.kind === "vbsd" ? "vbsd" : (ua.replace(/^NTRIP\s+/, "") || s.kind);
    }
    return ua.replace(/^NTRIP\s+/, "") || "—";
  }
  function volume(s) { return genre(s) === "sources" ? s.received_bytes : s.sent_bytes; }
  function adresse(s, t) { return genre(s) === "internes" ? t.local : (s.ip || "—"); }
  function pm(s) { return genre(s) === "sources" ? "—" : (s.mountpoint || "—"); }

  Vigie.page({
    onglet: "caster.html", sous: "sessions.html",
    titre: { fr: "Sessions", en: "Sessions" },
    intervalle: 10000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      return Promise.all([
        VR.lire(api, "/api/v1/me"), VR.lire(api, "/api/v1/overview"),
        api("/api/v1/sessions?active=true&limit=" + LIMITE).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; }),
        VR.lire(api, "/api/v1/sessions?active=false&limit=100"), VR.lireVbs(api)
      ]).then(function (r) {
        return { vbs: r[4], me: r[0], ouvertes: Array.isArray(r[2]) ? r[2] : null, erreur: r[2] && r[2].erreur, nombres: r[1] && r[1].sessions_open,
          historique: Array.isArray(r[3]) ? r[3] : [] };
      });
    },
    contenu: function (lg, d, o) {
      var t = TXT[lg], esc = o.esc, tel = VR.tel();
      var liste = d.ouvertes || [];
      var n = { toutes: 0, rovers: 0, sources: 0, internes: 0 };
      if (d.nombres && typeof d.nombres === "object") {
        Object.keys(d.nombres).forEach(function (k) { var c = Number(d.nombres[k]) || 0; n.toutes += c; n[GENRES[k] || "rovers"] += c; });
      } else {
        liste.forEach(function (s) { n.toutes++; n[genre(s)]++; });
      }
      var puces = '<div style="display:flex;gap:8px;flex-wrap:wrap">' + ["toutes", "rovers", "sources", "internes"].map(function (k) {
        return VR.puce(t.puces[k], esc(VR.nombre(n[k], lg)), filtre === k);
      }).join("") + "</div>";
      var rangs = liste.filter(function (s) { return filtre === "toutes" || genre(s) === filtre; });
      var op = d.me && (d.me.role === "admin" || d.me.role === "operator");
      affiches = rangs;
      var corps;
      if (!d.ouvertes) {
        corps = VR.inconnu(lg, t.inconnu);
      } else if (!rangs.length) {
        corps = VR.vide("vide", VR.VIDE_TXT[lg].rien, filtre === "toutes" ? t.vide : t.videFiltre);
      } else if (tel) {
        corps = rangs.map(function (s) {
          return VR.ligneTel(esc(nom(s)), VR.petitMut(t.genre[genre(s)]), esc(pm(s)) + " · " + VR.duree(s.duration_s, lg) + " · " + esc(VR.octets(volume(s), lg)));
        }).join("");
      } else {
        corps = '<div class="tbl"><table style="min-width:820px"><thead><tr>' + t.cols.map(function (c) { return "<th>" + c + "</th>"; }).join("") +
          "</tr></thead><tbody>" + rangs.map(function (s) {
            var g = genre(s);
            return "<tr><td>" + t.genre[g] + '</td><td class="m">' + esc(nom(s)) + '</td><td class="m">' + esc(pm(s)) + '</td><td class="m">' +
              esc(adresse(s, t)) + '</td><td class="m">' + VR.duree(s.duration_s, lg) + '</td><td class="m">' + esc(VR.octets(volume(s), lg)) + "</td><td>" +
              (op && g !== "internes" && /^\d+$/.test(String(s.caster_id)) ? VR.bouton(t.couper) : "") + "</td></tr>";
          }).join("") + "</tbody></table></div>";
      }
      var total = n[filtre];
      var html = VR.ph(t.titre, t.phrase, "") + puces + (message ? VR.message(message.sorte, message.texte) : "") +
        '<div class="g"><section class="p c12">' + VR.tete("caster", t.ouvertes, d.ouvertes ? t.sur(esc(VR.nombre(rangs.length, lg)), esc(VR.nombre(Math.max(total, rangs.length), lg))) : null) +
        corps + "</section>";
      var h = d.historique.filter(function (s) { return filtre === "toutes" || genre(s) === filtre; });
      if (h.length) {
        html += '<section class="p c12">' + VR.tete("horloge", t.historique, esc(VR.nombre(h.length, lg))) + (tel ? h.map(function (s) {
          return VR.ligneTel(esc(nom(s)), VR.petitMut(t.genre[genre(s)]), esc(pm(s)) + " · " + esc(VR.moment(s.ended_at, lg)) + " · " + VR.duree(s.duration_s, lg) + " · " + esc(VR.octets(volume(s), lg)));
        }).join("") : '<div class="tbl"><table style="min-width:820px"><thead><tr>' + t.colsH.map(function (c) { return "<th>" + c + "</th>"; }).join("") +
          "</tr></thead><tbody>" + h.map(function (s) {
            return "<tr><td>" + t.genre[genre(s)] + '</td><td class="m">' + esc(nom(s)) + '</td><td class="m">' + esc(pm(s)) + '</td><td class="m">' +
              esc(adresse(s, t)) + '</td><td class="m">' + esc(VR.moment(s.ended_at, lg)) + '</td><td class="m">' + VR.duree(s.duration_s, lg) +
              '</td><td class="m">' + esc(VR.octets(volume(s), lg)) + "</td></tr>";
          }).join("") + "</tbody></table></div>") + "</section>";
      }
      return html + "</div>";
    },
    brancher: function (main, d, o) {
      VR.suivre(o);
      var t = TXT[o.langue()];
      // Liaison par la place des éléments : aucun attribut ajouté au balisage de base.
      main.querySelectorAll(":scope > div:not(.ph):not(.g) > a").forEach(function (a, i) {
        a.addEventListener("click", function (ev) { ev.preventDefault(); filtre = PUCES[i]; message = null; o.rendre(); });
      });
      VR.brancherReessayer(main, o);
      main.querySelectorAll(".g > section:first-child tbody tr").forEach(function (tr, i) {
        var b = tr.querySelector("button"), s = affiches[i];
        if (!b || !s) { return; }
        b.addEventListener("click", function () {
          var id = String(s.caster_id);
          var quoi = s ? t.genre[genre(s)] + " " + nom(s) + (s.ip ? " (" + s.ip + ")" : "") : "n° " + id;
          if (!VR.confirmer(t.confirmer(quoi))) { return; }
          b.disabled = true;
          o.api("/api/v1/sessions/" + encodeURIComponent(id), { methode: "DELETE" }).then(function (r) {
            var res = r && r.result && typeof r.result === "object" ? r.result.result : r && r.result;
            message = Number(res) > 0 ? { sorte: "ok", texte: t.coupee } : { sorte: "warn", texte: t.introuvable };
            o.rafraichir();
          }, function (e) {
            message = { sorte: "err", texte: t.echec + VR.raison(e, o.langue()) };
            b.disabled = false;
            o.rendre();
          });
        });
      });
    }
  });
})();
