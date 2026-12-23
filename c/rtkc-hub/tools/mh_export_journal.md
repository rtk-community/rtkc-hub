# Export local du journal du Hub

L'outil facultatif `mh-export-journal` lit un lot fini de rapports sur l'entrée standard.
Seule la commande `envoyer` ouvre une connexion, en HTTP vers le port choisi sur
`127.0.0.1`. Elle ne suit aucune redirection. L'outil n'écoute sur aucun port et ne
lance aucun traitement en arrière-plan. Le Hub continue de fonctionner indépendamment.

## Préparer une file

Construire la cible depuis le dossier du Hub. Utiliser un répertoire privé dédié, vide
au départ, sur un système de fichiers local prenant en charge le verrouillage et la
synchronisation sur disque. Le compte qui exécute l'outil doit en être propriétaire.

```sh
make build/mh-export-journal
mkdir -m 700 file-journal
printf '%s\n' '{"origin":"hub","level":"warning","code":"backoffice","count":2}' |
  build/mh-export-journal importer file-journal
build/mh-export-journal etat file-journal
```

Le dossier contient `journal.json` et, pendant une écriture, un fichier temporaire
réservé à l'outil. Ne jamais copier une file active vers une seconde instance.
Un verrou exclusif protège les opérations concurrentes. L'écriture d'un état complet,
sa synchronisation, son renommage puis la synchronisation du répertoire précèdent
la validation locale. Un répertoire occupé ou un état illisible provoque un échec.

## Préparer les rapports

Le Hub regroupe les rapports par heure. Chaque ligne représente un groupe et
`count` indique son nombre d'occurrences. Un lecteur autorisé peut préparer une
tranche horaire achevée avec la requête suivante. Les variables de `psql` `debut`
et `fin` doivent inclure le fuseau horaire. Utiliser le format texte sans en-tête
ni pied de page (`-XAtq -v ON_ERROR_STOP=1`).

```sql
SELECT json_build_object(
    'origin', origin, 'level', level, 'code', coalesce(code, 'autre'), 'count', count
)::text
FROM error_reports
WHERE origin = 'hub' AND level IN ('warning', 'error')
  AND hour >= :'debut'::timestamptz AND hour < :'fin'::timestamptz
ORDER BY hour, fingerprint, level, code, count;
```

Vérifier la réussite de la lecture avant l'import. Découper les résultats en lots
tenant dans les places disponibles. Conserver côté lecteur la dernière tranche et
les lots déjà importés. Un second import de la même entrée crée de nouveaux numéros.
Les modifications tardives d'un groupe déjà lu demandent un rapprochement côté
lecteur. L'outil ne consulte pas la base et ne gère aucun identifiant de connexion.

Chaque ligne JSON (8 192 octets maximum) doit fournir l'origine `hub`, un niveau
`warning` ou `error`, un code texte et un compteur entier de 1 à 2 147 483 647.
L'outil remplace tout code extérieur à sa liste de modules par `autre`. Il écarte
les autres champs, y compris les messages et le contexte, avant toute écriture
ou transmission. Une entrée incorrecte ou une capacité insuffisante fait refuser
le lot d'entrée complet. Aucun rapport en attente n'est évincé pour lui faire place.

## Contrat du collecteur

Pour émettre, utiliser `build/mh-export-journal envoyer file-journal PORT` avec le
port numérique d'un collecteur local de confiance. Vérifier au préalable quel
processus possède ce port. Le protocole local est en clair et sans authentification.
Il n'y a ni adresse distante configurable ni gestion de transport hors de la machine.

Chaque requête `POST /journal` contient de 1 à 64 événements dans l'ordre de la file.
Le champ `flux` identifie une file. Le numéro croît à chaque rapport importé.
`ajoute` donne l'instant de l'import en secondes depuis l'époque Unix.

```json
{"flux":"00112233445566778899aabbccddeeff","evenements":[{"numero":1,"ajoute":1800000000,"level":"warning","code":"backoffice","count":2}]}
```

Le collecteur doit enregistrer chaque couple `(flux, numero)` une seule fois.
Il vérifie que toute répétition a le même contenu et accepte les sauts dus aux
expirations. Après validation durable du lot entier, y compris lors d'une répétition,
il répond en HTTP 200 avec exactement les deux champs suivants. Le numéro doit
être celui du dernier événement du lot reçu.

```json
{"flux":"00112233445566778899aabbccddeeff","acquitte":1}
```

Le délai est de trois secondes par requête. Toute absence d'accusé valide arrête
l'envoi. Le prochain appel reprend au premier lot encore en attente. Un arrêt
entre l'enregistrement côté collecteur et l'écriture de l'accusé sur disque
peut donc entraîner une répétition. Conserver les clés de dédoublonnage du côté
collecteur au moins pendant la durée de vie des événements.

## Surveillance et conservation

La file contient au plus 1 024 rapports. Chaque commande purge les rapports
en attente depuis au moins 24 heures. Programmer un appel régulier à `etat`
même si les envois sont suspendus. Une file hors service reste sur le disque
jusqu'au prochain appel ou au retrait du répertoire dédié. Une horloge fiable
est nécessaire.

Le bilan JSON indique `en_attente`, `capacite`, `plus_ancien` (instant d'import
du plus ancien rapport en attente, zéro si vide), `dernier` (numéro attribué),
`acquitte` (dernier numéro confirmé), `livres` (rapports confirmés), `expires`
(rapports perdus par expiration), `refus` (lots d'entrée refusés) et `echecs`
(envois sans accusé valide). Surveiller les expirations et les refus séparément
des erreurs de transport. Les compteurs portent sur la file courante.

| Code de sortie | Suite à donner |
|---|---|
| 0 | L'opération a réussi. Vérifier aussi les expirations. |
| 1 | Vérifier le verrou, les droits, le disque et l'état avant de réimporter. |
| 2 | Corriger les arguments. |
| 3 | Vérifier le collecteur puis relancer `envoyer`. |
| 4 | Corriger l'entrée, vérifier l'horloge ou libérer des places puis reprendre le lot entier. |

## Essai isolé

`make essai-export-journal` utilise une file jetable et un collecteur factice en
boucle locale. Le scénario vérifie 1 000 numéros après perte d'une réponse et
arrêt brutal du processus. Il contrôle aussi les répétitions, les accusés
incorrects, la capacité, l'expiration simulée et le filtrage des champs.
Il commence par un collecteur absent : sept envois vers un port local sans écoute,
sans attente entre eux. Aucun événement n'est perdu ni livré et chaque échec est
compté. L'option `--panne-60s` de `tests/essai_export_journal.py` espace ces mêmes
sept envois de 10 secondes pour couvrir 60 secondes d'absence. Cette version longue
reste à lancer à la main : elle ne fait pas partie de `make check`.
