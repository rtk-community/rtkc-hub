# Installer le hub sur un serveur dédié

Un **serveur dédié** est une machine physique entière, louée chez un hébergeur. Pour le hub, le
dépôt le traite **comme un VPS** : même script, même option `--vps`, mêmes étapes. Lisez d'abord
[Installer le hub sur un serveur loué (VPS)](installer-hub-vps.md) ; cette page ne dit que ce qui
change.

Source : `docs/exploitation/mise-en-service-casters-publics.md` § 0.

## 1. Ce qui est pareil

- **Système** : Debian 13 ou Ubuntu 24.04 sur un serveur neuf.
- **Installation** : `sudo bash installer-debian.sh --vps`, avec les mêmes options (`--ginan`,
  `--ssh-cles-seules`, `--nom-ntrip`, `--nom-api`, `--courriel-acme`). Sans le serveur météo inclus :
  `sudo HUB_METEO=off bash installer-debian.sh --vps` ; sans le moteur du VBS : `HUB_VBS=off`, de la même façon.
- **Back-office** : jamais publié sur internet ; on l'ouvre par un tunnel SSH
  (`ssh -L 8080:127.0.0.1:8080 utilisateur@192.0.2.10`, puis `http://127.0.0.1:8080/`).
- **Adresse publique** : fixe, donnée par l'hébergeur.
- **Entrée réseau** : le pare-feu de l'hébergeur (dans sa console web) plus le pare-feu de la
  machine posé par le script. Mêmes ports que pour le VPS.
- **Contrôle de la mise en service** : même outil, avec `--cas dedie` au lieu de `--cas vps`.

Source : `docs/exploitation/mise-en-service-casters-publics.md` § 0, § 1 et § 3.a,
`deploy/install.sh`.

## 2. Ce qui change

1. **L'adresse fixe.** Vérifiez dans la console de l'hébergeur que l'adresse ne change pas au
   redémarrage. Sinon, demandez une adresse fixe (souvent appelée « IP failover » ou « IP
   flottante »).

2. **Le chien de garde matériel.** Avec `--vps`, le script ne pose pas le chien de garde
   matériel (le réglage qui redémarre la machine si elle se fige) : il considère que
   l'hébergeur surveille la machine. Sur un serveur dédié, ce point n'est **pas précisé dans le
   dépôt**. Demandez à votre hébergeur ce qu'il fait si la machine se fige.

3. **Le fichier d'échange (swap).** Le script en crée un de 2 Go si la machine a moins de 3,5 Go
   de mémoire. Un serveur dédié en a en général plus : rien à faire.

4. **La taille.** Le dépôt propose des processeurs « dédiés » (ou deux serveurs, le hub d'un côté
   et Ginan de l'autre) quand le réseau dépasse le palier régional, ou quand les processeurs
   partagés d'un VPS freinent Ginan. Le signe à surveiller : le « vol de temps » (`steal` dans
   `top`) au-delà de 10 % en continu.

5. **Le contrôle.** Pour l'outil de contrôle de la mise en service, donnez `--cas dedie` :

   ```bash
   python3 deploy/public_casters/controle_mise_en_service.py --cas dedie \
       --nom-ntrip caster.exemple.fr --nom-api api.exemple.fr --ip-publique 192.0.2.10
   ```

   Lancez-le sur le serveur, puis **depuis l'extérieur** avec `--depuis exterieur` (par exemple un
   portable relié à la 4G d'un téléphone). Il ne change jamais rien.

Source : `deploy/install.sh` (chien de garde, swap), `docs/deploiement-vps.md` § 3,
`docs/exploitation/mise-en-service-casters-publics.md` § 1 et § 5.

## 3. Ce qui est éteint par défaut

Exactement la même liste que pour le VPS : voir
[Installer le hub sur un serveur loué, § 7](installer-hub-vps.md). En bref : frontal public,
Ginan, SSH par clé seule, archive des flux, station virtuelle VBS, firmware des récepteurs à
distance, copie chiffrée, envois d'alertes, double authentification obligatoire, validation
automatique des Stations.

Source : `deploy/install.sh`, `.env.example`, `docker-compose.yml`.

## 4. Ce que le dépôt ne précise pas

- Le chien de garde matériel sur un serveur dédié.
- Une taille de serveur dédié conseillée en chiffres (le dépôt ne donne que des paliers de VPS).
- Aucun essai sur un vrai serveur dédié n'est décrit.

Source : `docs/deploiement-vps.md`, `docs/exploitation/mise-en-service-casters-publics.md` § 7.
