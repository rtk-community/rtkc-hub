// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Casters publics » : données du hub :
//   GET/POST /api/v1/public-casters (liste, création en état suspendu),
//   GET/POST /api/v1/public-casters/{id}/members (bases publiées), GET …/readiness (contrôle des
//   bases), POST …/actions (activer, suspendre, renouveler le certificat, retirer), POST …/dns-access.
// Partie ajoutée, avec ses éléments : accès DNS (GET/POST /api/v1/dns-credentials, …/check,
// …/remove). Une demande enregistrée n'est pas une mise en service : la page montre à part l'état
// observé et la révision appliquée. Les secrets DNS ne sont jamais réaffichés.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var ICONE = '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>';
  var T = {
    fr: {
      titre: "Casters publics", desc: "Les adresses publiques sous lesquelles le réseau sert ses corrections, chacune avec ses bases. Une demande de mise en service n’est pas une mise en service : l’état observé est montré à part. Rien n’est appliqué d’ici : ni DNS, ni port, ni caster ne changent sur la machine.",
      ajouter: "Ajouter un caster", casters: "Casters", surMax: function (n, m) { return n + " sur " + m + " possibles"; },
      bilan: function (n, t) { return n + " sur " + t + (t > 1 ? " casters publics en service." : " caster public en service."); },
      th: ["Domaine", "Port clair", "Port TLS", "Bases", "Demandé", "Observé", ""], bases: "Bases", gerer: "Gérer",
      basesTel: "Bases publiées par caster", basesDe: function (d) { return "Bases de " + d; },
      demande: { enabled: "en service", suspended: "suspendu", absent: "retiré" },
      observe: { unconfigured: "non configuré", checking: "vérification", dns_pending: "en attente du DNS", certificate_pending: "en attente du certificat", serving: "en service",
        suspended: "suspendu", removing: "retrait en cours", removed: "retiré", error: "erreur" },
      enAttente: "demande pas encore appliquée", ports: function (p, t, n) { return "ports " + p + " · " + t + " · " + n + " bases"; },
      note: "Plusieurs casters peuvent partager le port TLS 443 ; un port clair ne se partage pas. Une base peut appartenir à plusieurs casters.",
      aucun: "Aucun caster public configuré.", aucunTxt: "Les casters où le réseau est annoncé apparaîtront ici quand un caster public sera ajouté.",
      inconnu: "La liste des casters n’a pas pu être lue. La valeur n’est pas zéro : elle n’est pas connue.",
      // création
      creerT: "Ajouter un caster public", creerX: "Le caster est créé en état suspendu : rien n’est servi tant qu’il n’est pas activé et que son certificat n’est pas obtenu.",
      domaine: "Domaine", portClair: "Port clair", portClairAide: "de 1024 à 65535, propre à ce caster", portTls: "Port TLS", contact: "Adresse e-mail pour le certificat", contactExemple: "vous@exemple.fr", contactAide: "par exemple vous@exemple.fr : sert seulement à vous prévenir, par exemple avant l’expiration du certificat",
      creer: "Créer en état suspendu", cree: "Caster créé, en état suspendu.",
      // fenêtre d'un caster
      revision: "Révision appliquée", certificat: "Certificat", nonVerifie: "non vérifié", expire: function (q) { return "valable jusqu’au " + q; }, erreurL: "Dernière erreur",
      basesL: "Bases publiées", basesAide: "un point de montage existant par ligne ; une liste vide retire toutes les associations",
      verifier: "Vérifier les bases", enregistrerBases: "Enregistrer les bases", basesOk: "Bases enregistrées, application en attente.", fermer: "Fermer",
      admissible: "Bases admissibles à la préparation.", bloquee: "Préparation bloquée.", controle: function (n, r) { return n + " base(s) · révision " + r + ". Ce contrôle ne prouve ni le déploiement ni la disponibilité du flux."; },
      problemes: { invalid_mountpoint: "point de montage invalide", remote_base_requires_relay: "base distante : relais requis", base_not_publishable: "base non publiable", sourcetable_missing: "ligne de sourcetable manquante",
        sourcetable_invalid: "ligne de sourcetable invalide", source_credentials_missing_or_invalid: "identifiants source manquants ou invalides" },
      demandes: "Demandes", actions: { enable: "Activer", suspend: "Suspendre", renew: "Renouveler le certificat", remove: "Retirer" },
      retirerQ: "Retirer ce caster ?", retirerX: "Le caster cessera d’être servi une fois la demande appliquée. Ses bases restent sur le hub.",
      actionOk: "Demande enregistrée, application en attente.", listeModifiee: "Configuration modifiée pendant la lecture : recommencez.", listeTrop: "Liste trop grande.",
      dnsL: "Accès DNS", dnsAucun: "aucun accès automatique", associer: "Associer l’accès DNS", dnsAssocie: "Accès DNS associé. L’association ne vérifie pas l’accès et ne modifie pas le DNS.",
      // accès DNS (ajout)
      acces: "Accès DNS", accesX: "Les secrets sont chiffrés sur le serveur et ne sont jamais réaffichés. Enregistrer un accès ne le vérifie pas.",
      thD: ["Fournisseur", "Zone", "Vérification", ""], verifie: "accès en lecture vérifié", pasVerifie: "accès non vérifié",
      verifierAcces: function (z) { return "Vérifier l’accès à " + z; }, supprimerAcces: function (z) { return "Supprimer l’accès à " + z; },
      verifierQ: "Vérifier l’accès en lecture auprès du fournisseur ?", verifierX: "Aucun enregistrement DNS ne sera modifié.", verifierB: "Vérifier",
      supprimerQ: "Supprimer cet accès DNS ?", supprimerX: "Les opérations qui en dépendent ne pourront plus être faites.", supprimerB: "Supprimer",
      nouvelAcces: "Ajouter un accès DNS…", fournisseur: "Fournisseur", zone: "Zone DNS", enregistrerAcces: "Enregistrer l’accès", accesOk: "Accès DNS enregistré (non vérifié).",
      aucunAcces: "Aucun accès DNS enregistré.", fait: "Fait."
    },
    en: {
      titre: "Public casters", desc: "The public addresses under which the network serves its corrections, each with its bases. A request to go live is not going live: the observed state is shown separately. Nothing is applied from here: no DNS, port or caster changes on the machine.",
      ajouter: "Add a caster", casters: "Casters", surMax: function (n, m) { return n + " of " + m + " possible"; },
      bilan: function (n, t) { return n + " of " + t + (t > 1 ? " public casters in service." : " public caster in service."); },
      th: ["Domain", "Plain port", "TLS port", "Bases", "Requested", "Observed", ""], bases: "Bases", gerer: "Manage",
      basesTel: "Bases published by each caster", basesDe: function (d) { return "Bases of " + d; },
      demande: { enabled: "in service", suspended: "suspended", absent: "removed" },
      observe: { unconfigured: "not configured", checking: "checking", dns_pending: "waiting for DNS", certificate_pending: "waiting for certificate", serving: "in service",
        suspended: "suspended", removing: "removing", removed: "removed", error: "error" },
      enAttente: "request not applied yet", ports: function (p, t, n) { return "ports " + p + " · " + t + " · " + n + " bases"; },
      note: "Several casters can share TLS port 443; a plain port cannot be shared. A base can belong to several casters.",
      aucun: "No public caster configured.", aucunTxt: "The casters announcing the network will appear here once a public caster is added.",
      inconnu: "The caster list could not be read. The value is not zero: it is unknown.",
      creerT: "Add a public caster", creerX: "The caster is created suspended: nothing is served until it is enabled and its certificate obtained.",
      domaine: "Domain", portClair: "Plain port", portClairAide: "from 1024 to 65535, own to this caster", portTls: "TLS port", contact: "Email address for the certificate", contactExemple: "you@example.com", contactAide: "for example you@example.com: only used to warn you, for example before the certificate expires",
      creer: "Create suspended", cree: "Caster created, suspended.",
      revision: "Applied revision", certificat: "Certificate", nonVerifie: "not checked", expire: function (q) { return "valid until " + q; }, erreurL: "Last error",
      basesL: "Published bases", basesAide: "one existing mountpoint per line; an empty list removes all associations",
      verifier: "Check the bases", enregistrerBases: "Save the bases", basesOk: "Bases saved, waiting to be applied.", fermer: "Close",
      admissible: "Bases eligible for preparation.", bloquee: "Preparation blocked.", controle: function (n, r) { return n + " base(s) · revision " + r + ". This check proves neither deployment nor stream availability."; },
      problemes: { invalid_mountpoint: "invalid mountpoint", remote_base_requires_relay: "remote base: relay required", base_not_publishable: "base not publishable", sourcetable_missing: "sourcetable line missing",
        sourcetable_invalid: "sourcetable line invalid", source_credentials_missing_or_invalid: "source credentials missing or invalid" },
      demandes: "Requests", actions: { enable: "Enable", suspend: "Suspend", renew: "Renew the certificate", remove: "Remove" },
      retirerQ: "Remove this caster?", retirerX: "The caster will stop being served once the request is applied. Its bases stay on the hub.",
      actionOk: "Request saved, waiting to be applied.", listeModifiee: "Configuration changed while reading: try again.", listeTrop: "List too large.",
      dnsL: "DNS access", dnsAucun: "no automatic access", associer: "Link the DNS access", dnsAssocie: "DNS access linked. Linking neither checks the access nor changes the DNS.",
      acces: "DNS access", accesX: "Secrets are encrypted on the server and never shown again. Saving an access does not check it.",
      thD: ["Provider", "Zone", "Check", ""], verifie: "read access checked", pasVerifie: "access not checked",
      verifierAcces: function (z) { return "Check access to " + z; }, supprimerAcces: function (z) { return "Delete access to " + z; },
      verifierQ: "Check read access with the provider?", verifierX: "No DNS record will be changed.", verifierB: "Check",
      supprimerQ: "Delete this DNS access?", supprimerX: "Operations that depend on it can no longer be done.", supprimerB: "Delete",
      nouvelAcces: "Add a DNS access…", fournisseur: "Provider", zone: "DNS zone", enregistrerAcces: "Save the access", accesOk: "DNS access saved (not checked).",
      aucunAcces: "No DNS access saved.", fait: "Done."
    }
  };
  var FOURNISSEURS = [["cloudflare", "Cloudflare", ["api_token"]], ["ovh", "OVHcloud EU", ["application_key", "application_secret", "consumer_key"]]];
  var SECRETS = { api_token: "Cloudflare API token", application_key: "OVH application key", application_secret: "OVH application secret", consumer_key: "OVH consumer key" };
  function admin(d) { return d.me && d.me.role === "admin"; }
  function telephone() { return window.matchMedia("(max-width: 700px)").matches; }
  function observe(c, x) {
    var o = c.observed_state, t = Vigie.esc(x.observe[o] || o);
    var e = o === "serving" ? S.etat("ok", t) : o === "suspended" || o === "removed" ? t : o === "error" ? S.etat("err", t) : o === "unconfigured" ? S.etat("mut", t) : S.etat("warn", t);
    return e;
  }
  function attente(c, x) { return c.applied_revision < c.revision ? '<span style="display:block;font-size:12px;color:var(--mut)">' + x.enAttente + "</span>" : ""; }

  function contenu(lg, d) {
    var x = T[lg], esc = Vigie.esc, cs = d.casters || [], tel = telephone(), ad = admin(d);
    S.debut();
    var entete = S.enTete(x.titre, x.desc, ad ? S.bouton(x.ajouter, { plein: true, icone: "plus", act: "ajouter" }) : "");
    var corps;
    // États sans donnée (systeme-etats-vides.html) : aucun caster (vide), liste illisible (inconnu).
    if (d.erreur || !cs.length) {
      return entete + '<div class="g">' + S.vide(lg, "c12", "caster", x.casters, d.erreur ? "inconnu" : "vide", d.erreur ? x.inconnu : x.aucunTxt, d.erreur ? null : x.aucun) +
        "</div>" + S.ajouts(accesPanneau(d, lg, x));
    }
    var servis = cs.filter(function (c) { return c.observed_state === "serving"; }).length;
    var changement = cs.some(function (c) { return c.applied_revision < c.revision || c.observed_state === "error"; });
    entete += S.bilanPage(x.bilan(servis, cs.length), changement ? "warn" : servis === cs.length ? "ok" : "");
    var etat = function (colonne, texte) {
      return '<div class="etat-public"><b>' + x.th[colonne] + '</b> ' + texte + "</div>";
    };
    var etats = function (c) {
      return etat(4, esc(x.demande[c.desired_state] || c.desired_state)) + etat(5, observe(c, x)) + attente(c, x);
    };
    if (tel) {
      corps = '<div role="group" aria-label="' + esc(x.basesTel) + '">' + cs.map(function (c) {
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center"><span style="font-weight:600;min-width:0"><span style="font-family:' +
          S.MONO + '">' + esc(c.domain) + '</span></span></span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' +
          esc(x.ports(c.plain_port, c.tls_port || "—", S.nb(c.mountpoint_count, lg))) + "</span>" + etats(c) + S.rangee(S.bouton(esc(x.basesDe(c.domain)), { icone: "caster", act: "caster", donnee: c })) + "</div>";
      }).join("") + "</div>";
    } else {
      corps = '<div class="tbl liste-publics"><table><thead><tr>' + x.th.slice(0, 4).map(function (h) { return "<th>" + h + "</th>"; }).join("") + '<th>' + x.th[4] + " / " + x.th[5] + "</th><th></th></tr></thead><tbody>" + cs.map(function (c) {
        return '<tr><td class="m">' + esc(c.domain) + '</td><td class="m">' + esc(c.plain_port) + '</td><td class="m">' + (c.tls_port ? esc(c.tls_port) : "—") + '</td><td class="m">' + S.nb(c.mountpoint_count, lg) +
          "</td><td>" + etats(c) + "</td><td>" + S.bouton(x.gerer, { act: "caster", donnee: c }) + "</td></tr>";
      }).join("") + "</tbody></table></div>";
    }
    corps += '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.note + "</p>";
    var tete = '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex"><svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' +
      ICONE + '</svg></span><h2 style="margin:0;font-family:' + S.DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + x.casters + '</h2><span style="margin-left:auto;font-family:' + S.MONO +
      ';font-size:12px;color:var(--mut);text-align:right">' + x.surMax(cs.length, 64) + "</span></div>";
    return entete + '<div class="g"><section class="p c12">' + tete + corps + S.annonce("casters") + "</section></div>" + S.ajouts(accesPanneau(d, lg, x));
  }

  function accesPanneau(d, lg, x) {
    var esc = Vigie.esc, a = d.dns;
    if (!a || !admin(d)) { return ""; }
    if (a.erreur) { return S.panneau("c12", "reglages", x.acces, "", S.message("err", esc(a.erreur))); }
    var rs = a.credentials || [];
    var nom = function (p) { var f = FOURNISSEURS.filter(function (q) { return q[0] === p; })[0]; return f ? f[1] : p; };
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.accesX + "</p>";
    c += rs.length ? '<div class="tbl"><table style="min-width:560px"><thead><tr>' + x.thD.map(function (h) { return "<th>" + h + "</th>"; }).join("") + "</tr></thead><tbody>" + rs.map(function (r) {
      var ok = r.check_result === "read_access_verified";
      return "<tr><td>" + esc(nom(r.provider)) + '</td><td class="m">' + esc(r.zone) + "</td><td>" + S.etat(ok ? "ok" : "mut", (ok ? x.verifie : x.pasVerifie) + (r.checked_at ? " · " + S.quand(r.checked_at, lg) : "")) +
        '</td><td style="white-space:nowrap">' + S.boutonIcone(esc(x.verifierAcces(r.zone)), "ok", "verifier-acces", r) + S.boutonIcone(esc(x.supprimerAcces(r.zone)), "croix", "supprimer-acces", r) + "</td></tr>";
    }).join("") + "</tbody></table></div>" : '<p style="margin:0;font-size:13.5px;color:var(--ink2)">' + x.aucunAcces + "</p>";
    c += S.rangee(S.bouton(x.nouvelAcces, { icone: "plus", act: "nouvel-acces" }));
    return S.panneau("c12", "reglages", x.acces, rs.length ? S.nb(rs.length, lg) : "", c + S.annonce("acces"));
  }

  function charger(api) {
    return api("/api/v1/me").then(function (me) {
      return Promise.all([S.lireEtat(api, "/api/v1/public-casters"), me.role === "admin" ? S.lireEtat(api, "/api/v1/dns-credentials") : null]).then(function (r) {
        return { me: me, casters: (r[0] && r[0].casters) || [], erreur: !r[0] || r[0].erreur ? true : false, dns: r[1] };
      });
    });
  }

  function saisie(id, libelle, valeur, type, aide, attrs) {
    return '<div class="fd"><label for="' + id + '">' + libelle + '</label><input id="' + id + '" type="' + type + '" value="' + Vigie.esc(valeur) + '"' + (attrs || "") +
      (aide ? ' aria-describedby="' + id + 'h"' : "") + ">" + (aide ? '<span class="hint" id="' + id + 'h">' + aide + "</span>" : "") + "</div>";
  }

  // Bases publiées d'un caster : lues page par page, avec la révision de la liste.
  function lireBases(api, id, x) {
    var bases = [], vu = {}, rev = null;
    var page = function (n, apres) {
      return api("/api/v1/public-casters/" + encodeURIComponent(id) + "/members" + (apres ? "?after=" + encodeURIComponent(apres) : "")).then(function (p) {
        if (rev !== null && rev !== p.revision) { throw new Error(x.listeModifiee); }
        rev = p.revision;
        (p.mountpoints || []).forEach(function (m) { if (!vu[m]) { vu[m] = true; bases.push(m); } });
        if (!p.next) { return { revision: rev, bases: bases }; }
        if (n >= 100) { throw new Error(x.listeTrop); }
        return page(n + 1, p.next);
      });
    };
    return page(0, null);
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api, esc = Vigie.esc;
    rendreLa = outils.rendre;
    S.suivre(main, outils);
    var apres = function (cle, texte) { S.annoncer(cle, "ok", texte); return outils.rafraichir(); };
    var dlg = function () { return document.querySelector(".voile .dlg"); };
    var val = function (id) { var el = dlg().querySelector("#" + id); return el ? el.value.trim() : ""; };
    var dansDlg = function (sorte, texte) {
      var v = dlg(), vieux = v.querySelector(".msg");
      if (vieux) { vieux.remove(); }
      v.querySelector(".pied").insertAdjacentHTML("beforebegin", S.message(sorte, texte));
    };
    S.relier(main, {
      reessayer: function () { outils.rafraichir(); },
      ajouter: function (b) {
        var corps = "<p>" + x.creerX + '</p><div class="fg fg2">' + saisie("pc-dom", x.domaine, "", "text", null, ' maxlength="253" autocomplete="off"') +
          saisie("pc-clair", x.portClair, "2101", "number", x.portClairAide, ' min="1024" max="65535"') + saisie("pc-tls", x.portTls, "443", "number", null, ' min="1" max="65535"') +
          saisie("pc-mail", x.contact, "", "email", x.contactAide, ' maxlength="254" autocomplete="email" placeholder="' + x.contactExemple + '"') + "</div>";
        S.dialogue(x.creerT, corps, [[x.fermer, null, null], [x.creer, { plein: true }, function () {
          return api("/api/v1/public-casters", { methode: "POST", corps: { domain: val("pc-dom").toLowerCase(), plain_port: Number(val("pc-clair")), tls_port: Number(val("pc-tls")), contact_email: val("pc-mail") } })
            .then(function () { apres("casters", x.cree); });
        }]], b);
      },
      caster: function (b, c) {
        b.disabled = true;
        Promise.all([lireBases(api, c.id, x), admin(d) && d.dns && !d.dns.erreur ? Promise.resolve(d.dns.credentials || []) : Promise.resolve(null)]).then(function (r) {
          b.disabled = false;
          var liste = r[0], creds = r[1], ad = admin(d) && c.desired_state !== "absent";
          var corps = S.cle(x.th[4], esc(x.demande[c.desired_state] || c.desired_state)) + S.cle(x.th[5], esc(x.observe[c.observed_state] || c.observed_state)) +
            S.cle(x.revision, S.nb(c.applied_revision, lg) + " / " + S.nb(c.revision, lg), c.applied_revision < c.revision ? "var(--warnt)" : null) +
            S.cle(x.certificat, c.certificate_expires_at ? esc(x.expire(S.dateHeure(c.certificate_expires_at, lg))) : x.nonVerifie) +
            (c.last_error_code ? S.cle(x.erreurL, esc(c.last_error_code), "var(--errt)") : "") +
            '<div class="fd" style="margin-top:14px"><label for="pc-bases">' + x.basesL + '</label><textarea id="pc-bases" rows="8" aria-describedby="pc-basesh"' + (ad ? "" : " readonly") + ">" +
            esc(liste.bases.join("\n")) + '</textarea><span class="hint" id="pc-basesh">' + x.basesAide + "</span></div>";
          if (ad && creds) {
            var choix = [["", esc(x.dnsAucun)]].concat(creds.filter(function (k) { return c.domain === k.zone || c.domain.slice(-(k.zone.length + 1)) === "." + k.zone; })
              .map(function (k) { return [k.id, esc(k.provider + " · " + k.zone)]; }));
            corps += '<div class="fg fg2" style="margin-top:12px">' + S.champ("pc-dns", x.dnsL, c.dns_credential_id || "", { choix: choix, valeurs: true }) + "</div>" +
              '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">' + S.bouton(x.associer, { horsPage: true }) + "</div>";
          }
          if (ad) {
            corps += '<p style="margin:16px 0 6px;font-size:13.5px;font-weight:600">' + x.demandes + '</p><div style="display:flex;gap:10px;flex-wrap:wrap">' +
              ["enable", "suspend", "renew", "remove"].map(function (k) { return S.bouton(x.actions[k], { horsPage: true }); }).join("") + "</div>";
          }
          var boutons = [[x.fermer, null, null], [x.verifier, null, function () {
            return api("/api/v1/public-casters/" + encodeURIComponent(c.id) + "/readiness").then(function (q) {
              var t = (q.eligible ? x.admissible : x.bloquee) + " " + x.controle(S.nb(q.members, lg), q.revision) +
                (q.problems || []).map(function (p) { return " " + p.mountpoint + " : " + (x.problemes[p.code] || p.code) + "."; }).join("");
              dansDlg(q.eligible ? "ok" : "warn", esc(t));
              return false;
            });
          }]];
          if (ad) {
            boutons.push([x.enregistrerBases, { plein: true }, function () {
              var mps = val("pc-bases").split(/\r?\n/).map(function (v) { return v.trim(); }).filter(Boolean);
              return api("/api/v1/public-casters/" + encodeURIComponent(c.id) + "/members", { methode: "POST", corps: { expected_revision: liste.revision, mountpoints: mps } })
                .then(function () { apres("casters", x.basesOk); });
            }]);
          }
          S.dialogue(esc(c.domain), corps, boutons, b);
          var v = dlg();
          if (!v || !ad) { return; }
          var corpsB = v.querySelectorAll(":scope > div:not(.pied) button");
          var i = 0;
          if (creds) {
            corpsB[i].addEventListener("click", function () {
              this.disabled = true;
              var bt = this;
              api("/api/v1/public-casters/" + encodeURIComponent(c.id) + "/dns-access", { methode: "POST", corps: { expected_revision: c.revision, credential_id: val("pc-dns") || null } })
                .then(function () { S.fermer(); apres("casters", x.dnsAssocie); }, function (e) { bt.disabled = false; dansDlg("err", esc(e.message)); });
            });
            i += 1;
          }
          ["enable", "suspend", "renew", "remove"].forEach(function (k, j) {
            corpsB[i + j].addEventListener("click", function () {
              var envoyer = function () {
                return api("/api/v1/public-casters/" + encodeURIComponent(c.id) + "/actions", { methode: "POST", corps: { expected_revision: c.revision, action: k } })
                  .then(function () { apres("casters", x.actionOk); });
              };
              if (k === "remove") { S.confirmer(x.retirerQ, x.retirerX, x.actions.remove, { danger: true }, envoyer, b); return; }
              this.disabled = true;
              var bt = this;
              envoyer().then(function () { S.fermer(); }, function (e) { bt.disabled = false; dansDlg("err", esc(e.message)); });
            });
          });
        }, function (e) { b.disabled = false; S.annoncer("casters", "err", e.message); outils.rendre(); });
      },
      "verifier-acces": function (b, r) {
        S.confirmer(x.verifierQ, x.verifierX, x.verifierB, { plein: true }, function () {
          return api("/api/v1/dns-credentials/" + encodeURIComponent(r.id) + "/check", { methode: "POST", corps: { expected_revision: r.revision } }).then(function () { apres("acces", x.fait); });
        }, b);
      },
      "supprimer-acces": function (b, r) {
        S.confirmer(x.supprimerQ, x.supprimerX, x.supprimerB, { danger: true }, function () {
          return api("/api/v1/dns-credentials/" + encodeURIComponent(r.id) + "/remove", { methode: "POST", corps: { expected_revision: r.revision } }).then(function () { apres("acces", x.fait); });
        }, b);
      },
      "nouvel-acces": function (b) {
        var champs = Object.keys(SECRETS).map(function (k) { return saisie("pc-s-" + k, esc(SECRETS[k]), "", "password", null, ' autocomplete="new-password"'); }).join("");
        var corps = "<p>" + x.accesX + '</p><div class="fg fg2">' + S.champ("pc-four", x.fournisseur, "cloudflare", { choix: FOURNISSEURS.map(function (f) { return [f[0], f[1]]; }), valeurs: true }) +
          saisie("pc-zone", x.zone, "", "text", null, ' maxlength="253" autocomplete="off"') + champs + "</div>";
        S.dialogue(x.nouvelAcces.replace("…", ""), corps, [[x.fermer, null, null], [x.enregistrerAcces, { plein: true }, function () {
          var p = val("pc-four"), f = FOURNISSEURS.filter(function (q) { return q[0] === p; })[0], cr = {};
          f[2].forEach(function (k) { cr[k] = dlg().querySelector("#pc-s-" + k).value; });
          return api("/api/v1/dns-credentials", { methode: "POST", corps: { provider: p, zone: val("pc-zone").toLowerCase(), credentials: cr } }).then(function () { apres("acces", x.accesOk); });
        }]], b);
      }
    });
  }

  // Sur téléphone, des fiches remplacent le tableau : on réécrit la page quand la
  // largeur passe d'un côté à l'autre.
  var largeur = null, rendreLa = null;
  window.addEventListener("resize", function () {
    var t = telephone();
    if (largeur !== null && t !== largeur && rendreLa) { largeur = t; rendreLa(); }
  });
  Vigie.page({ onglet: "serveur.html", sous: "casters-publics.html", titre: { fr: "Casters publics", en: "Public casters" }, charger: charger, intervalle: 30000,
    contenu: function (lg, d) { largeur = telephone(); return contenu(lg, d); }, brancher: brancher });
})();
