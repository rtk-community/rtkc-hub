# Comparateur de provenance (`outils/provenance.py`)

## À quoi il sert

Il mesure quelle part d'un code C (le « nouveau ») se retrouve dans un autre code C
(l'« ancien »), même si les noms ont été changés et les commentaires et espaces retouchés.
Il sert à la preuve de provenance du caster (`docs/publication/provenance-caster.md`, si ce
document est présent dans le dépôt).

## Ce qu'il lit, ce qu'il écrit

- Il lit **deux dossiers** : tous les fichiers `.c` et `.h` qu'ils contiennent, sous-dossiers
  compris.
- Il écrit **un fichier de résultats** (texte, colonnes séparées par des tabulations) et un
  court résumé à l'écran.
- Il n'écrit **jamais un mot du code lu** : seulement des noms de fichiers, des numéros de
  ligne du côté « nouveau », des nombres et des pourcentages. Pas de texte, pas de nom de
  fonction, pas d'extrait, pas de diff. Une erreur s'écrit par son seul genre
  (`UnicodeDecodeError`, `PermissionError`…), jamais par son texte, qui pourrait contenir du
  code.
- Il ne se connecte à rien et n'utilise que la bibliothèque standard de Python.
- Le fichier de résultats peut être lu par un humain sans voir de code, mais il **nomme** les
  fichiers de l'ancien code : à garder hors de tout dépôt public si ces noms sont sensibles.

## Lancer

Toujours avec `python3 -I` (Python 3.10 ou plus). Mettre les deux dossiers et le fichier de
résultats dans un dossier temporaire neuf, hors de tout dépôt.

1. Comparer (sans verdict) :

```bash
python3 -I outils/provenance.py DOSSIER_NOUVEAU DOSSIER_ANCIEN resultats.tsv
```

2. Calibrer : comparer le « nouveau » à deux projets C **sans lien**, puis calculer le bruit de
   fond (95ᵉ centile, rang le plus proche) et les seuils (bruit de fond + 10 points). Le seuil
   FICHIER est celui de la ligne « fichiers » ; le seuil FONCTION est celui de la ligne
   « meilleure fonction par fichier » (le verdict compare la meilleure fonction de chaque
   fichier : un seuil calculé sur les fonctions une à une ferait signaler beaucoup de fichiers
   sans lien) :

```bash
python3 -I outils/provenance.py DOSSIER_NOUVEAU DOSSIER_SANS_LIEN_1 calibrage1.tsv
```

```bash
python3 -I outils/provenance.py DOSSIER_NOUVEAU DOSSIER_SANS_LIEN_2 calibrage2.tsv
```

```bash
python3 -I outils/provenance.py --calibre calibrage1.tsv calibrage2.tsv
```

3. Mesurer avec verdicts (seuil fichier puis seuil fonction, en %, donnés par l'étape 2) :

```bash
python3 -I outils/provenance.py --seuils 30.5 40.2 DOSSIER_NOUVEAU DOSSIER_ANCIEN mesure.tsv
```

(30.5 et 40.2 sont des exemples ; mettre les seuils calculés.)

4. Effacer le dossier temporaire à la fin (`rm -rf` sur ce dossier, puis vérifier qu'il
   n'existe plus).

Codes de retour : 0 réussi ; 2 dossier introuvable ou arguments faux ; 3 échec imprévu (genre de
l'erreur seulement).

## Fichier de résultats

- Première ligne : `#`, version de la méthode, réglages, nombres de fichiers.
- Une ligne par fichier du nouveau :
  `fichier`, fichier du nouveau, fichier de l'ancien qui lui ressemble le plus, part du fichier
  retrouvée (%), meilleure part d'une de ses fonctions (%), nombre de fonctions évaluées,
  verdict (`tenu`, `à examiner`, `non évaluable (…)`, ou vide sans `--seuils`).
- Une ligne par fonction évaluée du nouveau :
  `fonction`, fichier du nouveau, ligne où commence la fonction, fichier de l'ancien qui
  contient l'unité la plus ressemblante, part retrouvée (%), nombre d'empreintes.

## Méthode (version 3)

1. **Normalisation** : commentaires et espaces retirés ; nombres → `N`, chaînes → `S`,
   caractères → `C` ; mots-clés du C et symboles gardés ; **identifiants renommés dans chaque
   fenêtre**, par ordre d'apparition (le premier nom devient « a », le deuxième nom différent
   « b »…). Renommer les variables ne cache donc rien, mais le fait qu'un même nom revienne à
   tel endroit compte : deux codes sans lien se ressemblent moins qu'avec un renommage en un
   seul mot.
2. **Découpage** : chaque définition de fonction est une unité ; tout le reste du fichier
   (déclarations, types, directives du préprocesseur) forme une dernière unité, le « reste ».
3. **Empreintes** : fenêtres glissantes de **12 mots** dans chaque unité (une fenêtre ne
   déborde pas d'une unité), empreinte BLAKE2b de 64 bits.
4. **Part d'une unité** du nouveau : la meilleure part de ses empreintes retrouvée dans **une
   seule** unité de l'ancien (une fonction ne peut pas « emprunter » un peu partout).
5. **Part d'un fichier** : moyenne des parts de ses unités, pondérée par leur nombre
   d'empreintes.
6. **Fonctions évaluées** : au moins 20 empreintes ; les plus petites comptent dans la part du
   fichier mais n'ont pas de ligne à elles (trop courtes, elles ressemblent à tout).
7. **Calibrage** (`--calibre`) : bruit de fond des parts de fichier, et bruit de fond de la
   **meilleure fonction de chaque fichier** (version 3 ; la version 2 prenait les fonctions une
   à une, ce qui sous-estimait le seuil).
8. **Verdict** (avec `--seuils F G`) : `à examiner` si la part du fichier dépasse F **ou** si
   une fonction évaluée dépasse G ; `tenu` sinon ; `non évaluable` si le fichier n'a aucune
   empreinte (moins de 12 mots) ou n'a pas pu être lu.

Limites : la découpe en fonctions est simple (une accolade ouvrante au niveau du fichier,
juste après une parenthèse fermante) ; une macro qui ouvre ou ferme des accolades peut la
tromper. Le code dans un `#if` est compté comme le reste. La méthode retrouve une **reprise
du texte** (même renommée), pas une reprise d'idées.

## Essai

```bash
python3 -I outils/provenance-essai.py
```

Il fabrique deux petits dossiers factices et vérifie qu'une fonction recopiée puis renommée
est retrouvée, qu'un fichier sans lien reste bas, qu'un fichier vide est « non évaluable »,
qu'un dossier absent est refusé, et qu'**aucun mot du code** n'apparaît à l'écran ni dans le
fichier de résultats. Il tourne dans la CI (travail `preuves-tests`).
