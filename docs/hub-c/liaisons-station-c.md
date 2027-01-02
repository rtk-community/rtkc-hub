# Correspondance des essais de liaison de la Station

Contrôle statique au niveau du scénario, avant exécution sur le programme retenu.
Les numéros désignent les lignes dans les sources de départ. Le fichier
`crates/hub/tests/liaison_station.rs` donne les contrôles d’origine.
Les fonctions du Hub sont dans `c/rtkc-hub/tools/`. « Chaîne » désigne
`verif_station_chaine.py` et « Appairage » désigne `essai_appairage_station.py`.
« Durable » renvoie à [appairage-durable.py](https://github.com/rtk-community/rtkc-station/blob/76cf42a4756a6d9fc7f16985fb43987338fe918c/c_port/station/controle/appairage-durable.py) de la Station,
révision `76cf42a4`.

Les neuf cas réunissent 70 assertions. Il faut rejouer les essais sur la Station retenue et vérifier
les points ci-dessous avant de retirer le client historique. Une correspondance
partielle ne valide pas un retrait.

| Cas hors pilote | Lignes des assertions | Essais à rejouer | Couverture et réserves |
| --- | --- | --- | --- |
| Appairage nominal (`appairage_nominal_meme_code_des_deux_cotes`) | 511, 512, 528, 532, 533, 537, 538, 539, 544, 548, 551, 555 | Chaîne 1134–1177, Appairage 128–155 et 216–220 | Ouverture, décision, sauvegarde, confirmation et reconnexion. Comparer encore le format et l’égalité du code en mode interactif, les données remises et l’ordre des appels. L’accord en arrière-plan ne présente pas ce code. |
| Code différent (`la_station_abandonne_si_le_code_du_hub_n_est_pas_le_sien`) | 570, 571, 577 | Chaîne 1072–1097, Appairage 141–149 | Le Hub refuse le mauvais code et le relais modifié ne va pas jusqu’à la confirmation. Distinguer le refus de l’opérateur de l’abandon spontané par le client. |
| Autorité étrangère dès l’ouverture (`la_station_ne_revele_rien_a_une_machine_intercalee`) | 599, 600, 606, 607 | Chaîne 1072–1097, Durable 706–718 | Le premier appel, l’absence de révélation et le refus sont vérifiés. Comparer précisément le motif du client et l’absence de code calculé. |
| Changement pendant l’attente (`la_station_refuse_une_ac_ou_un_code_changes_en_cours_de_route`) | 626, 627, 638, 639, 648, 649, 664, 665, 666 | Durable 706–738 et 873–890, Chaîne 1717–1726 | Le changement d’autorité et la reprise de confiance sont exercés. Prouver séparément les décisions en cours de consultation, le changement de code et le refus avant toute nouvelle requête. |
| Retour du Hub (`hub_coupe_puis_relance_la_station_ouvre_une_connexion_neuve`) | 763, 770, 771, 772, 777, 791, 792, 793, 800, 807, 808, 809, 810, 815, 816, 817, 826, 827 | Chaîne 1671–1704, Durable 858–871 et 975–1035 | Rétablissement automatique et reprise d’écriture couverts en partie. Il manque le comptage exact des connexions et des appels par opération après redémarrage. |
| Annulation locale (`annuler_sur_la_station_previent_le_hub`) | 896, 898, 901, 902, 911, 915, 919, 920, 922 | Chaîne 1012–1042, Durable 892–915 | Demande retirée, trace du côté Hub, délai de huit secondes et absence au contrôle suivant. Vérifier encore les deux parcours et la réception unique de l’annulation. |
| Hub saturé (`hub_sature_la_station_dit_quoi_faire`) | 940, 942 | Chaîne 1099–1118 | Le mode interactif contrôle le statut et le code de refus. Le mode en arrière-plan contrôle le texte et l’attente. Il faut vérifier le texte pour le même mode que le contrat d’origine. |
| Tunnel interrompu (`tunnel_coupe_la_station_diffuse_toujours_puis_se_relie_seule`) | 1211, 1224, 1233, 1239, 1240, 1256, 1257, 1262, 1267 | Chaîne 1671–1704 | Le réseau, la diffusion vers la sortie du Hub et la reprise sont contrôlés. Il manque la continuité d’une autre sortie et le comptage de ses sessions, ainsi que l’état et le motif avant et après reprise. |
| Autre autorité après liaison (`liaison_signale_un_certificat_etranger_sans_cesser_de_diffuser`) | 1297, 1298, 1301, 1309 | Chaîne 1717–1739 | État, message, poursuite de la diffusion et absence d’utilisation du jeton sont vérifiés. Distinguer une absence d’utilisation côté serveur de la preuve client qu’aucun appel n’a été envoyé. |

## Vérifications du client dans les scénarios du Hub

Ces 21 vérifications complètent les 316 contrôles directs du Hub. Les numéros
correspondent à la colonne Station du [tableau d’intégration](integration-c.md).

| Fonction | Numéros | Essais à rapprocher | Reste à établir |
| --- | --- | --- | --- |
| `ac_etrangere` | 4, 6, 7, 8, 11, 12 | Chaîne 1717–1739 | Contrôle positif initial, erreur précise et journal expurgé côté Station. |
| `appairage_complet` | 39 | Durable 486–505 | État exact du lien après refus. |
| `base_sans_flux` | 4 | Appairage 153–158, 216–220 | Moment où la liaison devient visible, avant la première analyse. |
| `annonce_du_hub` | 6 à 9 | Chaîne 1058–1067, `c_appairage.c` 55–81 | Échec de recherche et découverte d’une seule adresse, hôte et port compris. |
| `trois_recepteurs` | 1, 2, 19 à 25 | Chaîne 1767–1811 | Trois propositions et trois liaisons enregistrées. Vérifier le détail des sorties, le rapprochement avec chaque source et les fichiers associés. |

## Comment lire les résultats

Dans le dépôt Station, [c_appairage.c](https://github.com/rtk-community/rtkc-station/blob/76cf42a4756a6d9fc7f16985fb43987338fe918c/c_port/station-appairage/tests/c_appairage.c) vérifie
notamment le nom tiré de l’annonce. Le lancer avec
`test_station_appairage -q --c-seul` contrôle les fonctions de la bibliothèque.
Il faut également tester la découverte sur la boucle locale, le dialogue avec
le Hub et les fichiers réellement écrits. Chaque ligne doit être vérifiée dans
son mode d’appairage. Un changement de mode ne démontre pas à lui seul que
l’ancien contrat est rempli.
