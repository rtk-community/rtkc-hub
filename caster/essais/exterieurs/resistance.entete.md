# Résistance du caster aux abus venus du réseau

Essais extérieurs (mission du 05/12/2026), relevés du @DATE@. Le caster est construit depuis
`main` (dernier changement du code : `@COMMIT@`) et employé comme une boîte noire sur
`127.0.0.1`. Rien n'a été lu ni changé dans `src/`. Aucune attaque n'est sortie de la machine
d'essai.

Ce fichier est écrit par `python3 essais/exterieurs/resistance.py` : le § 1 vient de
`resistance.entete.md`, les tableaux des § 2 à 6 viennent de `resultats/resistance.json`.

## 1. À retenir

- **Aucun abus ne passe.** Sur les dix abus essayés, le caster ne s'est jamais arrêté, les
  rovers honnêtes ont toujours reçu leurs corrections (jamais plus d'une seconde entre deux
  lots), et sa mémoire est restée bornée (une quarantaine de Mo au plus, avec 12 000 connexions
  ouvertes d'un coup ; 7 Mo au repos). Les chiffres exacts de ce relevé sont au § 2.
- **Fuzz par le réseau : 6 000 requêtes abîmées, une par connexion, aucun plantage**, aucune
  fuite visible (mémoire stable : chiffres au § 2).
- **TLS** : les connexions TLS muettes, les poignées de main abandonnées au milieu et les
  connexions chiffrées qui n'envoient jamais de requête sont toutes fermées à 61 s. 2 000
  poignées de main à la suite coûtent environ 0,5 ms de processeur chacune, sans gêner les
  rovers.
  Mesure faite à la main le 05/12, hors de ce script : après 32 000 poignées de main, la
  mémoire a pris 1,2 Mo puis ne bouge plus (pas de fuite vue).
- **Mots de passe en rafale** : après 5 mots de passe faux, l'adresse est bannie ; le caster ne
  répond plus et ne calcule plus rien pour elle (0,02 s de processeur pour 60 essais), même
  avec le bon mot de passe, comme le dit son contrat.
- **Une remarque, pas une panne** : 12 formes de requêtes mal formées sur 21 sont bien refusées
  (400 ou 431), mais **ne laissent aucune ligne**, ni au journal général (seulement « New
  connection »), ni au journal d'accès. C'est ce que dit le contrat `docs/contrats/journaux.md`
  (« Rien n'est écrit pour une erreur 400/… »), repris du caster en service. L'exploitant ne
  voit donc pas cet abus dans ses journaux. Amélioration proposée à la session caster :
  issue rtk-community/caster#86, avec le scénario qui le reproduit.

### Points d'attention (ni pannes, ni défauts)

- **Le journal grossit avec l'abus.** Chaque connexion écrit une ligne « New connection », et
  une seconde (« Connection closed ») quand c'est le client qui ferme : 12 000 connexions d'un
  coup font 1,5 Mo de journal. Une source dont
  les trames sont abîmées écrit une ligne « RTCM: bad checksum! » par trame (environ 830 lignes
  en 30 s dans l'essai). Rien ne limite ce débit : sur un caster exposé à Internet, il faut une
  rotation des journaux (ou un niveau de journal plus haut).
- **Connexions muettes** : le caster les accepte toutes (12 000 en moins d'une seconde, 3 ko
  chacune) et les
  ferme au bout de 60 s (délai de lecture). Le plafond `max_clients` vaut par défaut la limite
  de fichiers du processus : c'est elle, donc le réglage du système, qui borne ce nombre.
- **Source qui inonde** (90 Mo/s) : le caster y passe la plus grande part d'un cœur (chiffre
  dans le tableau ; il n'a qu'un fil d'exécution), sans gêner les autres rovers ; le rover de cette source est
  écarté (« dropping due to backlog »). Aucune limite de débit par source n'a été vue.
- **Mémoire après un pic** : la mémoire prise pendant un pic de connexions n'est pas rendue au
  système quand elles partent, mais elle est réemployée. Mesure faite à la main le 05/12, hors
  de ce script : trois pics de 900 connexions TLS de suite donnent 23,0 puis 23,1 puis 23,1 Mo
  (environ 16 ko par connexion TLS tenue ; 3 ko en clair).
- **Trames RTCM abîmées** : elles sont relayées telles quelles aux rovers de ce point de
  montage (c'est le contrat : le caster ne corrige pas un flux). Un rover sérieux les rejette
  par leur CRC.

### Méthode

- Chaque abus est joué contre **un caster neuf**, avec deux bases honnêtes (`BASE1`, `BASE2`)
  et **deux rovers témoins** qui reçoivent un lot par seconde et vérifient le CRC de chaque
  trame. Trois vérifications par abus : (1) les témoins restent servis ; (2) la mémoire du
  caster (lue dans `/proc` toutes les 0,2 s) reste sous 200 Mo (20 Mo de plus qu'au départ
  pour le fuzz) ; (3) une ligne propre à l'abus apparaît au journal. La vérification (3) n'est
  pas faite pour le fuzz (ses formes de lignes sont au § 6) ; pour les requêtes mal formées
  elle est faite forme par forme (§ 3). S'y ajoutent des vérifications propres à chaque abus
  (connexions fermées, réponses attendues, effet de chaque GGA).
- Verdicts : **OK** ; **OK, avec remarque** (le service tient, un point est à améliorer) ;
  **DÉFAUT** (une des trois vérifications manque, ou le caster s'arrête).
- Réglages par défaut du caster, sauf pour les requêtes mal formées et le fuzz
  (`ban_failures: 0`, pour que le bannissement ne cache pas les réponses).

### Limites

- Sauf l'abus « TLS », tout est en clair : les requêtes mal formées et le fuzz ne sont pas
  rejoués à l'intérieur d'une connexion chiffrée.
- Une seule adresse d'attaque (`127.0.0.1`) : le bannissement et les quotas par adresse ne
  sont pas essayés avec beaucoup d'adresses.
- L'API d'administration n'est essayée que par quelques requêtes du fuzz, sans compte.
- Le fuzz par le réseau envoie une requête par connexion ; le fuzz du code lui-même
  (libFuzzer) est fait par la session caster dans la CI.
