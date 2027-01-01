# Fonction : comptes des rovers

Un **compte de rover** est un nom et un mot de passe NTRIP donnés à un utilisateur. Avec des
comptes, on peut réserver les corrections à des membres, limiter leurs connexions, ou couper un
abus sans bloquer toute une adresse.

**Par défaut, les rovers sont anonymes** : ils se connectent au caster sans compte, comme sur le
réseau Centipède.

## 1. Où ça se règle

Menu **Rovers › Comptes NTRIP** de Vigie. L'équipe voit la page ; seul un **administrateur** crée,
modifie ou supprime un compte, et réserve des bases.

Un compte ne sert que sur les bases **réservées**. Tant qu'aucune base n'est réservée, tout le monde
passe, avec ou sans identifiants, même si des comptes existent.

À ne pas confondre avec **Rovers › Appareils et applications** : un appareil reçoit des identifiants qui
servent à le reconnaître (sa session, ses événements), pas à refuser les autres rovers.

Source : `c/rtkc-hub/src/rovers_comptes.h`, `c/rtkc-hub/src/routes_rovers_comptes.c`,
`docs/manuel/fr/manuel.md`.

## Reprendre une liste de comptes

Dans **Rovers → Comptes NTRIP**, un administrateur peut exporter les comptes ou
choisir **Importer un CSV**. L'export ne contient ni mot de passe ni empreinte.
Il comprend aussi les comptes suspendus et expirés. Gardez-le en lieu sûr.

Téléchargez le modèle. Le fichier est du texte UTF-8 séparé par des virgules.
Gardez cet en-tête et une ligne par compte, de 1 à 500 lignes par fichier.

```csv
username,max_sessions,mounts,expires_at,suspended
rover01,1,BASE1|BASE2,,false
```

- L'identifiant doit être nouveau. Les comptes existants ne sont jamais remplacés.
- Indiquez de 1 à 1 000 connexions simultanées, ou −1 sans limite (écrire `-1`).
- Séparez les points de montage par `|`. L'astérisque `*` donne accès à toutes les bases.
- La date de fin est une date future en UTC, par exemple `2030-10-12T18:00:00Z`,
  ou une case vide si le compte n'a pas de fin. Revoyez les comptes déjà expirés
  avant de les inclure dans un import.
- Écrivez `true` pour garder le compte suspendu ou `false` pour l'activer.

L'aperçu affiche les numéros de ligne à corriger. Une seule ligne refusée bloque
le lot. Si un nom est pris entre l'aperçu et la confirmation, l'import est annulé.
Après confirmation, téléchargez les nouveaux accès une seule fois. Remettez à
chaque titulaire ses propres accès par un moyen sûr. Si le téléchargement n'a
pas abouti, vérifiez les comptes présents avant de renouveler leurs mots de passe.

## 2. Mettre en place des comptes

1. **Nouveau compte** : un identifiant (1 à 64 lettres, chiffres ou `. _ @ + -`), un mot de passe
   (8 caractères au moins ; laissé vide, le hub en tire un), les bases permises ou toutes les bases,
   le nombre de connexions en même temps, et une date de fin facultative.
2. **Notez le mot de passe tout de suite** : il n'est affiché qu'une fois. Le hub n'en garde qu'une
   empreinte. Remettez-le à l'utilisateur par un moyen sûr.
3. **Réservez** ensuite les bases voulues, une par une, ou tout le réseau. C'est ce geste qui change
   quelque chose pour les rovers : ceux qui n'ont pas de compte sont coupés de ces bases aussitôt.
   Prévenez-les avant.

La liste des points de montage reste publique. Un compte peut être **suspendu**, **repris**, modifié ou
supprimé à tout moment : suspendu, expiré ou supprimé, il perd ses connexions ouvertes. Le caster est
mis à jour sans redémarrage ; s'il ne répond pas, la page le dit et le hub réessaie dans la minute.

**NEAR et les comptes** :

- une base réservée une par une n'est plus donnée par NEAR à personne ; le rover la demande par son nom ;
- quand tout le réseau est réservé, NEAR ne donne à un compte que les bases de sa liste. Un compte qui
  n'a que `NEAR` ne reçoit rien : ajoutez-lui ses bases, ou donnez-lui toutes les bases. La page compte
  ceux à compléter.

Source : `docs/hub-c/near-bases.md` § 4, `deploy/caster/caster.yaml` (`near_respect_rights`).

## 3. Ce qui est allumé par défaut

- **Blocage des essais de mots de passe** : une adresse qui se trompe 5 fois en une minute est
  bloquée 60 secondes, puis plus longtemps à chaque récidive (une heure au plus). Cela ne joue
  que lorsqu'un mot de passe est demandé.
- **Modération** (menu **Rovers › Modération**) : le hub signale les comportements anormaux ; un
  opérateur peut couper une session, bloquer ou limiter un groupe d'adresses.

Source : `caster/docs/extensions/acces.md` § 1, `docs/manuel/fr/manuel.md` § 7.

## 4. Ce que le hub garde sur les rovers

- Les positions des rovers sont **arrondies** dans les listes et la carte (100 m), 10 m dans le
  détail (équipe seulement).
- Par défaut, **aucune trace de position** (phrases GGA) n'est gardée : la position sert en
  direct, puis la session n'en garde qu'un arrondi à 0,1°. L'administrateur peut en garder (de 1 à
  8784 heures) avec le réglage « Traces des rovers » de Vigie (Système › Données) ; il doit alors
  l'indiquer dans sa politique de confidentialité. Couper le réglage efface aussitôt les traces
  gardées. Sans réglage, la variable `ROVER_TRACK_HOURS` de la machine est lue (0 par défaut).
- Pour un compte, le hub garde l'identifiant, l'empreinte du mot de passe, les droits, le nombre de
  connexions permis et les dates. Son **journal des connexions** (base, début, durée, octets envoyés ;
  ni adresse ni position) est effacé au bout de 7 jours. L'administrateur peut le garder plus longtemps,
  ou garder des totaux par jour : à indiquer alors dans sa politique de confidentialité.
- Pour un appareil, le hub garde une **empreinte** de son nom NTRIP, pas son mot de passe NTRIP.
- Une page publique `/vie-privee` explique ce qui est gardé ; le nom et le contact du
  responsable s'y règlent dans `.env` (`HUB_OPERATOR_NAME`, `HUB_OPERATOR_CONTACT`).

Source : `docs/manuel/fr/manuel.md` § 7, `.env.example`,
`docs/contrat-api-rover/R02-identite-acces.md`.

## 5. Ce qui est éteint par défaut

- **La réservation des bases** : aucune base réservée, donc rovers anonymes.
- **L'espace « Mon compte »** de l'application Rover (le titulaire voit ses bases, sa date de fin et ses
  connexions, et change son mot de passe) : fermé tant que l'administrateur ne l'ouvre pas.
- **Les totaux d'usage par jour** de chaque compte ; les éteindre efface ceux qui ont été gardés.
- **La collecte « rovers distincts »** (statistique du nombre de rovers différents) : donnée
  personnelle, éteinte par défaut ; l'éteindre efface tout.

Source : `caster/docs/extensions/acces.md`, `CHANGELOG.md` (« rovers distincts et heures
servies »).

## 6. À savoir avant de réserver

- Passer d'un réseau ouvert à des comptes est un **changement visible pour tous les utilisateurs** :
  créez et remettez les comptes d'abord, réservez ensuite.
- Pour revenir en arrière, videz la liste des bases réservées et décochez « Tout le réseau réservé aux
  comptes » : tout le monde passe de nouveau, sans rien changer sur les rovers.
