# Clause « republication d'un flux » pour les conditions d'usage du hub

**PROPOSITION, à approuver par le propriétaire.** Brouillon seul : rien n'est publié, rien n'est
en vigueur, aucun texte existant n'est modifié. Étape 0 de la note de conception
« anti-minage » (§ 10), qui n'est pas dans ce dépôt. Décision 2 de son § 11 (08/12/2026) : clause oui, **avec relecture par un juriste avant toute
publication**.

## Où vit le texte en vigueur, et où ce brouillon s'y insérerait

Les conditions d'utilisation que le hub affiche viennent d'un **modèle** dans
`c/rtkc-hub/src/legal.c` (document `conditions`, français et anglais ; l'administrateur de
chaque hub le remplit et le relit avec un juriste). Il dit déjà qu'un usage qui gêne le service,
dont « la revente non prévue par la licence des corrections », peut entraîner la fermeture du
compte. Il ne dit **rien** de la republication d'un flux de base (constat de la note, § 3.2).
Ce brouillon n'y touche pas. S'il est approuvé, il s'ajouterait comme un paragraphe de plus
dans ce modèle, par une PR à part, après la relecture du juriste.

Marques entre accolades doubles : les cases que le hub remplit déjà (`{{organisation}}`,
`{{contact}}`). Le hub décrit ci-dessous **n'a pas encore** le repérage dont parle la clause
(aucune ligne de code n'est écrite) : le texte est au conditionnel ; il ne devrait entrer en
vigueur que le jour où une personne peut réellement regarder un constat. À décider avec le
propriétaire (point J7).

---

## Version française

> **PROPOSITION, à approuver par le propriétaire. Ne pas publier avant relecture par un juriste.**

### Republication d'un flux

**Principe.** Les flux de corrections servis par {{organisation}} viennent de bases GNSS dont
chacune a un propriétaire. Il est interdit de **republier** le flux d'une base sans l'accord du
propriétaire de cette base.

**Ce que « republier » veut dire.** Reprendre un flux servi par le hub, entier ou retouché
(numéro de station, position, description, messages retirés, mesures recodées), pour :

- l'envoyer à un autre caster, ou à un réseau qui rémunère ou récompense les bases (réseaux à
  jetons, par exemple) ;
- le servir à des clients, gratuitement ou non ;
- ou le présenter, sur ce hub ou ailleurs, comme la base d'une autre personne que son
  propriétaire.

**Ce qui reste permis.**

- Lire un flux pour son propre usage (positionnement avec son propre rover, essai, étude).
- Envoyer le flux de **sa propre** base à plusieurs casters : c'est le droit de son propriétaire.
- Les relais prévus entre ses propres bases, et les relais installés par l'exploitant du hub.
- Un relais que le propriétaire de la base a accepté, de préférence par écrit à
  {{contact}}.

**En cas de doute.** Le hub pourrait repérer deux flux qui ont l'air d'avoir la même origine. Un tel
repérage **n'est pas une accusation** : deux flux semblables ont souvent une cause honnête (même
propriétaire, entrée de secours, relais prévu, base voisine, compte prêté ou volé). Dans ce cas :

1. **une personne** de l'équipe de {{organisation}} regarde ; rien n'est coupé, bloqué ni
   supprimé automatiquement, et aucune sanction n'est décidée par un programme ;
2. le **titulaire du compte concerné est entendu** avant toute décision, et peut répondre,
   expliquer ou demander la correction du constat ;
3. un constat désigne **un compte**, non une personne : il dit seulement « ce compte semble avoir
   servi de source », jamais « cette personne a copié » ;
4. si la republication est avérée, la décision (avertissement, fermeture du compte, ou rien) est
   prise par une personne et peut être contestée auprès de {{contact}}.

**Information.** Pour permettre ce repérage, {{organisation}} pourrait comparer entre eux les
flux reçus et servis, et pourrait glisser dans le flux servi à un compte un signe discret, propre
à ce compte. Ce que le hub garde à ce sujet, pourquoi et combien de temps est dit dans la
politique de confidentialité.

---

## English version

> **PROPOSAL, to be approved by the owner. Do not publish before review by a lawyer.** (Courtesy
> translation of the French text above; the French version is the reference.)

### Republishing a stream

**Principle.** The correction streams served by {{organisation}} come from GNSS base stations,
each of which has an owner. It is forbidden to **republish** the stream of a base station without
the consent of that base station's owner.

**What "republishing" means.** Taking a stream served by the hub, whole or altered (station
number, position, description, messages removed, measurements re-encoded), in order to:

- send it to another caster, or to a network that pays or rewards base stations (token networks,
  for example);
- serve it to customers, free of charge or not;
- or present it, on this hub or elsewhere, as the base station of someone other than its owner.

**What stays allowed.**

- Reading a stream for one's own use (positioning with one's own rover, testing, study).
- Sending the stream of **one's own** base to several casters: that is the owner's right.
- Relays set up between one's own bases, and relays installed by the hub operator.
- A relay the base owner has accepted, preferably in writing to {{contact}}.

**In case of doubt.** The hub could detect two streams that look as if they share an origin. Such a
detection **is not an accusation**: two similar streams often have an honest cause (same owner,
backup input, planned relay, neighbouring base, lent or stolen account). In that case:

1. **a person** on the {{organisation}} team looks at it; nothing is cut, blocked or deleted
   automatically, and no penalty is decided by a program;
2. the **holder of the account concerned is heard** before any decision, and may reply, explain
   or ask for the finding to be corrected;
3. a finding points to **an account**, not a person: it only says "this account appears to have
   been the source", never "this person copied";
4. if republishing is established, the decision (warning, account closure, or nothing) is taken by
   a person and can be challenged with {{contact}}.

**Information.** To make this detection possible, {{organisation}} could compare the streams it
receives and serves, and could add to the stream served to an account a discreet sign specific to
that account. What the hub keeps about this, why, and for how long, is stated in the privacy
policy.

---

## Points à faire relire par un juriste (liste non exhaustive, aucun avis juridique)

Ce brouillon n'est pas un avis juridique. Le propriétaire devrait faire relire :

- **J1.** La **validité de l'interdiction** : les mesures GNSS brutes sont-elles protégées par un
  droit (droit du producteur de base de données, droit d'auteur, secret) ? Qui est
  « propriétaire » d'une base posée chez un particulier, une collectivité ou un revendeur ? La
  clause lie-t-elle bien l'abonné au moment où il ouvre un compte (acceptation des conditions,
  preuve de cette acceptation) ?
- **J2.** La **définition de « republier »** : trop large, elle interdit des usages honnêtes (relais
  entre bases d'un même propriétaire, essais) ; trop étroite, elle laisse passer des cas visés.
  Faut-il citer les réseaux à jetons dans le texte, ou rester général ? (La note ne cite aucun
  réseau, leur fonctionnement étant « non vérifié ».)
- **J3.** Le **droit de réponse** : délai laissé au titulaire, forme (courriel, écrit), qui décide,
  recours possible ; compatibilité avec la décision du 08/12/2026 « jamais de sanction
  automatique ».
- **J4.** La **valeur d'un constat comme preuve** (note, § 12) : ce que vaut un constat technique
  produit par le hub devant un juge ou un tiers ; ce qu'il faut garder pour pouvoir le défendre,
  sans garder plus que le RGPD ne le permet (§ 8 de la note).
- **J5.** La **sanction proportionnée** : fermeture du compte, suspension, signalement à un tiers
  (autre caster, réseau, propriétaire de la base). Le hub peut-il prévenir le propriétaire de la
  base, et que peut-il lui dire du compte concerné sans violer le RGPD ?
- **J6.** La **marque propre à un compte** : annonce dans les conditions et la politique de
  confidentialité (décision 7 de la note), base légale, effet d'une marque sur une donnée servie
  à un tiers de bonne foi.
- **J7.** Le **moment d'entrée en vigueur** : une clause qui annonce un contrôle que le hub ne
  fait pas encore est-elle prudente ? Faut-il l'écrire seulement à l'étape où le repérage existe ?
- **J8.** Le **droit applicable et la juridiction** pour un abonné établi hors de France.
- **J9.** L'articulation avec la **licence des corrections** du hub (qui dit déjà ce qui est
  permis ou non) : une seule règle, sans contradiction.
- **J10.** Les **responsabilités de l'exploitant** s'il ne repère pas une copie : le texte ne doit
  pas laisser croire à une surveillance garantie.
