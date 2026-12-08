// SPDX-License-Identifier: AGPL-3.0-or-later
// Maquette Vigie : menu « Affichage » (langue, thème, couleurs pour daltoniens, animations).
// Le choix est gardé dans le navigateur (localStorage) et suit d'une page à l'autre.
(function () {
  "use strict";
  var KEY = "vigie-affichage";
  var root = document.documentElement;
  var page = JSON.parse(root.getAttribute("data-page") || "{}");
  var saved = null;
  try { saved = JSON.parse(localStorage.getItem(KEY) || "null"); } catch (e) { saved = null; }
  var base = { en: false, light: false, cb: false, still: false };
  var s = Object.assign({}, base, page.force ? page : (saved || {}));
  var open = !!page.menu;
  function save() { try { localStorage.setItem(KEY, JSON.stringify({ en: s.en, light: s.light, cb: s.cb, still: s.still })); } catch (e) { } }
  var pressed = { fr: function () { return !s.en; }, en: function () { return s.en; }, dark: function () { return !s.light; },
    light: function () { return s.light; }, cb: function () { return s.cb; }, still: function () { return s.still; } };
  function apply() {
    root.lang = s.en ? "en" : "fr";
    document.querySelectorAll(".app").forEach(function (el) {
      el.classList.toggle("cb", s.cb); el.classList.toggle("still", s.still); el.classList.toggle("light", s.light);
    });
    document.querySelectorAll("[data-lang]").forEach(function (el) { el.hidden = (el.getAttribute("data-lang") === "en") !== s.en; });
    document.querySelectorAll("[data-menu]").forEach(function (el) { el.hidden = !open; });
    document.querySelectorAll("[data-act=menu]").forEach(function (el) { el.setAttribute("aria-expanded", open ? "true" : "false"); });
    document.querySelectorAll("[data-p]").forEach(function (el) { el.setAttribute("aria-pressed", pressed[el.getAttribute("data-p")]() ? "true" : "false"); });
  }
  var acts = {
    menu: function () { open = !open; },
    fr: function () { s.en = false; save(); }, en: function () { s.en = true; save(); },
    dark: function () { s.light = false; save(); }, light: function () { s.light = true; save(); },
    cb: function () { s.cb = !s.cb; save(); }, still: function () { s.still = !s.still; save(); }
  };
  document.addEventListener("click", function (ev) {
    var b = ev.target.closest("[data-act]");
    if (b) { ev.preventDefault(); acts[b.getAttribute("data-act")](); apply(); return; }
    if (open && !ev.target.closest("[data-menu]")) { open = false; apply(); }
  });
  document.addEventListener("keydown", function (ev) { if (ev.key === "Escape" && open) { open = false; apply(); } });
  apply();
})();
