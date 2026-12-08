# Sondes boîte noire de l'étape 2

Petits scripts qui ont servi à écrire les contrats (`docs/contrats/`) : chacun lance le caster
désigné par `CASTER_REF` sur 127.0.0.1 (ports 25100 à 26300, dossier de travail
`build/sondes/`), lui envoie des requêtes brutes et imprime ce qui revient. Les contrats citent
leurs sorties sous la forme « sonde pN ». Python 3, bibliothèque standard seulement.

```sh
export CASTER_REF=/tmp/ref/caster/caster        # binaire de référence (banc/README.md)
python3 -I banc/sondes/p1.py                    # une sonde
python3 -I banc/sondes/p6.py p6a 400 'ntripsrv_default_read_timeout: 1000\n' 25200   # délais
```

**Transcriptions** : la sortie brute de chaque sonde contre la référence (27/11/2026) est dans
`transcriptions/pN.txt` (p6a à p6e : p6 avec les réglages de `tout.sh`), pour vérifier les
contrats sans le binaire de référence. `CASTER_REF=… banc/sondes/tout.sh` les refait toutes
(environ 7 min). Les heures, ports éphémères et mesures TCP y varient d'un passage à l'autre.

Ce ne sont pas des essais automatiques : elles impriment, un humain lit. Elles serviront à
vérifier ce caster lui-même aux étapes suivantes (`CASTER_REF=build/caster`), en complément du
banc. Durées : quelques secondes, sauf p5 (60 s), p6 (durée passée en argument), p13 (40 s), p19 (20 s), p20 (20 s).

| Sonde | Sujet | Contrat |
|---|---|---|
| p1 | choix NTRIP 1 / 2 / HTTP, chemins, méthodes, rover avec `Authorization` | ntrip, sourcetable |
| p2b | lignes de `sourcetable.dat` : ce qui est refusé, gardé, servi | sourcetable |
| p3 | tri, virtuels, joker `*`, source hors sourcetable ; fichiers absents, clés de fichier absentes | sourcetable, auth, defauts |
| p4 | clés obligatoires, clés inconnues, valeurs invalides de caster.yaml | defauts |
| p5 | délais par défaut (60 s), `queue_size`, `ss` | defauts |
| p6 | délais et file d'un client lent, avec réglages en argument | defauts, ntrip |
| p7b | `source.auth` : champs, espaces, doublons, joker, empreintes `$5$ $6$ $y$ $2b$ $1$` | auth |
| p8, p8b | `blocklist` : format, quotas par adresse, préfixe le plus long | auth |
| p9 | `http_header_max_size`, `http_content_length_max`, `backlog_socket` | defauts, ntrip |
| p10 | API d'administration : authentification, erreurs, `drop`, `rtcm` vide | admin-api |
| p11 | proxy amont simulé : requêtes, fusion, `host.auth`, filtre | sourcetable |
| p12 | proxy vers une seconde instance de la référence ; variantes de filtre JSON | sourcetable |
| p13 | hystérésis NEAR par défaut, 0 et 100 | defauts, ntrip |
| p14, p14f, p14g | ports par défaut (écoute, proxy, VBS), booléens, obligations | defauts |
| p15 | sources NTRIP 1/2 (formes), `Ntrip-GGA`, GGA sur une base nommée | ntrip |
| p16 | chemins relatifs : au dossier de caster.yaml | defauts |
| p17 | valeurs limites de `sourcetable.dat` ; rechargement de fichiers invalides | sourcetable, auth |
| p18 | compte d'administration (`admin_user`) | auth, admin-api |
| p19 | étape 3 : ligne de requête et en-têtes aux limites (mots, casse, `User-Agent`, `Ntrip-Version`, `Content-Length`), journaux de chaque cas, NEAR sans GGA, rover muet | ntrip, journaux |
| p20 | étape 3 : découpage RTCM (hors trame, trame coupée, CRC faux, bits réservés) et journal « packets sent » | ntrip, journaux |
| p21 | étape 3 : sources « chunked » aux limites (extension, taille illisible ou énorme, fin de morceau fausse, fin) | ntrip, journaux |
| p22 | étape 3 : `X-Forwarded-For` en liste ou répété, mandataire non fiable, ligne PROXY (pair non fiable, TCP6, champs), quota sur l'adresse annoncée | ntrip, journaux |
| p23 | étape 3 : identifiants des sources NTRIP 2 aux limites (hors sourcetable, joker, `Authorization` répété, schéma, base64), `SOURCE` en chunked | ntrip, auth |
| p24 | étape 4 : quota de la blocklist aux limites (écoute d'administration, mandataire de confiance avec PROXY ou `X-Forwarded-For`, source et rover d'une adresse, blocklist rechargée plus stricte) ; 20 mots de passe faux de suite (pas de bannissement chez l'ancien caster) | auth |
