# Reprendre des bases déjà en service

Une base locale qui envoie son flux au Hub peut garder son identifiant et son mot de passe NTRIP. Une création ordinaire dans Vigie donne un nouveau mot de passe. Pour garder les accès distribués, utilisez la commande locale ci-dessous, avec le compte qui administre l’installation. Faites d’abord une sauvegarde et vérifiez que le caster répond.

## Préparer le tableau

Sur le serveur, préparez un fichier UTF-8 privé, lisible par vous seul. Mettez ces trois noms sur la première ligne, séparés par des **tabulations**.

```text
mountpoint	user	password
```

Saisissez une ligne par base, avec les mêmes séparateurs. La dernière colonne contient le mot de passe actuel en clair. Ne transmettez ce fichier ni au support ni au dépôt. N’inscrivez aucun mot de passe dans la commande.

- Le fichier accepte de 1 à 10 000 bases. Une ligne vide, une colonne en trop ou un nom en double fait refuser le fichier.
- Le point de montage accepte de 1 à 100 lettres ou chiffres ASCII et les signes `_`, `-`, `.`. Les noms `.` et `..` sont réservés. Le contrôle des noms déjà utilisés inclut les bases archivées, les relais et les noms réservés, sans distinction de casse.
- L’identifiant accepte jusqu’à 100 octets et le mot de passe jusqu’à 256. Ils sont obligatoires. Évitez les espaces en début ou fin de champ. Les caractères de contrôle, le point-virgule et les deux-points sont refusés. L’identifiant ne peut pas contenir d’astérisque. Une valeur commençant par un dollar et contenant un autre dollar est refusée pour le mot de passe.
- Si un accès doit être changé, faites-le en accord avec l’exploitant avant la bascule. Le programme refuse de le transformer silencieusement.

## Vérifier et confirmer

Dans le dossier de l’installation, lancez d’abord l’aperçu. Il indique les noms et les numéros de ligne sans montrer les mots de passe. Il ne crée aucune base.

```sh
docker compose exec -T backoffice hubctl import-bases < bases.tsv
```

Vérifiez les lignes, puis confirmez avec le même fichier. L’option `-T` laisse le fichier arriver sur l’entrée standard. Les noms sont revérifiés dans une transaction. Une erreur sur la dernière base annule aussi les précédentes.

```sh
docker compose exec -T backoffice hubctl import-bases --apply < bases.tsv
```

Un retour 0 confirme la réussite de la commande choisie. Si l’enregistrement a réussi mais que le rechargement du caster reste à vérifier (code 3), les bases sont déjà présentes. Corrigez la cause, puis lancez `docker compose exec -T backoffice hubctl caster-sync`. Si la confirmation SQL manque, consultez la liste avant de recommencer.

Les bases sont locales et actives. Dans **Bases**, complétez leur fiche et vérifiez que le flux arrive au bon point de montage. Un changement de nom de serveur ou de port reste à prendre en compte sur le réseau. Supprimez la copie de travail du fichier dès que la reprise est vérifiée.
