# Contrat : sous-ensemble YAML lu par le caster

État : étape 1 (socle), 27/11/2026. Lecteur : `src/config/yaml.c`. Essais : `tests/test_yaml.c`,
fuzzing : `fuzz/fuzz_yaml.c`.

Le caster ne lit pas « du YAML » en général : il lit **le sous-ensemble ci-dessous**, déduit de
tous les `caster.yaml` connus. Tout ce qui sort de ce sous-ensemble est **refusé** avec un message
clair et le numéro de ligne : jamais deviné, jamais ignoré en silence.

## 1. Fichiers étudiés

| Fichier (dépôt principal) | Particularités vues |
|---|---|
| exemple de configuration de l'ancien caster (exemple amont) | tabulations comme séparateurs après `clé:` ; séquences de correspondances (`listen:`) indentées de 2 ; blocs entiers en commentaire (`proxy`, `vbs`, `syslog`, `graylog`, `rtcm_filter` : indentation 2, 4, 6, 8, 10) ; valeurs entre apostrophes (`'/gelf'`, `'/tmp/%Y%m%d-%H%M%S.log'`) ; liste d'entiers séparés par des virgules dans un scalaire simple (`pass: 1005,1006,…`) ; commentaires dans une séquence (`#    #`) |
| `deploy/caster/caster.yaml` (production) | espaces comme séparateurs alignés ; commentaires à l'intérieur d'une séquence, indentés de 2 ; séquence de scalaires (`trusted_http_proxy:` puis `  - 172.31.254.2/32`) ; texte UTF-8 (accents, guillemets « ») dans les commentaires |
| `deploy/caster/caster-vbs.yaml` | concaténé à la fin du précédent par `deploy/caster/entrypoint.sh` (avec une ligne vide entre les deux) ; le script réécrit les lignes `    vbs_mountpoint: …` (4 espaces) et `  - 172.31.254.2/32` (2 espaces) par `sed` |
| `c_port/caster/banc/config/rtkc/caster.yaml` (banc) | tabulations ; **séquence en ligne** `[ "127.0.0.1" ]` ; chaîne **entre guillemets doubles** `"X-Forwarded-For"` ; marqueurs `@PORT@` remplacés par le banc avant lecture |
| `c_port/caster/banc/config/rtkc/caster-invalide.yaml` | doit être refusé (`port: pas-un-nombre`) |
| `bench/vrs/repetition/caster.yaml`, `caster-vbs.yaml` | deux éléments `vbs:` ; la première clé d'un élément peut être n'importe laquelle (`- vbs_mountpoint: VBST`) ; commentaires indentés de 2 entre deux éléments |
| `scripts/*.sh`, `scripts/*.py`, `tests/local/*.py` (configurations écrites par nos scripts) | `queue_size` dans un élément de `listen` ; `trusted_http_proxy: ["127.0.0.1/32"]` (séquence en ligne sans espaces) ; `true`/`false` |
| `crates/hub/src/castercfg.rs` | n'écrit **pas** `caster.yaml` (il écrit `sourcetable.dat`, `source.auth`, `blocklist`) : rien à en tirer pour ce contrat |

## 2. Ce qui est accepté

**Encodage.** UTF-8 valide. Une marque d'ordre (BOM) en tout début de fichier est sautée. Fins de
ligne `LF` ou `CRLF`. Dernière ligne sans fin de ligne acceptée ; un `CR` seul en toute fin de
fichier compte comme fin de ligne. Un `CR` seul ailleurs est refusé.

**Lignes vides et commentaires.** Une ligne vide, ou dont le premier caractère non blanc est `#`,
est ignorée, quelle que soit son indentation (espaces et tabulations admis). Un commentaire peut
aussi suivre une valeur s'il est précédé d'une espace ou d'une tabulation (`clé: valeur  # note`) ;
collé à la valeur (`"x"# note`), il est refusé ; dans un scalaire simple, `a#b` est du texte.

**Indentation.** Espaces seulement. La structure suit l'indentation, comme en YAML :

- **correspondance** (`clé: valeur`) : toutes les clés d'une même correspondance ont la même
  indentation ;
- **séquence en bloc** (`- élément`) : tous les tirets d'une séquence ont la même indentation ;
  un élément peut être un scalaire, une correspondance (première clé sur la ligne du tiret, les
  suivantes alignées sur elle), ou une séquence (`- - x`) ;
- la séquence valeur d'une clé peut être plus indentée que la clé (`listen:` puis `  - port:`)
  **ou au même niveau** (`listen:` puis `- port:`), comme le permet YAML ;
- profondeur d'imbrication : **16 niveaux au plus, pour tout nœud**. Règle unique : la racine est
  au niveau 1 ; tout enfant est au niveau de son parent + 1, qu'il soit une correspondance, une
  séquence (en bloc, au niveau de la clé, ou en ligne `[…]`), un scalaire ou une valeur nulle
  (`clé:` sans rien, `-` seul), et qu'il soit valeur d'une correspondance ou élément d'une
  séquence. Une séquence en ligne vide `[]` n'a pas d'enfant. Aucun nœud au-delà du niveau 16 :
  la vérification est faite à la création de chaque nœud, en un seul endroit du lecteur. Les
  fichiers réels utilisent 6 niveaux (`rtcm_filter` → élément → `convert` → élément → valeur).

**Clés.** Scalaires simples formés de lettres ASCII, chiffres, `_`, `-`, `.` (premier caractère :
lettre, chiffre ou `_`), suivis de `:` puis d'une espace, d'une tabulation ou de la fin de ligne.
Après `:`, espaces et tabulations en nombre quelconque. Une clé en double dans une même
correspondance est une erreur.

**Valeurs** (sur une seule ligne) :

| Forme | Exemple | Règles |
|---|---|---|
| vide | `proxy:` sans rien de plus indenté | valeur nulle |
| scalaire simple | `0.0.0.0`, `/etc/rtkc/host.auth`, `1005,1006,1008` | va jusqu'à la fin de ligne ou jusqu'à ` #` ; espaces de fin retirées ; ne commence pas par un indicateur YAML (`[ ] { } # & * ! \| > ' " % @` `` ` `` `,`, ni `- `, `? `, `: `) ; ne contient pas `: ` ni ne finit par `:` |
| entre apostrophes | `'/gelf'` | `''` vaut une apostrophe ; fermée sur la même ligne |
| entre guillemets doubles | `"X-Forwarded-For"` | échappements admis : `\\` `\"` `\/` `\ ` (espace) `\t` `\x`*hh* `\u`*hhhh*¹ ; fermée sur la même ligne |
| séquence en ligne | `[ "127.0.0.1" ]`, `["127.0.0.1/32"]`, `[a, b]`, `[]` | sur une seule ligne, éléments scalaires (simples ou entre guillemets), virgule finale admise, pas d'imbrication ; un élément simple suit les mêmes règles qu'en bloc, et ne commence pas non plus par `?` |

¹ Les échappements qui donnent un caractère de contrôle autre que la tabulation (`\0 \a \b \n
\v \f \r \e \N`, et `\x`/`\u` vers U+0000–U+001F ou U+007F–U+009F) ou un demi-codet (U+D800–U+DFFF)
sont refusés, comme tout échappement inconnu (`\U`, `\L`, `\P`, `\_`…) : une valeur lue ne
contient jamais d'octet nul ni de caractère de contrôle autre que la tabulation.

Le lecteur ne donne aucun type aux scalaires : `2101`, `"2101"` et `'2101'` sont le même texte.
C'est le chargement de la configuration (`docs/contrats/caster-yaml.md`) qui convertit selon la clé.

Un marqueur de début de document `---` est admis sur la première ligne utile.

## 3. Ce qui est refusé (message, ligne, colonne)

**Les messages ne recopient jamais le texte du fichier** : il peut contenir un secret (jeton
Graylog, mot de passe mal placé) et le message finit sur la sortie d'erreur, donc souvent dans un
journal. Ils donnent la ligne, la colonne (en octets, depuis 1, comptée après la marque d'ordre
sur la ligne 1) quand elle est connue, la nature
de la faute et, au plus, un nom de clé (les clés sont limitées à `[A-Za-z0-9_.-]`). Le texte de
l'erreur est effacé (`OPENSSL_cleanse`) avant chaque réutilisation.

| Construction | Message (extrait) |
|---|---|
| tabulation dans l'indentation d'une ligne utile | « tabulation dans l'indentation » |
| indentation incohérente (clé ou tiret décalé) | « indentation inattendue » |
| valeur sur plusieurs lignes (scalaire simple continué, chaîne non fermée, `[` non fermé) | « valeur sur plusieurs lignes non prise en charge » / « guillemet fermant manquant » / « `]` manquant » |
| scalaires en bloc `\|` et `>` | « scalaire en bloc non pris en charge » |
| ancres `&`, alias `*`, étiquettes `!` (en bloc et dans `[…]`) | « ancres, alias et étiquettes non pris en charge » |
| correspondances en ligne `{…}`, séquences en ligne imbriquées | « non pris en charge » |
| clés entre guillemets, clés complexes `? ` | « clé … non prise en charge » |
| plusieurs documents, `...`, directives `%` | « non pris en charge » |
| clé en double | « clé en double » |
| octet nul, caractère de contrôle, UTF-8 invalide | « caractère interdit » / « UTF-8 invalide » |

## 4. Bornes

| Borne | Valeur | Pourquoi |
|---|---|---|
| taille du fichier | 1 Mio | les fichiers réels font moins de 10 Kio |
| longueur d'une ligne | 4 096 octets | idem |
| profondeur d'imbrication (tout nœud, racine = 1) | 16 | 6 utilisés |
| éléments d'une correspondance ou d'une séquence | 4 096 | évite un coût quadratique (recherche des clés en double) |
| nœuds en tout | 65 536 | mémoire bornée quoi qu'on lise |

Au-delà : refus avec message. La mémoire des valeurs et le texte lu sont effacés
(`OPENSSL_cleanse`) quand ils sont libérés, car le fichier peut contenir un secret (jeton Graylog).

## 5. Écarts connus avec un lecteur YAML complet

Ce sous-ensemble refuse des fichiers que YAML accepte (§ 3). Aucun fichier réel connu n'utilise
ces constructions. Il ne donne pas de type aux scalaires simples (`yes`, `null`, `~` restent du
texte) : c'est voulu, chaque clé a son type dans `caster-yaml.md`. Un fichier qui utiliserait une
construction refusée et que l'ancien caster accepte serait un **écart de compatibilité** à
signaler et à décider (ajout au sous-ensemble ou message de migration).
