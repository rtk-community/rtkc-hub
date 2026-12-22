# Fonction : comptes des rovers

Un **compte de rover** est un nom et un mot de passe NTRIP donnés à un utilisateur. Avec des
comptes, on peut réserver les corrections à des membres, limiter leurs connexions, ou couper un
abus sans bloquer toute une adresse.

**Par défaut, les rovers sont anonymes** : ils se connectent au caster sans compte, comme sur le
réseau Centipède.

## 1. Ce qui existe aujourd'hui dans le dépôt

1. **Le caster sait contrôler des comptes.** Le caster C23 (celui des installations neuves)
   peut lire un fichier de comptes (`rover_auth_file`).
   Pour chaque compte : les points de montage permis (un par un, par groupe, ou tous), le nombre
   de connexions en même temps, ou « désactivé ». Ce fichier est **absent par défaut** : le caster
   sert alors tout le monde, sans contrôle.
2. **Le hub sait enregistrer des « appareils ».** Menu **Rovers › Appareils et applications** :
   un appareil reçoit ses propres identifiants NTRIP, affichés **une seule fois**. Ils servent à
   reconnaître l'appareil (voir sa session, ses événements), pas à refuser les autres rovers.
3. **Le hub ne sait pas encore gérer les comptes du caster.** Créer, suspendre, donner des droits
   ou une date d'expiration depuis le back-office : **pas encore dans la version principale**.
   Le travail est en cours sur des branches à part.

Source : `caster/docs/extensions/acces.md` § 1 et 2, `.env.example`,
`docs/manuel/fr/manuel.md` § 7 et § 16, `docs/contrat-api-rover/R02-identite-acces.md`,
`docs/audit-casters-concurrents.md` (point I1).

## 2. Comment ça marche, quand le fichier de comptes est en place

- La **liste des points de montage** reste publique.
- Pour recevoir un flux, le rover doit donner un nom et un mot de passe qui ont droit à ce point
  de montage. Sinon, il est refusé avant de recevoir quoi que ce soit.
- Un compte qui a atteint son nombre de connexions est refusé.
- Les mots de passe ne sont **jamais gardés en clair** : seulement une empreinte.

Le fichier se règle aujourd'hui à la main, côté caster. Le dépôt ne donne pas de procédure pour
l'installateur ; tant que le hub n'a pas son écran, demandez à la personne qui maintient le hub.

Source : `caster/docs/extensions/acces.md` § 2.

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
- Pour un appareil, le hub garde une **empreinte** de son nom NTRIP, pas son mot de passe NTRIP.
- Une page publique `/vie-privee` explique ce qui est gardé ; le nom et le contact du
  responsable s'y règlent dans `.env` (`HUB_OPERATOR_NAME`, `HUB_OPERATOR_CONTACT`).

Source : `docs/manuel/fr/manuel.md` § 7, `.env.example`,
`docs/contrat-api-rover/R02-identite-acces.md`.

## 5. Ce qui est éteint par défaut

- **Le contrôle des rovers par comptes** : pas de fichier de comptes, donc rovers anonymes.
- **La collecte « rovers distincts »** (statistique du nombre de rovers différents) : donnée
  personnelle, éteinte par défaut ; l'éteindre efface tout.
- **L'écran de gestion des comptes dans le hub** : pas encore livré.

Source : `caster/docs/extensions/acces.md`, `CHANGELOG.md` (« rovers distincts et heures
servies »), `docs/audit-casters-concurrents.md`.

## 6. Ce que le dépôt ne précise pas

- La date d'arrivée de l'écran des comptes dans le hub.
- Une procédure pas à pas, pour l'installateur, de mise en place du fichier de comptes.
- Le passage des rovers anonymes aux comptes est un **changement visible pour tous les
  utilisateurs** : le dépôt le laisse à la décision du propriétaire.

Source : `docs/conception/anti-minage.md` (point 12), `docs/audit-casters-concurrents.md`.
