# IA interne du hub

> **Vous écrivez des cas d'épreuve ? Arrêtez-vous ici.** Cette page contient les règles à juger.
> Pour les causes, lisez seulement le [protocole des épreuves](ia-interne-protocole.md). Pour les actions,
> lancez `python3 -I tools/interne_actions_cas.py --consigne` depuis `c/rtkc-hub`.

Une aide à l'exploitation faite de règles écrites dans le hub : ranger les alertes par panne, nommer
la cause probable, dire quoi vérifier. Sans modèle de langue, sans fournisseur extérieur, et sans rien
envoyer hors du hub. À ne pas confondre avec l'[Assistant IA](assistant-ia.md), qui interroge un
fournisseur choisi par l'administrateur.

## Où on en est

**Une page range les alertes : « Alertes › À faire ».** Elle est toujours là, sans réglage, et ne fait que
lire. Elle dit une cause quand les mesures suffisent. Elle n'a jamais tourné sur un vrai réseau. Sont faits :

- le protocole et les cas de réglage, écrits avant le moteur ;
- le moteur qui range les alertes en dossiers et les met en ordre, puis la page « À faire »
  qui les montre ;
- une seule cause, la même sur « À faire », l'Accueil, la fiche d'une base et le résumé des agents.
- le [protocole des actions](ia-interne-actions-protocole.md) que l'IA pourrait
  faire seule, et leurs cas de réglage. **Aucune action n'existe** : le hub n'a aucun code pour agir seul.

| Pièce | Rôle |
| --- | --- |
| [Protocole des épreuves](ia-interne-protocole.md) | causes, format des cas, épreuves, seuils, ce que les nombres prouvent |
| `c/rtkc-hub/tools/interne_cas.py` | fabrique les cas de réglage, contrôle un fichier de cas, compte les fautes d'une réponse |
| `c/rtkc-hub/tests/donnees/interne_cas_reglage.json` | 278 cas inventés, aucune donnée réelle |
| `c/rtkc-hub/tools/essai_interne_cas.py` | contrôle l'outil, les cas, les nombres du protocole et la liste des alertes du hub |
| [Protocole des actions](ia-interne-actions-protocole.md) | quand chacune des quatorze actions partirait, ce qui l'arrête, ses plafonds, épreuves et seuils |
| `c/rtkc-hub/tools/interne_actions_cas.py` | fabrique les cas de réglage des actions, contrôle un fichier de cas, donne la consigne à l'auteur des cas d'épreuve |
| `c/rtkc-hub/tests/donnees/interne_actions_cas_reglage.json` | 838 cas inventés, aucune donnée réelle |
| `c/rtkc-hub/tools/essai_interne_actions_cas.py` | contrôle l'outil, les cas, les tableaux et les nombres du protocole des actions |
| `c/rtkc-hub/src/interne_regles.c` | la table fermée : famille, classe d'urgence et règle de rangement de chaque sorte d'alerte |
| `c/rtkc-hub/src/interne_dossiers.c` | le moteur : alertes en dossiers, ordre des dossiers. Ni base de données, ni réseau, ni horloge |
| `c/rtkc-hub/src/interne_faits.c` | des mesures aux faits : oui, non ou inconnu, aux seuils que le hub applique déjà (protocole, § 5) |
| `c/rtkc-hub/src/interne_causes.c` | la cause d'un dossier ou d'une base, ses preuves, ce qui manque |
| `c/rtkc-hub/src/interne_lecture.c` | la seule lecture de la base de données ; toutes les pages passent par elle |
| `c/rtkc-hub/vigie/causes.js` | les phrases des causes, en français et en anglais, partagées par toutes les pages |
| `c/rtkc-hub/tests/test_interne_causes.c` | chaque fait à sa borne, les contradictions, puis 100 000 tirages au hasard |
| `scripts/test-hub-vigie-une-cause.cjs` | les mêmes mots sur « À faire », l'Accueil et la fiche, avec un vrai hub |
| `c/rtkc-hub/tests/test_interne_dossiers.c` | un essai par règle avec ses bornes, puis 100 000 tirages au hasard |
| `c/rtkc-hub/tools/essai_interne_cles.py` | chaque alerte ouverte par le hub est rangée dans une famille |
| `c/rtkc-hub/tools/essai_interne_moteur.py` | passe les cas de réglage au moteur, sans leur réponse, et juge le rangement, les faits et la cause |
| `c/rtkc-hub/src/routes_interne.c` | `GET /api/v1/ia-interne/a-faire` et `…/causes` : des codes et des nombres ; `causes` ajoutées à `GET /api/v1/agent/brief` |
| `c/rtkc-hub/src/interne_texte.c` | un texte venu d'une Station ou d'un rover, sur une ligne et coupé |
| `c/rtkc-hub/vigie/a-faire.js` | la page : phrases en français et en anglais, titre et liens de chaque sorte d'alerte |
| `c/rtkc-hub/tools/essai_interne_page.py` | chaque sorte d'alerte a son titre, chaque lien mène quelque part, aucune phrase interdite |
| `c/rtkc-hub/tools/essai_interne_a_faire.py` | la route sur un vrai hub et une base jetable |
| `scripts/test-hub-vigie-a-faire.cjs` | la page dans Chromium |

```bash
make -C c/rtkc-hub essai-interne-cas essai-interne-actions-cas check-interne essai-interne-cles essai-interne-moteur essai-interne-page
make -C c/rtkc-hub essai-interne-a-faire vigie-a-faire-check   # un hub et PostgreSQL ; Chromium
```

Ces essais font aussi partie de `make check`. Ceux de la première ligne ne demandent ni base de données, ni
réseau, ni construction du hub. Trois d'entre eux lisent les sources du hub : **une nouvelle alerte ajoutée
dans `c/rtkc-hub/src` les fait échouer** tant qu'elle n'est pas dans la table `ALERTES` de l'outil, dans
l'annexe du protocole, dans `src/interne_regles.c` et dans la table `SORTES` de `vigie/a-faire.js`.

## La page « À faire »

Dans **Alertes › À faire**, ouvrez **Chronologie et continuité** pour dater les indices du
dossier en UTC. Les ouvertures d’alertes, la dernière présence de chaque source et la dernière
fenêtre de corrections proviennent du même instantané. Le volet reprend au plus 30 bases et
200 alertes et signale une liste partielle. Les alertes individuelles restent consultables
séparément. Déplier un volet ne les acquitte jamais.

L’équipe voit les sessions mobiles encore ouvertes et peut consulter les six premières
par base dans **Rovers**. Une session NEAR peut figurer sur deux montages. Le total du caster
la compte une seule fois. La liste ne reconstitue pas les déconnexions passées et ne prouve
aucune réception sur le terrain. Un propriétaire ne reçoit pas les données du volet.

Si le Hub mesure encore des corrections après une alerte de sonde, vérifiez d’abord la
visibilité du service. Une mesure vieille de 25 secondes ou plus ne suffit plus. Un indice
sur le réseau entier ne garantit jamais la continuité d’une base particulière. Les horaires
proches aident à comparer les incidents. À eux seuls, ils ne prouvent pas une cause commune.


En haut, elle dit ce que c'est : des règles écrites par nous, pas un modèle de langue ; elle peut se tromper ;
elle n'envoie rien à une IA extérieure. « En savoir plus » ajoute que les liens sont choisis d'avance, une ligne
par sorte d'alerte : il n'y a pas de recherche dans cette version. Un bandeau dit combien de dossiers sont à voir
et lequel ouvrir d'abord. Elle ne dit jamais que tout va bien : sans dossier,
elle écrit « Rien à signaler parmi ce que j'ai pu voir », et la liste de ce qu'elle n'a **pas** pu voir reste
affichée (bases sans contrôle qualité, sans position mesurée, sans compte rendu de leur Station, surveillance
arrêtée, machine sans nouvelles, alertes trop nombreuses pour être lues…).

- **Calculée à l'ouverture, rien gardé** : une seule lecture de la base, dans une transaction en lecture
  seule, annulée à la fin. Aucune table, aucun programme de plus. Relue chaque minute tant qu'elle est ouverte.
- **Droits** : chacun voit ce que son compte voit déjà. Un propriétaire ne voit que les alertes de ses bases.
  Un compte IA extérieur est refusé (403).
- **« J'ai vu »** fait la même chose qu'« Acquitter ». La page envoie le numéro de chaque alerte affichée à la
  route habituelle (`POST /api/v1/alerts/{id}/ack`, opérateur ou administrateur) : une alerte ouverte après
  l'affichage n'est donc jamais marquée. Le bouton dit combien d'alertes il marque et si le message à la
  [deuxième personne](alertes-escalade.md) est déjà parti, à quelle heure, ou quand il partirait. 200 alertes au
  plus par clic : un dossier de 10 000 alertes de sécurité en demande 50.
- **Déjà vu** : un dossier reste « déjà vu » tant qu'aucune alerte plus grave, plus urgente, ou déjà ouverte au
  moment du clic n'attend dedans. Toute hausse de gravité exige une nouvelle lecture. Si le niveau a augmenté entre l'affichage et le clic, le hub refuse cet acquittement et la page se rafraîchit.
  Une panne vue qui dure garde sa ligne, avec qui l'a vue et quand, et le bandeau reste orange. Il ne le reste pas
  pour la seule sécurité : le hub ne ferme jamais ces alertes, elles ne disent pas si l'attaque dure encore.
- **Premier geste** : une phrase par dossier, tirée des fiches d'incident, du manuel et de la page Serveur
  (table `GESTES` de `vigie/a-faire.js`), ou celle de la cause quand elle est plus précise.
- **Sécurité** : un compteur et des dates. Les messages et les adresses restent sur la page Alertes.
- **Textes venus d'ailleurs** (noms de bases, messages, clés inconnues) : une ligne, sans caractère invisible ni
  changement du sens de lecture, entre guillemets, échappés. Un point de montage est entier (100 caractères au
  plus) ; les autres noms sont coupés à 60, les messages à 240.
- **Lecture en panne** : la page dit qu'elle ne sait pas, et le journal du hub nomme la requête et l'erreur de
  PostgreSQL.
- **Liens** : le passage du manuel, la page du hub, et la fiche d'incident quand il y en a une. Le hub sert les
  fiches de `docs/exploitation/incidents` sur `/manuel/incidents/<fiche>`, en français, sans compte, comme le
  manuel. Elles sont dans l'image Docker à côté du manuel ; si elles manquent, le hub démarre et la page ne les
  propose pas.
- **Bornes** : 5 000 alertes ouvertes et 20 000 alertes de sécurité lues au plus ; au-delà, la page dit
  combien n'ont pas été lues. Avec 300 bases et 10 000 alertes de sécurité, la réponse a pris entre 0,1 et 0,2 s sur la machine
  de développement, hub instrumenté ; ce n'est pas une mesure sur Raspberry Pi. L'essai échoue au-delà de 1,5 s.

## Une seule cause

**Une panne a une cause, la même partout.** Avant, le hub en donnait trois : le message de la surveillance, la
colonne de l'Accueil, et un calcul du navigateur sur la fiche. Maintenant, `interne_lecture.c` lit une fois,
`interne_causes.c` décide, et chaque page ne fait qu'écrire des phrases (`vigie/causes.js`). Deux pages ouvertes
à des moments différents peuvent différer le temps d'une relecture.

- **Douze causes**, définies par ce qu'on trouverait sur place (protocole, § 3), « très probable » ou
  « possible ». Chacune vient avec ses preuves et ce qui manque pour en être sûr.
- **« Je ne peux pas trancher »** : une mesure manque, ou deux indices se contredisent. Une base muette dont la
  Station n'envoie pas de compte rendu est dans ce cas : courant, internet, sortie NTRIP et câble donnent la
  même image. C'est le cas de tout réseau où la télémétrie est éteinte, comme à l'installation.
- **Une demande, une sauvegarde, une alerte de sécurité ou inconnue** : aucune cause n'est écrite.
- **Une base muette, dans l'ordre** : le caster injoignable, le démarrage du hub, la panne de groupe ; puis ce
  que la Station a dit. Elle s'est tue en même temps que ses corrections (à 10 minutes près) : courant, internet
  ou logiciel. Elle rend encore compte : son récepteur se tait, ou c'est sa sortie NTRIP. Ses comptes rendus
  s'étaient arrêtés bien avant : ils ne prouvent rien.
- **Au retour**, si la Station a redémarré pendant la coupure, ou non, le hub le dit. Si elle a rendu compte au
  début de la coupure, il ne conclut pas : elle avait alors du courant et internet. Coupure de moins de 7 minutes
  sans redémarrage : il ne conclut pas non plus, car un compte rendu ne part que chaque minute.
- **Une base d'un autre caster** (relayée ou lue ailleurs) : le hub ne voit ni sa Station ni son récepteur. Il le
  dit, sans cause de Station ni compte rendu à attendre, et renvoie vers cet autre caster. Elle ne compte pas dans
  une panne de groupe. Sa position et son antenne, que le hub mesure lui-même, restent jugées.
- **Une base en quarantaine ou archivée** : c'est le hub qui refuse ses corrections. Il le dit, au lieu d'accuser la
  Station.
- **Corrections en retard** : la liaison de la base, ou l'horloge du hub quand toutes les bases ont le même
  décalage. Si la machine se dit pourtant à l'heure, il ne tranche pas.
- **Sans aucune alerte**, deux faits sont dits à l'équipe : l'horloge du hub fausse, et au moins trois Stations
  qui cessent ensemble de rendre compte alors que leurs corrections arrivent.
- **Le propriétaire d'une base** lit la même cause que l'équipe, cherchée avec tout le réseau, mais jamais
  combien d'autres bases sont touchées.
- **Branchée ou non** : d'après la dernière présence au caster notée par `mh-poller` (30 secondes), pas en
  interrogeant le caster. L'Accueil peut donc lister une base muette quelques secondes avant sa cause.
- **Ne pas accuser à tort, sur la fiche** : une base lente et saine reste verte entre deux corrections ; une base neuve,
  ou un hub qui vient de démarrer, a trois minutes pour une première mesure ; quand le hub reçoit les corrections, un
  compte rendu plus ancien qui dit le récepteur muet ne compte pas.
- **Quatre mesures de plus que le format des cas** : le dernier emploi d'un jeton par la Station, ses erreurs CRC
  qui augmentent, la première connexion d'une base et la durée de l'état des corrections. Le trajet
  de la fiche les lisait déjà. Aucun cas de réglage ne les éprouve, ni une base d'un autre caster, ni une panne sur une base en quarantaine : seulement `make check-interne essai-interne-a-faire`.
- **Messages des alertes** : la surveillance y écrit une cause générale. Les pages Accueil, Alertes, Modération,
  À faire et la fiche ne la montrent plus. Les courriels, Telegram, les webhooks et le texte brut de l'API
  l'ont encore, comme le hub Rust.

## Comment les alertes sont rangées

Les règles sont appliquées dans cet ordre ; une alerte prise par l'une n'est plus vue des suivantes.

1. **Rien à faire** : une ligne de journal, ou une alerte que le hub ne ferme jamais alors que tout est
   réglé. Au moindre doute, elle garde son dossier.
2. **Sécurité** : toutes ces alertes, un seul dossier.
3. **Caster injoignable**. Les silences commencés pendant la panne ou juste avant restent rattachés au
   caster pendant les 150 premières secondes du retour, le temps que les Stations se rebranchent.
4. **Démarrage du hub**. Pendant 10 minutes, le redémarrage peut expliquer un silence si le hub n'a pas
   revu la base depuis. Une présence datée de plus d'une minute dans le futur indique une heure à vérifier.
5. **Panne de groupe** : au moins 2 bases suivies et 30 % d'entre elles, muettes à partir des mêmes
   10 minutes. C'est la règle que le hub applique déjà (`src/fleet.c`), sans les bases d'un autre caster.
   Une majorité de Stations encore joignables oriente vers les sorties, le port ou le caster. Sans comptes
   rendus ou si tout le réseau tombe, la cause reste possible. Si une seule base reste muette dix minutes
   après le retour des autres, le hub la traite séparément.
6. **Panne commune mesurée par le hub** (`fleet:`) : les alertes de même nature des bases touchées. Le hub doit
   avoir jugé lui-même au moins 2 bases et 30 % des bases suivies. Une annonce des Stations, seules ou mêlées à
   moins de bases jugées par le hub, ne réunit rien : quelques Stations suffiraient à cacher la panne d'une autre.
   Une base seulement citée par l'annonce n'est pas comptée dans le dossier.
7. **Même base** : son flux et son matériel ensemble ; sa position à part.
8. **Services ou corrections** arrêtés à moins de 10 minutes les uns des autres.
9. **Le reste**, et toute sorte inconnue : un dossier par alerte.

L'ordre : les dossiers pas encore vus, puis la classe (rovers privés de corrections, risque, dégradé,
administratif), le niveau, le nombre de bases, l'ancienneté. Le moteur donne pour chaque dossier ce qui le
place avant le suivant. Il montre 20 dossiers au plus par famille et compte les autres. Quand plusieurs
bases tombent ensemble sans faire une panne de groupe, il le dit comme un fait, sans rien réunir.

## Ce que donnent les cas de réglage

**Un réglage, pas une preuve** : ces cas ont servi à écrire le moteur, et c'est nous qui les avons écrits en
connaissant ses règles. Un sans-faute était attendu. Sur les 278 cas du dépôt, puis sur
trois autres tirages du même programme (graines 1, 2 et 20261228) : aucune panne fondue avec une autre,
aucune panne coupée en deux, aucune alerte mal rangée, aucune panne ouverte cachée, aucun faux dossier, et
le bon nombre de dossiers partout.

| Causes, sur les 278 cas du dépôt | Résultat |
| --- | --- |
| Bonne cause en premier | 234 dossiers sur 234 |
| « Très probable » dit quand il le faut | 205 sur 205 |
| « Très probable » mais faux | 0 sur 207 |
| Même cause sur la fiche que dans le dossier | 1 553 comparaisons, aucune différence |

Aucune erreur, sur les trois autres tirages. Cela dit que les règles sont celles que nous voulions
écrire, pas qu'elles sont justes sur un vrai réseau : seule l'épreuve (protocole, § 6) peut le dire.

## Ce qui manque avant de pouvoir dire « ça marche »

- Un commit « gel : », qui fige les règles et leurs seuils.
- Les cas d'épreuve et les questions, **écrits par quelqu'un qui n'a pas lu la table des causes**.
- Le banc de pannes (`scripts/pannes/`) sur le hub C : il n'a tourné que sur l'ancien hub Rust. C'est un
  contrôle sur des pannes connues, pas une épreuve.
- Pour les actions : le code, leurs simulateurs, et 440 cas d'épreuve **écrits par quelqu'un qui n'a
  pas lu leurs règles**.
- L'accord du propriétaire pour l'essai en silence sur son réseau et pour la mesure du temps passé.
