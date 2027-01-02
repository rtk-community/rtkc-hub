// SPDX-License-Identifier: AGPL-3.0-or-later
(function () {
  "use strict";
  var S = Systeme;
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

  function nomAction(a, x) { return a === "hub-check" ? x.recherche : /^hub-update@v/.test(a || "") ? x.versionHub(a.slice(12)) : (x.actions[a] || [a])[0]; }
  var esc = Vigie.esc, ouvert = "", faire = {}, GO = 1e9;
  function hm(iso) { var q = new Date(iso); return String(q.getHours()).padStart(2, "0") + ":" + String(q.getMinutes()).padStart(2, "0"); }
  var IC = {
    cpu: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.500H6M2.5 14.5H6M18 9.500h3.500M18 14.5h3.500"/>',
    mem: '<rect x="3" y="7" width="18" height="10" rx="2"/><path d="M7 10v4M11 10v4M15 10v4M6 17v3M10 17v3M14 17v3M18 17v3"/>',
    disk: '<ellipse cx="12" cy="6" rx="8" ry="3"/><path d="M4 6v12c0 1.700 3.600 3 8 3s8-1.300 8-3V6M4 12c0 1.700 3.600 3 8 3s8-1.300 8-3"/>',
    temp: '<path d="M10 13.500V5a2 2 0 0 1 4 0v8.500a4 4 0 1 1-4 0z"/><path d="M12 9v7"/>',
    caster: VR.I.caster, backoffice: '<rect x="3" y="4" width="18" height="13" rx="2"/><path d="M8 21h8M12 17v4"/>', db: '<ellipse cx="12" cy="6" rx="8" ry="3"/><path d="M4 6v12c0 1.700 3.600 3 8 3s8-1.300 8-3V6"/>',
    qc: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.500"/>', ppp: '<path d="M12 21s-6.500-6-6.500-11a6.500 6.500 0 0 1 13 0c0 5-6.500 11-6.500 11z"/><circle cx="12" cy="10" r="2.300"/>',
    ssr: '<circle cx="12" cy="12" r="3.500"/><path d="M12 3.500V6M12 18v2.500M3.500 12H6M18 12h2.500M6 6l1.800 1.800M16.200 16.200 18 18M18 6l-1.800 1.800M7.800 16.200 6 18"/>',
    transform: '<path d="M4 8h13M13.500 4.500 17 8l-3.500 3.500M20 16H7M10.500 12.500 7 16l3.500 3.500"/>', vbsd: VR.I.vbs, host: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9 12h6"/>', backup: '<path d="M4 7h16v13H4zM3 4h18v3H3zM10 11h4"/>',
    frontal: '<rect x="5" y="10.500" width="14" height="10" rx="2"/><path d="M8 10.500V8a4 4 0 0 1 8 0v2.500"/>', croix: '<path d="M8.200 3h7.600L21 8.200v7.600L15.800 21H8.200L3 15.800V8.200z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    maj: '<path d="M12 4v11M7.500 10.500 12 15l4.500-4.500M5 20h14"/>', secours: '<rect x="3" y="4" width="8" height="16" rx="2"/><rect x="13" y="4" width="8" height="16" rx="2" stroke-dasharray="3 3"/><path d="M6 8h2M16 8h2"/>',
    balai: '<path d="M14 4l6 6M12.500 5.500l6 6M12 6 4 14c1 4 3 6 7 7l8-9M8 13l4 4"/>', relancer: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>', cable: '<path d="M9 3v5M15 3v5M7 8h10v3a5 5 0 0 1-10 0zM12 16v5"/>'
  };
  function ph(lg) { var T = function (f, e) { return lg === "en" ? e : f; };
    return VR.ph(T("Serveur", "Server"), T("La machine qui fait tourner le hub, et ses services.", "The machine that runs the hub, and its services.")); }

  // ---- lecture : tout vient de /host ; rien n'est inventé quand une valeur manque.
  function lire(d, lg) {
    var T = function (f, e) { return lg === "en" ? e : f; }, n = function (v, k) { return S.nb(v, lg, k); }, o = function (v) { return S.octets(v, lg); };
    var h = d.host, l = h && h.last, data = (l && l.data) || {}, st = (h && h.state) || {}, inv = st.inventory || {}, up = st.updates || {};
    var vieux = !!(h && h.stale), dep = l ? (Date.now() - Date.parse(l.at)) / 1000 : null;
    var maj = Vigie.majGel ? Vigie.majGel() : "", enMaj = maj === "en_cours" || maj === "sans_nouvelles", muetteMaj = maj === "sans_nouvelles";
    var duree = function (s) { return s < 90 ? T(Math.max(1, Math.round(s)) + " s", Math.max(1, Math.round(s)) + " s") : s < 5400 ? Math.round(s / 60) + " min" : s < 172800 ? Math.floor(s / 3600) + " h" + (s % 3600 >= 60 && s < 36000 ? " " + String(Math.floor(s % 3600 / 60)).padStart(2, "0") : "") : Math.floor(s / 86400) + " " + T("jours", "days"); };
    var ilya = function (s) { return T("il y a " + duree(s), duree(s) + " ago"); };
    var niv = function (v, w, c) { return typeof v !== "number" ? "inc" : v >= c ? "err" : v >= w ? "warn" : "ok"; };
    var d0 = (data.disks || [])[0];
    var mes = [
      { k: "cpu", nom: T("Processeur", "Processor"), v: l && l.cpu_pct, u: "%", w: 70, c: 90, sous: inv.cpus ? inv.cpus + T(" cœurs", " cores") : "" },
      { k: "mem", nom: T("Mémoire", "Memory"), v: l && l.mem_used_pct, u: "%", w: 80, c: 92, sous: inv.mem_total_bytes && l && Number.isFinite(l.mem_used_pct) ? S.partSur(inv.mem_total_bytes * l.mem_used_pct / 100, inv.mem_total_bytes, lg) : "" },
      { k: "disk", nom: T("Disque", "Disk"), v: l && l.disk_used_pct, u: "%", w: 80, c: 90, sous: d0 ? T("libre : ", "free: ") + o(d0.free_bytes) : "" },
      { k: "temp", nom: T("Température", "Temperature"), v: l && l.temp_c, u: "°C", w: 70, c: 80, sous: l && l.throttled === true ? T("machine ralentie", "machine slowed down") : l && l.throttled === false ? T("pas de ralentissement", "no slowdown") : "" }];
    mes.forEach(function (m) { m.n = niv(m.v, m.w, m.c); });
    var bride = !!(l && l.throttled === true), manque = l ? mes.filter(function (m) { return m.k !== "temp" && m.n === "inc"; }).map(function (m) { return m.nom.toLowerCase(); }) : [];
    var NOMS = { caster: ["Caster", T("distribue les corrections", "hands out corrections")], backoffice: ["Hub", T("cette interface et ses calculs", "this interface and its processing")], db: [T("Base de données", "Database"), T("mesures, comptes, réglages", "measurements, accounts, settings")],
      qc: [T("Contrôle qualité", "Quality control"), T("note le signal des bases", "rates the bases’ signal")], ppp: [T("PPP des bases", "Base PPP"), T("vérifie les positions", "checks positions")], ssr: ["SSR", T("combine les fournisseurs", "combines the providers")],
      transform: ["Transformations", T("fabrique les flux modifiés", "makes the modified streams")], vbsd: ["VBS", T("station virtuelle", "virtual station")], ginan: ["Ginan", T("calcul PPP régional", "regional PPP processing")], "ginan-mongo": [T("Données de Ginan", "Ginan data"), T("stockage du calcul", "processing storage")],
      frontal: [T("Accès public", "Public access"), T("adresse web et chiffrement", "web address and encryption")], host: [T("Agent de la machine", "Machine agent"), T("envoie ces relevés", "sends these readings")], backup: [T("Copie de nuit", "Night copy"), T("sauvegarde sur ce disque", "backup on this disk")] };
    var RANG = Object.keys(NOMS);
    function rang(k) { return RANG.includes(k) ? RANG.indexOf(k) : RANG.length; }

    var svc = servicesLus(data.containers).map(function(c){
      var k = c.service || c.name || "?", nom = Object.hasOwn(NOMS,k) ? NOMS[k] : [k,c.image || ""];
      var connu = etatLu(c), arret = connu && c.state !== "running", off = arret && ((k==="vbsd" && d.vbsOff) ||
        ((k==="ginan" || k==="ginan-mongo") && d.ginanOff));
      var voulu = (k==="vbsd" && d.vbsOff) || ((k==="ginan" || k==="ginan-mongo") && d.ginanOff);
      if (l && !connu && !voulu) { manque.push(nom[0]); }
      var mal = connu && !arret && c.health==="unhealthy", reprise = enMaj && (arret || mal || c.restarts >= 3);
      var ton = vieux || !connu || off ? "inc" : reprise ? "warn" : arret || mal ? "err" : c.restarts >= 3 ? "warn" : "ok";
      var mot = vieux || !connu ? T("inconnu","unknown") : off ? T("éteint","off") : reprise ? T("redémarre","restarting") :
        arret ? T("arrêté","stopped") : mal ? T("répond mal","not healthy") :
        c.restarts >= 3 ? T("instable","unstable") : T("en marche","running");
      return {k:k,nom:nom[0],dit:nom[1],mal:mal && !enMaj,n:ton,mot:mot,c:c,off:off};
    }).sort(function(a,b){
      var ordre = ["err","warn","ok","inc"];
      return ordre.indexOf(a.n)-ordre.indexOf(b.n) || rang(a.k)-rang(b.k) || String(a.k).localeCompare(String(b.k));
    });
    var bk = inv.backup, sauv = {n:"inc",t:T("inconnue","unknown")};
    var telechargee = (Date.now() - Date.parse(d.derniereCopie)) / 1000;
    if (!vieux && Object.hasOwn(inv,"backup")) {
      var date = bk && (bk.offsite_at_utc || (bk.ok && bk.remote ? bk.at_utc : null));
      var limite = bk && bk.offsite_max_hours;
      if (!Number.isInteger(limite) || limite<1 || limite>8760) { limite = 72; }
      var age = (Date.now()-Date.parse(date))/1000;
      if (bk && bk.configured && bk.ok===false) { sauv = {n:"err",t:T("la dernière a échoué","the last one failed")}; }
      else if (telechargee >= 0 && telechargee < 30*86400) { sauv = {n:"ok",t:T("téléchargée, faite ","downloaded, made ")+ilya(telechargee)}; }
      else if (!bk) { sauv = {n:"warn",t:T("jamais faite","never made")}; }
      else if (!Number.isFinite(age)) { sauv = {n:"warn",t:T("seulement sur cette machine","only on this machine")}; }
      else if (age>limite*3600) { sauv = {n:"warn",t:T("trop ancienne, ","too old, ")+ilya(age)}; }
      else { sauv = {n:"ok",t:T("hors machine, ","off site, ")+ilya(age)}; }
    }
    var ad = d.me && d.me.role==="admin";
    function bouton(t,act,plein) {
      if (!ad) { return ""; }
      return S.bouton(t,{maj:true,act:act,plein:plein,desactive:vieux || !!st.request});
    }
    return { bouton:bouton, ad:ad, T: T, n: n, o: o, h: h, l: l, data: data, st: st, inv: inv, up: up, vieux: vieux, dep: dep, duree: duree, ilya: ilya, mes: mes, svc: svc, sauv: sauv, bride: bride, manque: manque, muetteMaj: muetteMaj, enMaj: enMaj, lg: lg };
  }

  // Le relevé du pare-feu a sa propre date. L’agent peut continuer à répondre sans inventaire récent.
  function pareFeu(x) {
    var T = x.T, age = (Date.now() - Date.parse(x.up.at)) / 1000;
    var etat = !x.vieux && age >= -300 && age <= 3600 && x.up.firewall;
    switch (etat) {
      case "enabled": return ["ok", T("chargé et confirmé", "loaded and confirmed"), etat];
      case "absent": return ["warn", T("non chargé", "not loaded"), etat];
      case "temporary": return ["warn", T("à confirmer", "awaiting confirmation"), etat];
      case "unmanaged": return ["inc", T("géré hors du hub", "not managed by the hub"), etat];
      default: return ["inc", T("inconnu", "unknown"), "unknown"];
    }
  }

  // ---- ce qu'il y a à faire : une carte par constat, la plus grave d'abord.
  function constats(x) {
    var T = x.T, l = [], cmd = function (t) { return '<code class="cmd">' + t + "</code>"; };
    var fond = x.h.background_tasks;
    if (x.vieux) { return l; }
    // Sonde du back-office en défaut parce que ses tâches de fond sont arrêtées : une seule carte, « fond » plus bas.
    x.svc.filter(function (s) { return (s.n === "err" || s.n === "warn" && !x.enMaj) && !(s.mal && s.k === "backoffice" && fond && !fond.ok); }).forEach(function (s) {
      var dep = s.c.started_at ? x.duree((Date.now() - Date.parse(s.c.started_at)) / 1000) : "";
      l.push({ k: "s-" + s.k, n: s.n, ic: IC[s.k] || IC.host, t: s.mal && s.k === "backup" ? T("La copie de nuit a échoué, ou manque depuis plus de 26 heures.", "The night copy failed, or has been missing for more than 26 hours.") : s.mal ? T("Le service " + esc(s.nom) + " répond mal.", "The " + esc(s.nom) + " service is not healthy.") : s.n === "err" ? T("Le service " + esc(s.nom) + " est arrêté.", "The " + esc(s.nom) + " service is stopped.") : T(esc(s.nom) + " redémarre trop souvent.", esc(s.nom) + " restarts too often."),
        d: s.k === "vbsd" && !s.mal && s.n === "err" ? T("La station virtuelle ne calcule plus de correction.", "The virtual station no longer computes corrections.") : T("Son rôle : ", "What it does: ") + esc(s.dit) + ".",
        a: s.n === "err" ? '<a class="btx" href="alertes.html">' + T("Voir l’alerte", "See the alert") + "</a>" : "", plus: !/^[A-Za-z0-9][A-Za-z0-9_.-]*$/.test(s.k) ? "" : "<p>" + (s.mal && s.k === "backup" ? T("Sur la machine, dans le dossier du hub, lire la cause, la corriger, puis faire une copie tout de suite ; réussie, elle ferme l’alerte :", "On the machine, in the hub’s folder, read the cause, fix it, then make a copy now; once it succeeds, the alert closes:") : T("Vigie ne sait pas relancer un seul service. Sur la machine, dans le dossier du hub, lire la cause puis relancer :", "Vigie cannot restart a single service. On the machine, in the hub’s folder, read the cause, then restart:")) + "</p>" + cmd("docker compose logs --tail 50 " + esc(s.k)) + cmd(s.mal && s.k === "backup" ? "docker compose exec backup sh /usr/local/bin/hub-backup maintenant" : (s.n === "err" && !s.mal ? "docker compose up -d " : "docker compose restart ") + esc(s.k)) + (s.c.restarts ? "<p>" + s.c.restarts + T(" redémarrages comptés par Docker.", " restarts counted by Docker.") + "</p>" : "") });
    });
    x.mes.forEach(function (m) {
      if (m.n !== "warn" && m.n !== "err") { return; }
      if (m.k === "disk") {
        l.push({ k: "disk", n: m.n, ic: IC.disk, t: T("Le disque est rempli à " + x.n(Math.round(m.v)) + "\u00a0%.", "The disk is " + x.n(Math.round(m.v)) + " % full."), d: T("Plein, le hub n’enregistre plus rien. Nettoyer retire les restes d’anciennes versions, jamais vos données ; cela peut ne pas suffire.", "Once full, the hub records nothing. Cleaning up removes leftovers of old versions, never your data; it may not be enough."),
          a: x.bouton(T("Nettoyer…", "Clean up…"), "prune", true), plus: "<p>" + T("Si cela ne suffit pas :", "If that is not enough:") + '</p><ul><li><a href="statistiques.html">' + T("garder les mesures moins longtemps", "keep measurements for less time") + '</a></li><li><a href="disques.html">' + T("déplacer les données sur un autre disque", "move the data to another disk") + "</a></li></ul>" });
      } else {
        l.push({ k: m.k, n: m.n, ic: IC[m.k], t: m.nom + T(" : ", ": ") + x.n(Math.round(m.v)) + " " + m.u, d: m.k === "temp" ? T("Dégager le boîtier, ajouter un ventilateur.", "Clear the case, add a fan.") : m.k === "cpu" ? T("Suivre moins de bases en PPP allège le calcul.", "Following fewer bases with PPP lightens the load.") : T("Suivre moins de bases en qualité ou PPP, ou une machine avec plus de mémoire.", "Follow fewer bases for quality or PPP, or use a machine with more memory."), a: "" });
      }
    });
    if (x.sauv.n === "warn" || x.sauv.n === "err") {
      var b = x.inv.backup, reglee = b && b.configured && (b.offsite_configured || b.remote || b.offsite_at_utc), rate = b && b.configured && !b.ok;
      l.push({ k: "sauv", n: x.sauv.n, ic: IC.backup, t: !b ? T("Aucune sauvegarde.","No backup yet.") : rate ? T("La dernière sauvegarde a échoué.", "The last backup failed.") : reglee ? T("La copie hors de la machine manque ou est trop ancienne.", "The copy outside the machine is missing or too old.") : T("Vos sauvegardes sont seulement sur cette machine.", "Your backups are only on this machine."),
        d: rate ? T("Rien de nouveau n’est mis à l’abri depuis.", "Nothing new has been put in safety since.") : T("Si son disque lâche, le hub et ses copies récentes partent ensemble.", "If its disk fails, the hub and its recent copies go together."),
        a: x.ad ? (rate ? '<a href="sauvegarde.html">' + T("Sauvegarde et restauration", "Backup and restore") :
          '<a href="sauvegarde.html#sauv-ordinateur">' + T("Sauvegarder sur mon ordinateur", "Back up to my computer")) + "</a>" : "" });
    }
    if (fond && !fond.ok) { l.push({ k: "fond", n: "err", ic: IC.relancer, t: T("Les tâches de fond du hub sont arrêtées.", "The hub’s background tasks are stopped."), d: T("La surveillance des bases, la collecte et l’envoi des alertes attendent. Le hub les relance seul.", "Base monitoring, data collection and alert sending are waiting. The hub restarts them by itself."), a: '<a class="btx" href="alertes.html">' + T("Voir l’alerte", "See the alert") + "</a>",
      plus: "<p>" + T("Si cela dure, lire la cause sur la machine, dans le dossier du hub :", "If this lasts, read the cause on the machine, in the hub’s folder:") + "</p>" + cmd("docker compose logs --tail 50 backoffice") }); }
    if (x.bride) { l.push({ k: "bride", n: "err", ic: IC.temp, t: T("La machine se bride.", "The machine is slowing itself down."), d: T("Alimentation trop faible ou trop de chaleur. Utiliser l’alimentation officielle, un câble court, et dégager le boîtier.", "Weak power supply or too much heat. Use the official power supply, a short cable, and clear the case."), a: "" }); }
    if (!x.svc.length) { l.push({ k: "svc", n: "warn", ic: IC.host, t: T("L’état des services est inconnu.", "The state of the services is unknown."), d: T("L’agent de la machine n’a pas pu lire Docker.", "The machine agent could not read Docker."), a: "" }); }
    if (x.data.clock && x.data.clock.synchronized === false) { l.push({ k: "heure", n: "warn", ic: VR.I.horloge, t: T("La machine n’est pas à l’heure.", "The machine’s clock is not in sync."), d: T("Les dates des mesures et des alertes peuvent être fausses.", "Dates of measurements and alerts may be wrong."), a: "" }); }
    var feu = pareFeu(x)[2];
    if (feu === "absent" || feu === "temporary") {
      var absent = feu === "absent";
      l.push({ k: "pare-feu", n: "warn", ic: IC.host,
        t: absent ? T("Le pare-feu du hub n’est pas chargé.", "The hub firewall is not loaded.") :
          T("Vérifiez la confirmation du pare-feu.", "Check the firewall confirmation."),
        d: T("Vérifiez les règles sur le serveur.", "Check the rules on the server.") +
          cmd("sudo rtkc-pare-feu etat") +
          (absent ? T("Si les règles manquent, appliquez-les.", "If the rules are missing, apply them.") +
            cmd("sudo rtkc-pare-feu appliquer") : "") +
          T("Gardez la première session SSH ouverte. Testez une nouvelle connexion. Si elle réussit, confirmez dans les deux minutes après l’application.",
            "Keep the first SSH session open. Test a new connection. If it succeeds, confirm within two minutes of applying the rules.") +
          cmd("sudo rtkc-pare-feu confirmer"), a: "" });
    }
    // Conseils du hub non repris au-dessus : rien n'est perdu. « category » existe pour les disques ; ailleurs, seul le titre distingue.

    function seuil(m) { return m.n==="warn" || m.n==="err"; }
    var pris = {disque:seuil(x.mes[2]),processeur:seuil(x.mes[0]),memoire_vive:seuil(x.mes[1]),
      refroidissement:seuil(x.mes[3]),bridage:x.bride,redemarrage:x.up.reboot_required,
      service_instable:x.enMaj || x.svc.some(function(s){return s.c.restarts>=3 && !s.off;}),
      sauvegarde:x.sauv.n!=="ok"};
    var CAT = { stockage_smart: [T("Un disque montre des signes d’usure.", "A disk shows signs of wear."), T("Faire une copie, puis prévoir son remplacement.", "Make a copy, then plan its replacement.")], stockage_plein: [T("Un autre disque est presque plein.", "Another disk is nearly full."), ""], stockage_place: [T("Des données importantes sont sur la carte SD.", "Important data is on the SD card."), T("Un SSD est branché : elles y seraient plus à l’abri.", "An SSD is connected: they would be safer there.")] };
    (x.h.suggestions || []).forEach(function(g,i){
      if (!["warn","crit"].includes(g.level) || (Object.hasOwn(pris,g.code) && pris[g.code])) {return;}
      var disque = /^stockage_/.test(g.code);
      var total = x.data.disks?.[0]?.total_bytes;
      // Petite partition du disque du hub (/boot…) : même disque, pas « un autre ».
      var meme = g.code === "stockage_plein" && Number.isFinite(total) ? (x.data.storage?.disks || []).find(function(d) {
        return d.device && String(g.detail).startsWith(d.device + " :") &&
          (d.volumes || []).some(function(v) { return v.total_bytes === total; });
      }) : null;
      if (pris.disque && meme) { return; }
      var conseil = meme ? [T("Une partition du disque " + esc(meme.device) + " est presque pleine.", "A partition of disk " + esc(meme.device) + " is nearly full."), ""] :
        Object.hasOwn(CAT,g.code) ? CAT[g.code] : null, detail = esc(traduire(g.detail,x.lg));
      l.push({k:"h"+i,n:g.level==="crit"?"err":"warn",ic:disque?IC.disk:VR.I.alerte,
        t:conseil ? conseil[0] : esc(traduire(g.title,x.lg)), d:conseil ? [conseil[1], detail && "(" + detail + ")"].filter(Boolean).join(" ") : detail,
        a:disque?'<a class="btx" href="disques.html">'+T("Voir les disques","See the disks")+"</a>":""});
    });
    if (x.up.reboot_required) { l.push({ k: "reb", n: "warn", ic: IC.relancer, t: T("Un redémarrage est demandé.", "A restart is requested."), d: T("Une mise à jour du système l’attend.", "A system update is waiting for it."), a: x.bouton(T("Redémarrer…", "Restart…"), "reboot") }); }
    return l.sort(function (a, b) { return (a.n === "err" ? 0 : 1) - (b.n === "err" ? 0 : 1); });
  }

  function verdict(x, c) {
    var T = x.T, cl = "ok", ic = VR.I.coche, t, d, a = "";
    var on = x.data.uptime_s, allume = typeof on === "number" ? T("Allumée depuis ", "Up for ") + x.duree(on) + "." : "";
    var err = c.filter(function (k) { return k.n === "err"; }).length;
    if (!x.l) { cl = "inc"; ic = VR.I.inconnu; t = x.h ? T("État inconnu : aucun relevé de la machine.", "Unknown state: no reading from the machine.") : T("État inconnu : lecture impossible.", "Unknown state: could not be read."); d = x.h ? T("Le service « Agent de la machine » n’a encore rien envoyé.", "The “Machine agent” service has not sent anything yet.") : T("Le hub n’a pas répondu. Nouvel essai dans 30 secondes.", "The hub did not answer. Trying again in 30 seconds."); }
    else if (x.vieux && !x.enMaj) { cl = "inc"; ic = VR.I.inconnu; t = T("État inconnu : plus aucun relevé depuis " + x.duree(x.dep) + ".", "Unknown state: no reading for " + x.duree(x.dep) + "."); d = T("Le hub répond, mais l’agent qui mesure la machine s’est tu. Ce qui suit date de " + hm(x.l.at) + ".", "The hub responds, but the agent that measures the machine went silent. What follows dates from " + hm(x.l.at) + "."); }
    else if (x.enMaj && !err) { cl = "maj"; ic = IC.maj; t = x.muetteMaj ? T("La mise à jour ne donne plus de nouvelles.", "The update has gone quiet.") : T("Rien à faire pendant la mise à jour.", "Nothing to do during the update."); d = x.muetteMaj ? T("La marche à suivre est en haut de la page.", "What to do is at the top of the page.") : T("Un service peut s’arrêter un instant : c’est normal.", "A service may stop for a moment: this is normal."); }
    else if (c.length) { var seule = c.length === 1 && c[0].k === "sauv" && !err && !x.manque.length; cl = err ? "err" : seule ? "ok" : "warn"; ic = err ? IC.croix : seule ? VR.I.coche : VR.I.alerte; t = err ? T("La machine a un problème.", "The machine has a problem.") : seule ? T("La machine va bien. Une chose à régler.", "The machine is fine. One thing to set up.") : T("À surveiller.", "Needs watching."); d = seule ? T("Vos sauvegardes, ci-dessous. ", "Your backups, below. ") + allume : T(c.length + (c.length > 1 ? " choses à faire, ci-dessous. " : " chose à faire, ci-dessous. "), c.length + (c.length > 1 ? " things to do, below. " : " thing to do, below. ")) + (x.manque.length ? T("Non mesuré : ", "Not measured: ") + x.manque.join(", ") + ". " : "") + allume; }
    else if (x.manque.length) { cl = "inc"; ic = VR.I.inconnu; t = T("Rien d’anormal dans ce qui est mesuré.", "Nothing wrong in what is measured."); d = T("Non mesuré : ", "Not measured: ") + x.manque.join(", ") + ". " + allume; }
    else { t = T("La machine va bien.", "The machine is fine."); d = T("Rien à faire. ", "Nothing to do. ") + allume; }
    var r = x.l && !x.vieux ? '<span class="rel">' + VR.point("ok", T("relevé ", "read ") + x.ilya(x.dep)) + "</span>" : x.l ? '<span class="rel">' + VR.point("mut", T("dernier relevé ", "last reading ") + hm(x.l.at)) + "</span>" : "";
    if (x.st.request && x.l && !x.vieux && Date.now()-Date.parse(x.st.requested_at)<=600000) { d = (x.st.request === "reboot" ? T("Un redémarrage est demandé : il part dans 5 minutes au plus. ", "A restart was requested: it starts within 5 minutes. ") : T("Une action est en attente, voir Entretien. ", "An action is pending, see Upkeep. ")) + (c.length ? d : ""); }
    // Une balise par état autour de l'icône : sans elle, le rendu partiel (coquille.js, GRAPHE_MS) garde l'ancienne icône jusqu'à une minute.
    return '<div class="ver ' + cl + '" role="' + (cl === "err" ? "alert" : "status") + '">' + "<etat-" + cl + ">" + VR.ico(ic, { taille: 28, trait: "2" }) + "</etat-" + cl + ">" + "<p><b>" + t + "</b><span>" + d + "</span></p>" + a + r + "</div>";
  }
  function aFaire(x, c) {
    var T = x.T;
    if (!x.h || (x.vieux && x.enMaj)) { return ""; }
    if (!x.l && x.h.agent_configured === false) { return S.message("mut",TextesHote[x.lg].agentAbsentTxt); }
    if (x.vieux || !x.l) {
      return '<section class="p"><ul class="cst"><li class="inc">' + '<span class="ri">' + VR.ico(IC.host, { taille: 20 }) + "</span><div><b>" + T("Relancer l’agent de la machine", "Restart the machine agent") + "</b><p>" + T("Les corrections ne dépendent pas de lui. Sur la machine, dans le dossier du hub :", "Corrections do not depend on it. On the machine, in the hub’s folder:") + '</p><code class="cmd">docker compose logs --tail 50 host</code><code class="cmd">docker compose up -d host</code></div></li></ul></section>';
    }
    if (!c.length) { return ""; }
    return '<section class="p">' + VR.tete("alerte", T("À faire sur la machine", "To do on the machine"), String(c.length)) + '<ul class="cst">' + c.map(function (k) {
      return '<li class="' + k.n + '"><span class="ri">' + VR.ico(k.ic, { taille: 20 }) + "</span><div><b>" + k.t + "</b><p>" + k.d + "</p>" +
        (k.plus ? '<details class="qf" data-qf="' + k.k + '"' + (faire[k.k] ? " open" : "") + "><summary>" + T(k.a && k.k === "disk" ? "Autres solutions" : "Que faire", k.a && k.k === "disk" ? "Other options" : "What to do") + "</summary>" + k.plus + "</details>" : "") + "</div>" + (k.a ? '<div class="cact">' + k.a + "</div>" : "") + "</li>";
    }).join("") + "</ul></section>";
  }

  // ---- mesures
  function chemin(d, k, max, L, H) {
    var pts = (d.histoire && d.histoire.points) || [], t1 = Date.now(), t0 = t1 - 86400000, saut = ((d.histoire && d.histoire.bucket_s) || 240) * 3000, s = [], cur = null, prec = 0;
    pts.forEach(function (p) {
      var v = p[k], t = Date.parse(p.at);
      if (typeof v !== "number" || !Number.isFinite(t) || t>t1 || t < t0) { cur = null; return; }
      if (!cur || t - prec > saut) { cur = []; s.push(cur); }
      cur.push([((t - t0) / 86400000 * L).toFixed(1), (H - Math.min(max, Math.max(0, v)) / max * (H - 4) - 1).toFixed(1)]); prec = t;
    });
    return { ligne: s.map(function (c) { return "M" + c.map(function (q) { return q.join(" "); }).join("L"); }).join(""), aire: s.filter(function (c) { return c.length > 1; }).map(function (c) { return "M" + c[0][0] + " " + H + "L" + c.map(function (q) { return q.join(" "); }).join("L") + "L" + c[c.length - 1][0] + " " + H + "Z"; }).join(""), n: s.reduce(function(n,c){return n+c.length;},0), seg: s };
  }
  var CLE = { cpu: "cpu_pct", mem: "mem_used_pct", disk: "disk_used_pct", temp: "temp_c" };
  function tuiles(x, d) {
    var T = x.T;
    return '<section class="mes" aria-label="' + T("Mesures de la machine", "Machine measurements") + '">' + x.mes.map(function (m) {
      var inc = x.vieux || typeof m.v !== "number", o = ouvert === m.k, max = 100, c = chemin(d, CLE[m.k], max, 300, 44), pos = Math.min(100, (m.v || 0) / max * 100);
      var mot = inc ? (x.vieux ? T("inconnu", "unknown") : T("non mesurée", "not measured")) : m.n === "err" ? T("trop haut", "too high") : m.n === "warn" ? T("à surveiller", "to watch") : m.k === "temp" && x.bride ? T("machine bridée", "slowed down") : T("normal", "normal"), et = m.k === "temp" && x.bride && m.n === "ok" ? "err" : m.n;
      return '<button type="button" class="me m-' + m.k + " " + (inc ? "inc" : et) + '" data-m="' + m.k + '" aria-expanded="' + o + '"><span class="mh"><span class="nic">' + VR.ico(IC[m.k], { taille: 20, trait: "1.9" }) + "</span><b>" + m.nom + '</b><span class="ch" aria-hidden="true"></span></span>' +
        '<span class="mv">' + (inc ? "<b>?</b>" : "<b>" + x.n(Math.round(m.v)) + "</b><i>" + m.u + "</i>") + '<span class="mot">' + VR.point(inc ? "mut" : et, mot) + "</span></span>" +
        '<span class="jau" aria-hidden="true">' + (inc ? "" : '<i style="width:' + pos + '%"></i>') + '<u style="left:' + m.w / max * 100 + '%"></u></span>' +
        '<span class="ms">' + (x.vieux && typeof m.v === "number" ? T("était à ", "was ") + x.n(Math.round(m.v)) + " " + m.u + T(" à ", " at ") + hm(x.l.at) : typeof m.v !== "number" ? T("cette machine ne la donne pas", "this machine does not provide it") : m.sous) + "</span>" +
        '<svg class="spk" viewBox="0 0 300 44" preserveAspectRatio="none" aria-hidden="true"><path class="ai" d="' + c.aire + '"/><path class="li2" d="' + c.ligne + '" vector-effect="non-scaling-stroke"/></svg>' + (c.n && c.n < 15 ? '<span class="spt">' + T("la courbe se remplit", "the curve is filling up") + "</span>" : "") + '</button>' + (o ? detail(x, d, m) : "");
    }).join("") + "</section>";
  }
  function dl(l) { return "<dl>" + l.filter(Boolean).map(function (k) { return "<div><dt>" + k[0] + "</dt><dd>" + k[1] + "</dd></div>"; }).join("") + "</dl>"; }
  function detail(x, d, m) {
    var T = x.T, L = 1000, H = 150, c = chemin(d, CLE[m.k], 100, L, H), y = H - m.w / 100 * (H - 4) - 1, l = x.l, sto = x.data.storage || {};
    var fin = Date.now();
    var vals = ((d.histoire && d.histoire.points) || []).filter(function(p) {
      var t=Date.parse(p.at);return t<=fin && t>=fin-86400000;
    }).map(function (p) { return p[CLE[m.k]]; }).filter(function (v) { return typeof v === "number"; });
    var heures = [24, 18, 12, 6, 0].map(function (h) { return "<span>" + (h ? hm(new Date(Date.now() - h * 3600000).toISOString()) : T("maintenant", "now")) + "</span>"; }).join("");
    var g = vals.length ? '<div class="gr"><div class="gt"><span>' + T("24 dernières heures", "last 24 hours") + "</span><span>" + T("le plus bas ", "lowest ") + x.n(Math.round(Math.min.apply(null, vals))) + " " + m.u + T(" · le plus haut ", " · highest ") + x.n(Math.round(Math.max.apply(null, vals))) + " " + m.u + '</span></div><div class="gz"><svg viewBox="0 0 1000 150" preserveAspectRatio="none" role="img" aria-label="' + m.nom + T(" sur 24 heures", " over 24 hours") + '"><path class="ai" d="' + c.aire + '"/><path class="seu" d="M0 ' + y + 'H1000" vector-effect="non-scaling-stroke"/><path class="li2" d="' + c.ligne + '" vector-effect="non-scaling-stroke"/></svg><span class="sl" style="top:' + (y / H * 100) + '%">' + T("à surveiller dès ", "to watch from ") + m.w + " " + m.u + '</span></div><div class="gx">' + heures + "</div></div>" : '<p class="nt">' + T("Pas de courbe : valeur non mesurée.", "No curve: value not measured.") + "</p>";
    var f = "", tri = function (k) { return x.svc.filter(function (s) { return typeof s.c[k] === "number"; }).sort(function (a, b) { return b.c[k] - a.c[k]; }).slice(0, 3); };
    if (m.k === "cpu") { f = dl([[T("Les plus gourmands (% d’un cœur)", "Biggest users (% of one core)"), tri("cpu_pct").map(function (s) { return esc(s.nom) + " " + x.n(s.c.cpu_pct, 1) + " %"; }).join("<br>")], [T("Charge sur 1 min", "Load over 1 min"), (l.load_1 == null ? "?" : x.n(l.load_1, 1)) + T(" pour ", " for ") + (x.inv.cpus || "?") + T(" cœurs", " cores")], [T("Modèle", "Model"), esc(x.inv.model || T("inconnu", "unknown"))]]); }
    if (m.k === "mem") { f = dl([[T("Les plus gourmands", "Biggest users"), tri("mem_bytes").map(function (s) { return esc(s.nom) + " " + x.o(s.c.mem_bytes); }).join("<br>")], [T("Utilisée", "Used"), m.sous], [T("Débordement sur le disque", "Overflow to disk"), (l.swap_used_pct == null ? "?" : x.n(Math.round(l.swap_used_pct))) + " %"]]); }
    if (m.k === "temp") { f = dl([[T("Ralentissement", "Slowdown"), l.throttled == null ? T("non mesuré", "not measured") : l.throttled ? T("oui : chaleur ou alimentation", "yes: heat or power supply") : T("non", "no")]]); }
    if (m.k === "disk") {
      var db = x.h.db || {}, SM = { passed: T("bon", "good"), failed: T("défaut", "failure"), warning: T("à vérifier", "to check") };
      f = dl([].concat((x.data.disks || []).map(function (k) { return [T("Libre", "Free"), x.o(k.free_bytes) + T(" sur ", " of ") + x.o(k.total_bytes)]; }), (sto.disks || []).map(function (k) { return [T("Santé du disque", "Disk health"), esc(k.kind) + " · " + (SM[k.smart] || T("inconnue", "unknown"))]; }), [[T("Base de données", "Database"), Number.isFinite(db.size_bytes) ? x.o(db.size_bytes) : T("inconnu", "unknown")]] )) +
        '<details class="qf"><summary>' + T("Les plus grosses tables", "Largest tables") + "</summary>" + dl((db.tables || []).slice(0, 8).map(function (t) { return ['<span class="mp">' + esc(t.table) + "</span>", x.o(t.bytes) + " · " + x.n(t.rows) + " " + T("lignes", "rows")]; })) + '</details><div class="dl"><a class="li" href="disques.html">' + T("Disques et déplacement", "Disks and move") + VR.ico(VR.I.fleche, { taille: 15, trait: "2" }) + '</a><a class="li" href="statistiques.html">' + T("Durée gardée des mesures", "How long measurements are kept") + VR.ico(VR.I.fleche, { taille: 15, trait: "2" }) + "</a></div>";
    }
    (x.h.suggestions || []).forEach(function(g) {
      if (g.level!=="info") { return; }
      if ((m.k==="mem" && g.code==="marge_memoire") ||
          (m.k==="disk" && ["stockage_smart","stockage_inventaire","base_donnees"].includes(g.code))) {
        f+='<p class="nt">'+esc(traduire(g.title,x.lg))+" : "+esc(traduire(g.detail,x.lg))+'</p>';
      }
    });
    return '<div class="med m-' + m.k + (x.vieux ? " inc" : "") + '" role="region" aria-label="' + m.nom + '">' + g + f + "</div>";
  }

  // ---- services (tableau des conteneurs et page Ressources, fondus)
  function services(x) {
    var T = x.T, arr = x.svc.filter(function (s) { return s.n === "err" && !s.mal; }).length, malades = x.svc.filter(function (s) { return s.mal; }).length, ko = arr + malades, tot = x.inv.mem_total_bytes, ok = x.svc.filter(function(s){return s.n !== "inc";}).length - ko;
    var max = Math.max(1,...x.svc.map(function (s) { return s.c.mem_bytes || 0; }));
    var li = x.svc.map(function (s) {
      var inc = typeof s.c.mem_bytes !== "number" || x.vieux;
      return '<li class="sv v-' + esc(s.k) + " " + s.n + '"><span class="nic">' + VR.ico(IC[s.k] || (/ginan/.test(s.k) ? IC.ssr : IC.host), { taille: 18, trait: "1.9" }) + '</span><span class="sn"><b>' + esc(s.nom) + "</b><small>" + esc(s.dit) + '</small></span><span class="se">' + VR.point(s.n === "inc" ? "mut" : s.n, s.mot) + "</span>" +
        '<span class="sb"><span class="jau" aria-hidden="true">' + (inc ? "" : '<i style="width:' + Math.max(1.5, s.c.mem_bytes / max * 100) + '%"></i>') + '</span></span><span class="sm mp">' + (inc ? "–" : x.o(s.c.mem_bytes)) + '</span><span class="sc mp">' + (x.vieux || typeof s.c.cpu_pct !== "number" ? "–" : x.n(s.c.cpu_pct, 1) + " %") + "</span></li>";
    }).join("");
    var tab = '<details class="plus tech"><summary>' + T("Détails techniques", "Technical details") + " <span>" + T("version, redémarrages, limites", "version, restarts, limits") + '</span></summary><div class="tbl"><table><thead><tr><th>' + [T("Service", "Service"), "Image", T("Redémarrages", "Restarts"), T("Depuis", "Since"), T("Processeur permis", "CPU allowed"), T("Mémoire permise", "Memory allowed")].join("</th><th>") + "</th></tr></thead><tbody>" +
      x.svc.map(function (s) { return '<tr><td class="m">' + esc(s.k) + "</td><td>" + esc(s.c.image) + '</td><td class="m">' + (s.c.restarts==null?"?":x.n(s.c.restarts)) + '</td><td class="m">' + S.quand(s.c.started_at, x.lg) + '</td><td class="m">' + (s.c.cpu_limit == null ? "?" : s.c.cpu_limit ? x.n(s.c.cpu_limit) + T(" cœurs", " cores") : T("sans limite", "no limit")) + '</td><td class="m">' + (s.c.mem_limit_bytes == null ? "?" : s.c.mem_limit_bytes && (!tot || s.c.mem_limit_bytes < tot) ? x.o(s.c.mem_limit_bytes) : T("sans limite", "no limit")) + "</td></tr>"; }).join("") + "</tbody></table></div></details>";
    var liste = '<ul class="svs">' + li + "</ul>";
    if (!x.l) { liste = '<p class="nt">' + T("Aucun relevé disponible pour les services.", "No service readings available.") + "</p>"; tab = ""; }
    else if (!x.svc.length) { liste = '<p class="nt">' + T("L’agent n’a pas pu les lire.", "The agent could not read them.") + "</p>"; tab = ""; }
    else if (x.vieux) { liste = '<p class="nt">' + T("Plus de nouvelles depuis " + hm(x.l.at) + ". Ils tournent peut-être très bien.", "No news since " + hm(x.l.at) + ". They may be running just fine.") + '</p><details class="qf"><summary>' + T("Les " + x.svc.length + " services connus", "The " + x.svc.length + " known services") + "</summary>" + liste + "</details>"; }
    return '<section class="p" id="services">' + VR.tete("courbe", "Services", x.vieux || !x.svc.length ? T("inconnus", "unknown") : ko ? (arr ? arr + T(arr > 1 ? " arrêtés" : " arrêté", " stopped") + " · " : "") + (malades ? malades + T(" en défaut", " unhealthy") + " · " : "") + ok + T(" en marche", " running") : ok + T(" en marche", " running")) +
      '<div class="svt" aria-hidden="true"' + (x.vieux || !x.svc.length ? " hidden" : "") + '><span></span><span></span><span></span><span>' + T("Mémoire", "Memory") + "</span><span></span><span>" + T("% d’un cœur", "% of a core") + '</span></div>' + liste + tab + "</section>";
  }

  function autour(x, d) {
    var T = x.T, n = x.up.apt_count, k = x.data.clock, r = d.red, pair = r && r.report && r.report.hub ? r.report.hub.peer_healthy : null;
    var paq = x.vieux ? ["inc", T("inconnu", "unknown")] : typeof n !== "number" ? ["inc", T("non vérifié", "not checked")] : n ? ["info", n + T(n > 1 ? " paquets du système à installer" : " paquet du système à installer", n > 1 ? " system packages to install" : " system package to install")] : ["ok", T("système à jour", "system up to date")];
    var sec = !r ? ["inc", T("inconnue", "unknown")] : r.state === "unconfigured" ? ["inc", T("aucune : pas réglée", "none: not set up")] : r.state === "recent" ? (pair === true ? ["ok", T("répond", "responding")] : pair === false ? ["err", T("ne répond pas", "not responding")] : ["inc", T("état inconnu", "state unknown")]) : ["warn", T("rapport indisponible", "report unavailable")];
    var heu = x.vieux || !k ? ["inc", T("inconnue", "unknown")] : k.synchronized === true ? ["ok", T("à l’heure", "in sync") + (typeof k.esterror_ms === "number" ? T(", à ", ", within ") + x.n(k.esterror_ms, 2) + " ms" + T(" près", "") : "")] : k.synchronized === false ? ["warn", T("pas synchronisée", "not synchronised")] : ["inc", T("non mesurée", "not measured")];
    var L = function (c, ic, t, e, h) { var i = '<span class="ri c-' + c + '">' + VR.ico(ic, { taille: 18 }) + "</span><span><b>" + t + "</b>" + VR.point(e[0] === "inc" || e[0] === "info" ? "mut" : e[0], e[1]) + "</span>"; return h ? '<a href="' + h + '">' + i + VR.ico(VR.I.fleche, { taille: 16 }) + "</a>" : "<div" + (c === "h" && raison(x) ? ' title="' + esc(raison(x)) + '"' : "") + ">" + i + "</div>"; };
    // Tâches de fond : dites par le hub lui-même, pas par l'agent de la machine (à jour même si x.vieux).
    var f = x.h.background_tasks, signe = f && Date.parse(f.last_sign_at), vu = Number.isFinite(signe) ? T(", dernier signe de vie ", ", last sign of life ") + x.ilya(Math.max(0, (Date.now() - signe) / 1000)) : "";
    var fond = f && [f.ok ? "ok" : "err", (f.ok ? T("en marche", "running") : T("arrêtées", "stopped")) + vu + (f.stops ? T(" ; arrêts depuis le démarrage du hub : ", "; stops since the hub started: ") + x.n(f.stops) : "")];
    return '<section class="p">' + VR.tete("reglages", T("Autour de la machine", "Around the machine")) + '<div class="aut">' + (fond ? L("s", IC.relancer, T("Tâches de fond", "Background tasks"), fond, "alertes.html") : "") + L("b", IC.backup, T("Sauvegarde", "Backup"), [x.sauv.n, x.sauv.t], x.ad ? "sauvegarde.html" : "") + L("m", IC.maj, T("Mises à jour", "Updates"), paq, "mises-a-jour.html") + L("s", IC.secours, T("Machine de secours", "Standby machine"), sec, "secours.html#etat") + L("h", VR.I.horloge, T("Heure", "Clock"), heu) +
      L("s", IC.host, T("Pare-feu", "Firewall"), pareFeu(x)) + "</div></section>";
  }


  function attente(x) {
    var a = x.st, T = x.T;
    if (Date.now()-Date.parse(a.requested_at)>600000) {
      return T("Trop ancienne : la machine ne la fera plus. À redemander.","Too old: the machine will no longer run it. Ask again.");
    }
    if (x.vieux) {return T("Pas encore prise : l’agent ne répond plus.","Not picked up yet: the agent no longer responds.");}
    return T("Part dans 5 minutes au plus.","Starts within 5 minutes.");
  }
  function ligneRapport(x) {
    var T=x.T;
    return '<div id="rapport" tabindex="-1"><b>'+T("Rapport technique","Technical report")+
      '</b><p>'+T("Un fichier texte à envoyer vous-même à la personne qui vous aide. Sans nom, position, adresse ni mot de passe.",
        "A text file to send yourself to the person helping you. No name, position, address or password. The file is in French.")+
      '</p><div class="rt-actions">'+S.bouton(T("Voir le rapport…","View the report…"),{act:"rapport"})+
      S.bouton(T("Signaler un problème","Report a problem"),{act:"signaler"})+'</div><small>'+
      T("Pour une faille de sécurité, utilisez le signalement privé indiqué dans SECURITY.md.",
        "For security issues, use private reporting as described in SECURITY.md.")+'</small></div>';
  }

  // Reconstruire tous les libellés. Aucune ligne du rapport n'est transmise telle quelle.
  function lienProbleme(texte) {
    var version = /^version : (\d{1,5}\.\d{1,5}\.\d{1,5}(?:-(?:rc|beta|alpha)\.?\d{1,4})?)$/m.exec(texte);
    var machine = "Autre / Other";
    if (/^modèle : Raspberry Pi [345] \/ architecture : aarch64$/m.test(texte)) { machine = "Raspberry Pi (64 bits / 64-bit)"; }
    else if (/^modèle : Raspberry Pi [345] \/ architecture : armv7l$/m.test(texte)) { machine = "Raspberry Pi (32 bits / 32-bit)"; }
    else if (/^modèle : .* \/ architecture : x86_64$/m.test(texte)) { machine = "PC x86_64"; }
    var url = new URL("https://github.com/rtk-community/rtkc-hub/issues/new");
    var p = url.searchParams;
    p.set("template","probleme.yml");
    p.set("version",version ? version[1] : "");
    p.set("machine",machine);
    var codes = ["RAM","LATENCY","RECONNECT","RESTART","PROBE","HOST","DISK","CLOCK","QUEUE","TASK"];
    var noms = ["mémoire","retards","reconnexions","redémarrages","essais internes","machine","disque","horloge","files","tâches"];
    var lignes = texte.split("== Signes ==\n").pop().split("\n== ")[0].split("\n"), liste = [];
    noms.forEach(function (nom,i) {
      if (lignes.includes("[GRAVE] "+nom)) { liste.push(codes[i]+" = GRAVE"); }
      else if (lignes.includes("[À SURVEILLER] "+nom)) { liste.push(codes[i]+" = À SURVEILLER"); }
    });
    p.set("observe",liste.join("\n"));
    while (url.href.length >= 2000 && liste.length) {
      liste.pop();
      p.set("observe",liste.concat("suite dans le rapport").join("\n"));
    }
    return url.href;
  }

  function preparer(b, o, T, signaler) {
    var titre = signaler ? T("Signaler un problème","Report a problem") : T("Rapport technique","Technical report");
    var fermer = [T("Fermer","Close")];
    var attente = S.dialogue(titre,"<p role=\"status\">"+T("Préparation du rapport…","Preparing the report…")+"</p>",[fermer],b);
    o.api("/api/v1/host/technical-report",{texte:true}).then(function (texte) {
      if (!attente || !attente.isConnected) { return; }
      if (typeof texte !== "string" || !texte.startsWith("RAPPORT TECHNIQUE RTKC\nformat : 1\nproduit : hub\n") ||
          !texte.endsWith("\nFIN DU RAPPORT\n")) { throw new Error("format"); }
      if (signaler) {
        var href = lienProbleme(texte);
        var v = S.dialogue(titre,"<p>"+T("Ce que vous envoyez sera public. Relisez avant d’envoyer.",
          "What you send will be public. Review it before submitting.")+"</p>",
          [[T("Annuler","Cancel")],[T("Ouvrir GitHub","Open GitHub")]],b);
        var bouton = v.querySelector(".pied button:last-child"), lien = document.createElement("a");
        lien.target = "_blank"; lien.rel = "noopener noreferrer"; lien.href = href;
        lien.textContent = bouton.textContent; lien.className = "rt-lien";
        bouton.replaceWith(lien);
        v.querySelector('.pied button').focus();
        return;
      }
      var date = /^établi le : (\d{4})-(\d\d)-(\d\d) (\d\d):(\d\d) UTC$/m.exec(texte);
      var nom = "rapport-technique-hub-" + (date ? date[1]+date[2]+date[3]+"-"+date[4]+date[5] : "utc") + ".txt";
      var dlg = S.dialogue(titre,"<p>"+T("Voici tout le fichier. Rien n’est envoyé. Vous le téléchargez, puis vous choisissez à qui le donner.",
        "This is the whole file. Nothing is sent. You download it, then choose who to give it to. The file is in French.")+
        '</p><pre class="rt-texte" lang="fr" tabindex="0">'+Vigie.esc(texte)+"</pre>",
        [fermer,[T("Télécharger","Download"),{plein:true},function () {
          var a = document.createElement("a");
          var fichier = URL.createObjectURL(new Blob([texte],{type:"text/plain;charset=utf-8"}));
          a.download=nom; a.href=fichier; a.click();
          setTimeout(function () { URL.revokeObjectURL(fichier); },30000);
        }]],b);
      dlg.querySelector(".pied button").focus();
    }).catch(function (e) {
      if (!attente || !attente.isConnected) { return; }
      var message = e.statut === 409 ? T("Un rapport est déjà en préparation. Réessayez dans un instant.",
        "A report is already being prepared. Try again in a moment.") :
        T("Le rapport n’a pas pu être fait. Rien n’a été téléchargé.","The report could not be made. Nothing was downloaded.");
      S.dialogue(titre,'<p role="alert">'+message+"</p>",[fermer],b);
    });
  }

  function entretien(x) {
    var T=x.T, st=x.st, la=st.last_action, B=x.bouton;
    var nom=function(a){return esc(nomAction(a,TextesHote[x.lg]));};
    return '<section class="p" id="entretien">' + VR.tete("recharger", T("Entretien", "Upkeep")) + S.annonce("page") +
      (!x.ad ? '<p class="nt">'+T("Réservé à l’administrateur.","Administrators only.")+'</p>' :
      ligneRapport(x) + '<div class="ent" id="nettoyer" tabindex="-1"><div><b>' + T("Nettoyer", "Clean up") + "</b><small>" + T("Libère de la place. Rien ne s’arrête.", "Frees space. Nothing stops.") + "</small></div>" + B(T("Nettoyer…", "Clean up…"), "prune") + "</div>" +
      '<div class="ent" id="redemarrer" tabindex="-1"><div><b>' + T("Redémarrer", "Restart") + "</b><small>" + T("Coupe bases et rovers une à deux minutes.", "Cuts bases and rovers for one to two minutes.") + "</small></div>" + B(T("Redémarrer…", "Restart…"), "reboot") + "</div>" + (x.vieux ? '<p class="nt">' + T("Boutons grisés : l’agent transmet ces demandes, et il ne répond plus.", "Greyed out: the agent passes on these requests, and it no longer responds.") + "</p>" : "") + S.gele(x.lg)) +
      (st.request ? '<div class="ent att" role="status"><div><b>' + T("En attente : ", "Pending: ") + nom(st.request) + (st.requested_by ? T(" · par "," · by ") + esc(st.requested_by) : "") + "</b><small>" + attente(x) + "</small></div>" + (x.ad ? S.bouton(T("Annuler","Cancel"),{act:"annuler",maj:/^hub-update(@|$)/.test(st.request) && "annuler",desactive:/^hub-update(@|$)/.test(st.request) && !!st.request_sent_at}) : "") + "</div>" : "") +
      '<p class="nt">' + (la ? T("Dernière action : ", "Last action: ") + nom(la.action).toLowerCase() + ", " + S.quand(la.finished_at, x.lg) + ", " + S.bilan(la, x.lg) + ". " + '<button type="button" class="lb" data-sortie>' + T("Voir le compte rendu", "See the report") + "</button>" : T("Aucune action demandée jusqu’ici.", "No action requested so far.")) + "</p></section>";
  }

  function servicesLus(cs) {
    return Array.isArray(cs) ? cs.filter(function(c) { return c && typeof c === "object" && !Array.isArray(c); }) : [];
  }
  function etatLu(c) { return typeof c.state === "string" && !!c.state.trim(); }
  function raison(x) {
    var k = x.data.clock;
    return k && typeof k.synchronized !== "boolean" && TextesHote[x.lg].horlogeLue?.[k.reason] || "";
  }
  // « 1.0.0-rc.1 » quand l'étiquette installée est une candidate de cette version, comme dans le rapport technique.
  // Sans relevé depuis une heure, elle ne compte pas : le hub a pu être mis à jour depuis.
  function versionHub(x) {
    var v = x.inv.hub_version, r = x.up.hub_releases || {}, tag = String(r.installed_tag);
    return v && !x.vieux && Math.abs(Date.now() - Date.parse(r.tried_at)) <= 3600000 && tag.indexOf("v" + v + "-rc.") === 0 ? tag.slice(1) : v;
  }
  function fiche(x) {
    var hor = x.data.clock || {};
    function debit(v) { return Number.isFinite(v) ? x.o(v) + "/s" : na; }
    var T = x.T, i = x.inv, l = x.l, cst = x.svc.filter(function (s) { return s.k === "caster"; })[0], na = T("inconnu", "unknown");
    return '<section class="p"><details class="plus"><summary>' + T("Fiche de la machine", "Machine details") + " <span>" + esc([i.hostname,i.model || i.arch].filter(Boolean).join(" · ")) + "</span></summary>" + '<div class="fic">' +
      dl([[T("Heure", "Clock"), [hor.synchronized === true ? T("à l’heure","in sync") : hor.synchronized === false ? T("pas synchronisée","not synchronised") : na,
          Number.isFinite(hor.esterror_ms) ? x.n(hor.esterror_ms,2) + " ms" : "", esc(raison(x))].filter(Boolean).join(" · ")],
        [T("Nom", "Name"), esc(i.hostname || na)], [T("Modèle", "Model"), esc(i.model || na)], [T("Système", "System"), esc(i.os || na)], [T("Noyau", "Kernel"), esc(i.kernel || na) + ", " + esc(i.arch || "")], ["Docker", esc(i.docker || na)], ["Hub", "version " + esc(versionHub(x) || na)], ["Caster", cst && cst.c.image_version ? "version " + esc(cst.c.image_version) : na],
        [T("Réseau", "Network"), T("reçu ", "in ") + debit(l.net_rx_bps) + T(" · envoyé ", " · out ") + debit(l.net_tx_bps)], [T("Dernier démarrage", "Last start"), (Number.isFinite(Date.parse(l.at)) && Number.isFinite(x.data.uptime_s) ? S.quand(new Date(Date.parse(l.at) - x.data.uptime_s * 1000).toISOString(), x.lg) : na)]]) +
      '<div class="tbl"><table style="min-width:480px"><thead><tr><th>' + [T("Carte réseau", "Network card"), T("État", "State"), T("Reçu", "In"), T("Envoyé", "Out"), T("Erreurs", "Errors")].join("</th><th>") + "</th></tr></thead><tbody>" + (x.data.ifaces || []).map(function (f) { return '<tr><td class="m">' + esc(f.name) + "</td><td>" + VR.point(f.state === "up" ? "ok" : "mut", f.state === "up" ? T("branchée", "connected") : f.state === "down" ? T("coupée", "down") : na) + '</td><td class="m">' + x.o(f.rx_bytes) + '</td><td class="m">' + x.o(f.tx_bytes) + '</td><td class="m">' + ([f.rx_errors,f.tx_errors,f.rx_dropped].every(Number.isFinite) ? x.n(f.rx_errors + f.tx_errors + f.rx_dropped) : "?") + "</td></tr>"; }).join("") + "</tbody></table></div></div></details></section>";
  }

  function contenu(lg, d) {
    S.debut();
    var x = lire(d, lg), c = x.l ? constats(x) : [];
    if (!x.l) { return ph(lg) + '<div class="srv">' + verdict(x, c) + aFaire(x, c) + services(x) +
      (x.ad ? '<section class="p">' + ligneRapport(x) + "</section>" : "") + "</div>"; }
    return ph(lg) + '<div class="srv">' + verdict(x, c) + aFaire(x, c) + tuiles(x, d) + '<div class="duo">' + services(x) + '<div class="col">' + autour(x, d) + entretien(x) + "</div></div>" + fiche(x) + "</div>";
  }
  Vigie.page({
    attente: function(lg) {
      return '<h1>' + (lg==="en" ? "Server" : "Serveur") + '</h1><section class="p" data-attente>' +
        (lg==="en" ? "Memory by service · Loading…" : "Mémoire par service · Chargement…") + "</section>";
    },
    onglet: "serveur.html", sous: "serveur.html", titre: { fr: "Serveur", en: "Server" }, intervalle: 30000,

    charger: async function(api) {
      var L = function(p){return S.lire(api,"/api/v1/"+p);};
      var r = await Promise.all([api("/api/v1/me"),L("host?detail=c"),L("host/history?hours=24"),L("host/redundancy"),L("overview")]);
      var d = {me:r[0],host:r[1],histoire:r[2],red:r[3],ov:r[4]};
      if (d.me.role === "admin") {
        var copies = await api("/api/v1/host/backups").catch(function () { return null; });
        d.derniereCopie = copies && copies.last_download_utc;
      }
      var cs = servicesLus(d.host?.last?.data?.containers);
      var arret = cs.filter(function(c){return etatLu(c) && c.state!=="running";}).map(function(c){return c.service;});
      if (arret.includes("vbsd")) {d.vbsOff = (await L("vbs"))?.enabled === false;}
      if (arret.includes("ginan") || arret.includes("ginan-mongo")) {d.ginanOff = (await L("ssr"))?.config?.ginan_enabled === false;}
      return d;
    },
    contenu: contenu,
    brancher: function (main, d, o) {
      var lg = o.langue(), T = function (f, e) { return lg === "en" ? e : f; }, su = d.ov && d.ov.sessions_open, so = su || {};
      VR.suivre(o); S.suivre(main, o);
      main.querySelectorAll("[data-m]").forEach(function (b) { b.onclick = function () { var k = b.getAttribute("data-m"); ouvert = ouvert === k ? "" : k; o.rendre(); }; });
      main.querySelectorAll("[data-qf]").forEach(function (b) { b.ontoggle = function () { faire[b.getAttribute("data-qf")] = b.open; }; });
      var so1 = main.querySelector("[data-sortie]"); if (so1) { so1.onclick = function () { S.compteRendu(T("Compte rendu", "Report"), d.host.state, nomAction(d.host.state.last_action.action,TextesHote[lg]), lg, T("Fermer", "Close"), so1); }; }

      function envoi(act) {
        return function(){
          var etat = d.host?.state;
          if (!etat || d.me.role!=="admin" || (act && (etat.request || d.host.stale || Vigie.majGel()))) {return;}
          return o.api("/api/v1/host/request",act?{methode:"POST",corps:{action:act}}:{methode:"DELETE"})
            .then(function(){S.annoncer("page","ok",act?T("Demande enregistrée.","Request saved."):T("Demande annulée.","Request cancelled."));o.rafraichir();},
            function(e){S.annoncer("page","err",e.message);o.rendre();});
        };
      }
      var nb = d.ov && Object.hasOwn(d.ov,"sessions_open");
      var impact = nb ? "<b>"+S.nb(so.source||0,lg)+T(" bases et "," bases and ")+S.nb(so.client||0,lg)+
        (d.ov.demo?T(" rovers de démonstration"," demo rovers"):T(" rovers connectés"," rovers connected"))+"</b>" :
        T("<b>Toutes les bases et tous les rovers connectés</b> (nombre inconnu)","<b>All connected bases and rovers</b> (number unknown)");
      S.relier(main,{
        rapport: function (b) { preparer(b, o, T, false); },
        signaler: function (b) { preparer(b, o, T, true); },
        prune: function (b) { S.confirmer(T("Nettoyer la machine ?", "Clean up the machine?"), T("Retire les images et caches Docker inutilisés, et limite le journal du système à 200 Mo. Bases, mesures, comptes et enregistrements ne sont pas touchés. Rien ne s’arrête.", "Removes unused Docker images and caches, and limits the system log to 200 MB. Bases, measurements, accounts and recordings are untouched. Nothing stops."), T("Nettoyer", "Clean up"), { plein: true }, envoi("prune"), b); },

        reboot:function(b){
          S.confirmer(T("Redémarrer la machine ?","Restart the machine?"),
            impact + T(" seront coupés pendant une à deux minutes. Les rovers au travail peuvent perdre leur fixe. Le redémarrage part dans 5 minutes au plus. Vous pouvez l’annuler d’ici là.",
            " will be cut for one to two minutes. Rovers at work may lose their fix. The restart begins within 5 minutes. You can cancel it until then."),
            T("Redémarrer","Restart"),{danger:true},envoi("reboot"),b);
        },
        annuler:envoi(null)
      });
    }
  });
})();
