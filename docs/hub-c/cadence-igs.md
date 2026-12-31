# Cadence annoncée du flux SSR combiné

Le Hub indique dans la table des sources la période nominale configurée lorsque le programmateur et
le champ IDF004 peuvent représenter la même valeur. Un réglage de 5 s donne `4076(5)` et un réglage
de 10 s donne `4076(10)`. Si aucun intervalle IDF004 ne correspond exactement au réglage, par exemple
3 s ou 2,5 s, le Hub indique `4076` sans période. Le programmateur est exécuté une fois par seconde en
conditions normales et le codec choisit l'intervalle IDF004 le plus proche. Un arrondi dans la table des
sources confondrait la période programmée et la valeur portée par les messages.

La génération de la table des sources et la relecture du réglage par `mh-ssr` sont indépendantes.
Après une modification à chaud, le service relit sa configuration à son prochain contrôle, prévu
toutes les 10 s, et conserve l'échéance déjà programmée. La période nominale annoncée peut donc
précéder les premières trames du nouveau réglage. Elle ne mesure pas leur fréquence de réception.
Quand le nouveau réglage change l'indice IDF004, le service ouvre une nouvelle transmission avant
le premier lot concerné, comme le décrit [Changement de l'intervalle](transmission-igs.md).

Références [spécification IGS SSR v1.00, tableau 7 et IDF004](https://files.igs.org/pub/data/format/igs_ssr_v1.pdf#page=26)
et [recommandations des diffuseurs IGS, champ STR format-details](https://files.igs.org/pub/resource/guidelines/Guidelines_for_IGS_Real_Time_Broadcasters_and_Stations.pdf#page=16).
