/* Appareils de rover (routes_rover_devices.c) : extracteurs Manager et Device. */
#ifndef MH_ROVER_DEVICES_H
#define MH_ROVER_DEVICES_H

#include "comptes.h"

/* rover_apps::Manager : compte du hub, ou application (`ra1`). */
typedef struct {
	bool app;
	mh_user user; /* compte (si !app) */
	char app_id[13];
	int64_t max_devices;
} mh_manager;

/* Manager::from_request_parts : 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_manager_auth(mh_ctx *c, mh_db *db, mh_manager *m);
void mh_manager_free(mh_manager *m);

/* rover_devices::Device */
typedef struct {
	char id[13];
	char user_hash[72];
	char scopes[256]; /* tableau text[] tel que rendu par PostgreSQL */
} mh_device;

/* device_from_parts : 1 et l'appareil, 0 sans en-tête Authorization, -1 et l'erreur écrite. */
NODISCARD int mh_device_auth(mh_ctx *c, mh_db *db, mh_device *d);
/* Device::require : vrai si la portée est dans le jeton, sinon 403 écrit. */
NODISCARD bool mh_device_require(mh_ctx *c, const mh_device *d, const char *scope);

#endif
