// SPDX-License-Identifier: AGPL-3.0-or-later
// Moteurs de correction. Le Hub tranche les conflits et le budget sur les
// ressources de cet hôte. L'interface montre le bilan avant toute demande.
/* global Vigie, VR, VC */
var ControleMoteurs = (function () {
  "use strict";
  var esc = Vigie.esc, usages = ["rtk_near","rtk_network","ppp_ssr","base_control"];
  var textes = {
    rtk_near: ["RTK proche", "Nearby RTK"], rtk_network: ["RTK réseau · station virtuelle", "Network RTK · virtual station"],
    ppp_ssr: ["PPP / SSR", "PPP / SSR"], base_control: ["Contrôle des bases", "Base checks"],
    other_usage: ["Usage non disponible", "Usage unavailable"],
    simultaneous: ["Chaque moteur garde son point de montage. Le client choisit lequel utiliser.",
      "Each engine keeps its own mountpoint. The client chooses which one to use."],
    nearInfo: ["Allumé par défaut, NEAR relaie la base admissible la plus proche. Un rover peut le découvrir avant de se connecter.",
      "Enabled by default, NEAR relays the nearest eligible base. A rover can discover it before connecting."],
    near_disabled: ["NEAR désactivé dans le caster", "NEAR disabled in the caster"],
    near_not_listed: ["Point absent de la table des sources", "Mountpoint missing from the sourcetable"],
    near_no_base: ["Aucune base active admissible", "No eligible active base"],
    near_unknown: ["Relevé du caster indisponible ou incomplet", "Caster report unavailable or incomplete"],
    near_stale: ["Relevé du caster périmé", "Stale caster report"],
    base_relay: ["Service de base (relais d’une vraie base)", "Basic service (relay of a physical base)"],
    recommended: ["Conseillé", "Recommended"], recommend: ["Moteur conseillé", "Recommended engine"],
    recUnavailable: ["indisponible", "unavailable"],
    recKept: ["Conseil mémorisé, indisponible pour les clients. Pour l’effacer, choisissez « Aucun conseil » puis enregistrez.",
      "Saved recommendation, unavailable to clients. To clear it, choose “No recommendation” and save."],
    noChoice: ["Aucun conseil", "No recommendation"], recSaved: ["Conseil enregistré.", "Recommendation saved."],
    recInvalid: ["Ce moteur doit être allumé et correspondre à cet usage.", "The engine must be enabled and match this use."],
    resources: ["Budget du back-office", "Back-office budget"], preflight: ["Total après activation", "Total after activation"],
    limits: ["Au-delà de 70 %, un avertissement apparaît. Au-delà de 90 %, l’activation exige une dérogation journalisée.",
      "Usage above 70 % triggers a warning. Above 90 %, enabling requires a logged override."],
    memory: ["Mémoire", "Memory"], cpu: ["Processeur", "CPU"], mib: ["Mio", "MiB"], cores: ["millicœurs", "millicores"],
    estimate: ["Estimation", "Estimate"], measured: ["Mesure", "Measured"],
    scope: ["Le catalogue indique le besoin des moteurs. Le plafond est celui du conteneur du back-office. Capacité de la machine du moteur inconnue, y compris si VBS+ est distant.",
      "The catalog provides engine requirements. The limit belongs to the back-office container. Engine host capacity is unknown, including for remote VBS+."],
    adequate: ["Dans le budget", "Within budget"], warning: ["Attention, plus de 70 %", "Warning, over 70 %"],
    exceeded: ["Plus de 90 % du budget", "Over 90 % of budget"],
    budgetRefused: ["Refus au-delà de 90 %", "Refused above 90 %"], overridden: ["Dérogation confirmée", "Override confirmed"],
    incomplete: ["Capacité du back-office inconnue ou incomplète.", "Back-office capacity is unknown or incomplete."],
    override: ["Le total dépasse 90 % du budget du back-office. Lever le refus pour cette activation ? Cette décision sera journalisée.",
      "The total exceeds 90 % of the back-office budget. Override this refusal for this activation? This decision will be logged."],
    blocked: ["Activation refusée.", "Activation refused."],
    mountConflict: ["Point de montage déjà utilisé", "Mountpoint already in use"],
    fileConflict: ["Fichier déjà écrit par un autre moteur", "File already written by another engine"],
    portConflict: ["Port déjà utilisé", "Port already in use"],
    dependency: ["Moteur requis éteint ou absent", "Required engine disabled or absent"]
  };
  function liste(v) { return Array.isArray(v) ? v : []; }
  function allume(e) { return e.connected === true && (e.enabled === true || (e.enabled === null && e.default_enabled === true)); }
  function groupes(t, items, render) {
    return usages.concat("other_usage").map(function (k) {
      var rows = items.filter(function (e) { return (usages.includes(e.usage) ? e.usage : "other_usage") === k; });
      if (!rows.length) { return ""; }
      return '<section class="mot-usage" data-usage="' + k + '"><h2>' + t[k] + "</h2>" + render(k,rows) + "</section>";
    }).join("");
  }
  function conseil(t) { return '<div data-recommended="true">' + VC.pastille("ok",t.recommended) + "</div>"; }
  // Les légendes surplombent les valeurs. Seuls les identifiants sont en chasse fixe.
  function fiche(lignes) {
    return '<dl class="mot-fiche">' + lignes.map(function (r) {
      return "<div><dt>" + r[0] + "</dt><dd>" + (r[2] ? "<code>" + r[1] + "</code>" : r[1]) + "</dd></div>";
    }).join("") + "</dl>";
  }
  function choix(t, d, k, moteurs) {
    if (!usages.includes(k) || !Number.isInteger(d.revision)) { return ""; }
    var options = moteurs.filter(allume), actuel = d.recommendations && d.recommendations[k];
    if (!options.length && !actuel) { return ""; }
    // Une demande d’arrêt retire le montage côté client, mais conserve le conseil de l’opérateur.
    var suspendu = actuel && !options.some(function (e) { return e.id === actuel; });
    var ancien = suspendu && moteurs.find(function (e) { return e.id === actuel; });
    var select = '<label class="mot-champ">' + t.recommend + '<select id="engine-recommend-' + k + '">' +
      (suspendu ? '<option selected disabled value="' + esc(actuel) + '">' +
        esc((ancien && ancien.name) || actuel) + " · " + t.recUnavailable + "</option>" : "") +
      '<option value="">' + t.noChoice + "</option>" + options.map(function (e) {
        return '<option value="' + esc(e.id) + '"' + (actuel === e.id ? " selected" : "") + ">" + esc(e.name || e.id) + "</option>";
      }).join("") + "</select></label>";
    return (suspendu ? VC.note(t.recKept) : "") + '<div class="mot-conseil">' + select +
      VR.bouton(t.save,{attrs:' id="engine-recommend-save-' + k + '" disabled'}) + "</div>";
  }
  function catalogue(t, d, carte) {
    return groupes(t,d.engines,function (k,moteurs) {
      moteurs.sort(function (a,b) { return Number(b.connected === true) - Number(a.connected === true); });
      var actifs = moteurs.filter(function (e) { return allume(e) || (e.connected === true && e.state === "serving"); });
      return (actifs.length > 1 && usages.includes(k) ? VC.note(t.simultaneous) : "") +
        moteurs.map(carte).join("") + choix(t,d,k,moteurs);
    });
  }
  function client(t,d) {
    if (!Array.isArray(d.mounts)) { return t.unavailable; }
    var choices = liste(d.choices);
    var items = d.mounts.filter(function (s) { return typeof s === "string" && s.length; }).map(function (s) {
      return choices.find(function (x) { return x && x.mountpoint === s; }) || {mountpoint:s};
    });
    if (!items.length) { return t.noMount; }
    return groupes(t,items,function (k,rows) {
      var multiple = new Set(rows.map(function (r) { return r.id; })).size > 1;
      return (multiple && usages.includes(k) ? VC.note(t.simultaneous) : "") + rows.map(function (r) {
        return '<div class="mot-option" data-mountpoint="' + esc(r.mountpoint) + '">' +
          fiche([[esc(r.name || t.mount),esc(r.mountpoint),true]]) + (r.recommended === true ? conseil(t) : "") + "</div>";
      }).join("");
    });
  }
  function nombre(t, v) {
    return Number.isFinite(v) && v >= 0 ? VR.nombre(v,t.lg,Number.isInteger(v) ? 0 : 1) : t.unavailable;
  }
  function cout(t, b) { return b.estimated === true ? t.estimate : b.estimated === false ? t.measured : t.unavailable; }
  function individuel(t,e) {
    var b = e.resources;
    if (!b) { return ""; }
    return "<small>" + cout(t,b) + " · " + nombre(t,b.memory_mib) + " " + t.mib + " · " +
      nombre(t,b.cpu_milli) + " " + t.cores + "</small>";
  }
  function etat(b) {
    var max = Math.max(Number.isFinite(b.cpu_percent) ? b.cpu_percent : 0,Number.isFinite(b.memory_percent) ? b.memory_percent : 0);
    if (b.status === "refused" || max > 90) { return "refused"; }
    if (b.status === "warning" || max > 70) { return "warning"; }
    return b.status === "ok" ? "ok" : "unknown";
  }
  function conflit(t,c) {
    var motif = c.kind === "mountpoint" ? t.mountConflict : c.kind === "port" ? t.portConflict :
      c.kind === "file" ? t.fileConflict : c.kind === "dependency" ? t.dependency : t.blocked;
    var noms = [c.engine,c.other].filter(Boolean).join(" / ");
    return VR.message("err",[motif,c.resource,noms].filter(Boolean).join(" · "));
  }
  function bilan(t,controle,id) {
    var control = controle || {}, b = control.budget || {}, actuel = id === "engine-budget", status = etat(b);
    var pastille = status === "ok" ? VC.pastille("ok",t.adequate) : status === "warning" ? VC.pastille("warn",t.warning) :
      status === "refused" ? VC.pastille(b.overridden ? "warn" : "err",b.overridden ? t.overridden : actuel ? t.exceeded : t.budgetRefused) : "";
    function mesure(v,lim,pct,u) {
      var total = nombre(t,v), limite = Number.isFinite(lim) ? nombre(t,lim) : (t.lg === "en" ? "unknown" : "inconnue");
      if (Number.isFinite(lim)) { limite += " " + u; }
      else if (Number.isFinite(v)) { total += " " + u; }
      // Ne pas arrondir un franchissement à la valeur exacte du seuil.
      var taux = pct > 90 && pct < 90.1 ? "&gt; 90" : pct > 70 && pct < 70.1 ? "&gt; 70" : nombre(t,pct);
      return total + " / " + limite + (Number.isFinite(pct) ? " · " + taux + " %" : "");
    }
    var chiffres = fiche([[t.memory,mesure(b.memory_mib,b.memory_limit_mib,b.memory_percent,t.mib)],
      [t.cpu,mesure(b.cpu_milli,b.cpu_limit_milli,b.cpu_percent,t.cores)]]);
    var incomplet = status === "unknown" || !Number.isFinite(b.cpu_percent) || !Number.isFinite(b.memory_percent);
    return '<div id="' + id + '" class="mot-budget' + (actuel ? " p" : "") + '" data-budget="' + status + '">' +
      '<div class="mot-outils"><strong>' + (actuel ? t.resources : t.preflight) + " · " + cout(t,b) + "</strong>" + pastille + "</div>" +
      '<p class="mot-portee-budget">' + t.scope + "</p>" + chiffres +
      (incomplet ? VC.note(t.incomplete) : "") + (actuel ? VC.note(t.limits) : "") +
      liste(control.conflicts).filter(Boolean).map(function (c) { return conflit(t,c); }).join("") + "</div>";
  }
  function refus(t,control) {
    var erreurs = liste(control && control.conflicts).filter(Boolean);
    return erreurs.length ? erreurs.map(function (c) { return conflit(t,c); }).join("") :
      VR.message("err",control && control.budget && etat(control.budget) === "refused" ? t.budgetRefused : t.blocked);
  }
  function verifier(control) {
    if (!control || !control.budget || liste(control.conflicts).length ||
      (control.allowed !== true && etat(control.budget) !== "refused")) { throw {control:control || {}}; }
    return etat(control.budget) === "refused";
  }
  return { textes:textes, usages:usages, catalogue:catalogue, client:client, conseil:conseil, allume:allume,
    bilan:bilan, individuel:individuel, refus:refus, verifier:verifier, fiche:fiche };
})();
