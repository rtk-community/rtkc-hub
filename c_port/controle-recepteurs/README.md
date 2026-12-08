# Contrôle croisé de récepteurs sur une même antenne

Outil en C23 qui compare 2 à 4 flux RTCM 3 **enregistrés** par des récepteurs branchés sur une
même antenne (cas de la Station multi-récepteur). Il dit si les récepteurs voient la même chose,
et sinon lequel s'écarte, et sur quoi. Aucune connexion réseau : il ne lit que les fichiers
donnés. Il ne modifie rien du reste de `c_port/` : il s'appuie sur le moteur (`gnss_engine`),
le codec (`gnss_codec`) et le contrôle croisé de la Station (`st_crosscheck`).

## Utilisation

```
controle-recepteurs --date AAAA-MM-JJ [--seuils FICHIER] [--texte SORTIE] [--json SORTIE] \
                    FICHIER1 FICHIER2 [FICHIER3 [FICHIER4]]
```

- `--date` : un jour à moins d'une demi-semaine du début de l'enregistrement (les messages MSM
  ne portent pas la semaine GPS).
- `--seuils` : fichier « clé valeur » (une par ligne, `#` commente), lu par-dessus les valeurs
  par défaut ; une clé inconnue, une valeur hors de son intervalle ou une ligne trop longue est
  refusée avec son numéro de ligne.
- Code de sortie : **0** conforme, **1** anomalie, **3** non concluant (pas assez de données, ou
  un critère requis manque), **2** erreur d'usage ou de lecture.
- Les sorties ne donnent **jamais de position absolue**, seulement des écarts entre récepteurs.

`fabriquer-recepteurs` fabrique des flux d'essai avec le simulateur du moteur (même ciel, graine,
horloges, décalage d'antenne, bande affaiblie, sauts non signalés, GLONASS) : aucune donnée réelle.

## Ce qui est comparé

Époques communes, satellites vus (masque d'élévation), écarts de C/N0 par bande, doubles
différences de code et de phase par signal (GLONASS exclu des doubles différences), sauts de cycle
entre récepteurs et propres à chaque récepteur, positions autonomes, constats que ferait la
Station, ligne de base estimée en code et en phase. Les seuils par défaut sont dans
`cr_seuils_defaut` (`src/cr_controle.c`).

Limite connue : sans éphémérides dans les flux, ni ligne de base ni correction de l'écart
d'horloge entre récepteurs ; les critères qui en dépendent sortent « MANQUE », et le verdict est
« non concluant ».

## Construction et preuves

```
make            # outils et essais (gcc-14)
make test       # t_seuils, t_controle, tests/outils.sh
make normes     # gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, essais joués
make asan       # ASan + UBSan (clang-18), fuites comprises
make valgrind   # --leak-check=full, code 99 à la moindre erreur
make fuzz       # libFuzzer : fz_flux (2 à 4 flux découpés, lectures de 1 à 64 octets) et
                # fz_seuils (fichier de seuils), FUZZ_SECONDS par cible
```

## Mesure réelle

La mesure sur les flux STN, STN2 et STN3 (jamais STN4) suit un protocole commité seul, puis des
seuils gelés par un commit « gel : », avant toute mesure (`AGENTS.md` § 4 ter). Elle se fait par
un agent sur le PC du propriétaire, seul autorisé à lire ces flux, jamais depuis le cloud.
