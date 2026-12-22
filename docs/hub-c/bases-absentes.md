# Hub C : entrées relayées et bases absentes de la table des sources

Propre au hub C (le hub Rust garde l'ancien comportement). Code : `c/rtkc-hub/src/bases_absentes.h`,
`src/poller.c` (`presence_relever`, `fermer_alertes_hors_suivi`), `src/routes_bases_absentes.c` ;
migration `crates/hub/migrations/0185_bases_absentes.sql` ; essai de bout en bout
`c/rtkc-hub/tools/essai_bases_absentes.py` (`make essai-bases-absentes`).

## 1. Le défaut corrigé

Chaque minute, `mh-poller` lit la table des sources du caster local (`/adm/api/v1/sourcetables`).
Elle contient la table `LOCAL` (les bases qui poussent vers notre caster) et, quand le caster relaie
un caster amont, les tables de ce caster amont. Jusqu'ici, chaque entrée relayée devenait une base
« proxy » active du réseau. Quand le relais est coupé, ces bases restent actives pour toujours :
l'accueil affiche « 0 base sur 1 432 », toutes muettes, avec autant d'alertes, et la carte se
remplit de bases mortes.

## 2. Ce qui change

1. **Entrées relayées** : une entrée d'une table autre que `LOCAL` n'est plus enregistrée comme
   base par défaut. Réglage `bases:table_sources` → `relayees` (booléen, **éteint par défaut**) pour
   retrouver l'ancien comportement. Les bases proxy déjà en base ne sont ni effacées ni changées.
2. **Absentes** : une base proxy que la table des sources ne contient plus depuis plus de
   `absence_jours` jours (réglage, **7 jours par défaut**, de 1 à 365) — et que le caster n'a pas vue
   depuis aussi longtemps — devient « absente de la table des sources ». Rien n'est supprimé ni
   archivé automatiquement ; son état (`bases.state`) ne change pas. Une base absente :
   - ne compte plus parmi les bases du réseau (accueil, `GET /api/v1/bases-live`,
     `GET /api/v1/bases-compact`, page Bases, carte) ;
   - n'est plus surveillée (surveillance, règle « muette »), ne compte plus dans la disponibilité ;
   - ses alertes ouvertes sont closes, datées, avec la raison « base absente de la table des
     sources » (`alerts.data.fermeture.raison`) ;
   - est listée à part : carte « Absentes de la table des sources » de la page Bases
     (`GET /api/v1/bases-absentes`), avec sa dernière présence et la date de son absence ;
     l'administrateur ou l'opérateur l'archive d'un clic, et la rétablit.
   Si elle réapparaît dans la table des sources, elle n'est plus absente au tour suivant.
3. **Accueil** : « N bases sur M » ne compte plus les absentes ; une ligne à part dit « N entrées
   absentes de la table des sources », avec un lien vers la liste.
4. **Alertes d'une base archivée** : à l'archivage (par l'application, ou par du SQL direct), les
   alertes ouvertes de la base sont closes, datées, avec la raison « base archivée » : tout de suite
   par l'application, au tour suivant de la minute de `mh-poller` pour du SQL direct. Elles ne
   comptent plus dans « points à surveiller » ni dans la cloche. Remise en service, la base est de
   nouveau surveillée normalement.

## 3. Pourquoi 7 jours

Un caster amont peut couper un relais quelques heures ou quelques jours (maintenance, coupure
réseau, redémarrage) sans que ses bases aient disparu ; une semaine couvre un long week-end et une
panne de plusieurs jours sans garder indéfiniment des bases mortes dans les comptes. L'administrateur
règle la durée (`PUT /api/v1/bases-absentes/settings {"absence_jours": N}`).

## 4. Réglage

`PUT /api/v1/bases-absentes/settings` (administrateur seulement), corps
`{"relayees": bool, "absence_jours": 1..365, "fermer_alertes": bool}` (champs facultatifs, tout
autre champ refusé) ; journal de modération `bases_table_sources` (avant, après). `fermer_alertes`
(allumé par défaut) commande la fermeture des alertes des bases archivées ou absentes (§ 2.4).
Un réglage illisible en base est ignoré : défauts (relayées éteintes, 7 jours, alertes closes).

## 5. Migration 0185

Une table du hub C seulement, `base_sourcetable_presence` (dernière présence, date d'absence), qui
n'écrit ni ne modifie aucune ligne existante. Retour arrière : en tête du fichier de migration.

## 6. Banc

Le banc compare le C au Rust avec l'ancien comportement remis dans la base du C
(`banc/ecarts_c.json`, `sql_avant_c` : `{"relayees": true, "fermer_alertes": false}`) ; la table et
sa ligne de migration sont déclarées propres au C. Les deux fonctions et leurs défauts sont essayés
par `tools/essai_bases_absentes.py`.

## 7. Sur une installation existante

Au premier tour de `mh-poller` après la migration, chaque base proxy reçoit pour dernière présence
connue la dernière écriture de sa ligne (`updated_at`) : des bases plus relayées depuis une bascule
deviennent absentes sept jours après cette date (ou plus tôt si l'administrateur baisse la durée).
Les bases proxy déjà archivées sont listées aussi (état « archivée »), et peuvent être rétablies.
