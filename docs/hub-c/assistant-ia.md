# « Demander à l'assistant » : ce qui part chez le fournisseur d'IA

Propre au hub C. Page Vigie **Alertes › Agents IA**, carte « Demander à l'assistant ».

## État par défaut

Inchangé : l'assistant n'est utilisable que si l'administrateur du serveur règle une clé
d'API (`ANTHROPIC_API_KEY` ou `ANTHROPIC_API_KEY_FILE`). Sans clé, rien ne part jamais ; la carte
n'est affichée que si une clé est réglée ou si des demandes passées existent.

## Fournisseur

Anthropic, API Messages, à l'adresse `ANTHROPIC_API_URL` (par défaut `https://api.anthropic.com`),
avec le modèle réglé dans le budget de l'assistant. Les données quittent le hub.

## Ce qui part

Pour chaque demande (`POST /api/v1/ai/ask`) :

- la question de l'opérateur ;
- le résumé de situation du hub (le même que `GET /api/v1/agent/brief`) : noms, états, origines et
  scores des bases, alertes ouvertes, rapports d'erreur des dernières 24 h, nombre de sessions du
  caster, état du SSR, agents internes ;
- si une base est indiquée : sa fiche technique et sa dernière suite de messages RTCM ;
- la consigne fixe de l'assistant (`AI_SYSTEM_PROMPT`, `src/routes_agent.c`).

## Ce qui est retiré avant l'envoi (correctif RGPD par défaut)

`src/ai_contexte.c`, appliqué partout dans le résumé, puis à la question :

- champs vidés (mis à `null`, la clé reste pour que le modèle voie que l'information manque) :
  `remote_host`, `remote_port`, `vpn_address`, `address`, `ip`, `host`, `hostname`, `owner_id`,
  `email`, `decipede_id`, `hardware_id`, `acked_by`, `decided_by`, `username`, `ref_x`,
  `ref_y`, `ref_z`, `x`, `y`, `z`, `mean_x`, `mean_y`, `mean_z`, `str_line` ;
- alertes de sécurité (source `securite`), d'appairage (source `pairing`) et d'alignement sur le réseau
  (clé `network:adopt:…`) : retirées, leur texte désigne des comptes ou des personnes ;
- `lat` et `lon` arrondis à 0,1° (environ 10 km), comme la position d'un rover en fin de session ;
- dans tout texte (messages d'alerte, rapports d'erreur, avis, clés d'objet, question) : adresse
  IPv4, adresse IPv6 (même abrégées par le hub) ou adresse matérielle → `[adresse IP]`, courriel → `[courriel]`.

Aucune trace de rover ne fait partie du résumé. Le journal local des demandes (`ai_requests`)
garde la question telle qu'elle a été tapée ; il ne quitte pas le hub.

Écart voulu avec le hub Rust, qui envoyait la fiche complète de la base (adresse IP de la source,
adresse VPN, propriétaire, position précise). Quand il n'y a rien à retirer, la requête est la même
octet pour octet (banc : scénarios `ia_demander` et `ia_injoignable`).

## Comptes IA (jeton `ai1.…`, serveur MCP `rtkc-mcp`)

Aucun compte IA n'existe d'origine : un administrateur le crée. Ce qu'il lit est une liste fermée
(`LECTURES_IA`, `src/garde.c`) ; toute autre route est refusée (403), une route nouvelle aussi :

- outils de `rtkc-mcp`, sous `/api/v1/` : `agent/brief`, `agent/proposals`, `alerts`, `bases`,
  `bases/{mp}` et ses séries `qc`, `sky`, `rtk`, `hybrid`, `network`, `streams/{mp}/health`,
  `stats/rtcm`, `rovers/stats`, `ssr`, `search` ; et le manuel (`/manuel`) ;
- vue d'ensemble, caster et moteur : `overview`, `monitoring`, `/api/v1/caster/status`, `network`, `ppp`,
  `ppp/bases/{mp}` et son `history`, `ai/budget`.

Chaque réponse passe par la même protection que ci-dessus (`mh_agent_proteger`, appelée par
`mh_resp_json`) ; si elle échoue, rien ne part. En plus, `rovers/stats` est rendu sans la carte
(`heatmap` vide) et la recherche ne porte ni sur les sessions ni sur les rapports d'erreur ; elle ne
garde un résultat que si son texte, une fois protégé, contient encore la question. Écart
voulu avec le hub Rust, qui n'interdisait que quelques chemins.

## Voir ce qui sera envoyé

`POST /api/v1/ai/apercu` (opérateur, même corps que `/ai/ask` : `question` et `mountpoint`,
facultatifs) rend, sans rien envoyer ni journaliser : le fournisseur, l'adresse, le modèle, les
en-têtes (la clé n'est jamais montrée), le corps exact de la requête et le nombre de champs vidés,
de positions arrondies, d'adresses IP et de courriels remplacés. Dans Vigie, le bouton « Voir ce
qui sera envoyé » l'affiche sous l'avertissement. Le résumé est relu au moment de l'envoi : l'heure
et les états peuvent avoir changé entre-temps.

## Essais

- `make check-ai-contexte` (et `valgrind-ai-contexte`) : `tests/test_ai_contexte.c`, contexte
  rempli de données personnelles inspecté après protection ; repérage des adresses et courriels.
- `make essai-ia-apercu` : de bout en bout sur une base jetable, faux fournisseur local ; l'aperçu,
  puis l'envoi (le fournisseur reçoit exactement l'aperçu, sans donnée personnelle), puis la page
  dans Chromium en français et en anglais (`scripts/test-hub-vigie-ia-apercu.cjs`).
- `fuzz/fuzz_ai_contexte.c` (`make fuzz`) : textes et arbres JSON quelconques ; jamais de
  plantage ni de fuite, une seconde protection ne change plus rien, aucun champ retiré ne reste.
  Le repérage se répète jusqu'à ce que plus rien ne change : un remplacement peut faire d'un voisin
  collé une adresse bien bornée (cas trouvés par le fuzz, gardés dans `tests/test_ai_contexte.c`).
- `make essai-portee-ia` : `tools/essai_portee_ia.py`, un compte IA appelle toutes les routes GET du
  hub sur une base jetable pleine de données personnelles inventées.
