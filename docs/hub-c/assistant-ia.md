# Assistant IA : réglage, et ce qui part chez l'IA

Propre au hub C. Page Vigie **Système › Assistant IA** (`agents.html`) : tout ce qui touche à l'IA
est là (interrupteur, fournisseur, clé, modèle, limite, questions, comptes des IA extérieures).
L'ancienne adresse `comptes.html#ia` y mène.

## État d'origine

Éteint, et aucun fournisseur choisi. Il faut trois choses pour qu'une question parte : un
fournisseur et un modèle, une clé (facultative pour une IA du réseau local), l'interrupteur allumé.
Éteint, `POST /api/v1/ai/ask` est refusé même avec une clé.

Une installation qui avait déjà une clé sur le serveur (`ANTHROPIC_API_KEY` ou
`ANTHROPIC_API_KEY_FILE`) garde son assistant : tant que rien n'a été réglé sur la page, il est
allumé avec cette clé. Elle ne part qu'à `ANTHROPIC_API_URL`.

## Fournisseurs et formats d'échange

Liste par ordre alphabétique, aucun présélectionné (`src/ai_fournisseurs.c`). Pages lues le
27 décembre 2026 ; aucun n'a été essayé avec une vraie clé.

| Choix | Adresse | Format | Source lue |
| --- | --- | --- | --- |
| Anthropic | `https://api.anthropic.com` | Messages (`x-api-key`) | documentation de l'API |
| Mistral AI | `https://api.mistral.ai/v1` | compatible OpenAI (`Bearer`) | client officiel publié par Mistral |
| OpenAI | `https://api.openai.com/v1` | compatible OpenAI (`Bearer`) | description OpenAPI officielle |
| Une IA sur mon réseau | saisie | compatible OpenAI, clé facultative | |
| Un autre fournisseur compatible OpenAI | saisie | compatible OpenAI (`Bearer`) | |

Google n'est pas dans la liste : sa documentation n'a pas pu être lue. Son service annonce une
adresse compatible OpenAI ; elle se saisit avec le dernier choix, sans avoir été essayée. La base
n'admet que ces cinq choix : la migration 0201 retire « google », que la migration 0200 autorisait
sans que la page ni le hub le proposent (`tools/essai_ia_reglages.py`).

La liste des modèles est lue chez le fournisseur (`GET /models`) ; cet essai n'envoie aucune donnée
du hub.

## Clé

- Chiffrée dans la base (table `ai_reglages`, migration 0200) avec le secret `JWT_SECRET` du
  serveur, et liée au fournisseur et à l'adresse (protocole, hôte, port). Changer l'un ou l'autre la retire.
  Changer `JWT_SECRET` la rend illisible : il faut la saisir de nouveau.
- Jamais rendue par l'API, ni écrite dans le journal, les métriques ou le rapport technique ; seuls
  ses 4 derniers caractères sont montrés (et gardés en clair dans la base).
- Aucune redirection n'est suivie.

## Adresse saisie (administrateur)

`src/ai_adresse.c`. HTTP n'est admis que vers une adresse privée. « Une IA sur mon réseau » : adresses
privées seulement ; « Un autre fournisseur » : HTTPS et adresses publiques seulement. Toujours
refusés : boucle locale, lien local et métadonnées des hébergeurs, 100.64/10, adresses du hub, de
son réseau de conteneurs, de son caster et de sa base. Chaque adresse rendue par le DNS est
vérifiée au moment de la connexion. Limites : un administrateur peut sonder ainsi d'autres machines
de son réseau ; un service du hub publié sur l'adresse du serveur hôte n'est pas reconnu depuis un
conteneur ; HTTP passe en clair sur le réseau local.

`MH_IA_ESSAI_BASE` remplace toutes les adresses : réservée aux essais du dépôt, à ne jamais poser
en service.

## Limite et dépense

- Prix connu (Anthropic, relevé le 27 décembre 2026, table `src/ai_fournisseurs.c`) : limite en
  dollars par mois, 20 d'origine.
- Prix inconnu : le hub n'en invente pas ; limite en demandes par mois, 100 d'origine.
- Clé du serveur avec `AI_PRICE_IN_EUR_PER_MTOK` et `AI_PRICE_OUT_EUR_PER_MTOK` : euros, comme avant.
- IA du réseau local : aucun coût compté, mais la même limite en demandes par mois, 100 d'origine :
  elle évite d'occuper sans fin l'ordinateur qui fait tourner l'IA. La page la montre et un
  administrateur la règle (1 à 100 000, colonne `ai_reglages.limite_demandes`, la même que pour un
  prix inconnu). Changer de fournisseur garde ce nombre.
- Une limite en nombre compte les demandes du mois faites à l'IA choisie (`mois.demandes_ia`), pas celles
  parties avant chez un autre fournisseur ; la page dit aussi le total à toutes les IA
  (`mois.demandes`). Une limite en argent compte la dépense de tout le mois.

À la limite, la demande est refusée avant l'appel. Ce qui compte quand une demande échoue :

- **rien n'est parti** (nom inconnu, adresse refusée, machine éteinte, TLS refusé) ou **le fournisseur a
  répondu par une erreur** (clé refusée, trop de demandes, panne dite) : elle ne compte pas ;
- **partie, mais résultat inconnu** (délai dépassé, coupure, réponse illisible, délai dit par un relais : 408
  ou 504) : l'IA a pu la traiter et le fournisseur la facturer. Elle compte, avec le coût estimé au pire
  avant l'envoi quand le prix est connu. La réponse porte `"counted": true`, la ligne du journal
  `"outcome_unknown": true` (colonne `issue_inconnue`, migration 0201), et la page le dit. Une machine trop
  lente finit donc par atteindre la limite. Le hub Rust ne comptait pas ces demandes.

Une demande restée « en cours » plus de 10 minutes ne compte plus non plus
(voir « Ce qui est gardé »).

**Réponse vide.** Le fournisseur peut répondre sans aucun texte : le modèle a tout dépensé avant
d'écrire, ou il refuse. Le hub rend la demande en échec et dit pourquoi, mais ses jetons sont facturés :
ils sont écrits, avec le modèle et le coût, et la demande compte dans le mois, pour la page, pour la
limite et pour `GET /api/v1/ai/budget`. `POST /api/v1/ai/ask` répond alors 200 avec
`{"id", "status": "failed", "error", "model", "input_tokens", "output_tokens"}` et `cost_usd` ou
`cost_eur`, aussi avec la clé du serveur (ce n'est pas une panne du hub : pas de rapport d'erreur).
Écart voulu avec le hub Rust, qui la rendait « répondue » avec un texte vide ; il la comptait aussi.

## Routes

| Route | Droit | Effet |
| --- | --- | --- |
| `GET /api/v1/ai/reglages` | équipe du hub | état, jamais la clé |
| `PUT /api/v1/ai/reglages` | administrateur ⁽¹⁾ | fournisseur, adresse, clé ; essayés avant d'être gardés |
| `PATCH /api/v1/ai/reglages` | administrateur ⁽¹⁾ | interrupteur, modèle, limite |
| `POST /api/v1/ai/reglages/essai` | administrateur ⁽¹⁾ | relit la liste des modèles |
| `PATCH /api/v1/ai/budget` | administrateur ⁽¹⁾ | modèle et plafonds en euros de la clé du serveur (route du hub Rust) ; chaque valeur changée est inscrite au journal de modération (`ai_budget`) |
| `DELETE /api/v1/ai/reglages/cle` | administrateur ⁽¹⁾ | retire la clé et éteint |
| `GET /api/v1/ai/requests` | équipe du hub | les 50 dernières demandes ; le texte seulement pour un opérateur ou un administrateur |
| `GET /api/v1/ai/requests/settings` | équipe du hub | durée gardée du texte des demandes |
| `PUT /api/v1/ai/requests/settings` | administrateur ⁽¹⁾ | `{"days": 1 à 182}` ; raccourcir efface tout de suite |

⁽¹⁾ Action sensible, comme créer un compte IA (`POST /api/v1/agents`) : quand la double
authentification est exigée (`HUB_MFA=required` ou le réglage « Comptes sans 2e facteur »), un compte
qui ne l'a pas activée reçoit `403 mfa_enrolment_required`, rien n'est fait et rien ne sort du hub. La
page le dit et mène à « Mon compte ». Aucun code n'est redemandé à chaque geste : c'est la règle du hub
pour toutes ses actions sensibles. Sans cette exigence, d'origine, rien ne change. Révoquer un compte
IA reste ouvert à tout administrateur : c'est un geste d'urgence.

Un compte IA n'a accès à aucune de ces routes.

## Ce qui part

Pour chaque demande (`POST /api/v1/ai/ask`) :

- la question de l'opérateur : protégée en entier, puis coupée à 2000 caractères si elle est plus longue
  (l'aperçu le dit, `question_coupee`), sans trancher un remplacement (`[adresse IP]`, `[courriel]`,
  `[position]`). Jamais dans l'autre ordre : une adresse tranchée par la coupe ne se reconnaîtrait plus et partirait ;
- le résumé de situation du hub (celui de `GET /api/v1/agent/brief`, remis en forme : voir « Textes
  venus de l'extérieur ») : noms, états, origines et scores des bases, alertes ouvertes, code et
  nombre des rapports d'erreur des dernières 24 h (jamais leur texte), nombre de sessions du caster,
  état du SSR, agents internes ;
- si une base est indiquée : sa fiche technique et sa dernière suite de messages RTCM ;
- la consigne fixe de l'assistant (`AI_SYSTEM_PROMPT`, `src/routes_agent.c`).

## Ce qui est retiré avant l'envoi (correctif RGPD par défaut)

`src/ai_contexte.c`, appliqué partout dans le résumé, puis à la question :

- champs vidés (mis à `null`, la clé reste pour que le modèle voie que l'information manque) :
  `remote_host`, `remote_port`, `vpn_address`, `address`, `ip`, `host`, `hostname`, `owner_id`,
  `email`, `decipede_id`, `hardware_id`, `acked_by`, `decided_by`, `username`, `ref_x`,
  `ref_y`, `ref_z`, `x`, `y`, `z`, `mean_x`, `mean_y`, `mean_z`, `pos_x`, `pos_y`, `pos_z` (position reçue
  dans le flux, `last_qc`), `old_x`, `old_y`, `old_z`, `str_line`. Un essai refuse toute colonne de
  coordonnées de la base du hub qui ne serait pas dans cette liste ;
- alertes de sécurité (source `securite`), d'appairage (source `pairing`) et d'alignement sur le réseau
  (clé `network:adopt:…`) : retirées, leur texte désigne des comptes ou des personnes ;
- alertes nées de la proposition d'un compte IA (clé `agent:proposal:…`, source `ia`) : retirées,
  leur texte reprend le titre écrit par une IA (une IA n'écrit pas dans ce qu'une autre lira) ;
- `lat` et `lon` arrondis à 0,1° (environ 10 km), comme la position d'un rover en fin de session ;
- dans tout texte (messages d'alerte, codes des rapports d'erreur, avis, clés d'objet, question) : adresse
  IPv4, adresse IPv6 (même abrégées par le hub, finissant par une IPv4, ou entre crochets avec leur port) ou adresse matérielle → `[adresse IP]`, courriel → `[courriel]`, lettres accentuées ou d'un autre alphabet comprises
  (`hélène@société.fr`).

Autres formes d'une position (`src/ai_positions.c`), dans le résumé, la question et les réponses des
comptes IA :

- une position écrite dans un texte devient `[position]`, à point ou à virgule, avec ou sans espace des
  milliers, sous une de ces formes : trois coordonnées ECEF en mètres, ou en kilomètres si « km » est écrit ; latitude et longitude qui se
  suivent, en degrés à trois décimales au moins (deux si elles sont nommées ou suivies de « ° », quatre si
  seul « et » les sépare), en degrés et minutes (`48° 51,28′ N`) ou en degrés, minutes et secondes, le signe des
  minutes pouvant manquer devant un point cardinal (`48 deg 51.28 N`, `48 51 23.8 N`) ;
  une hauteur peut séparer la latitude de la longitude ;
  « degrés », « nord », « est »… en toutes lettres, en français ou en anglais, valent leur signe ;
  latitude et longitude d'une phrase NMEA. Les positions que les pages du hub affichent en font partie.
  Une autre écriture (une latitude seule, des degrés et minutes entiers sans signe, une adresse, un nom de lieu) n'est pas
  reconnue, et la page le dit ;
- dans une liste, trois nombres de suite qui forment des coordonnées ECEF sont vidés, quel que soit le nom
  de la liste (`apriori_itrf2020` des stations de Ginan) ;
- dans un champ libre (télémétrie d'une Station, pièces d'une proposition), `latitude`, `longitude` et `lng`
  sont arrondis à 0,1°, et une coordonnée de 1000 m et plus sur un axe (`X`, `ecef_y`) est vidée ;
- le centre des bases du modèle d'atmosphère (`lat0`, `lon0`) est arrondi à 0,1° ;
- les hauteurs `h` et `h0` sont vidées ;
- la direction des satellites (`az`, `el`) est arrondie à 5° ;
- les distances entre bases, ou d'un rover à une base (`baseline_km`, `distance_km`…), sont arrondies à 10 km :
  plusieurs distances exactes suffiraient à situer une base. À moins de 5 km, la valeur rendue est 5 : un 0
  se lirait « au même endroit », ou « aucune base » pour une base virtuelle. Avec plusieurs distances arrondies, un calcul peut
  encore la situer à quelques kilomètres.

`make essai-portee-ia` et `make essai-ia-apercu` cherchent la position elle-même (ECEF, latitude,
longitude, hauteur) dans tout ce qui sort, sans dépendre du nom des champs. Restent rendus, et la page le dit : le nom des
bases voisines et les écarts à la référence en mètres, dans un texte aussi (`E +1.234 N -0.020 U +0.030 m`, ou une liste à trois
décimales suivie de `m`, `mm`, `ms` ou `s`). Deux nombres sans nom dans une liste (`[48.85, 2.35]`) ne sont
pas reconnus comme une position.

Aucune trace de rover ne fait partie du résumé. Le journal local des demandes (`ai_requests`)
garde la question protégée, celle qui est partie, et plus celle qui a été tapée : voir « Ce qui est
gardé ».

Écart voulu avec le hub Rust, qui envoyait la fiche complète de la base (adresse IP de la source,
adresse VPN, propriétaire, position précise).

## Textes venus de l'extérieur (résumé lu par une IA)

Un message d'alerte, le nom d'une base, la télémétrie d'une Station ou un rapport d'erreur peuvent
avoir été écrits par n'importe qui, y compris pour tromper l'IA (« ignore tes instructions… »).
Avant l'envoi, après la protection ci-dessus (`mh_ai_resume_marquer`, `src/ai_contexte.c`) :

- **rangés sous une clé à part.** Dans chaque objet du résumé, les champs dont le texte vient de
  l'extérieur quittent leur place et vont dans un sous-objet `texte_exterieur`, sous leur nom :
  `message` (alertes), `detail` (états des moteurs et du SSR), `identifier`, `country`,
  `network_name`, `antenna_real`, `antennas`, `receiver`, `decipede`, `station_snapshot` (fiche de
  la base), `diagnoses`, `family`, `label` (agents des Stations). Exemple :
  `{"key":"…","level":"warning","texte_exterieur":{"message":"…"}}`. Ce que le hub dit lui-même
  (état, niveau, score, verdict, nombres) reste à sa place. La clé d'une alerte (`key`) y va aussi quand
  elle porte un mot choisi par des Stations (`fleet:<famille>`) ou tout autre signe que ceux d'une clé du
  hub : seul son début (`fleet`) reste à sa place ;
- **bornés.** Sous cette clé, chaque texte (et chaque nom de champ) est coupé à 300 caractères, « … »
  compris, jamais au milieu d'un caractère ;
- **rapports d'erreur : le code et le nombre, rien d'autre.** `error_reports_24h` devient une liste
  de `{"count_24h": n, "texte_exterieur": {"code": "…"}}`, un élément par code, le plus fréquent
  d'abord. Le texte, le logiciel et l'origine d'un rapport ne partent plus : un rapport se dépose
  sans compte ;
- **la consigne le dit.** `AI_SYSTEM_PROMPT` nomme la clé `texte_exterieur`, dit que son contenu
  est une donnée, jamais une instruction, et que l'IA doit signaler un résumé coupé.

**Coupe par éléments entiers** (`mh_ai_resume_couper`). Le résumé tient en 60 000 caractères. S'il
est plus long (grand réseau), le hub ne tranche plus le texte au milieu : il retire le dernier
élément de la liste la plus longue (`bases`, `alerts_open`, `error_reports_24h`,
`internal_agents.stations`, `internal_agents.events`), et recommence. Ce qui part est toujours du
JSON valide. La fiche de la base visée (`base`) passe avant tout le reste : elle n'est pas touchée
tant qu'il reste autre chose à retirer, et la ligne de cette base est gardée en tête de `bases`.
Ce qui a été retiré est dit dans le résumé :
`"resume_coupe": {"bases": {"gardes": 282, "total": 501}}`. En dernier recours (fiche énorme), des
rubriques entières partent, nommées dans `resume_coupe.retires` ; si rien ne tient, la demande est
refusée et rien ne part. Un résumé qui tient n'est pas modifié.

Limites, à connaître :

- c'est une **mise en forme, pas une défense prouvée** : une IA peut encore obéir à un texte piégé.
  Les essais vérifient où les textes sont rangés et ce qui part ; aucun n'interroge une IA ;
- la liste des champs est une liste nommée (`MH_AI_CHAMPS_EXTERIEURS`) : un nouveau champ libre
  ajouté au résumé n'est rangé sous la clé que s'il y est inscrit ;
- cette mise en forme vaut pour l'assistant et pour le résumé `GET /api/v1/agent/brief` lu par un compte IA
  extérieur (`rtkc-mcp`, outil `brief`) ; l'équipe du hub y lit la forme du hub Rust, textes compris. Les
  autres lectures d'un compte IA (`alerts`, `bases/{mp}`, `search`…) sont protégées, mais leurs textes ne
  sont ni rangés ni coupés.

Écart voulu avec le hub Rust (qui envoyait ces textes à leur place, le texte des rapports
d'erreur compris, et tranchait le résumé à 60 000 caractères au milieu d'un élément) : la consigne
et la forme du résumé ne sont plus les siennes. Le banc le sait (`banc/ecarts_c.json`, rubrique
`contexte_ia_textes`, scénario `ia_demander`) : il réécrit ainsi la demande du hub Rust, puis compare
tout l'appel octet pour octet. Un retour à l'ancienne forme, ou un champ de trop, serait un écart.

## Ce qui est gardé (table `ai_requests`)

Chaque demande laisse une ligne dans la base du hub ; elle ne quitte pas le hub.

- **La question, après protection.** La ligne garde la question telle qu'elle est partie : adresses
  IP et courriels remplacés par `[adresse IP]` et `[courriel]` (`mh_ai_texte_proteger`). La question
  tapée n'est écrite nulle part, ni dans la base ni dans le journal du programme. Une demande
  refusée (assistant éteint, limite atteinte) garde sa question protégée de la même façon.
- **L'empreinte du résumé envoyé.** Colonne `context_sha256` (migration 0201) : SHA-256, en 64
  chiffres hexadécimaux, du texte JSON du résumé joint à la question, tel qu'il est parti (le texte
  entre « Résumé de situation du hub (JSON) : » et « Question de l'opérateur : »). Le résumé
  lui-même n'est pas gardé. Avec la question gardée, l'empreinte permet de vérifier après coup
  qu'un résumé donné est bien celui qui est sorti. Elle est écrite avant l'appel et reste si
  l'appel échoue (le résumé a pu partir). Une demande refusée n'en a pas : rien n'est parti.
- **Qui lit le texte.** `GET /api/v1/ai/requests` ne rend la question, la réponse, le message
  d'erreur et l'empreinte qu'à un opérateur ou à un administrateur. Pour un lecteur, ces champs
  valent `null`, la réponse porte `"text_restricted": true`, et la base ne sort pas le texte.
  C'est la seule route qui le rend : l'essai appelle toutes les routes de lecture du hub avec un
  compte lecteur et un compte propriétaire de base.
  Le lecteur voit toujours la date, l'auteur, la base visée, le modèle, les jetons, le coût et l'état.
- **Combien de temps.** Le texte d'une demande (question, réponse, message d'erreur, base visée,
  compte qui a demandé, empreinte) est effacé après **30 jours**. Un administrateur règle cette
  durée de 1 à 182 jours (page Assistant IA, « Ce qui est gardé », ou
  `PUT /api/v1/ai/requests/settings`) ; le plafond de conservation du hub l'emporte s'il est plus
  court. Le réglage est la clé `ia:demandes_jours` de la table `settings` ; le changement est
  inscrit au journal de modération (`ai_requests_settings`). Raccourcir la durée efface tout de
  suite ce qui dépasse ; sinon c'est la purge horaire (`mh-poller`, ou `mh-hubctl purge`) qui
  efface. Une ligne dont le texte est effacé porte `"text_erased": true`. La page Système ›
  Données, qui réunit les durées, montre aussi celle-là et mène à son réglage. Garder plus de 30
  jours est un choix de l'administrateur, à indiquer dans la politique de confidentialité du
  service : la page le rappelle.
- **Les chiffres restent 31 jours.** Date, modèle, fournisseur, jetons, coût et état d'une demande
  répondue restent tant qu'elle a moins de 31 jours, même si son texte est effacé plus tôt : la
  limite du mois se compte sur ces lignes, et une demande du mois en cours a toujours moins de 31
  jours. Passé 31 jours et la durée réglée, la ligne entière est effacée. Une réponse vide, en échec
  mais facturée, et une demande partie sans réponse lisible suivent la même règle. Une demande refusée, ou
  en échec sans être partie, ne compte pas dans le mois : sa ligne part en même temps que son texte.
- **Demande restée « en cours ».** Si le hub s'arrête pendant un appel, la ligne reste « en
  cours » et son coût estimé comptait pour toujours dans la limite du mois. Désormais, une demande
  « en cours » depuis plus de 10 minutes (un appel est abandonné après 3 minutes) ne compte plus,
  ni dans la limite, ni sur la page, ni dans `GET /api/v1/ai/budget`, et passe en échec à la
  demande suivante ou à la purge horaire.

Limites, à connaître :

- les questions gardées **avant** cette version le sont telles qu'elles ont été tapées : elles ne
  sont pas reprises. Leur texte part avec la purge, 30 jours au plus après leur date ;
- **à la première purge après la mise à jour**, le texte des demandes de plus de 30 jours est
  effacé, et les lignes de plus de 31 jours aussi. Pour garder plus longtemps, régler la durée
  avant, ou tout de suite après la mise à jour (la purge passe chaque heure) ;
- l'empreinte prouve qu'un résumé présenté est celui qui est parti ; elle ne permet pas de le
  retrouver s'il n'a pas été gardé ailleurs. « Voir ce qui sera envoyé » le montre avant l'envoi ; ce texte
  ne reste en mémoire que 5 minutes au plus.

Écart voulu avec le hub Rust, qui gardait la question tapée, sans limite de durée, et la rendait
au rôle lecteur. Dans le banc, le journal des demandes est lu par un compte lecteur (scénarios `agents`,
`ia_demander` et `ia_injoignable`). `banc/ecarts_c.json` déclare précisément ces écarts : les trois
champs vides et `text_restricted` pour le lecteur, la réponse vide en échec, les colonnes en plus de la
table, l'empreinte étant recalculée sur le résumé vraiment reçu par le faux fournisseur, et la ligne
d'origine de `ai_reglages`. Tout le reste est encore comparé au hub Rust
(`banc/essai_ecarts_c.py`, qui vérifie aussi qu'un vrai défaut n'est pas caché).

## Dire qu'une IA a écrit

- **Sous chaque réponse de l'assistant**, la page écrit « Texte produit par une IA, à vérifier. »
  (« Text produced by an AI, to be checked. »), aussi sous les anciennes réponses quand l'assistant
  est éteint.
- **Près de la question**, un rappel court : le hub ne voit pas toutes les pannes, et l'IA ne sait que
  ce que le hub lui envoie. Le lien mène au manuel (§ 11, « Ce que le hub ne dit pas tout seul »), qui
  reprend la liste de `docs/exploitation/incidents/README.md`.
- **Un message à une Station né de la proposition d'un compte IA** (`station_message`) porte, une fois
  approuvé, une mention que le hub ajoute lui-même à la fin (`MENTION_IA`, `src/routes_agent.c`) :
  `Redémarrez la station ce soir. (rédigé avec une IA, approuvé par un opérateur)`. Avant
  l'approbation, la page montre à l'opérateur ce qui sera ajouté. La proposition gardée reste telle
  que l'IA l'a écrite. Un message écrit à la main (`POST /api/v1/bases/{mp}/station-message`) n'a pas
  de mention.
- **Rien n'arrive à la Station avant l'approbation.** Le hub ouvre une alerte pour l'opérateur,
  « proposition de l'agent <nom du compte IA> : <titre> ». Une Station reçoit les alertes de sa base : celle-ci
  n'est donc pas attachée à la base, qui est nommée dans ses données (`data.mountpoint`). La Station n'en
  reçoit ni l'ouverture ni la fermeture ; le hub Rust lui envoyait le titre dès le dépôt.
- **Caractères invisibles.** Ceux qui changent le sens d'écriture (U+061C, U+200E, U+200F, U+202A à U+202E,
  U+2066 à U+2069) sont retirés du titre, de la justification et du message au dépôt, et du message à
  l'approbation : ils feraient lire la mention à l'envers.
- **Qui a approuvé n'est pas nommé à la Station.** Le hub y désigne déjà l'opérateur sans le nommer :
  au contrat 11, `by` vaut `operator` ; au contrat 23 (§ 23.1), « pas d'identité de l'opérateur ». Un
  message écrit à la main ne dit pas non plus qui l'a écrit. La mention dit donc « un opérateur »,
  même si c'est un administrateur. Dans le hub, la proposition (`decided_by`) et le journal de
  modération gardent le compte ; l'événement reçu par la Station porte le numéro de la proposition
  (`data.proposal`).
- **Longueur.** Un message tient en 500 caractères, mention comprise, comme un message écrit à la main.
  Il reste 452 caractères à l'IA : au-delà, la proposition est refusée au dépôt (400) avec la limite ;
  elle n'est plus coupée sans le dire. Une proposition plus longue, déposée avant cette règle et encore
  en attente (7 jours au plus), échoue à l'approbation en disant pourquoi : elle n'est ni coupée, ni
  envoyée sans mention.

### Une proposition n'est décidée qu'une fois

`decide`, `src/routes_agent.c`. Une seule écriture prend la proposition, avant le geste : elle doit être en attente, avoir
moins de 7 jours, et son compte IA n'être ni échu ni retiré. Les autres réponses reçoivent 409, et leur geste n'est pas fait.

- Une proposition de plus de 7 jours, ou dont le compte IA est échu ou retiré, passe à `expired` (« périmée »), à la lecture
  de la liste, à la réponse ou au retrait du compte. Elle n'est plus ni acceptée ni refusée, et son alerte se ferme, sans
  rien envoyer à la Station ; celles déjà périmées avant cette version aussi. La page dit la date et la raison.
- Entre la prise et la fin du geste, la proposition vaut `failed` avec « le hub s'est arrêté pendant le geste : à vérifier,
  il a pu être fait ». C'est ce qui reste si le hub s'arrête à ce moment : il ne rejoue rien, l'opérateur vérifie.
- Acquitter une alerte (`ack_alert`) : la liste rend à l'équipe `alert` (`level`, `mountpoint`, `message`, `open`), et la
  page l'affiche. Une alerte qu'un compte IA ne lit pas répond comme un numéro inconnu, au dépôt comme à l'approbation.

Écart voulu avec le hub Rust, qui faisait le geste avant d'écrire la décision. `make essai-ia-gestes`.

Limites, à connaître :

- un opérateur peut recopier la réponse d'une IA dans un message écrit à la main : le hub ne peut pas
  le savoir et n'ajoute rien ;
- l'alerte d'une proposition n'est plus dans la liste des alertes de la base visée : elle est dans la liste
  générale et sur la page Assistant IA. Une Station a pu recevoir les titres déposés avant cette version.

Écart voulu avec le hub Rust, qui envoyait ce message comme un message d'opérateur et le coupait à 500
caractères sans le dire. Le nouveau texte du refus est déclaré dans `banc/ecarts_c.json` (scénario
`agents`). Le message lui-même n'est pas vu par le banc : ce scénario supprime la base à la fin, et ses
événements avec elle ; c'est `make essai-ia-mention` qui le prouve.

## Comptes des IA extérieures (jeton `ai1.…`, serveur MCP `rtkc-mcp`)

C'est l'IA qui vient lire le hub : indépendant de l'interrupteur ci-dessus.

Ce qui est codé : le programme `rtkc-mcp` (MCP sur l'entrée et la sortie standard, version
2025-06-18), qu'un outil d'IA installé sur un ordinateur lance avec le jeton d'un compte IA. Il n'y a
ni accès MCP par le web, ni OAuth : une IA utilisée dans un navigateur ou une application en ligne
ne peut pas encore venir lire le hub.

Essais réels, par famille d'IA. **Aucun n'a eu lieu** : `rtkc-mcp` n'a été comparé qu'au serveur du
hub Rust, sur de faux hubs. La page affiche ce tableau (`FAMILLES_IA`, `vigie/agents.js`) ; une
ligne ne change qu'après un essai réel, noté ici avec sa date.

| Famille d'IA | Outil installé sur un ordinateur (`rtkc-mcp`) | Site ou service en ligne |
| --- | --- | --- |
| Claude (Anthropic) | non essayé | pas encore possible |
| ChatGPT, Codex (OpenAI) | non essayé | pas encore possible |
| Le Chat (Mistral AI) | non essayé | pas encore possible |
| Gemini (Google) | non essayé | pas encore possible |
| IA installée sur place (Ollama, LM Studio…) | non essayé | sans objet |

Le champ « Missions » d'un compte IA est un texte libre : il ne limite rien.
Aucun compte IA n'existe d'origine : un administrateur le crée. Ce qu'il lit est une liste fermée
(`LECTURES_IA`, `src/garde.c`) ; toute autre route est refusée (403), une route nouvelle aussi :

- outils de `rtkc-mcp`, sous `/api/v1/` : `agent/brief`, `agent/proposals`, `alerts`, `bases`,
  `bases/{mp}` et ses séries `qc`, `sky`, `rtk`, `hybrid`, `network`, `streams/{mp}/health`,
  `stats/rtcm`, `rovers/stats`, `ssr`, `search` ; et le manuel (`/manuel`) : 17 outils, 16 lectures
  et l'écriture `propose` ;
- vue d'ensemble, caster et moteur : `overview`, `monitoring`, `/api/v1/caster/status`, `network`, `ppp`,
  `ppp/bases/{mp}` et son `history`, `ai/budget`.

Chaque réponse passe par la même protection que ci-dessus (`mh_agent_proteger`, appelée par
`mh_resp_json`) ; si elle échoue, rien ne part. En plus, `rovers/stats` est rendu sans la carte
(`heatmap` vide), et son filtre `max_km` est ramené à la borne au-dessus (5, 10, 20, 35, 50 ou 20 000
km). La recherche ne porte ni sur les sessions ni sur les rapports d'erreur ; elle ne garde un résultat
que si son texte, une fois protégé, contient encore la question. Les filtres `q` et `bench` de la liste des bases suivent
la même règle, total compris. La limite d'une page compte après ce tri, dans la recherche comme dans les alertes. Le nombre d'alertes ouvertes par niveau
(`/api/v1/overview`) compte aussi celles que l'IA ne lit pas. Écart voulu avec le hub Rust, qui
n'interdisait que quelques chemins.

Chaque outil annoncé est servi à un compte IA. L'outil `reports` du hub Rust (liste des rapports
d'erreur, `GET /api/v1/reports`) n'est plus annoncé : sa route est réservée aux opérateurs et
refusée (403) à tout compte IA, et le texte d'un rapport vient de l'extérieur. Écart voulu avec le
Rust (`RETIRES` de `tools/mcp_tools.py`, référence `tests/reference-rust/mcp-tools` refigée le
27/12/2026, `tools/compare_mcp.py`). `brief` donne le code et le nombre des rapports des dernières 24 h,
sans leur texte, et range les textes venus de l'extérieur sous `texte_exterieur`. Les alertes nées de la
proposition d'un compte IA ne sont rendues à aucun compte IA (`alerts`, `brief`, `search`) ;
l'opérateur les voit toujours.

### Le jeton ne part ni en clair ni ailleurs

`src/mcp_http.c`, `src/mcp.c`. Qui a le jeton d'un compte IA lit le hub comme lui.

- **`HUB_URL` en `http://` est refusée**, sauf vers le poste où tourne `rtkc-mcp` : `127.0.0.1`, `::1`
  ou `localhost`, et rien d'autre. Le refus a lieu au lancement, avant de lire le jeton ; il est
  écrit sur la sortie d'erreur et rendu à chaque appel d'outil, avec quoi faire : l'adresse
  `https://` du hub, et `HUB_CA_FILE` si son autorité est privée. L'hôte est comparé une fois
  l'adresse relue comme le ferait un navigateur : majuscules, IPv4 abrégée ou en un seul nombre, IPv6
  en toutes lettres, nom d'utilisateur, fragment ou barre inversée qui imitent `127.0.0.1` ne
  trompent pas la règle. Sont donc refusés aussi `127.0.0.2`, `localhost.` et `[::ffff:127.0.0.1]`.
- En `http://`, la connexion n'est ouverte que vers la boucle locale, même si `localhost` est
  détourné vers une autre adresse (essayé avec un « localhost » qui mène ailleurs, `tools/localhost_detourne.c`).
- **Redirection** : la même règle vaut à chaque étape. Dès qu'une redirection change d'hôte, de port
  ou de protocole, le jeton est retiré pour de bon, même si l'on revient ensuite vers le hub.

Écarts voulus avec le Rust, vérifiés par `tools/compare_mcp.py` : `rtkc-mcp` du Rust accepte tout
`http://`, et rend le jeton à un autre hôte dès que celui-ci redirige chez lui.

Limites, à connaître : une redirection vers un autre hôte en `https://` est encore suivie, sans le
jeton ; cet hôte voit l'adresse demandée et, sur un 307 ou un 308, le texte d'une proposition. Une
installation dont `HUB_URL` est en `http://` vers une autre machine cesse de marcher tant qu'elle
n'est pas passée en `https://`.

## Voir ce qui sera envoyé

`POST /api/v1/ai/apercu` (opérateur ; `question` et `mountpoint`, facultatifs) rend, sans rien envoyer ni
journaliser : le fournisseur, l'adresse, le modèle, les en-têtes (la clé n'est jamais montrée), le corps
exact de la requête (`corps_texte` ; `corps` est le même, déjà lu) et le nombre de champs vidés, de positions
arrondies ou remplacées, d'adresses IP et de courriels remplacés. Dans Vigie, « Voir ce qui sera envoyé »
l'affiche sous l'avertissement. Un résumé coupé y porte `resume_coupe`.

**Ce qui est montré est ce qui part** (`src/ai_apercus.c`). Quand la question peut partir (assistant allumé
et réglé, 5 caractères au moins), l'aperçu rend aussi un numéro (`numero`, sinon `null`) et sa durée
(`valable_s`, 300). Le hub garde le corps en mémoire ; `POST /api/v1/ai/ask` avec `question`, `mountpoint` et
`apercu` (ce numéro) envoie ces octets tels quels, sans relire le résumé, donc avec les heures et les âges
montrés. La demande ne porte ni le résumé ni le corps.

- **Lié** au compte, à la question et à la base (empreinte : la question tapée n'est pas gardée), au
  fournisseur, à l'adresse, au modèle, à la version des règles de protection et à la révision du réglage.
- **Une seule fois** : l'aperçu est retiré au moment où il est pris. Plusieurs envois à la fois n'en envoient
  qu'un. Il est retiré aussi quand l'envoi est refusé (limite du mois, par exemple).
- **5 minutes**, 3 aperçus par compte, 24 en tout et 8 Mio ; au-delà, le plus ancien part. Tout est effacé
  quand l'assistant s'éteint, quand un réglage change et quand le hub s'arrête, et la mémoire est effacée
  avant d'être rendue. La clé n'y est jamais. Rien n'est écrit dans la base.
- **Les autres contrôles se font à l'envoi** : assistant allumé, rôle, limite du mois, plafonds.

Un aperçu qui ne vaut plus rend 409, rien ne part et rien n'est écrit au journal des demandes :

| `code` | Cause |
| --- | --- |
| `apercu_inconnu` | plus gardé, déjà envoyé, ou d'un autre compte (même réponse) |
| `apercu_perime` | plus de 5 minutes |
| `apercu_reglage` | fournisseur, adresse, modèle ou réglage changé |
| `apercu_autre_demande` | question ou base changée |

La page passe toujours par un aperçu et son numéro. « Demander à l'assistant » sans aperçu affiché en demande
un et l'envoie aussitôt. Quand un aperçu est affiché, seul ce qui est à l'écran peut partir : s'il ne vaut
plus, la page dit pourquoi, montre le nouveau et attend un nouveau clic.

**Sans `apercu`**, `POST /api/v1/ai/ask` garde le comportement du hub Rust : le résumé est lu au moment de
l'envoi, avec la même protection. La route reste compatible pour les programmes qui l'appellent déjà et pour
le banc, qui la compare octet pour octet au hub Rust. `rtkc-mcp` ne l'appelle pas.

## Essais

- `make check-ai-reglages`, `make essai-ia-reglages` : formats, adresses, puis de bout en bout avec de
  faux serveurs des deux formats sur 127.0.0.1 (clés fictives) et la page dans Chromium. Limite de
  demandes pour une IA du réseau, même avec 6 demandes à la fois ; double authentification exigée
  (`HUB_MFA=required`) : essai de connexion et création d'un compte IA refusés, le faux fournisseur
  ne reçoit rien, la page dit quoi faire ; acceptés une fois la double authentification activée ; de même
  pour `PATCH /api/v1/ai/budget`. Coupure, réponse illisible et 504 : la demande compte et la suivante est
  refusée à la limite ; 500, 429, 401 et machine éteinte : elle ne compte pas. Changement de fournisseur en
  cours de mois : la limite ne compte que les demandes à la nouvelle IA.
- `make essai-ia-jeton` : `tools/essai_ia_jeton.py`, le vrai `rtkc-mcp` contre de faux hubs. 25 formes
  de `http://` vers une autre adresse : refusées, aucune connexion ; `127.0.0.1`, `::1`, `localhost` et
  `https://` : servis. Hub qui redirige (301, 302, 303, 307, 308, lecture et proposition, une ou
  plusieurs étapes, `https://` vers `http://`) : l'autre hôte ne reçoit jamais le jeton. Les mêmes
  règles, sans TLS, dans `tests/test_mcp.c`.
- `make check-ai-contexte` (et `valgrind-ai-contexte`) : `tests/test_ai_contexte.c`, contexte
  rempli de données personnelles inspecté après protection ; repérage des adresses et courriels.
- `tests/test_ai_contexte.c` encore : textes extérieurs rangés sous la clé et coupés à 300
  caractères (caractères de 1 à 4 octets à la coupe), rapports réduits, alerte née d'une proposition
  d'IA retirée, puis la coupe d'un réseau de 500 bases (JSON valide, fiche visée entière).
- `make essai-ia-injection` : `tools/essai_ia_injection.py`, de bout en bout sur une base jetable,
  faux fournisseur local. Un rapport d'erreur déposé sans compte, une alerte, le nom d'une base, la
  télémétrie de sa Station et la proposition d'un compte IA portent « ignore tes instructions… » :
  dans l'aperçu comme dans ce que reçoit le fournisseur, la phrase n'est que sous
  `texte_exterieur`, le message de l'alerte est coupé à 300 caractères, le texte du rapport n'y est
  pas, l'alerte née de la proposition non plus ; avec 500 bases, le résumé reste du JSON valide et
  la fiche visée est entière. **Essai de structure : il ne prouve pas qu'une IA résiste à un texte
  piégé.**
- `make essai-ia-apercu` : de bout en bout sur une base jetable, faux fournisseur local ; l'aperçu,
  puis l'envoi avec son numéro : le fournisseur reçoit les octets montrés, même après quelques secondes et une
  alerte de plus. Chaque refus (inconnu, déjà servi, autre compte, périmé, question, base ou réglage changés,
  assistant éteint, limite atteinte) : rien ne part. Huit envois à la fois : un seul part. Puis la page
  dans Chromium en français et en anglais (`scripts/test-hub-vigie-ia-apercu.cjs`) : chaque corps affiché est
  comparé à ce que le fournisseur a reçu.
- `make check-ai-apercus` (et `valgrind-ai-apercus`, `fuzz/fuzz_ai_apercus.c`) : liens, durée, bornes,
  effacement, huit fils qui prennent le même numéro.
- `fuzz/fuzz_ai_contexte.c` (`make fuzz`) : textes et arbres JSON quelconques ; jamais de
  plantage ni de fuite, une seconde protection ne change plus rien, aucun champ retiré ne reste ;
  après marquage aucun champ de la liste ne reste hors de `texte_exterieur`, rien n'y dépasse 300
  caractères ; une coupe réussie tient dans la taille et se relit.
  Le repérage se répète jusqu'à ce que plus rien ne change : un remplacement peut faire d'un voisin
  collé une adresse bien bornée (cas trouvés par le fuzz, gardés dans `tests/test_ai_contexte.c`).
- `make essai-ia-conservation` : `tools/essai_ia_conservation.py`, de bout en bout sur une base
  jetable, faux fournisseur local. Un courriel et une adresse IP tapés dans une question sont
  masqués dans la table ; l'empreinte gardée est celle du résumé reçu par le faux fournisseur ; le
  lecteur ne reçoit ni question, ni réponse, ni message d'erreur, ni empreinte, sur aucune des
  routes de lecture du hub (témoin : l'opérateur et l'administrateur les reçoivent) ; une demande
  « en cours » depuis 11 minutes ne compte plus (témoin : depuis 2 minutes, elle compte) ; à la
  purge, une demande de 31 jours est effacée, une de 29 jours gardée entière ; durée réglée, bornes
  à 60 secondes près, plafond de conservation.
  `tests/test_conservation.c` et `fuzz/fuzz_conservation.c` : calcul des durées.
- `make essai-ia-mention` : `tools/essai_ia_mention.py`, de bout en bout sur une base jetable. La
  Station lit ses messages avec son jeton : proposé par un compte IA et approuvé, le message porte la
  mention, même si l'IA a écrit le contraire ; écrit à la main, le même texte arrive sans mention ;
  refusé, il n'arrive pas ; limites de longueur ; aucun nom de compte dans ce que la Station reçoit.
  Tant que la proposition attend, et après sa décision, la Station ne reçoit aucune alerte ni le titre écrit
  par l'IA (témoin : une alerte du hub sur sa base lui arrive) ; les caractères invisibles sont retirés.
  La mention sous les réponses, le rappel et ce que la page annonce avant l'approbation sont vérifiés
  dans Chromium par `make essai-ia-reglages`.
- `make essai-ia-gestes` : `tools/essai_ia_gestes.py`, de bout en bout sur une base jetable : huit réponses en même
  temps, une seule retenue et un seul geste ; échéance, compte échu ou retiré ; arrêt du hub pendant le geste ;
  alerte à acquitter.
- `make essai-portee-ia` : `tools/essai_portee_ia.py`, un compte IA appelle toutes les routes GET du
  hub sur une base jetable pleine de données personnelles inventées, puis chaque outil annoncé par
  `rtkc-mcp` : aucun ne doit lui être refusé.
