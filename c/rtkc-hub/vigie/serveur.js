// SPDX-License-Identifier: AGPL-3.0-or-later
(function () {
  "use strict";
  var S = Systeme;
  var T = TextesHote;
  function admin(d) { return d.me && d.me.role === "admin"; }

  // ---- tuiles
  function tuiles(d, lg, x) {
    var l = d.host && d.host.last, inv = (d.host && d.host.state && d.host.state.inventory) || {}, data = (l && l.data) || {};
    if (!d.host) { return S.vide(lg, "c12", "puce", x.machineTitre, "inconnu", x.chargeInconnue); }
    if (!l) {
      return d.host.agent_configured ? S.vide(lg, "c12", "puce", x.machineTitre, "vide", x.aucunReleve)
        : S.vide(lg, "c12", "puce", x.machineTitre, "eteint", x.agentAbsentTxt, x.agentAbsent);
    }
    var pct = function (v) { return typeof v === "number" ? S.nb(Math.round(v), lg) : "—"; };
    var ton = function (v, w, c) { return typeof v !== "number" ? null : v >= c ? "var(--errt)" : v >= w ? "var(--warnt)" : null; };
    var memSous = typeof inv.mem_total_bytes === "number" && typeof l.mem_used_pct === "number" ? S.partSur(inv.mem_total_bytes * l.mem_used_pct / 100, inv.mem_total_bytes, lg) : "";
    var d0 = (data.disks || [])[0];
    var dSous = d0 && typeof d0.total_bytes === "number" ? S.partSur(d0.total_bytes - (d0.free_bytes || 0), d0.total_bytes, lg) : "";
    var up = data.uptime_s, upV = "—", upU = "", upS = "";
    if (typeof up === "number") {
      if (up >= 86400) { upV = S.nb(Math.floor(up / 86400), lg); upU = x.jours(Math.floor(up / 86400)); }
      else if (up >= 3600) { upV = S.nb(Math.floor(up / 3600), lg); upU = x.heures; }
      else { upV = S.nb(Math.floor(up / 60), lg); upU = x.minutes; }
      var at = Date.parse(l.at);
      if (isFinite(at)) { upS = x.dernierRedem(S.jourMois(new Date(at - up * 1000), lg)); }
    }
    return '<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px">' +
      S.tuile(x.proc, pct(l.cpu_pct), "%", typeof inv.cpus === "number" ? x.coeurs(inv.cpus) : "", ton(l.cpu_pct, 70, 90)) +
      S.tuile(x.mem, pct(l.mem_used_pct), "%", memSous, ton(l.mem_used_pct, 80, 92)) +
      S.tuile(x.disque, pct(l.disk_used_pct), "%", dSous, ton(l.disk_used_pct, 80, 90)) +
      S.tuile(x.temp, pct(l.temp_c), "°C", l.throttled === true ? x.bride : l.throttled === false ? x.pasBride : "", ton(l.temp_c, 70, 80)) +
      S.tuile(x.allume, upV, upU, upS) + "</div></section>";
  }

  // ---- courbe sur 24 heures (balisage de base ; x selon l'heure, y : 0 % en bas, 100 % en haut)
  function courbe(d, lg, x) {
    var h = d.histoire;
    if (!h) { return S.vide(lg, "c7", "pouls", x.charge, "inconnu", x.chargeInconnue); }
    var pts = (h.points || []).filter(function (p) { return isFinite(Date.parse(p.at)); });
    if (!pts.length) { return S.vide(lg, "c7", "pouls", x.charge, "vide", x.chargeVide); }
    var t1 = Date.now(), t0 = t1 - 86400000, saut = Math.max(Number(h.bucket_s) || 30, 30) * 3000;
    var trace = function (cle) {
      var s = "", prec = null;
      pts.forEach(function (p) {
        var v = p[cle], t = Date.parse(p.at);
        if (typeof v !== "number" || t < t0 || t > t1) { prec = null; return; }
        var X = (t - t0) / 86400000 * 1000, Y = 170 - Math.min(100, Math.max(0, v)) * 1.6;
        s += (s === "" ? "M" : prec !== null && t - prec <= saut ? " L" : " M") + X.toFixed(1) + " " + Y.toFixed(1);
        prec = t;
      });
      return s;
    };
    var arrondi = function (t) { var d30 = 1800000, o = new Date(t).getTimezoneOffset() * 60000; return new Date(Math.round((t - o) / d30) * d30 + o); };
    var lab = [0, 1, 2, 3].map(function (i) { return arrondi(t0 + i * 21600000); });
    var leg = function (dash, coul, txt) {
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' +
        dash + '" style="stroke:var(' + coul + ')"/></svg>' + txt + "</span>";
    };
    var serie = function (cle, dash, coul) {
      var p = trace(cle);
      return p ? '<path d="' + p + '" fill="none" stroke-width="2.2" stroke-dasharray="' + dash + '" vector-effect="non-scaling-stroke" style="stroke:var(' + coul + ')"/>' : "";
    };
    var grille = [10, 90, 170].map(function (y) { return '<path d="M0 ' + y.toFixed(1) + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("");
    return '<section class="p c7">' + S.tete("pouls", x.charge) + '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' +
      leg("", "--G", x.procPct) + leg("6 4", "--E", x.memPct) + '</div><div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + S.MONO +
      ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right"><span>100</span><span>50</span><span>0</span></div><div style="flex:1;min-width:0"><svg role="img" aria-label="' +
      x.chargeAria + '" viewBox="0 0 1000 180" preserveAspectRatio="none" class="draw" style="width:100%;height:180px;display:block">' + grille +
      serie("cpu_pct", "", "--G") + serie("mem_used_pct", "6 4", "--E") + '</svg></div></div><div style="display:flex;justify-content:space-between;font-family:' + S.MONO +
      ';font-size:11px;color:var(--mut);padding:6px 0 0 30px"><span>' + (lab[0].toDateString() !== new Date(t1).toDateString() ? x.hier : "") + S.hm(lab[0]) + "</span><span>" +
      S.hm(lab[1]) + "</span><span>" + S.hm(lab[2]) + "</span><span>" + S.hm(lab[3]) + "</span><span>" + S.hm(new Date(t1)) + "</span></div></section>";
  }

  // Suggestions du hub (src/host.c, textes en français comme le hub Rust) : traduites ici pour
  // l'affichage en anglais, sans changer ce que rend le hub. Un texte inconnu reste en français.
  var EN = [
    [/^Inventaire disque incomplet$/, "Disk inventory incomplete"],
    [/^La capacité et la santé des disques ne sont pas vérifiées\.$/, "Disk capacity and health are not checked."],
    [/^Liste des disques absente ou au-delà de la limite\.$/, "Disk list missing or beyond the limit."],
    [/^SMART inconnu$/, "SMART unknown"], [/^Liste des disques incomplète\.$/, "Disk list incomplete."],
    [/^Défaut SMART$/, "SMART failure"], [/^Avertissement SMART$/, "SMART warning"],
    [/^Capacité disque inconnue$/, "Disk capacity unknown"], [/^Disque presque plein$/, "Disk almost full"],
    [/^Données sur carte SD$/, "Data on an SD card"],
    [/^(.*) : un SSD est disponible$/, function (m) { return (m[1] === "données" ? "data" : m[1]) + ": an SSD is available"; }],
    [/^Sauvegarde chiffrée$/, "Encrypted backup"],
    [/^non configurée : déposer les clés publiques age du propriétaire dans data\/backup\/recipients\.txt .*$/,
      "not configured: put the owner's age public keys in data/backup/recipients.txt (local copy and remote store in data/backup/backup.conf, docs/exploitation.md)."],
    [/^dernière tentative en échec : (.*) \(journalctl -u (\S+)\)\.$/, function (m) { return "last attempt failed: " + m[1] + " (journalctl -u " + m[2] + ")."; }],
    [/^dernière sauvegarde le (.*) : vérifier systemctl status (\S+)\.$/, function (m) { return "last backup on " + m[1] + ": check systemctl status " + m[2] + "."; }],
    [/^Agent serveur absent$/, "Server agent missing"],
    [/^Aucun relevé : vérifier le service « host » .*$/, "No reading: check the « host » service (docker compose ps host) and HOST_AGENT_TOKEN in .env."],
    [/^Refroidissement$/, "Cooling"],
    [/^température maximale ([\d.]+) °C sur 24 h : .*$/, function (m) { return "highest temperature " + m[1] + " °C over 24 h: add a fan or a heat sink, clear the case (the Pi throttles at 80–85 °C)."; }],
    [/^Alimentation ou bridage$/, "Power supply or throttling"],
    [/^vcgencmd signale une sous-tension ou une limitation : .*$/, "vcgencmd reports under-voltage or throttling: use the official 27 W power supply (Pi 5) and a short cable."],
    [/^Mémoire vive$/, "Memory"],
    [/^swap utilisé jusqu'à ([\d.]+) % : .*$/, function (m) { return "swap used up to " + m[1] + " %: lower PostgreSQL shared_buffers or the number of bases followed in QC/PPP, or move to a Pi with more memory."; }],
    [/^Processeur$/, "Processor"],
    [/^charge à ([\d.]+) % en moyenne, ([\d.]+) % au 95ᵉ centile : .*$/, function (m) { return "load " + m[1] + " % on average, " + m[2] + " % at the 95th percentile: limit real-time PPP to the useful bases (about 3 % of processor per base at 1 Hz) or lower the stream rate."; }],
    [/^Disque$/, "Disk"],
    [/^disque rempli à ([\d.]+) % : réduire RETENTION_DAYS \(actuellement (\d+)\), .*$/, function (m) { return "disk " + m[1] + " % full: lower RETENTION_DAYS (now " + m[2] + "), run the Docker clean-up, purge the RTCM recordings in data/records."; }],
    [/^Base de données$/, "Database"],
    [/^([\d.]+) Go : la rétention de (\d+) jours .*$/, function (m) { return m[1] + " GB: the " + m[2] + "-day retention weighs mostly on stream_qc (rover GGA tracks are erased after ROVER_TRACK_HOURS hours); RETENTION_DAYS=14 halves the space."; }],
    [/^Marge mémoire$/, "Memory headroom"],
    [/^mémoire utilisée à ([\d.]+) % en moyenne : .*$/, function (m) { return "memory " + m[1] + " % used on average: PostgreSQL can be given shared_buffers=512MB (docker-compose.yml) to speed up history queries."; }],
    [/^Conteneur instable$/, "Unstable container"],
    [/^(.*) redémarré (\d+) fois : consulter docker compose logs (.*)\.?$/, function (m) { return m[1] + " restarted " + m[2] + " times: see docker compose logs " + m[3].replace(/\.$/, "") + "."; }],
    [/^Mises à jour système$/, "System updates"],
    [/^(\d+) paquets? à mettre à jour : .*$/, function (m) { return m[1] + (m[1] === "1" ? " package" : " packages") + " to update: « Update the system » button (apt-get upgrade by the host)."; }],
    [/^Redémarrage requis$/, "Restart required"],
    [/^Un noyau ou une bibliothèque système mis à jour attend un redémarrage .*$/, "An updated kernel or system library is waiting for a restart (to do outside the hours of use)."],
    [/^Mise à jour du hub$/, "Hub update"],
    [/^(\d+) commits? en retard sur la branche (.*) : bouton « Mettre à jour le hub » \(deploy\/update\.sh\)\.$/, function (m) { return m[1] + (m[1] === "1" ? " commit" : " commits") + " behind on branch " + m[2] + ": « Update the hub » button (deploy/update.sh)."; }],
    [/^Rien à signaler$/, "Nothing to report"],
    [/^Aucun dépassement détecté dans les mesures disponibles .*$/, "No limit exceeded in the available measurements; missing data are not validated."],
    [/^(.*) : ([\d.]+) %$/, function (m) { return m[1] + ": " + m[2] + " %"; }]
  ];
  function traduire(t, lg) {
    if (lg !== "en" || typeof t !== "string") { return t; }
    for (var i = 0; i < EN.length; i++) {
      var m = EN[i][0].exec(t);
      if (m) { return typeof EN[i][1] === "function" ? EN[i][1](m) : EN[i][1]; }
    }
    return t;
  }

  function suggestions(d, lg, x) {
    var esc = Vigie.esc, l = (d.host && d.host.suggestions) || [];
    var corps = l.length ? l.map(function (s) { return S.suggestion(s.level, esc(traduire(s.title, lg)), esc(traduire(s.detail, lg))); }).join("")
      : S.suggestion("good", x.rienASignaler, x.rienDetail);
    return '<section class="p c5">' + S.tete("ok", x.suggestions) + corps +
      (admin(d) ? S.rangee(S.bouton(x.nettoyer, { maj: true, act: "prune" })) : "") + "</section>";
  }

  function systeme(d, lg, x) {
    var esc = Vigie.esc, inv = (d.host && d.host.state && d.host.state.inventory) || {};
    var machine = inv.model ? esc(inv.model) + (typeof inv.cpus === "number" ? " · " + x.coeurs(inv.cpus) : "") : "—";
    return '<section class="p c7">' + S.tete("puce", x.systeme) + S.cle(x.machine, machine) + S.cle(x.sys, inv.os ? esc(inv.os) : "—") +
      S.cle(x.hub, inv.hub_version ? x.version(esc(inv.hub_version)) : "—") + casterVersion(d, x) + horloge(d, x, lg) + "</section>";
  }

  // Version du caster : étiquette OCI de son image, relevée par l'agent de la machine (hub C) ;
  // sinon « inconnue » et la raison, avec le nom de l'image.
  function casterVersion(d, x) {
    var esc = Vigie.esc, l = (d.host && d.host.last && d.host.last.data && d.host.last.data.containers) || [];
    var c = l.filter(function (k) { return k && k.service === "caster"; })[0];
    if (!c) { return S.cle(x.caster, x.casterAbsent, "var(--mut)"); }
    if (c.image_version) { return S.cle(x.caster, x.version(esc(c.image_version))); }
    return S.cle(x.caster, x.casterSansVersion + (c.image ? " · " + x.casterImage(esc(c.image)) : ""), "var(--mut)");
  }

  // Heure : état NTP du noyau de la machine, lu par l'agent (adjtimex en lecture seule).
  function horloge(d, x, lg) {
    var k = d.host && d.host.last && d.host.last.data && d.host.last.data.clock;
    if (!k) { return S.cle(x.heure, x.horlogeAncienne, "var(--mut)"); }
    if (k.synchronized === true) { return S.cle(x.heure, x.horlogeOk(typeof k.esterror_ms === "number" ? S.nb(k.esterror_ms, lg, 2) : null)); }
    if (k.synchronized === false) { return S.cle(x.heure, x.horlogeNon, "var(--warnt)"); }
    return S.cle(x.heure, x.horlogeLue[k.reason] || x.horlogeLue.adjtimex_failed, "var(--mut)");
  }

  // ---- parties ajoutées (onglet « Serveur »)
  function tableau(entetes, lignes, min) {
    return '<div class="tbl"><table style="min-width:' + min + 'px"><thead><tr>' + entetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  // Hub C : recherche et installation d'une version publiée (Système › Mises à jour).
  function nomAction(a, x) { return a === "hub-check" ? x.recherche : /^hub-update@v/.test(a || "") ? x.versionHub(a.slice(12)) : (x.actions[a] || [a])[0]; }
  // Le hub se met à jour depuis sa page, où un seul bouton dit ce qu'il installe.
  var LIEN_MAJ = '<a href="mises-a-jour.html" style="display:inline-flex;align-items:center;min-height:44px;color:var(--ink);font-weight:600;font-size:14px;text-decoration:underline">';
  function demandes(d, lg, x) {
    var esc = Vigie.esc, st = (d.host && d.host.state) || {}, up = st.updates, la = st.last_action;
    if (!up && !st.request && !la) { return ""; }
    up = up || {};
    var nomAct = function (a) { return nomAction(a, x); };
    var c = S.cle(x.paquets, typeof up.apt_count === "number" ? (up.apt_count ? x.aMettre(up.apt_count) : x.aJour) : x.inconnue, typeof up.apt_count === "number" && up.apt_count ? "var(--warnt)" : null);
    if (up.reboot_required) { c += S.cle(x.redemRequis, x.requis, "var(--warnt)"); }
    // Dépôt illisible (révision vide) ou dépôt distant injoignable (retard absent) : dit tel quel, jamais « à jour ».
    if (up.hub_rev) { c += S.cle(x.hubRev, esc(up.hub_rev) + (up.hub_branch && up.hub_branch !== "HEAD" ? " (" + esc(up.hub_branch) + ")" : "") + " · " + (typeof up.hub_behind !== "number" ? x.nonVerif : up.hub_behind ? x.retard(up.hub_behind) : up.hub_releases ? x.sansRetard : x.aJour)); }
    else if (Object.keys(up).length) { c += S.cle(x.hubRev, x.nonVerif); }
    var inv = st.inventory || {};
    if (inv.docker) { c += S.cle(x.docker, esc(inv.docker)); }
    if (st.request) { c += S.cle(x.attente, esc(x.attenteTxt(nomAct(st.request), st.requested_by || "—", S.quand(st.requested_at, lg))), "var(--warnt)"); }
    if (la) { c += S.cle(x.derniere, esc(nomAct(la.action)) + " · " + S.quand(la.finished_at, lg) + " · " + S.bilan(la, lg), S.bilanCouleur(la)); }
    var b = "";
    if (admin(d)) {
      b = S.bouton(x.actions.upgrade[0], { maj: true, act: "upgrade" }) +
        (st.request ? S.bouton(x.annulerDemande, { maj: /^hub-update(@|$)/.test(st.request) && "annuler", act: "annuler-demande" }) : "") + LIEN_MAJ + x.lienMaj + "</a>";
    }
    if (la && la.output) { b += S.bouton(x.sortie, { act: "sortie" }); }
    return '<section class="p c6">' + S.tete("telecharger", x.demandes, up.at ? x.releve(S.quand(up.at, lg)) : "") + c + (b ? S.rangee(b) : "") +
      S.annonce("demande") + "</section>";
  }
  function machine(d, lg, x) {
    var esc = Vigie.esc, h = d.host || {}, l = h.last, data = (l && l.data) || {}, inv = (h.state && h.state.inventory) || {};
    var cs = data.containers || [], ifs = data.ifaces || [], disks = data.disks || [];
    if (!cs.length && !ifs.length) { return ""; }
    var o = function (v) { return S.octets(v, lg); };
    var c = S.cle(x.hote, inv.hostname ? esc(inv.hostname) : "—") + S.cle(x.noyau, inv.kernel ? esc(inv.kernel) + (inv.arch ? ", " + esc(inv.arch) : "") : "—") +
      S.cle(x.charge1, typeof l.load_1 === "number" ? S.nb(l.load_1, lg, 2) : "—") + S.cle(x.swap, typeof l.swap_used_pct === "number" ? S.nb(Math.round(l.swap_used_pct), lg) + " %" : "—") +
      S.cle(x.reseau, x.recuEnvoye(o(l.net_rx_bps), o(l.net_tx_bps)));
    if (cs.length) {
      c += '<div style="margin-top:14px">' + tableau([x.service, x.etat, x.proc, x.memoire, x.redemarrages, x.depuis], cs.map(function (k) {
        var marche = k.state === "running", sante = k.health && k.health !== "healthy";
        return '<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:var(--ink);font-weight:500">' + esc(k.service || k.name) + '</span><span style="font-size:12.5px;color:var(--mut)">' + esc(k.image || "") + "</span></div></td><td>" +
          S.etat(marche ? (sante ? "warn" : "ok") : "err", esc(marche ? (sante ? k.health : x.enMarche) : k.state)) + '</td><td class="m">' + (typeof k.cpu_pct === "number" ? S.nb(k.cpu_pct, lg, 1) + " %" : "—") +
          '</td><td class="m">' + o(k.mem_bytes) + '</td><td class="m">' + S.nb(k.restarts || 0, lg) + '</td><td class="m">' + (k.started_at ? S.quand(k.started_at, lg) : "—") + "</td></tr>";
      }), 640) + "</div>";
    }
    if (ifs.length) {
      c += '<div style="margin-top:14px">' + tableau([x.iface, x.etat, x.recu, x.envoye, x.erreurs], ifs.map(function (i) {
        return '<tr><td class="m">' + esc(i.name) + "</td><td>" + S.etat(i.state === "up" ? "ok" : "mut", esc(i.state || "?")) + '</td><td class="m">' + o(i.rx_bytes) + '</td><td class="m">' + o(i.tx_bytes) +
          '</td><td class="m">' + S.nb((i.rx_errors || 0) + (i.tx_errors || 0) + (i.rx_dropped || 0), lg) + "</td></tr>";
      }), 480) + "</div>";
    }
    disks.forEach(function (k) { c += S.cle(x.disques + " " + esc(k.mount), x.libre(o(k.free_bytes), o(k.total_bytes)) + " · " + esc(k.device || "") + " " + esc(k.fs || "")); });
    var sto = data.storage;
    if (sto && sto.available) {
      (sto.disks || []).forEach(function (k) { c += S.cle(esc(k.device), esc(k.kind || "") + " · " + o(k.size_bytes) + " · " + x.smart + " " + (x.smartL[k.smart] || x.smartL.unknown), k.smart === "failed" ? "var(--errt)" : k.smart === "warning" ? "var(--warnt)" : null); });
      (sto.placements || []).filter(function (p) { return p.sd_with_ssd_available; }).forEach(function (p) { c += S.message("warn", esc(x.sdSsd(p.data))); });
    }
    var db = h.db || {};
    c += S.cle(x.base, o(db.size_bytes) + " · " + x.retention(h.retention_days));
    (db.tables || []).slice(0, 8).forEach(function (t) { c += S.cle(esc(t.table), o(t.bytes) + (Number(t.rows) >= 0 ? " · " + S.nb(Number(t.rows), lg) + " " + x.lignes : "")); });
    return '<section class="p c6">' + S.tete("puce", x.conteneurs, l && l.at ? (h.stale ? x.perime(S.quand(l.at, lg)) : x.releve(S.quand(l.at, lg))) : "") + c + "</section>";
  }
  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    return S.enTete(x.titre, x.desc, admin(d) ? S.bouton(x.redemarrer, { icone: "relancer", maj: true, act: "reboot" }) : "") + S.gele(lg) +
      S.annonce("page") +
      '<div class="g">' + tuiles(d, lg, x) + courbe(d, lg, x) + suggestions(d, lg, x) + systeme(d, lg, x) + "</div>" +
      // Fonctions ajoutées : partie ajoutée, après les panneaux de base (<!-- vigie:ajouts -->, protocole de comparaison v2).
      S.ajouts(demandes(d, lg, x) + machine(d, lg, x));
  }
  function charger(api) {
    return Promise.all([api("/api/v1/me"), S.lire(api,"/api/v1/host?detail=c"), S.lire(api,"/api/v1/host/history?hours=24")])
      .then(function(r){return {me:r[0],host:r[1],histoire:r[2]};});
  }
  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    S.suivre(main, outils);
    var apres = function (cle, sorte, texte) { S.annoncer(cle, sorte, texte); return outils.rafraichir(); };
    var echec = function (cle) { return function (e) { S.annoncer(cle, "err", e && e.message ? e.message : String(e)); outils.rendre(); }; };
    var actions = {}, sur = function (nom, f) { actions[nom] = f; };
    var demande = function (action, cle) {
      return function (b) {
        var a = x.actions[action];
        S.confirmer(a[2] || a[0] + " ?", a[1], a[3] || a[0], action === "reboot" ? { danger: true } : { plein: true }, function () {
          return api("/api/v1/host/request", { methode: "POST", corps: { action: action } }).then(function (r) {
            apres(cle, "ok", x.demandeFaite(r && r.note ? r.note : a[0]));
          });
        }, b);
      };
    };
    sur("reboot", demande("reboot", "page"));
    sur("prune", demande("prune", "page"));
    sur("upgrade", demande("upgrade", "demande"));
    sur("annuler-demande", function (b) {
      b.disabled = true;
      api("/api/v1/host/request", { methode: "DELETE" }).then(function () { apres("demande", "ok", x.demandeAnnulee); }, echec("demande"));
    });
    sur("sortie", function (b) {
      S.compteRendu(x.sortieTitre, d.host.state, nomAction(d.host.state.last_action.action, x), lg, x.fermer, b);
    });
    sur("reessayer", function () { outils.rafraichir(); });
    S.relier(main, actions);
  }

  Vigie.page({ onglet: "serveur.html", sous: "serveur.html", titre: { fr: "Serveur", en: "Server" }, charger: charger, intervalle: 30000,
    contenu: contenu, brancher: brancher });
})();
