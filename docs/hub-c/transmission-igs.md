# Changement de l’intervalle IDF004 sur le flux combiné

Le service C ouvre une nouvelle connexion source NTRIP avant d'envoyer le premier lot qui porte un
autre indice IDF004. Un changement de réglage qui conserve le même indice ne renouvelle pas la
connexion. Si la connexion échoue, l'ancien flux reste fermé et le service tente une nouvelle
publication au cycle suivant. La règle IDF004 figure dans le tableau 7 de la spécification.
[Spécification IGS SSR v1.00](https://files.igs.org/pub/data/format/igs_ssr_v1.pdf#page=26)

Le caster C met fin aux abonnements directs lorsque leur source ferme sa connexion. Les clients
directs doivent alors se reconnecter au même point de montage. Si le nouveau POST atteint le caster
avant qu'il ait traité la fermeture de l'ancien, le caster peut répondre HTTP 409. Selon le relais
ou le caster tiers, la fermeture de la source peut aussi laisser une connexion aval ouverte. La
séparation des transmissions est assurée sur la connexion source au caster C et sur ses
abonnements directs. Les relais tiers doivent appliquer leur propre séparation des transmissions.
