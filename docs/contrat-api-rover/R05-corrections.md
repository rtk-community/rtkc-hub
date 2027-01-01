# R5. Corrections NTRIP et passerelle WebSocket

**Objet.** Les corrections restent du NTRIP standard. Ce document dit comment un rover l'utilise au
mieux sur ce réseau, et ajoute une passerelle pour les environnements qui n'ont pas de socket TCP
(navigateurs).

## NTRIP

| Point | Règle |
| --- | --- |
| Version | NTRIP v2 conseillé (`Ntrip-Version: Ntrip/2.0`) ; v1 accepté |
| Point de montage | `NEAR` (base la plus proche, suit le rover), `VBS` (base virtuelle), ou une base nommée |
| GGA | Obligatoire pour `NEAR` et `VBS`. Envoyer la position mesurée et récente à la connexion puis environ toutes les 10 s, au plus une fois par seconde (R11). |
| Champs de position | Respecter l’ordre et la somme de contrôle NMEA. Laisser vides les champs facultatifs que le récepteur ne fournit pas. Renseigner l’âge différentiel et le numéro de référence lorsqu’ils sont observés. |
| Hauteur de la GGA | Transmettre l’altitude MSL et la séparation du géoïde en mètres dans leurs champs respectifs. La hauteur ellipsoïdale se reconstitue par addition quand les deux valeurs sont connues. Une séparation inconnue reste vide. |
| User-Agent | `NTRIP <application>/<version>` : sert au classement des sessions (logiciel de drone, agricole…) et au diagnostic |
| Identifiants | anonyme, ou ceux de l'appareil (R2) |
| Bascule de base | sous `NEAR`, le caster peut changer de base (hystérésis 500 m) : le rover voit une nouvelle 1005/1006 ; c'est normal et annoncé par événement (R7) |

Le choix du caster et de son port est indépendant de l’adresse HTTPS de l’API du Hub. Les compteurs
d’émission vus sur l’appareil décrivent son client NTRIP. Consultez [R6](R06-session.md) pour vérifier
ce que le Hub a effectivement reçu sur une session rattachée.

## Passerelle WebSocket

Pour les applications web (PWA) et les environnements sans TCP brut :

- `wss://<nom>/api/v1/rover/ntrip/{mountpoint}` — sous-protocole `ntrip.v2.rtkc`.
- Les navigateurs ne savent pas poser `Authorization` sur un WebSocket : l'application obtient
  d'abord un **ticket** à usage unique, valable 30 s : `POST /api/v1/rover/ws-ticket` (jeton
  d'appareil, ou sans jeton pour l'accès public), puis l'ouvre avec `?ticket=<ticket>`. Le ticket
  n'est pas un secret durable : il est consommé à l'ouverture.
- Messages **binaires** du hub vers le rover : RTCM 3 tel que servi par le caster, trames entières.
- Messages **texte** du rover vers le hub : phrases GGA (`$..GGA,…*hh`) ; toute autre donnée ferme
  la connexion (`1008 policy violation`).
- Messages **texte** du hub vers le rover (ajouté le 4/11, sessions d'appareil seulement) :
  `{"event": {…}}`, un événement R7 par message (même forme que `GET /rover/events`), poussé
  dans les 5 s pour ce qui survient pendant la session ; l'historique n'est pas rejoué. Un
  constat, jamais un ordre ; une application peut l'ignorer. Le flux RTCM reste binaire et intact.
- La passerelle est un client NTRIP du caster comme un autre (user-agent
  `NTRIP RtkcHub-ws/<version>`, GGA relayée telle quelle) : le caster ne change pas.
- Fermeture propre avec un code et une raison JSON (`{"code":"mountpoint_unknown",…}`).

## Ce que le hub ne fait pas

- Il ne modifie pas les RTCM d'une base réelle (pas de réécriture, pas d'injection).
- Il ne pousse rien vers le récepteur d'un rover en dehors du flux demandé.

## Côté hub

Le service NTRIP utilise le port 2101. Le frontal peut servir NTRIP sur TLS sur 443 après
configuration. La passerelle WebSocket (`c/rtkc-hub/src/routes_rover_ws.c`) utilise des tickets à
usage unique de 30 s (10 000 en attente au plus),
200 sessions simultanées au plus, messages de 4 Kio au plus. Pour `NEAR` et `VBS`, la passerelle
attend la première GGA du rover (10 s) avant de se relier au caster, puis relaie au plus une GGA par
seconde. Une trame RTCM 3 entière (CRC vérifié) par message binaire. Codes de fermeture : `1008`
(`gga_required`, `invalid_message`), `1011` (`caster_unavailable`, `caster_silent`,
`caster_closed`, `caster_refused`), `4404` (`mountpoint_unknown`), `4401` (`unauthorized`).
Vérifiée dans `scripts/e2e.sh` (`scripts/rover-ws-check.py`, base nommée et `NEAR` avec GGA,
ticket refusé à la seconde utilisation).

**Ajouté le 4/11** : événements R7 poussés en trames texte dans la passerelle pour les sessions
d'appareil (vérifié dans `scripts/rover-ws-check.py` : base servie rétrogradée par un opérateur →
`base_degraded` reçu dans la liaison, sans position du rover).

**Limites (hub en C)** : 256 Kio au plus en attente d'envoi par session, réponses aux PING et
événements compris. Un client qui ne lit pas est déconnecté sans trame de fermeture dès que cette
limite serait dépassée, ou après 30 s sans que rien ne parte vers lui. Un client qui lit à quelques
ko/s un flux plus rapide que lui peut l'être aussi. Dans les deux cas, il se reconnecte avec un nouveau
ticket. Les 30 s ne partent qu'une fois pleins les tampons réseau du système : sur un flux à très
faible débit, la coupure peut venir bien plus tard.
