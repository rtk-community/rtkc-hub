# Paragraphe « repérage des flux en double » pour la politique de confidentialité du hub

**PROPOSITION, à approuver par le propriétaire.** Brouillon seul : rien n'est publié, rien n'est
en vigueur, aucun texte existant n'est modifié. Étape 0 de la note de conception
« anti-minage » (§ 10), qui n'est pas dans ce dépôt ; données et durées : § 8 et § 9 de cette note ; clause correspondante des conditions :
`docs/legal/conditions-usage-clause-republication.md`.

## Où vit le texte en vigueur

La politique de confidentialité que le hub affiche vient d'un **modèle** dans
`c/rtkc-hub/src/legal.c` (document `confidentialite`, français et anglais). Il liste les
données traitées (comptes, connexions, position d'un rover en session), la durée
(`{{conservation_jours}}`), les droits et la CNIL, et rappelle qu'une conservation plus longue est
un réglage de l'administrateur, éteint par défaut, qui doit alors être indiqué. Ce brouillon
s'ajouterait comme une rubrique de plus, par une PR à part, après relecture d'un juriste.

**Le dispositif décrit n'est pas codé** (la note dit « aucune ligne de code », éteint par défaut).
Le paragraphe est donc au conditionnel. Il ne devrait être ajouté au modèle que le jour où
la fonction correspondante est allumée sur un hub (point J7 de la clause).

---

## Version française

> **PROPOSITION, à approuver par le propriétaire. Ne pas publier avant relecture par un juriste.**

### Repérage des flux en double (si cette fonction est activée par l'administrateur)

**Pourquoi.** Pour protéger les propriétaires de bases contre la republication de leur flux sans
leur accord (voir les conditions d'utilisation), {{organisation}} pourrait comparer entre eux les
flux reçus par le hub et, si l'administrateur l'a décidé, glisser dans le flux servi à un compte
un signe discret propre à ce compte.

**Ce qui serait gardé.**

- Les comparaisons elles-mêmes (empreintes de mesures de satellites) ne sont **pas** des données
  personnelles : elles restent en mémoire quelques dizaines de secondes et ne sont jamais écrites
  sur disque.
- Seulement si un constat « flux en double » est établi : une ligne avec l'heure, les deux
  points de montage, la durée, le résultat de la comparaison et la méthode, et le compte
  concerné sous un **pseudonyme** (une empreinte à clé qui ne permet pas de retrouver le nom sans
  la clé). Le constat ne contient **ni adresse IP, ni position, ni nom, ni mot de passe**.
- Le signe propre à un compte n'est **jamais stocké** : il est recalculé quand il faut le lire,
  à partir d'une clé secrète.
- Une capture de flux apportée par une personne pour une vérification est gardée le temps de
  l'étude.

**Combien de temps.** Au plus **182 jours** (six mois), puis effacement automatique, sans
exception. L'administrateur peut raccourcir cette durée, pas l'allonger. La clé qui relie un
pseudonyme ou un signe à un compte est changée puis effacée au même rythme : passé ce délai, plus
personne ne peut relier un ancien constat à un compte. Les copies de sauvegarde et les outils
extérieurs de collecte de journaux ont leur propre durée, fixée par l'administrateur. Toute
conservation plus longue (par exemple un dossier ouvert à la suite d'un constat) est une décision
écrite, datée, avec une date de fin, et effacée à cette date.

**Qui peut le voir.** Un seul administrateur désigné par {{organisation}}, au départ. Aucun
constat n'est montré à d'autres abonnés. Si un constat est transmis au propriétaire d'une base ou
à un tiers, ce sera pour une décision précise et sans nom, adresse ni position du titulaire du
compte, sauf obligation légale.

**Aucune décision automatique.** Un constat ne coupe aucun compte et n'en bloque aucun. Une
personne le regarde, et le titulaire du compte est entendu avant toute décision.

**Vos droits.** Vous pouvez demander à {{contact}} si un constat vous concerne, en obtenir la
copie, le faire corriger ou effacer, et présenter vos explications (**droit de réponse**) avant
toute décision. Vous pouvez saisir la CNIL.

---

## English version

> **PROPOSAL, to be approved by the owner. Do not publish before review by a lawyer.** (Courtesy
> translation of the French text above; the French version is the reference.)

### Detection of duplicate streams (if the administrator turns this feature on)

**Why.** To protect base owners against their stream being republished without their consent (see
the terms of use), {{organisation}} could compare the streams received by the hub with each other
and, if the administrator has decided so, add to the stream served to an account a discreet sign
specific to that account.

**What would be kept.**

- The comparisons themselves (fingerprints of satellite measurements) are **not** personal data:
  they stay in memory for a few tens of seconds and are never written to disk.
- Only if a "duplicate stream" finding is made: one line with the time, the two mountpoints, the
  duration, the comparison result and the method, and the account concerned under a
  **pseudonym** (a keyed fingerprint that cannot be traced back to a name without the key). The
  finding contains **no IP address, no position, no name, no password**.
- The account-specific sign is **never stored**: it is recomputed when it must be read, from a
  secret key.
- A stream capture brought by a person for a check is kept for the duration of the study.

**How long.** At most **182 days** (six months), then automatic erasure, with no exception. The
administrator can shorten this period, not extend it. The key that links a pseudonym or a sign
to an account is changed and then erased at the same pace: after that delay, nobody can link an
old finding to an account. Backup copies and external log-collection tools have their own
retention, set by the administrator. Any longer retention (for example a case opened after a
finding) is a written, dated decision with an end date, and is erased on that date.

**Who can see it.** One administrator appointed by {{organisation}}, to begin with. No finding is
shown to other subscribers. If a finding is passed to a base owner or a third party, it will be
for a specific decision and without the account holder's name, address or position, except where
the law requires it.

**No automatic decision.** A finding does not cut or block any account. A person looks at it, and
the account holder is heard before any decision.

**Your rights.** You may ask {{contact}} whether a finding concerns you, obtain a copy, have it
corrected or erased, and give your explanations (**right of reply**) before any decision. You may
complain to the French data protection authority (CNIL).

---

## Points à faire relire par un juriste (liste non exhaustive, aucun avis juridique)

Ce brouillon n'est pas un avis juridique. Voir aussi la liste J1 à J10 de
`docs/legal/conditions-usage-clause-republication.md`. En plus :

- **P1.** La **base légale** du traitement (intérêt légitime de protéger les bases ?) et la
  nécessité d'une **analyse d'impact** (AIPD) ; la mise à jour du registre des traitements.
- **P2.** Le **pseudonyme à clé** reste-t-il une donnée personnelle pour {{organisation}} (il l'est
  tant que la clé existe) ; ce que vaut son effacement avec la clé.
- **P3.** La **durée de 182 jours** : ce n'est pas la durée générale du modèle
  (`{{conservation_jours}}`, 30 jours pour les sessions aujourd'hui). La note § 8 interdit qu'un
  constat serve à garder plus longtemps ce que le hub efface déjà ; le texte du modèle devra dire
  clairement qu'une rubrique a sa propre durée. Durée justifiée ?
- **P4.** Le **droit d'effacement** et le **droit d'opposition** face à un dossier ouvert (décision 9
  du § 11 de la note, encore ouverte).
- **P5.** La **transmission** d'un constat au propriétaire d'une base ou à un tiers : à quelles
  conditions, avec quelles informations (RGPD, secret des correspondances).
- **P6.** La **capture apportée par une personne** : licéité de la capture elle-même (conditions du
  caster d'où elle vient) et de sa conservation.
- **P7.** L'**information préalable** : emplacement et formulation de l'annonce de la marque et du
  repérage (décision 7), avant ou lors de l'ouverture d'un compte.
- **P8.** La **conservation prolongée par réglage de l'administrateur** (AGENTS.md § 5) : rappel
  à l'administrateur de l'indiquer dans sa propre politique ; formulation du rappel.
