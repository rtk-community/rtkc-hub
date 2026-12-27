// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Bases › Accès des Stations (« acces-stations.html#CODE ») : jetons qui
// relient la Station d'une base au hub. Réservé à l'opérateur et à l'administrateur. Données du hub :
//   GET    /api/v1/bases?limit=2000                  bases proposées
//   GET    /api/v1/bases/{mp}/station-tokens         jetons de la base (jamais le secret)
//   POST   /api/v1/bases/{mp}/station-tokens         nouveau jeton {scopes, expires_days} : secret rendu une fois
//   POST   /api/v1/station-tokens/{id}/rotate        remplacer (l'ancien reste valable 24 h au plus)
//   DELETE /api/v1/station-tokens/{id}               révoquer
//   GET    /api/v1/station-ca                        certificat de l'AC du hub (hub-ca.pem), port HTTPS des Stations
//   GET    /api/v1/meta                              portées connues, clé de signature des mises à jour
//   GET    /api/v1/vpn                               adresse du tunnel de la base, s'il y en a un (bloc [hub])
//   Sur demande, GET /api/v1/bases/{mp}/receivers et /api/v1/bases-live en plus des accès et de l'AC.
// Remplacer et révoquer peuvent demander la double authentification (réglage « Comptes sans 2e
// facteur ») : le refus du hub est montré tel quel. Boutons reliés par data-as (action) et data-id
// (jeton), jamais par leur position. Saisie gardée d'une relecture à l'autre jusqu'à « Créer ».
/* global Vigie, VR */
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc;
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var MP_RE = /^[A-Za-z0-9_.-]{1,100}$/;
  var PORTEES = ["status:read", "telemetry:write", "reference:declare", "metadata:write", "operations:read", "receiver:update"];
  var PAR_DEFAUT = ["status:read", "telemetry:write", "metadata:write", "operations:read"];
  var SENS = {
    "status:read": ["lire son état et les événements du hub", "read its status and the hub events"],
    "telemetry:write": ["envoyer sa télémétrie", "send its telemetry"],
    "reference:declare": ["déclarer un changement de référence", "declare a reference change"],
    "metadata:write": ["décrire son matériel", "describe its equipment"],
    "operations:read": ["lire les corrections proposées", "read the suggested corrections"],
    "receiver:update": ["micrologiciel du récepteur sur ordre", "receiver firmware on order"]
  };
  var st = { role: "", message: null, brouillon: {}, d: null };

  function equipe() { return st.role === "admin" || st.role === "operator"; }
  function mpDemande() {
    var h = decodeURIComponent((location.hash || "").replace(/^#/, "")).split("/")[0];
    return MP_RE.test(h) ? h : "";
  }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  function charger(api) {
    var mp = mpDemande();
    return lire(api, "/api/v1/me").then(function (me) {
      st.role = me && me.role ? me.role : "";
      if (!equipe()) { return { mp: mp, refuse: true }; }
      var e = encodeURIComponent(mp);
      return Promise.all([lire(api, "/api/v1/bases?limit=2000"), mp ? lire(api, "/api/v1/bases/" + e + "/station-tokens") : null,
        lire(api, "/api/v1/station-ca"), lire(api, "/api/v1/meta"), lire(api, "/api/v1/vpn")]).then(function (r) {
        var bases = r[0] && Array.isArray(r[0].items) ? r[0].items : null;
        var vpn = r[4] && !r[4].erreur ? r[4] : null;
        var pair = vpn && vpn.enabled && Array.isArray(vpn.peers) ? vpn.peers.filter(function (x) { return x.mountpoint === mp; })[0] : null;
        return { mp: mp, bases: bases, erreurBases: r[0] && r[0].erreur, jetons: r[1] && Array.isArray(r[1].tokens) ? r[1].tokens : null, erreurJetons: r[1] && r[1].erreur,
          ca: r[2] && !r[2].erreur ? r[2] : null, meta: r[3] && !r[3].erreur ? r[3] : {},
          tunnel: pair && vpn.server_address ? String(vpn.server_address).split("/")[0] : null };
      });
    });
  }

  // ---- écriture
  function quand(t, lg) {
    var d = t ? new Date(t) : null;
    return d && !isNaN(d.getTime()) ? d.toLocaleString(lg === "en" ? "en-GB" : "fr-FR", { day: "numeric", month: "short", year: "numeric", hour: "2-digit", minute: "2-digit" }) : "—";
  }
  function etatJeton(t, lg) {
    if (t.revoked_at) { return ["err", L(lg, "révoqué", "revoked")]; }
    if (t.expires_at && new Date(t.expires_at) < new Date()) { return ["warn", L(lg, "expiré", "expired")]; }
    if (t.rotated_to) { return ["warn", L(lg, "remplacé (24 h au plus)", "replaced (24 h at most)")]; }
    return ["ok", L(lg, "actif", "active")];
  }
  function note(t) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t + "</p>"; }
  function tableau(tete, lignes, minw) {
    return '<div class="tbl"><table style="min-width:' + minw + 'px"><thead><tr>' + tete.map(function (h) { return '<th style="font-size:13px">' + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function danger(texte, attrs) {
    return VR.btn(texte, null, false, attrs + " data-coupure");
  }
  function val(id, v) { return Object.prototype.hasOwnProperty.call(st.brouillon, id) ? st.brouillon[id] : v; }
  function portees(d) { return Array.isArray(d.meta.station_scopes) && d.meta.station_scopes.length ? d.meta.station_scopes : PORTEES; }
  function tag(x, lg) {
    var s = SENS[x];
    return '<span title="' + esc(s ? L(lg, s[0], s[1]) : "") + '" style="display:inline-block;margin:2px 4px 2px 0;padding:2px 8px;border-radius:999px;border:1px solid var(--line);font:500 13px ' + MONO + ';color:var(--ink2)">' + esc(x) + "</span>";
  }

  // Instantané en lecture seule. Seuls des codes fermés sortent de cette fonction.
  function diagnostic(mp, jetons, groupe, flux, ca, maintenant) {
    var jour = 86400000, recent = 180000; // trois périodes de télémétrie à 60 s
    function date(v) { return typeof v === "string" && /(?:Z|[+-]\d\d:\d\d)$/.test(v) ? Date.parse(v) : NaN; }
    function age(v) {
      if (v === null) { return "absent"; }
      var delta = maintenant - date(v);
      if (!Number.isFinite(delta)) { return "inconnu"; }
      return delta < -2000 ? "horloge" : delta > recent ? "ancien" : "recent";
    }
    function echeance(v, jours) {
      var reste = date(v) - maintenant;
      return !Number.isFinite(reste) ? "inconnu" : reste <= 0 ? "expire" : reste <= jours * jour ? "proche" : "valide";
    }
    function unique(liste) {
      var lignes = Array.isArray(liste) ? liste.filter(function (x) { return x && x.mountpoint === mp; }) : [];
      return lignes.length === 1 ? lignes[0] : null;
    }
    var r = groupe && groupe.mountpoint === mp && unique(groupe.receivers);
    var f = flux && flux.caster_up === true && unique(flux.items);
    var b = {
      groupe: r && groupe.grouped_by === "pairing" ? "apparie" : r ? "non_documente" : "inconnu",
      https: ca && ca.enabled === false ? "desactive" : ca && ca.enabled === true ? echeance(ca.server_not_after, 30) : "inconnu",
      acces: "inconnu", usage: "inconnu", rotation: "inconnu", telemetrie_autorisee: "inconnu", mise_a_jour: "inconnu",
      telemetrie: r ? age(r.telemetry_at) : "inconnu", entree: "inconnu", changements: "inconnu",
      source: f && f.live === true ? "visible" : f && f.live === false ? "muette" : "inconnu",
      rover: "non_mesure"
    };
    // L'âge indiqué par le récepteur est celui de l'échantillon, jamais une mesure en direct.
    if (b.telemetrie === "recent") {
      if (Number.isFinite(r.last_byte_age_s) && r.last_byte_age_s >= 0) {
        b.entree = r.last_byte_age_s >= 30 ? "silence" : "recente";
      }
      if (Number.isSafeInteger(r.switches_last_hour) && r.switches_last_hour >= 0) {
        b.changements = r.switches_last_hour === 0 ? "aucun" : r.switches_last_hour === 1 ? "un" : "plusieurs";
      }
    }
    if (!Array.isArray(jetons) || !jetons.every(function (t) {
      return t && typeof t.token_id === "string" && t.token_id && Array.isArray(t.scopes) &&
        t.scopes.every(function (s) { return typeof s === "string"; }) &&
        (t.revoked_at === null || Number.isFinite(date(t.revoked_at))) &&
        (t.expires_at === null || Number.isFinite(date(t.expires_at))) &&
        (t.rotated_to === null || (typeof t.rotated_to === "string" && t.rotated_to));
    })) { return b; }
    var valides = jetons.filter(function (t) { return !t.revoked_at && (t.expires_at === null || date(t.expires_at) > maintenant); });
    var courants = valides.filter(function (t) { return !t.rotated_to; });
    var anciens = valides.filter(function (t) { return t.rotated_to; });
    var usages = courants.map(function (t) { return age(t.last_used_at); });
    b.acces = !courants.length ? (anciens.length ? "sursis" : "aucun") :
      courants.some(function (t) { return echeance(t.expires_at, 7) === "proche"; }) ? "proche" : "disponible";
    b.usage = ["horloge", "recent", "inconnu", "ancien", "absent"].find(function (x) { return usages.indexOf(x) >= 0; }) || "sans_objet";
    // Un autre jeton utilisé sur la même base ne confirme pas le passage au remplaçant.
    var utilises = new Set(courants.filter(function (t) { return age(t.last_used_at) === "recent"; })
      .map(function (t) { return t.token_id; }));
    b.rotation = !anciens.length ? "aucune" : anciens.every(function (a) {
      return utilises.has(a.rotated_to);
    }) ? "observee" : "a_verifier";
    function autorise(portee) {
      return valides.some(function (t) { return t.scopes.indexOf(portee) >= 0; }) ? "oui" : "non";
    }
    b.telemetrie_autorisee = autorise("telemetry:write");
    b.mise_a_jour = autorise("receiver:update");
    return b;
  }

  function conseil(b, lg) {
    if (b.source === "muette") {
      if (b.entree === "silence") { return L(lg, "Vérifier le récepteur, son alimentation et le câble d’entrée.", "Check the receiver, power supply and input cable."); }
      if (b.entree === "recente") { return L(lg, "Le récepteur signalait des trames. Vérifier la sortie NTRIP et la session source.", "The receiver reported frames. Check NTRIP output and the source session."); }
      return L(lg, "Vérifier la Station et sa sortie NTRIP. Les données ne permettent pas de localiser la coupure.", "Check the Station and NTRIP output. The interruption cannot be located yet.");
    }
    if (b.source === "inconnu") { return L(lg, "Vérifier la disponibilité de la vue du caster avant de conclure à une panne de Station.", "Check caster visibility before diagnosing a Station outage."); }
    if (b.telemetrie === "horloge" || b.usage === "horloge") { return L(lg, "Comparer les horloges de la Station, du Hub et du poste.", "Compare the Station, Hub and workstation clocks."); }
    if (b.rotation === "a_verifier") { return L(lg, "Confirmer l’usage du remplaçant avant la fin du délai de transition.", "Confirm use of the replacement before the grace period ends."); }
    if (b.telemetrie !== "recent") { return L(lg, "Source visible. Vérifier si la télémétrie est souhaitée, activée et acceptée. Préserver la diffusion.", "Source visible. Check whether telemetry is wanted, enabled and accepted. Keep streaming."); }
    if (b.entree === "silence") { return L(lg, "Comparer l’entrée active et les époques RTCM. La présence de la source ne garantit pas de nouvelles trames.", "Compare the active input and RTCM epochs. A listed source does not guarantee new frames."); }
    return L(lg, "Contrôler la progression des époques et les interruptions à la sortie d’un rover témoin.", "Check epoch progression and gaps at a monitoring rover.");
  }

  function bilan(lg, b, zone) {
    function l(fr, en) { return L(lg, fr, en); }
    var textes = {
      inconnu: l("Inconnu", "Unknown"), apparie: l("Groupe issu d’un appairage", "Pairing group"),
      non_documente: l("Groupe non documenté", "Group not documented"), desactive: l("Désactivé", "Disabled"),
      expire: l("Expiré", "Expired"), valide: l("Plus de 30 jours", "Over 30 days"),
      sursis: l("Anciens jetons uniquement", "Grace period only"), aucun: l("Aucun", "None"),
      disponible: l("Au moins un jeton valide", "At least one valid token"), sans_objet: l("Sans objet", "Not applicable"),
      horloge: l("Date future", "Future timestamp"), recent: "≤ 3 min", ancien: "> 3 min", absent: l("Aucun relevé", "No record"),
      aucune: l("Aucun ancien jeton valide", "No valid previous token"), observee: l("Remplaçant utilisé récemment", "Replacement recently used"),
      a_verifier: l("Usage du remplaçant à confirmer", "Check replacement usage"),
      oui: l("Oui", "Yes"), non: l("Non", "No"), silence: "≥ 30 s", recente: "< 30 s",
      un: "1", plusieurs: "≥ 2", visible: l("Visible", "Visible"), muette: l("Muette", "Silent"), non_mesure: l("Non mesurée", "Not measured")
    };
    var html = b.source === "muette" ? VR.msg("err", conseil(b, lg)) : "<p>" + conseil(b, lg) + "</p>";
    if (b.https === "expire" || b.https === "desactive" || b.https === "proche" ||
        b.acces === "aucun" || b.acces === "proche" || b.acces === "sursis" || b.rotation === "a_verifier") {
      html += VR.msg("warn", l("Vérifier le certificat et les échéances des accès avec le propriétaire avant toute intervention.",
        "Check the certificate and access deadlines with the owner before any intervention."));
    }
    function ligne(nom, cle) {
      var code = b[cle], v = code === "proche" ? (cle === "https" ? l("≤ 30 jours", "≤ 30 days") : l("≤ 7 jours", "≤ 7 days")) : textes[code];
      html += VR.kv(nom, esc(v));
    }
    ligne(l("Source au caster", "Caster source"), "source");
    ligne(l("Réception rover", "Rover reception"), "rover");
    ligne(l("Récepteurs", "Receivers"), "groupe");
    ligne(l("Dernière télémétrie de la base", "Latest base telemetry"), "telemetrie");
    ligne(l("Âge de la trame au relevé", "Frame age at sampling"), "entree");
    ligne(l("Changements d’entrée sur 1 h", "Input switches in 1 h"), "changements");
    ligne(l("Certificat HTTPS du Hub", "Hub HTTPS certificate"), "https");
    ligne(l("Jetons courants", "Current tokens"), "acces");
    ligne(l("Dernier usage des jetons courants", "Current token usage"), "usage");
    ligne(l("Transition en cours", "Transition in progress"), "rotation");
    ligne(l("Droit de télémétrie", "Telemetry permission"), "telemetrie_autorisee");
    ligne(l("Droit de mise à jour récepteur", "Receiver update permission"), "mise_a_jour");
    if (b.mise_a_jour === "oui") {
      html += VR.msg("warn", l("Vérifier avec le propriétaire que le droit de mise à jour est nécessaire. L’accord local reste distinct.",
        "Check with the owner whether update permission is needed. Local opt-in is separate."));
    }
    zone.innerHTML = html + note(l("Droits de tous les jetons valides, anciens inclus. Un droit ne prouve ni l’activation locale ni l’usage.", "Permissions include previous valid tokens. Permission does not prove local enablement or use.")) +
      '<details class="base-pli"><summary>' + l("Rapport sans identifiants", "Report without identifiers") +
      '</summary><pre style="white-space:pre-wrap;overflow-wrap:anywhere">' + esc(JSON.stringify(b, null, 2)) + "</pre></details>";
  }

  function examiner(o, lg, d) {
    if (!equipe() || !d.mp || d.mp !== mpDemande()) { return; }
    var prefixe = "/api/v1/bases/" + encodeURIComponent(d.mp);
    var dlg = VR.ouvrir('<h2 id="dlgT">' + L(lg, "Diagnostic de ", "Diagnostics for ") + esc(d.mp) + "</h2>" +
      note(L(lg, "Instantané demandé le ", "Snapshot requested on ") + esc(quand(Date.now(), lg))) +
      '<div data-bilan role="status">' + L(lg, "Lecture en cours…", "Reading…") + '</div><div class="pied">' +
      VR.btn(L(lg, "Fermer", "Close"), null, true, " data-fermer") + "</div>");
    var zone = dlg.querySelector("[data-bilan]");
    function indisponible() { zone.textContent = L(lg, "Diagnostic indisponible. Relire les accès.", "Diagnostics unavailable. Reload access details."); }
    function option(chemin) { return o.api(chemin).catch(function () { return null; }); }
    // L'accès opérateur est relu avant les autres mesures. Aucun sondage en arrière-plan.
    return o.api(prefixe + "/station-tokens").then(function (a) {
      if (!dlg.isConnected || !equipe() || d.mp !== mpDemande() || !a || a.mountpoint !== d.mp || !Array.isArray(a.tokens)) {
        indisponible(); return;
      }
      return Promise.all([option(prefixe + "/receivers"), option("/api/v1/bases-live"), option("/api/v1/station-ca")]).then(function (v) {
        if (!dlg.isConnected || !equipe() || d.mp !== mpDemande()) { indisponible(); return; }
        bilan(lg, diagnostic(d.mp, a.tokens, v[0], v[1], v[2], Date.now()), zone);
      });
    }).catch(indisponible);
  }

  function contenu(lg, d) {
    st.d = d;
    var head = VR.pageHead(L(lg, "Accès des Stations au hub", "Station access to the hub"),
      L(lg, "Chaque RTKC Station se relie au hub avec un jeton propre à sa base. Ici, vous voyez les jetons d’une base, vous en créez un, vous le remplacez ou vous le révoquez (Station volée ou compromise).",
        "Each RTKC Station links to the hub with a token of its own base. Here you see a base’s tokens, create one, replace it or revoke it (stolen or compromised Station)."), "");
    if (d.refuse) {
      return head + '<div class="g"><section class="p c12">' + VR.vide("inconnu", L(lg, "Réservé aux opérateurs", "Operators only"),
        L(lg, "Les accès des Stations se voient et se gèrent avec un compte opérateur ou administrateur.", "Station access is seen and managed with an operator or administrator account."), null, lg) + "</section></div>";
    }
    var corps = [];
    // Choix de la base.
    var bs = d.bases || [];
    // Le lien direct peut viser une base au-delà de la première page de la liste.
    if (d.mp && d.jetons && !bs.some(function (b) { return b.mountpoint === d.mp; })) {
      bs = [{ mountpoint: d.mp }].concat(bs);
    }
    var choix = VR.champ("as-base", L(lg, "Base", "Base"), '<select id="as-base"><option value="">' + L(lg, "Choisir une base…", "Choose a base…") + "</option>" + bs.map(function (b) {
      return '<option value="' + esc(b.mountpoint) + '"' + (b.mountpoint === d.mp ? " selected" : "") + ">" + esc(b.mountpoint) + (b.identifier ? " · " + esc(b.identifier) : "") +
        (b.state === "archived" ? L(lg, " (archivée)", " (archived)") : "") + "</option>";
    }).join("") + "</select>");
    corps.push(VR.card("pin", L(lg, "Base", "Base"), null, (d.bases ? choix : VR.videInconnu(L(lg, "La liste des bases n’a pas pu être lue.", "The base list could not be read."), lg)) +
      (d.mp ? note('<a href="base.html#' + encodeURIComponent(d.mp) + '" style="color:var(--ink)">' + L(lg, "Ouvrir la fiche de ", "Open the page of ") + esc(d.mp) + "</a>") : ""), "c6"));
    // Certificat du hub.
    var ca = d.ca, cc, couvert = false;
    if (!ca) { cc = VR.videInconnu(L(lg, "Le certificat du hub n’a pas pu être lu.", "The hub certificate could not be read."), lg); }
    else if (!ca.enabled || !ca.ca_pem) {
      cc = VR.vide("desactive", L(lg, "HTTPS des Stations non activé", "Station HTTPS not enabled"),
        L(lg, "Ce hub n’ouvre pas son port HTTPS des Stations (réglage HUB_TLS_BIND) : une Station ne peut pas s’y relier.", "This hub does not open its Station HTTPS port (HUB_TLS_BIND setting): a Station cannot link to it."), null, lg);
    } else {
      var hote = d.tunnel || location.hostname;
      couvert = Array.isArray(ca.server_sans) && ca.server_sans.indexOf(hote) >= 0;
      cc = VR.kv(L(lg, "Port HTTPS des Stations", "Station HTTPS port"), esc(String(ca.listen || "").split(":").pop())) +
        (d.tunnel ? VR.kv(L(lg, "Par le tunnel", "Through the tunnel"), esc(d.tunnel)) : "") +
        VR.kv(L(lg, "Empreinte de l’AC (SHA-256)", "CA fingerprint (SHA-256)"), '<span style="overflow-wrap:anywhere">' + esc(ca.ca_fingerprint_sha256 || "") + "</span>") +
        (ca.server_not_after ? VR.kv(L(lg, "Certificat valable jusqu’au", "Certificate valid until"), quand(ca.server_not_after, lg)) : "") +
        (Array.isArray(ca.server_sans) && !couvert ? VR.msg("warn", L(lg, "Le certificat des Stations ne couvre pas ", "The Station certificate does not cover ") + esc(hote) +
          L(lg, " (noms : ", " (names: ") + esc(ca.server_sans.join(", ")) + L(lg, ") : mettre dans « url » l’un de ces noms, ou l’ajouter à HUB_TLS_SANS.", "): put one of these names in “url”, or add it to HUB_TLS_SANS.")) : "") +
        '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.btn(L(lg, "Télécharger hub-ca.pem", "Download hub-ca.pem"), "down", false, ' data-as="ca"') + "</div>" +
        note(L(lg, "À mettre à côté de station.toml sur la Station (ca_file = \"hub-ca.pem\").", "To put next to station.toml on the Station (ca_file = \"hub-ca.pem\")."));
    }
    // Seule une échéance connue à plus de trente jours permet de replier le certificat.
    var valable = couvert && Date.parse(ca.server_not_after) > Date.now() + 30 * 86400000;
    corps.push('<section class="p c6" id="as-ca"><details class="base-pli"' + (valable ? "" : " open") + '><summary><h2>' +
      L(lg, "Certificat du hub", "Hub certificate") + "</h2></summary>" + cc + "</details></section>");
    if (!d.mp) {
      corps.push(VR.card("lock", L(lg, "Jetons", "Tokens"), null, VR.vide("vide", L(lg, "Aucune base choisie", "No base chosen"),
        L(lg, "Choisissez une base pour voir ses jetons.", "Choose a base to see its tokens."), null, lg), "c12"));
      return head + VR.recent(st) + '<div class="g">' + corps.join("") + "</div>";
    }
    if (d.jetons) {
      corps.push(VR.card("pin", L(lg, "Diagnostic Station et Hub", "Station and Hub diagnostics"), null,
        VR.btn(L(lg, "Lire le diagnostic", "Read diagnostics"), null, false, ' data-as="diagnostic"') +
        (window.VigieContinuite ? " " + window.VigieContinuite.bouton(lg) : "") +
        note(L(lg, "Comparer accès, télémétrie et source sans envoyer de commande à la Station.", "Compare access, telemetry and source without sending any command to the Station.")), "c12"));
    }
    // Jetons de la base.
    var cj, mp = d.mp;
    if (!d.jetons) {
      cj = d.erreurJetons && d.erreurJetons.statut === 404 ? VR.vide("inconnu", L(lg, "Base inconnue", "Unknown base"), L(lg, "Aucune base « ", "No base “") + esc(mp) + L(lg, " » sur ce hub.", "” on this hub."), null, lg)
        : VR.videInconnu(L(lg, "Les jetons n’ont pas pu être lus (", "The tokens could not be read (") + esc(d.erreurJetons && d.erreurJetons.message ? d.erreurJetons.message : "?") + ").", lg);
    } else if (!d.jetons.length) {
      cj = VR.vide("vide", L(lg, "Aucun jeton", "No token"), L(lg, "Cette base n’est reliée à aucune RTKC Station.", "This base is linked to no RTKC Station."), null, lg);
    } else {
      var colonnes = [L(lg, "Jeton", "Token"), L(lg, "Portées", "Scopes"), L(lg, "Créé", "Created"), L(lg, "Échéance", "Expires"), L(lg, "Dernier usage", "Last used"), L(lg, "État", "Status"), ""];
      var actifs = [], anciens = [];
      d.jetons.forEach(function (t) {
        var e = etatJeton(t, lg), actif = e[0] === "ok";
        var b = (actif ? VR.btn(L(lg, "Remplacer", "Replace"), null, false, ' data-as="remplacer" data-id="' + esc(t.token_id) + '"') : "") +
          (!t.revoked_at ? VR.btn(L(lg, "Révoquer", "Revoke"), null, false, ' data-as="revoquer" data-id="' + esc(t.token_id) + '"') : "");
        (actif ? actifs : anciens).push('<tr><td class="m">' + esc(t.token_id) + '</td><td style="white-space:normal;min-width:220px">' + (t.scopes || []).map(function (x) { return tag(x, lg); }).join("") + "</td><td>" + quand(t.created_at, lg) +
          "</td><td>" + (t.expires_at ? quand(t.expires_at, lg) : L(lg, "aucune", "none")) + "</td><td>" + (t.last_used_at ? VR.depuis(t.last_used_at, lg) : L(lg, "jamais", "never")) +
          "</td><td>" + VR.pill(e[0], e[1]) + '</td><td><span style="display:flex;gap:8px">' + b + "</span></td></tr>");
      });
      head += '<div class="bilan-page">' + esc(mp) + " · " + L(lg, "Jetons actifs", "Active tokens") + " · " + actifs.length + "</div>";
      cj = (actifs.length ? tableau(colonnes, actifs, 980) : "") +
        (anciens.length ? '<details class="base-pli" id="as-anciens"><summary>' + L(lg, "Anciens jetons", "Previous tokens") + " · " +
          anciens.length + "</summary>" + tableau(colonnes, anciens, 980) + "</details>" : "");
    }
    corps.push(VR.card("lock", L(lg, "Jetons de ", "Tokens of ") + esc(mp), null, cj, "c12", ' id="as-jetons"'));
    // Nouveau jeton.
    if (d.jetons) {
      var cases = portees(d).map(function (x) {
        var id = "as-p-" + x.replace(/[^a-z]/g, "-"), s = SENS[x], c = val(mp + "|" + id, PAR_DEFAUT.indexOf(x) >= 0);
        return '<label for="' + id + '" style="display:flex;align-items:center;gap:10px;min-height:44px;font-size:14px;color:var(--ink);cursor:pointer">' +
          '<input type="checkbox" id="' + id + '" data-b data-portee="' + esc(x) + '"' + (c ? " checked" : "") + ' style="width:20px;height:20px;margin:0;flex:none">' +
          '<span><span style="font-family:' + MONO + '">' + esc(x) + "</span>" + (s ? ' <span style="color:var(--mut)">· ' + L(lg, s[0], s[1]) + "</span>" : "") + "</span></label>";
      }).join("");
      var cn = '<fieldset style="border:0;margin:0;padding:0"><legend style="font-size:13px;font-weight:500;color:var(--ink2);margin-bottom:6px">' + L(lg, "Portées du nouveau jeton", "Scopes of the new token") + "</legend>" + cases + "</fieldset>" +
        '<div class="fg" style="margin-top:14px">' + VR.champ("as-jours", L(lg, "Durée (jours, 1 à 3650)", "Duration (days, 1 to 3650)"), '<input id="as-jours" data-b inputmode="numeric" autocomplete="off" value="' + esc(val(mp + "|as-jours", "365")) + '">') + "</div>" +
        '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.btn(L(lg, "Créer un jeton", "Create a token"), "plus", true, ' data-as="creer"') + "</div>" +
        note(L(lg, "Le jeton n’est affiché qu’une fois, avec le bloc [hub] à coller dans station.toml. « receiver:update » n’agit que si le propriétaire écrit aussi receiver_updates = true.",
          "The token is shown only once, with the [hub] block to paste into station.toml. “receiver:update” only acts if the owner also writes receiver_updates = true."));
      corps.push(VR.card("plus", L(lg, "Nouveau jeton pour ", "New token for ") + esc(mp), null, cn, "c12", ' id="as-nouveau"'));
    }
    return head + VR.recent(st) + '<div class="g">' + corps.join("") + "</div>";
  }

  // ---- fenêtres
  function prudent(titre, texte, ok, lg) {
    return new Promise(function (res) {
      var fait = false;
      var d = VR.ouvrir('<h2 id="dlgT">' + titre + "</h2><p>" + texte + '</p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, true, " data-fermer") +
        danger(ok, " data-ok") + "</div>", function (dlg) {
        dlg.querySelector("[data-ok]").addEventListener("click", function () { fait = true; VR.fermer(); res(true); });
        dlg.querySelectorAll("[data-fermer]").forEach(function (b) { b.addEventListener("click", function () { if (!fait) { res(false); } }); });
        dlg.addEventListener("keydown", function (ev) { if (ev.key === "Escape" && !fait) { res(false); } });
      });
      var annuler = d.querySelector("[data-fermer]");
      if (annuler) { annuler.focus(); }
    });
  }
  // Bloc [hub] de station.toml : adresse HTTPS des Stations (tunnel s'il y en a un), AC, jeton, clé.
  function blocHub(d, scopes) {
    var port = String((d.ca && d.ca.listen) || ":8443").split(":").pop() || "8443";
    var hote = d.tunnel || location.hostname;
    // Adresse construite par l'API URL du navigateur (port 443 omis, IPv6 entre crochets) à partir de la page.
    var u = new URL(location.href);
    u.protocol = "https";
    u.hostname = hote.indexOf(":") >= 0 ? "[" + hote + "]" : hote;
    u.port = port;
    var l = ["[hub]", "url = \"" + u.origin + "\"",
      "ca_file = \"hub-ca.pem\"      # certificat de l’AC du hub, à côté de station.toml",
      "token_file = \"jeton\"        # le jeton st1.… seul, fichier 0600",
      "receiver_updates = " + (scopes.indexOf("receiver:update") >= 0 ? "true" : "false")];
    if (d.meta && d.meta.update_signing_key) { l.push("update_signing_key = \"" + d.meta.update_signing_key + "\""); }
    return l.join("\n") + "\n";
  }
  function montrer(titre, r, d, lg) {
    var bloc = blocHub(d, r.scopes || []);
    VR.ouvrir('<h2 id="dlgT">' + titre + '</h2><p style="font-weight:600;color:var(--warnt)">' +
      L(lg, "Affiché une seule fois : copiez-le maintenant, il ne pourra plus être relu.", "Shown only once: copy it now, it cannot be read again.") + '</p><div class="fg" style="margin-top:14px">' +
      VR.champ("as-jeton", L(lg, "Jeton (fichier « jeton », droits 0600)", "Token (file “jeton”, mode 0600)"), '<input id="as-jeton" readonly value="' + esc(r.token || "") + '" style="font-family:' + MONO + '">') +
      '<div class="fd"><label for="as-bloc">' + L(lg, "Section [hub] de station.toml", "[hub] section of station.toml") + '</label><textarea id="as-bloc" readonly rows="7" style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 13.5px ' + MONO + ';width:100%;box-sizing:border-box;resize:vertical">' + esc(bloc) + "</textarea></div></div>" +
      (r.old_valid_until_utc ? "<p>" + L(lg, "L’ancien jeton cesse de fonctionner le ", "The old token stops working on ") + quand(r.old_valid_until_utc, lg) + ".</p>" : "") +
      "<p>" + L(lg, "À remettre au propriétaire de la Station par un canal sûr ; jamais dans une conversation, une adresse web ou un dépôt.", "Give it to the Station owner through a safe channel; never in a chat, a web address or a repository.") + "</p>" +
      '<div class="pied">' + VR.btn(L(lg, "J’ai noté, fermer", "Noted, close"), null, true, " data-fermer") + "</div>", function (dlg) {
      dlg.querySelectorAll("input[readonly],textarea[readonly]").forEach(function (i) { i.addEventListener("focus", function () { i.select(); }); });
    });
  }

  function agir(o, lg, main, act, id, el) {
    var d = st.d, mp = d.mp;
    if (act === "diagnostic") { return examiner(o, lg, d); }
    var echec = function (e) { if (el) { el.disabled = false; } st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); };
    if (act === "ca") {
      el.disabled = true;
      o.api("/api/v1/station-ca").then(function (ca) {
        el.disabled = false;
        if (!ca || !ca.ca_pem) { st.message = VR.msg("warn", L(lg, "Certificat du hub indisponible.", "Hub certificate unavailable.")); o.rendre(); return; }
        var a = document.createElement("a");
        a.href = URL.createObjectURL(new Blob([ca.ca_pem], { type: "application/x-pem-file" }));
        a.download = "hub-ca.pem";
        document.body.appendChild(a);
        a.click();
        setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 5000);
      }, echec);
      return;
    }
    if (act === "creer") {
      var scopes = Array.prototype.slice.call(main.querySelectorAll("input[data-portee]:checked")).map(function (x) { return x.getAttribute("data-portee"); });
      var jours = Number((main.querySelector("#as-jours") || {}).value);
      if (!scopes.length) { st.message = VR.msg("warn", L(lg, "Choisissez au moins une portée.", "Choose at least one scope.")); o.rendre(); return; }
      if (!Number.isInteger(jours) || jours < 1 || jours > 3650) { st.message = VR.msg("warn", L(lg, "Durée : 1 à 3650 jours.", "Duration: 1 to 3650 days.")); o.rendre(); return; }
      el.disabled = true;
      o.api("/api/v1/bases/" + encodeURIComponent(mp) + "/station-tokens", { methode: "POST", corps: { scopes: scopes, expires_days: jours } }).then(function (r) {
        Object.keys(st.brouillon).forEach(function (k) { if (k.indexOf(mp + "|") === 0) { delete st.brouillon[k]; } });
        st.message = VR.msg("ok", L(lg, "Jeton ", "Token ") + esc(r.token_id) + L(lg, " créé.", " created."));
        montrer(L(lg, "Jeton de la Station « ", "Station token “") + esc(mp) + L(lg, " »", "”"), r, d, lg);
        o.rafraichir();
      }, echec);
      return;
    }
    if (act === "remplacer") {
      prudent(L(lg, "Remplacer le jeton ", "Replace token ") + esc(id) + L(lg, " ?", "?"), L(lg, "L’ancien reste valable 24 h au plus ; la Station en est avertie.", "The old one stays valid 24 h at most; the Station is told."),
        L(lg, "Remplacer", "Replace"), lg).then(function (ok) {
        if (!ok) { return; }
        o.api("/api/v1/station-tokens/" + encodeURIComponent(id) + "/rotate", { methode: "POST" }).then(function (r) {
          st.message = VR.msg("ok", L(lg, "Jeton ", "Token ") + esc(id) + L(lg, " remplacé par ", " replaced by ") + esc(r.token_id) + ".");
          montrer(L(lg, "Nouveau jeton de la Station « ", "New Station token “") + esc(r.mountpoint || mp) + L(lg, " »", "”"), r, d, lg);
          o.rafraichir();
        }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
      });
      return;
    }
    if (act === "revoquer") {
      prudent(L(lg, "Révoquer le jeton ", "Revoke token ") + esc(id) + L(lg, " ?", "?"), L(lg, "Les requêtes utilisant ce jeton seront refusées. Les autres jetons restent inchangés.", "Requests using this token will be refused. The other tokens stay unchanged."),
        L(lg, "Révoquer", "Revoke"), lg).then(function (ok) {
        if (!ok) { return; }
        o.api("/api/v1/station-tokens/" + encodeURIComponent(id), { methode: "DELETE" }).then(function () {
          st.message = VR.msg("ok", L(lg, "Jeton ", "Token ") + esc(id) + L(lg, " révoqué.", " revoked."));
          o.rafraichir();
        }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
      });
    }
  }

  function brancher(main, d, o) {
    if (window.VigieContinuite && equipe() && d.mp) {
      window.VigieContinuite.brancher(main, d.mp, o.api, o.langue(), true);
    }
    VR.rattacher();
    VR.surFermeture(o.rendre);
    var lg = o.langue();
    main.querySelectorAll("[data-b]").forEach(function (el) {
      var garder = function () { st.brouillon[d.mp + "|" + el.id] = el.type === "checkbox" ? el.checked : el.value; };
      el.addEventListener("input", garder);
      el.addEventListener("change", garder);
    });
    var sel = main.querySelector("#as-base");
    if (sel) {
      sel.addEventListener("change", function () {
        history.replaceState(null, "", sel.value ? "#" + encodeURIComponent(sel.value) : location.pathname);
        // Liste quittée : sinon la coquille garde la page telle quelle tant qu'elle a le curseur.
        sel.blur();
        o.rafraichir();
      });
    }
    main.addEventListener("click", function (ev) {
      var el = ev.target.closest("[data-as]");
      if (!el || !main.contains(el)) { return; }
      ev.preventDefault();
      agir(o, lg, main, el.getAttribute("data-as"), el.getAttribute("data-id"), el);
    });
  }
  window.addEventListener("hashchange", function () { if (st.d && st.d.mp !== mpDemande() && st.o) { st.o.rafraichir(); } });

  Vigie.page({
    onglet: "bases.html", sous: "acces-stations.html", titre: { fr: "Accès des Stations", en: "Station access" }, intervalle: 30000,
    charger: VR.dernierSeul(charger), contenu: function (lg, d) { return contenu(lg, d); },
    brancher: function (main, d, o) { st.o = o; brancher(main, d, o); }
  });
})();
