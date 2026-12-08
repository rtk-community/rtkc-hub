# Commande groupée : antenne VSP6037L et support

Proposition pour les propriétaires de bases Centipède qui rejoignent le [réseau expérimental](reseau-experimental.md) et veulent l'antenne Tallysman VeroStar VSP6037L (nom ANTEX `TWIVSP6037L NONE`, présente dans `igs20.atx`) avec un support conforme au [cahier des charges](README.md) (§5). Aucun prix de palier n'est constaté : tout prix ci-dessous est « à demander ». Documents liés : [`support-mural.md`](support-mural.md), [`support-sol.md`](support-sol.md).

## 1. Principe

Un coordinateur recueille les engagements, demande un devis de groupe à un distributeur de l'antenne et à un découpeur de tôle, puis chaque participant règle sa part. L'intérêt attendu : un prix unitaire plus bas par palier de quantité, un seul envoi, un seul dossier de douane si l'achat est hors UE, une découpe laser en une planche. Cet intérêt n'est pas démontré tant qu'un distributeur n'a pas répondu.

Prix constaté seul : 849,01 USD pour la VSP6037L-58 chez un revendeur américain (soit ≈ 760 EUR hors taxes avec 1 USD ≈ 0,9 EUR, sans port) ([773grp](https://www.773grp.com/collections/rf-antennas/products/33-vsp6037l-58-tallysman-wireless-inc)). Hors taxes, hors port, hors douane.

## 2. Coordinateur

Un volontaire, qui n'avance de l'argent qu'après accord écrit des participants. Rôles :

- tenir la liste des participants et les engagements fermes (pas de « peut-être ») ;
- demander les devis (modèle de message en 5) ;
- choisir avec les participants le distributeur et le découpeur ;
- recevoir le colis, vérifier la livraison, expédier ;
- tenir le tableau de répartition (section 6) et le publier aux participants (sans adresse ni coordonnée de base).

Précaution : ne pas centraliser l'argent sur un compte personnel sans traçabilité. Préférer le paiement direct de chaque participant au distributeur si celui-ci l'accepte, ou une association existante. Le coordinateur ne fait aucune marge.

## 3. Paliers à demander au distributeur

Aucun palier n'est constaté. Demander, pour chaque quantité, le prix unitaire hors taxes, le délai, le port, l'incoterm :

| Quantité | Prix unitaire HT | Délai | Port et assurance | Remarques |
|---|---|---|---|---|
| 1 | À demander | À demander | À demander | Référence |
| 3 | À demander | À demander | À demander | |
| 5 | À demander | À demander | À demander | |
| 10 | À demander | À demander | À demander | Distributeur ou fabricant direct |

Demander aussi : la référence exacte de la variante (voir 7), la garantie, la politique de retour, les antennes de série non vendues en lot (numéros de série à noter), et si la fiche de calibration est fournie.

Le support se commande à part : une planche de découpe laser (platine et plateau, ou semelle et goussets) contient les pièces plates de plusieurs participants. Demander au découpeur le prix d'une planche, par matière (inox 3 à 5 mm ou aluminium 5 à 8 mm), avec les mêmes paliers. Les fichiers sont ceux de `support-mural.scad` et `support-sol.scad` (`sortie = "laser"`, piece `planche`). Les tubes, la quincaillerie et l'impression restent à la charge de chacun, sauf accord contraire.

## 4. UE ou hors UE, TVA

| Origine | À vérifier | Ce qui change |
|---|---|---|
| Distributeur dans l'UE | Prix HT, TVA appliquée, numéro d'identification TVA si le participant est assujetti, port intracommunautaire | TVA du pays vendeur ou autoliquidation selon le statut du client ; pas de droits de douane. |
| Distributeur hors UE (États-Unis, Royaume-Uni, etc.) | Incoterm (EXW, DAP, DDP), transitaire, droits de douane, TVA à l'importation, frais de dédouanement | Le prix HT affiché ne contient ni la TVA à l'importation, ni les frais de transitaire, ni les droits éventuels. Un colis groupé est dédouané une fois mais sa valeur déclarée est celle du colis entier : demander une facture par participant si l'on veut des déclarations séparées. |

Je n'ai pas établi les taux de TVA, de droits ni les seuils de franchise : à vérifier auprès de la douane ou du transitaire avant tout engagement. Particuliers : la TVA française n'est pas récupérable ; une structure assujettie suit d'autres règles.

## 5. Modèle de message au distributeur

```
Objet : Demande de prix groupé – Tallysman VeroStar VSP6037L (référence à confirmer)

Bonjour,

Je coordonne une commande groupée pour des stations de référence GNSS
(réseau amateur en France). Nous souhaitons acheter l'antenne Tallysman
VeroStar VSP6037L, variante pole mount, connecteur TNC.

Pouvez-vous nous indiquer, hors taxes, pour 1, 3, 5 et 10 pièces :
- le prix unitaire ;
- le délai de livraison ;
- le port et l'assurance vers la France (adresse unique) ;
- les conditions de livraison (incoterm) et, si vous êtes hors UE, qui
  s'occupe des formalités de douane ;
- la référence exacte de la variante (filetage de fixation, câble) ;
- si une fiche de calibration est fournie.

Nous pouvons payer par virement. Une facture par participant est-elle
possible ?

Cordialement,
[Nom du coordinateur]
```

Ne rien affirmer dans le message sur la quantité exacte tant que les engagements ne sont pas fermes.

## 6. Tableau de répartition par participant

Remplir au fur et à mesure ; aucun montant n'est pré-rempli.

| Participant (pseudo) | Antenne | Support (mural / sol, matière) | Tube et quincaillerie | Part du port | Douane et TVA à l'importation | Total | Réglé (date) |
|---|---|---|---|---|---|---|---|
| | À demander | À demander | À sa charge | Au prorata | À répartir | | |
| | | | | | | | |
| | | | | | | | |

Règles de répartition proposées : l'antenne et la planche au prix du palier atteint ; le port, la douane et les frais de transitaire répartis à parts égales par antenne ; les écarts de change à parts égales. Un participant qui se retire après la commande règle sa part.

## 7. Points à vérifier avant d'acheter

| Point | Pourquoi | Comment vérifier |
|---|---|---|
| Filetage de la version pole mount | **Deux variantes** selon la fiche Tallysman : suffixe **-58 = 5/8"-11 TPI** (standard géodésique, à commander) et suffixe **-01 = 1"-14 TPI** (adaptateur rigide obligatoire, sa hauteur entre dans l'ARP). Vérifier le suffixe exact sur le devis : `33-VSP6037L-58`. | Fiche technique ; essai de vissage à la réception. |
| Connecteur | TNC femelle sur l'antenne ; câble LMR terminé TNC mâle ; côté récepteur souvent SMA ou u.FL (README §3.2). Commander les câbles dans la même commande groupée, à la longueur de chaque site. | Fiche technique ; adaptateurs à prévoir. |
| Câble et alimentation du préampli | LMR-240 jusqu'à ~15 m, LMR-400 de 15 à 40 m, LMR-600 au-delà (README §3.2) ; gain net ≥ 15–20 dB à l'entrée du récepteur (README §3.2) ; parafoudre à passage du continu. | Fiche technique ; essai C/N0 à la réception. |
| Variante exacte | Plusieurs variantes existent (par exemple « -01 », « -58 ») : les références commerciales ne se valent pas toutes. | Demander la référence au distributeur ; la comparer à la fiche. |
| ANTEX | La calibration IGS `TWIVSP6037L NONE` est vérifiée présente dans `igs20.atx` ; les bandes calibrées restent à lire dans le fichier (README 2.3). | Commande du README 2.3. |
| Poids et dimensions | À comparer au support (la tête est dimensionnée pour ≈ 0,5 kg, antenne ANT3B de 152 x 67 mm). | Fiche technique ; `antenne_d` et `antenne_h` dans les fichiers `.scad`. |

## 8. Calendrier proposé

| Semaine | Étape |
|---|---|
| S0 | Annonce dans le groupe ; liste des intéressés (pseudo, antenne seule ou avec support, mural ou sol) |
| S1 à S2 | Engagements fermes ; choix du coordinateur ; envoi des demandes de devis (antenne, découpe) |
| S3 | Réponses ; choix du distributeur et du découpeur ; tableau de répartition |
| S4 | Date limite de confirmation et de paiement |
| S5 | Commande |
| S6 à S9 (délais à demander) | Livraison de l'antenne ; découpe et livraison de la planche |
| Après réception | Contrôle à la réception (filetage, connecteur, état) ; répartition des colis ; essai de vissage ; mise à jour de la fiche de site |

Les durées de S6 à S9 sont des hypothèses, à remplacer par les délais annoncés.

## 9. Sources

- [Fiche Tallysman VSP6037L (variantes -58 = 5/8"-11, -01 = 1"-14)](https://innovelec.co.uk/wp-content/uploads/2020/03/Tallysman-Wireless-VSP6037L-Datasheet-1.pdf)
- Pertes des câbles LMR à 1,5 GHz : [fiche LMR-240-DB (Times Microwave)](https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/5731/tmp_492811.tmp.pdf), [tableau LMR-240 / LMR-400](https://www.utmel.com/components/lmr240-vs-lmr400-video-which-one-is-better?id=1845)
- [Tallysman VSP6037L-58, 849,01 USD (773grp)](https://www.773grp.com/collections/rf-antennas/products/33-vsp6037l-58-tallysman-wireless-inc) : « TNC female pole mount » ; filetage non indiqué.
- [Tallysman VSP6037L-01, description (Radiomag)](https://www.radiomag.com.de/product/33-vsp6037l-01.html)
- Annonces IGS d'ajouts à `igs20.atx` : [README, section 8](README.md).
- [`reseau-experimental.md`](reseau-experimental.md), [`support-sol.md`](support-sol.md), [`support-mural.md`](support-mural.md).
