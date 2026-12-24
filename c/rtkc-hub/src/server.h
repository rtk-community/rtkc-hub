/*
 * Serveur HTTP/1.1 et HTTPS du hub C : un fil réseau (boucle libevent, TLS par OpenSSL) et un
 * groupe de fils de travail qui exécutent les routes en code séquentiel (architecture.md, §2).
 */
#ifndef MH_SERVER_H
#define MH_SERVER_H

#include "compat.h"
#include "app.h"

/* Lance l'écoute (HUB_BIND, et HUB_TLS_BIND si présent) et tourne jusqu'à SIGTERM ou SIGINT ;
 * arrêt propre : plus de nouvelle connexion, requêtes en cours terminées, puis sortie.
 * Rend 0 après un arrêt propre, -1 si l'écoute n'a pas pu démarrer. */
/* `arret_demande` (ou nullptr) : appelée une fois, dans le fil réseau, au premier SIGTERM ou SIGINT. */
NODISCARD int mh_server_run(mh_app *app, void (*arret_demande)(void));

#endif
