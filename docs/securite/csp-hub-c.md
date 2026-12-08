# Hub C : politique de sécurité de contenu (CSP) et en-têtes du navigateur

Point **F-09** de l'audit extérieur de novembre 2026 : le hub ne posait
aucun en-tête de protection du navigateur. Ce document dit ce que le **hub C** pose désormais, page
par page, et pourquoi. Le hub Rust n'est pas modifié (aucune fonction nouvelle en Rust).

Code : `c/rtkc-hub/src/csp.c`. Essais : voir la fin du document.

## 1. À quoi ça sert, en deux phrases

Une politique de sécurité de contenu dit au navigateur ce qu'une page a le droit de charger et
d'exécuter. Si quelqu'un parvient un jour à glisser du texte piégé dans une page du hub (un nom de
base, un message, une réponse d'un autre serveur), le navigateur refuse de l'exécuter et refuse
d'envoyer des données ailleurs.

## 2. Inventaire : ce que chaque page charge

Relevé sur les pages telles que le hub les sert (le relevé est refait à chaque passage de
`make verif-csp`, qui échoue s'il change sans que la politique suive).

### Pages (HTML)

| Page | Ressource | Origine |
|---|---|---|
| `/` back-office (`index.html`, 7 776 lignes) | 2 blocs `<script>` en ligne : le choix du thème (1 ligne) et toute l'application (≈ 7 300 lignes) | en ligne dans la page |
| | 1 bloc `<style>` en ligne | en ligne |
| | `/charte.css` | hub |
| | police des titres `/polices/BricolageGrotesque-variable.ttf` (déclarée par la charte, SIL OFL 1.1), **la seule police permise** ; hub C seulement, le hub Rust répond 404 et la page garde la police du système | hub |
| | attributs `style="…"` : 1 dans le balisage, **195 dans les gabarits JavaScript**, souvent avec une valeur calculée (`style="width:${…}%"`) | en ligne, écrits par la page |
| | gestionnaires `onclick`… : **aucun** (la page écoute par `data-act`, `data-form`) | — |
| | Leaflet (`/vendor/leaflet/leaflet.js`, `.css`, 5 images), chargé à la demande par la carte | hub |
| | ECharts (`/vendor/echarts/echarts.min.js`) et fonds de carte (`/geo/…`), chargés à la demande, vérifiés par leur empreinte | hub |
| | images `data:` posées par Leaflet et ECharts (image vide d'une tuile retirée, pictogrammes) | en ligne |
| | **tuiles de la carte** : `https://tile.openstreetmap.org/{z}/{x}/{y}.png` | **extérieur (la seule origine extérieure du hub)** |
| | appels `fetch` : `/api/v1/…`, `/i18n/en.json`, `/health` | hub |
| | WebSocket : `/api/v1/ws` | hub |
| | graphiques SVG dessinés par la page ; fichiers téléchargés par un lien `blob:` (clic de l'utilisateur) | fabriqués par la page |
| | liens sortants (ouverts par un clic, dans un autre onglet) : openstreetmap.org | pas une ressource chargée |
| `/rover` (hub C : page publique Vigie, écrite par `src/publiques_rover.c` ; éteinte par défaut, 404 « fonction éteinte ») | `/vigie/rover-liaisons.js`, `/vigie/rover.js` ; `/vigie/publiques.css` et ses polices | hub |
| | attributs `style` du balisage des maquettes et écrits par le script | en ligne |
| | `/rover-vigie.webmanifest`, `/rover-vigie-icone.svg` | hub |
| | service worker `/rover-vigie-sw.js` (portée `/rover`, relit et met en cache les fichiers de la page) | hub |
| | `fetch` vers `/api/v1/rover/…` (conseil en `POST`) et `/api/v1/rover-self/…` ; WebSocket `/api/v1/rover/ntrip/{mount}` | hub |
| (hub Rust et anciens fichiers, toujours servis par le hub C pour la parité) `/rover-links.js`, `/rover-app.js`, `/rover.webmanifest`, `/rover-icon.svg`, `/rover-sw.js` | — | hub |
| `/manuel` (hub C ; `/aide` du hub Rust), `/help` (manuel rendu au démarrage) | 2 blocs `<script>` en ligne (thème ; sommaire qui suit la lecture) | en ligne |
| | 1 bloc `<style>` | en ligne |
| | **1 gestionnaire en ligne** : `oninput` du champ « Filtrer le sommaire » (écrit dans le gabarit du hub Rust, `api/help.rs`) | en ligne |
| | attributs `style` : aucun aujourd'hui ; un tableau aligné du manuel en ferait naître (`text-align`, 3 valeurs possibles) | en ligne |
| `/vie-privee` (hub Rust ; sur le hub C, `/aide` et `/vie-privee` sont des pages publiques Vigie, éteintes par défaut, comme `/rover`, politique toujours bloquante) | 1 bloc `<style>` | en ligne |
| `/points-de-montage` (page d'état publique des points de montage, `src/routes_etat_public.c`, éteinte par défaut) | 1 bloc `<style>` | en ligne quand l'administrateur la publie ; profil de `/vie-privee`, **toujours bloquant** (aucun script : rien à casser), quel que soit le mode réglé |
| `/vigie/connexion.html` (interface Vigie, page « Connexion », intégrée au programme : `src/routes_vigie.c`) | `/vigie/hub.css`, `/vigie/affichage.js`, `/vigie/connexion.js` ; polices `/vigie/polices/…` (Bricolage Grotesque et IBM Plex, SIL OFL 1.1) | hub |
| | aucun bloc `<script>` ni `<style>` en ligne, aucun gestionnaire `on…=` (vérifié par `tests/test_vigie_fichiers.c`) | — |
| | attributs `style="…"` du balisage des maquettes, dans la page et écrits par `connexion.js` | en ligne, écrits par la page |
| | appels `fetch` : `/api/v1/branding/name`, `/api/v1/branding`, `/api/v1/auth/forgot`, `/api/v1/auth/login`, `/api/v1/auth/reset` | hub |
| `/etat`, `/couverture`, `/recepteurs`, `/bilan` (pages publiques, `src/publiques.c`) | 1 bloc `<style>` | **pas encore servies** : le cœur existe, il n'est branché à aucune route. Leur profil sera celui de `/vie-privee` |

### API qui renvoie du HTML

Aucune. Les routes sous `/api/v1` renvoient du JSON, du texte, du CSV, des fichiers (PNG, gzip, PEM,
binaire). Les erreurs 404 et 405 hors API n'ont pas de corps.

### Autres programmes du hub C

`mh-poller`, `mh-qc`, `mh-transform`, `mh-host`, `mh-mcp`, `mh-hubctl` ne servent aucune page : seul
`mh-backoffice` répond en HTTP (`src/server.c`).

## 3. Ce que le hub C pose

### Sur toute réponse (pages, fichiers, API, erreurs)

| En-tête | Valeur | Effet |
|---|---|---|
| `X-Content-Type-Options` | `nosniff` | le navigateur ne devine jamais le type d'un fichier |
| `X-Frame-Options` | `DENY` | la réponse ne s'affiche dans le cadre d'aucun site (les vieux navigateurs) |
| `Referrer-Policy` | `no-referrer` | l'adresse de la page n'est donnée à aucun autre site |
| politique de contenu | voir ci-dessous | |

Ces trois premiers en-têtes n'ont pas de mode « rapport » : ils sont actifs tout de suite. Rien dans
le dépôt ne met le hub en cadre ni ne lit le référent (vérifié par l'essai dans le navigateur).
Exception voulue par la page elle-même : les tuiles de la carte reçoivent l'origine du hub (jamais
le chemin), parce que les serveurs d'OpenStreetMap refusent une demande sans référent.

Rien n'est ajouté à la réponse 101 qui ouvre une WebSocket.

### Politique de chaque page

Toutes commencent par `default-src 'none'` (rien n'est permis sauf ce qui suit) et finissent par
`frame-ancestors 'none'; base-uri 'none'; form-action 'none'` (pas de cadre, pas de balise `<base>`
qui détourne les adresses, aucun formulaire envoyé où que ce soit : les formulaires du hub sont
traités par la page).

| Réponse | Politique (entre le début et la fin communs) |
|---|---|
| `/` | `script-src 'self' 'sha256-…' 'sha256-…'; script-src-attr 'none'; style-src 'self' 'sha256-…'; style-src-elem 'self' 'sha256-…'; style-src-attr 'unsafe-inline'; img-src 'self' data: https://tile.openstreetmap.org; connect-src 'self'; font-src 'self'` |
| `/rover` (page Vigie, profil `MH_CSP_VIGIE_ROVER` : celui des pages Vigie, plus le manifeste et le service worker ; la même, allumée ou éteinte) | `script-src 'self'; script-src-attr 'none'; style-src 'self'; style-src-elem 'self'; style-src-attr 'unsafe-inline'; img-src 'self'; connect-src 'self'; font-src 'self'; manifest-src 'self'; worker-src 'self'` |
| `/manuel` (hub C), `/aide` (hub Rust), `/help` | `script-src 'self' 'sha256-…' 'sha256-…'; script-src-attr 'unsafe-hashes' 'sha256-…'; style-src 'sha256-…'; style-src-elem 'sha256-…'; style-src-attr 'none'; img-src 'self'` |
| `/vie-privee` | `script-src-attr 'none'; style-src 'sha256-…'; style-src-elem 'sha256-…'; style-src-attr 'none'` |
| `/points-de-montage` | la même que `/vie-privee`, empreinte calculée sur la page rendue ; en-tête `Content-Security-Policy` (bloquant) dans les deux modes |
| `/vigie/….html` (pages de l'interface Vigie, profil `MH_CSP_VIGIE`, la même pour toutes) | `script-src 'self'; script-src-attr 'none'; style-src 'self'; style-src-elem 'self'; style-src-attr 'unsafe-inline'; img-src 'self'; connect-src 'self'; font-src 'self'` |
| `/rover-sw.js`, `/rover-vigie-sw.js` (la politique d'un service worker est celle de son script) | `connect-src 'self'` |
| tout le reste (API, fichiers, erreurs) | rien de plus : `default-src 'none'` et la fin commune |

### Comment les scripts en ligne sont permis sans `'unsafe-inline'`

Les pages portent leur code dans la page même. On ne les réécrit pas (leur mise en page est en
cours de retouche, et le hub Rust sert les mêmes fichiers). À la place, le hub C **calcule
l'empreinte SHA-256 de chaque bloc `<script>` et `<style>` de la page qu'il va servir**, au
démarrage, et n'autorise que ces empreintes. Conséquences :

- un script ajouté par une injection n'a pas d'empreinte connue : refusé ;
- si une page change (nouvelle version), ses empreintes sont recalculées au démarrage suivant :
  rien à tenir à jour à la main ;
- les pages restent identiques, octet pour octet, à celles du hub Rust.

## 4. Les trois entorses, et comment s'en passer

La consigne était : pas de `'unsafe-inline'` ni de `'unsafe-eval'` sauf si une page l'exige
absolument. `'unsafe-eval'` n'est nulle part. Pour les **scripts**, `'unsafe-inline'` n'est nulle
part. Il reste quatre entorses, toutes limitées :

| Où | Quoi | Pourquoi | Risque | Comment l'éviter |
|---|---|---|---|---|
| `/` (back-office) | `style-src-attr 'unsafe-inline'` : les attributs `style="…"` sont permis | la page en écrit 195 dans ses gabarits, avec des valeurs calculées : aucune liste d'empreintes n'est possible | faible : un attribut `style` ne peut pas exécuter de code ; il ne peut charger une image que depuis `img-src` (le hub et les tuiles) | remplacer ces attributs par des classes de `charte.css` ou par `element.style` en JavaScript (permis) : c'est une retouche de la page, à faire **après** les PR de design (#218, #221, #223), pas dans celle-ci |
| `/` (back-office) | `img-src … data:` | Leaflet et ECharts posent des images `data:` | très faible : une image `data:` ne sort rien de la machine | remplacer l'image vide de Leaflet par un fichier du hub (option `emptyImageUrl`) et vérifier ECharts ; à faire avec la retouche ci-dessus |
| `/vigie/….html` (interface Vigie) | `style-src-attr 'unsafe-inline'` : les attributs `style="…"` sont permis | le balisage des maquettes, reproduit à l'identique (décision du propriétaire du 15/12/2026), porte ses mises en forme dans des attributs `style`, et les scripts des pages l'écrivent | faible, comme pour `/` ; aucune image `data:`, aucune origine extérieure, aucun script en ligne | passer ces attributs en classes de `hub.css`, dans les maquettes d'abord puis dans les pages (la comparaison aux maquettes le vérifie) |
| `/aide`, `/help` | `script-src-attr 'unsafe-hashes'` avec **une** empreinte | le champ « Filtrer le sommaire » a un `oninput` en ligne, écrit dans le gabarit du hub Rust, que le hub C doit reproduire octet pour octet | très faible : seul ce texte exact est permis | déplacer ce code dans le bloc `<script>` de la page, quand le gabarit du Rust pourra changer (retrait du Rust) |

Une origine extérieure reste : `https://tile.openstreetmap.org`, en image seulement, pour le fond de
la carte. S'en passer demande de servir les tuiles depuis le hub : c'est une autre décision.

## 5. Mode : rapport d'abord, bloquant ensuite

| Mode | En-tête | Effet |
|---|---|---|
| **rapport seulement** (par défaut) | `Content-Security-Policy-Report-Only` | le navigateur **ne bloque rien** ; il écrit dans sa console ce qu'il aurait bloqué |
| bloquant | `Content-Security-Policy` | le navigateur bloque |

Réglage de démarrage : `MH_CSP_MODE=rapport` (défaut) ou `MH_CSP_MODE=bloquant`. Toute autre valeur
empêche le hub de démarrer (il ne devine pas un réglage de sécurité).

**Réglage dans le back-office** (propre au hub C) : menu Système › Serveur, onglet **Sécurité**.
Un administrateur choisit le mode ; il s'applique tout de suite, sans redémarrage, et l'emporte
sur `MH_CSP_MODE`. Le choix est gardé dans la table `settings` (clé `securite:csp`), sans migration
et sans nom de compte. Aide : manuel § 22 (`/manuel#securite-des-pages` sur le hub C, `/aide#…` sur le hub Rust, `/help#page-security`).
Sur le hub Rust, les routes n'existent pas (404) et l'onglet affiche « Disponible avec le hub C ».

| Route (hub C seulement) | Qui | Effet |
|---|---|---|
| `GET /api/v1/security/csp` | personnel | mode en vigueur, d'où il vient, relevé des violations |
| `PUT /api/v1/security/csp` `{"mode": "rapport" ou "bloquant"}` | administrateur | change le mode |
| `POST /api/v1/security/csp-reports` | sans compte (navigateurs) | compte un rapport de violation ; répond toujours 204 |

Limite : le mode en vigueur est tenu en mémoire par le programme `mh-backoffice` ; il est relu en
base au démarrage, à chaque changement et à chaque lecture de l'onglet. Un seul `mh-backoffice`
par hub aujourd'hui ; s'il y en avait deux, le second suivrait à la prochaine lecture de l'onglet.

### Relevé des violations : ce qui est gardé, et ce qui ne l'est pas

Chaque politique de page porte `report-uri /api/v1/security/csp-reports` : le navigateur y envoie
un rapport quand il constate une violation (dans les deux modes). Ce rapport contient l'adresse de
la page, parfois le référent, l'adresse refusée, un extrait de script. **Le hub n'en garde rien.**
Il en tire quatre mots, chacun pris dans une liste fermée écrite dans `src/csp_releve.c` :

| Mot | Valeurs possibles |
|---|---|
| page | `backoffice`, `rover`, `aide`, `help`, `vie-privee`, `service`, `autre` |
| directive | les 18 noms de directives CSP connus, ou `autre` |
| source | `inline`, `eval`, `data`, `blob`, `hub`, `externe`, `autre` |
| mode | `bloquant`, `rapport`, `inconnu` |

et il ajoute 1 au compte du jour (UTC) pour cette combinaison (table `settings`, clé
`securite:csp:releve:AAAA-MM-JJ`). Donc, par construction :

- **aucun identifiant, aucune donnée personnelle** : ni adresse IP (elle n'est pas lue), ni
  compte, ni navigateur, ni adresse de page, ni nom du site refusé, ni extrait ;
- **aucun journal par rapport** : rien n'est écrit dans le journal du hub quand un rapport arrive ;
  le changement de mode est journalisé sans nom de compte ;
- **conservation : 182 jours (6 mois, jamais 183), purge à borne stricte** : un jour plus ancien que
  (aujourd'hui − 182 jours) est supprimé (à chaque lecture de l'onglet, et au plus une fois par
  heure quand des rapports arrivent) et n'est jamais rendu, même s'il est encore en base ;
- **bornes** : un rapport de plus de 16 Kio est ignoré sans être lu ; 120 rapports comptés par
  minute au plus, tous visiteurs confondus (la route est ouverte sans compte : c'est le
  navigateur d'un visiteur qui écrit) ; le relevé ne peut pas dépasser 7 × 19 × 7 × 3 lignes par
  jour ; un compte plafonne à un milliard.

Ce que quelqu'un de mal intentionné peut faire avec cette route : gonfler des compteurs (120 par
minute au plus) avec de faux rapports. Il ne peut ni écrire un texte de son choix dans la base, ni
lire quoi que ce soit, ni savoir si son rapport a été compté.

**Recommandé : rester en « rapport seulement » pour commencer.** Raison : l'essai parcourt tous les
écrans et onglets du back-office sans violation, mais sur une base presque vide ; une branche de la
page qui ne s'affiche qu'avec des données réelles peut avoir échappé à l'essai, et le mode rapport
la montre sans rien casser.

Aucun journal n'est tenu par requête, aucune donnée de visiteur n'est lue (voir le relevé ci-dessus).

## 6. Terrain préparé pour le WebAssembly (rien n'est activé)

La note mrtklib-webassembly.md demande une politique propre
à une future page de calcul dans le navigateur. Le profil existe dans `src/csp.c`
(`MH_CSP_PAGE_WASM`), **servi par aucune route** :

```
default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self'; connect-src 'self';
style-src 'self'; img-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'
```

`'wasm-unsafe-eval'` permet de compiler du WebAssembly, pas d'exécuter du texte (`eval` reste
interdit). Il n'apparaît que dans ce profil : `make csp-check` (dans `make check`) échoue si une
route s'en sert ou si le mot est écrit ailleurs, et l'essai unitaire vérifie qu'aucun autre profil
ne le porte. Le jour où la page est décidée, sa route prend ce profil ; le back-office ne le reçoit
jamais.

## 7. Essais

| Essai | Ce qu'il prouve |
|---|---|
| `tests/test_csp.c` (`make check`, ASan et UBSan ; `make valgrind`) | relevé des pages (empreintes connues d'avance), politique de chaque profil mot pour mot, en-têtes dans les deux modes, règles qui ne cèdent jamais |
| `fuzz/fuzz_csp.c` (`make fuzz`) | le relevé d'une page arbitraire ne plante pas, ne lit pas hors de l'entrée, tient ses bornes |
| `make verif-csp` (`tools/verif_csp.py`) | hub Rust et deux hubs C côte à côte : pages et fichiers communs identiques octet pour octet ; le Rust sans en-têtes ; le C avec, sur toute réponse ; empreintes recalculées hors du C ; valeur inconnue de `MH_CSP_MODE` refusée |
| `scripts/test-hub-csp.cjs` (lancé par `make verif-csp`, Chromium) | mode bloquant : chaque page et tout le back-office (44 écrans, 82 onglets, carte, ECharts, service worker) **sans aucune violation** ; 11 formes d'injection et d'envoi de données refusées ; mode rapport : rien n'est bloqué, tout est signalé ; mise en cadre refusée |
| `tests/test_csp_releve.c` (`make check`, `make valgrind`) | un rapport de navigateur est réduit à quatre mots de listes fermées, rien d'autre ne passe dans la clé ; rapports illisibles refusés ; borne de 182 jours au jour près |
| `fuzz/fuzz_csp_releve.c` (`make fuzz`) | un rapport arbitraire ne plante pas, ne lit pas hors de l'entrée ; une clé rendue est toujours faite de mots des listes |
| `make verif-csp`, partie « réglage » | droits (401, 403), mode changé à chaud et gardé, réglage contre `MH_CSP_MODE` au démarrage, relevé compté, rien de privé en base ni au journal, débit borné, purge à 182 jours, lignes étrangères jamais rendues ; hub Rust : 404 |
| `scripts/test-hub-csp.cjs`, partie 6 | onglet Sécurité dans Chromium : choix recommandé marqué avec sa raison, relevé affiché sans adresse, passage en mode bloquant depuis la page puis retour ; hub Rust : « Disponible avec le hub C » |

Limites connues : essai dans Chromium seulement (Firefox et Safari non essayés ; les directives
`style-src-attr` et `script-src-attr` demandent Firefox 108 ou Safari 15.4 au moins, un navigateur
plus ancien applique `style-src` et bloquerait les attributs `style` du back-office en mode
bloquant) ; base d'essai presque vide.
