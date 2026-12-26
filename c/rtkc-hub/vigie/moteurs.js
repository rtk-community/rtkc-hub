// SPDX-License-Identifier: AGPL-3.0-or-later
/* global Moteurs */
if (new URLSearchParams(location.search).get("engine") === "vbs-plus") {
  location.replace("vbs-plus.html" + location.hash);
} else {
  Moteurs.page(new URLSearchParams(location.search).get("engine"), "moteurs.html");
}
