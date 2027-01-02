# Contrats d’intégration du Hub C

Dans `c/rtkc-hub`, `make verif-integration-c` lance les quatre groupes sur une base
jetable. Il faut PostgreSQL, un noyau avec les espaces de noms réseau et IPv6 sur
la boucle locale. Le pilote consigne les numéros et le nombre d’exécutions dans
`build/verif-integration/resultat-c.json`. Le résultat est non nul dès qu’au moins
un contrôle échoue, y compris si une autre exécution du même contrôle réussit.
Pour cibler un cas, passer son nom dans `ESSAIS`.

Chaque ligne renvoie à la fonction de `tools/verif_essais.py`. Les numéros
suivent les assertions dans `crates/hub/tests/<groupe>.rs`. Le groupe
`complement` porte les attentes propres au pilote. La dernière colonne distingue
les vérifications du client Station, qui ne se déduisent pas d’une réponse HTTP
du Hub. Les scénarios correspondants restent nécessaires.

| Groupe | Cas | Fonction | Contrôles distincts du Hub | Numéros côté Station |
| --- | --- | --- | ---: | --- |
| `audit_exterieur` | `f01_sans_connexion_seul_le_reseau_local_declare_est_administrateur` | `f01` | 4 | — |
| `audit_exterieur` | `f04_frontal_public_et_sans_connexion_refuses` | `f04` | 3 | — |
| `audit_exterieur` | `f02_une_page_web_etrangere_ne_pilote_plus_le_hub` | `f02` | 11 | — |
| `audit_exterieur` | `f05_connexion_avec_quota` | `f05` | 2 | — |
| `audit_exterieur` | `f06_journal_ppk_forge_refuse` | `f06_forge` | 5 | — |
| `audit_exterieur` | `f06_journal_ordinaire_accepte_et_trop_long_refuse` | `f06_ordinaire` | 6 | — |
| `audit_exterieur` | `f11_jeton_de_session_accepte_dans_l_adresse` | `f11` | 3 | — |
| `securite_comptes` | `verrouillage_progressif_par_compte_et_par_adresse` | `verrouillage` | 9 | — |
| `securite_comptes` | `changer_son_mot_de_passe_deconnecte_les_autres_sessions` | `changer_mdp` | 9 | — |
| `securite_comptes` | `reinitialisation_locale` | `reinit_locale` | 7 | — |
| `securite_comptes` | `lien_a_usage_unique_expire_rejoue` | `lien_unique` | 7 | — |
| `securite_comptes` | `oubli_reponse_identique_et_quota` | `oubli` | 12 | — |
| `securite_comptes` | `alertes_adresse_nouvelle_et_identifiant_piege` | `alertes` | 7 | — |
| `securite_comptes` | `session_du_navigateur_jusqu_a_se_deconnecter` | `session_navigateur` | 11 | — |
| `securite_comptes` | `sessions_listees_fermees_et_revoquees` | `sessions_listees` | 19 | — |
| `liaison_station` | `administration_par_8443_reservee_au_tunnel` | `admin_8443` | 9 | — |
| `liaison_station` | `garde_du_tunnel_meme_en_mode_developpement` | `garde_dev` | 3 | — |
| `liaison_station` | `la_station_refuse_un_certificat_etranger_a_l_ac_enregistree` | `ac_etrangere` | 6 | 4, 6, 7, 8, 11, 12 |
| `liaison_station` | `la_station_refuse_un_certificat_sans_l_adresse_du_hub_et_accepte_son_renouvellement` | `certificat_renouvele` | 7 | — |
| `liaison_station` | `appairage_complet_puis_etat_de_la_station_vu_du_hub` | `appairage_complet` | 38 | 39 |
| `liaison_station` | `appairage_refuse_ou_expire_rien_n_est_emis` | `appairage_refuse` | 11 | — |
| `liaison_station` | `annulation_par_la_station_libere_la_place` | `annulation` | 24 | — |
| `liaison_station` | `rejeux_et_preuves_fausses_refuses_par_le_hub` | `rejeux` | 17 | — |
| `liaison_station` | `base_tout_juste_reliee_sans_flux_analyse_la_station_se_dit_reliee` | `base_sans_flux` | 3 | 4 |
| `liaison_station` | `appairage_valide_automatiquement_selon_les_criteres` | `appairage_auto` | 60 | — |
| `liaison_station` | `la_station_trouve_le_hub_sans_connaitre_le_port` | `annonce_du_hub` | 6 | 6, 7, 8, 9 |
| `liaison_station` | `trois_recepteurs_une_demarche_trois_bases_sans_saisie` | `trois_recepteurs` | 28 | 1, 2, 19, 20, 21, 22, 23, 24, 25 |
| `liaison_station` | `plusieurs_recepteurs_validation_automatique_ou_refus` | `plusieurs_recepteurs` | 36 | — |
| `complement` | `pairs_ipv4_projetes_sur_un_ecouteur_ipv6` | `pairs_projetes` | 3 | — |
| `complement` | `lectures_longues_sans_bloquer_le_hub` | `lectures_longues` | 5 | — |
| `complement` | `version_de_la_station_de_plus_de_16_mio` | `grosse_version` | 4 | — |

Les 28 scénarios issus des essais d’intégration comportent 337 assertions directes.
Le Hub en contrôle 316. Les 21 restantes concernent le client Station. Le pilote
C ajoute 47 contrôles (n° 34 à 60 et n° 17 à 36). Un nom pris, même avec une
autre casse ou dans les archives, laisse la demande en attente. L’acceptation
sans remplacement explicite renvoie 409. La base existante reste intacte et un
lot en conflit ne crée aucune base, même pour les noms libres. Les cas sans
conflit vérifient la confirmation, les jetons, les annulations et le quota.
Le comparateur historique garde sa séquence d’origine. Les trois compléments ajoutent 12 contrôles. Les fonctions communes et les répétitions
s’ajoutent à ce décompte. `make contre-integration-c` ajoute une attente contraire
à un premier résultat exact dans chaque groupe. Il exige quatre échecs identifiés
et un retour 1 du pilote.

| Ancien contrôle dynamique | Rejeu | Attente |
| --- | --- | --- |
| 1 | `essai-reference-banc`, cas 7 | Témoin intact, zéro écart |
| 2 | `essai-reference-banc`, cas 8 | Référence modifiée, empreinte incohérente, preuve refusée |
| 3 | `essai-reference-banc`, cas 9 | Empreintes recalculées, différence de contenu détectée |
| 4 | `essai-reference-banc`, cas 10 | Changement du libellé HTTP 429 détecté |
| 5 | `essai-reference-pile` | Écart dans le fichier produit pour le caster |
| 6 | `essai-reference-pages` | Feuille de style et page de confidentialité contrôlées dans les deux modes |

Les cas 7 à 10 éprouvent les mêmes mécanismes sur le scénario de courriel du
banc. Le cas 11 contrôle aussi la comparaison de la base finale. Les cas 5 et 6
emploient respectivement les jeux publiés `verif-hub-complet` et `verif-csp`.
