/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "vbs_runtime.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool digest(const char *data, size_t n, char out[65])
{
	unsigned char bytes[EVP_MAX_MD_SIZE];
	unsigned int len = 0;
	if (!data || EVP_Digest(data, n, bytes, &len, EVP_sha256(), nullptr) != 1 || len != 32)
		return false;
	for (size_t i = 0; i < len; i++)
		snprintf(out + 2 * i, 3, "%02x", (unsigned)bytes[i]);
	return true;
}

/* Deux empreintes hexadécimales, dans l'ordre cache puis coordonnées, sans séparateur. */
int mh_vbs_manifest(const char *cache, size_t nc, const char *coords, size_t nx, char out[512])
{
	char pair[129], id[65];
	if (!digest(cache, nc, pair) || !digest(coords, nx, pair + 64) || !digest(pair, 128, id))
		return -1;
	return snprintf(out, 512, "{\"schema_version\":1,\"generation\":\"%s\","
			"\"cache_sha256\":\"%.64s\",\"coordinates_sha256\":\"%s\"}\n", id, pair, pair + 64);
}

static json_t *read_state(const char *path, bool *missing)
{
	char data[16385];
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) {
		*missing = errno == ENOENT;
		return nullptr;
	}
	size_t used = 0;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size < (off_t)sizeof data) {
		while (used < sizeof data) {
			ssize_t k = read(fd, data + used, sizeof data - used);
			if (k < 0 && errno == EINTR)
				continue;
			if (k < 0)
				used = 0;
			if (k <= 0)
				break;
			used += (size_t)k;
		}
	}
	close(fd);
	return used && used < sizeof data ? json_loadb(data, used, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
}

static const char *hex_id(json_t *v)
{
	const char *s = json_string_value(v);
	return s && json_string_length(v) == 64 && strspn(s, "0123456789abcdef") == 64 ? s : nullptr;
}

static bool counts(json_t *obj, const char *const keys[3], int out[3])
{
	for (int i = 0; i < 3; i++) {
		json_t *v = json_object_get(obj, keys[i]);
		if (!json_is_integer(v) || json_integer_value(v) < 0 || json_integer_value(v) > 1000000)
			return false;
		out[i] = (int)json_integer_value(v);
	}
	return true;
}

static json_t *summary(const char *const keys[3], const int a[3])
{
	return json_pack("{s:i,s:i,s:i}", keys[0], a[0], keys[1], a[1], keys[2], a[2]);
}

/* Capacité annoncée par le moteur : vrai ou faux tel quel, null si le moteur ne la donne pas. */
static json_t *capability(json_t *cap, const char *key)
{
	json_t *v = json_object_get(cap, key);
	return json_is_boolean(v) ? json_boolean(json_is_true(v)) : json_null();
}

static json_t *state_only(const char *state)
{
	return json_pack("{s:s,s:s}", "state", state, "position_quality", "unverified");
}

json_t *mh_vbs_runtime(bool enabled, bool executable, const char *bin, const char *dir, double now)
{
	if (!enabled)
		return state_only("disabled");
	if (!executable || !bin)
		return state_only("missing_binary");
	char path[4200];
	const char *slash = strrchr(bin, '/');
	if ((size_t)snprintf(path, sizeof path, "%.*s/runtime.json", slash ? (int)(slash - bin) : 1,
			     slash ? bin : ".") >= sizeof path)
		return state_only("invalid");
	bool missing = false;
	json_t *r = read_state(path, &missing);
	if (!r)
		return state_only(missing ? "unknown" : "invalid");

	static const char *const resources[] = {"clients", "tiles", "feeds"};
	static const char *const modes[] = {"synthesizing", "passthrough", "degraded"};
	int lim[3], used[3], tiles[3], clients[3];
	const char *id = hex_id(json_object_get(r, "reference_generation"));
	double age = now - json_number_value(json_object_get(r, "generated_at"));
	double budget = json_number_value(json_object_get(r, "max_observation_age_s"));
	json_t *rejects = json_object_get(r, "rejected_stale_epochs");
	json_t *hull = json_object_get(r, "inside_hull_required");
	json_t *cap = json_object_get(r, "capabilities");
	json_t *result = nullptr, *manifest = nullptr;
	const char *state = "invalid";
	if (!id || json_integer_value(json_object_get(r, "schema_version")) != 1 ||
	    !json_is_number(json_object_get(r, "generated_at")) || !isfinite(age) || age < -1 ||
	    !isfinite(budget) || budget < 1 || budget > 30 || !json_is_boolean(hull) ||
	    !json_is_integer(rejects) || json_integer_value(rejects) < 0 || (cap && !json_is_object(cap)) ||
	    !counts(json_object_get(r, "limits"), resources, lim) || !counts(json_object_get(r, "usage"), resources, used) ||
	    !counts(json_object_get(r, "modes"), modes, tiles) || !counts(json_object_get(r, "clients_by_mode"), modes, clients))
		goto done;
	for (int i = 0; i < 3; i++)
		if (!lim[i] || used[i] > lim[i] || (clients[i] && !tiles[i]))
			goto done;
	if (tiles[0] + tiles[1] + tiles[2] != used[1] || clients[0] + clients[1] + clients[2] > used[0])
		goto done;
	if (age > 8) {
		state = "stale";
		goto done;
	}
	if (!dir || (size_t)snprintf(path, sizeof path, "%s/reference-manifest.json", dir) >= sizeof path)
		goto done;
	manifest = read_state(path, &missing);
	const char *requested = hex_id(json_object_get(manifest, "generation"));
	if (!missing && (!requested || json_integer_value(json_object_get(manifest, "schema_version")) != 1))
		goto done;
	if (!requested || strcmp(id, requested))
		state = "configuration_pending";
	else if (clients[2] || tiles[2])
		state = "degraded";
	else if (tiles[0] && tiles[1])
		state = "mixed";
	else if (tiles[1])
		state = "passthrough";
	else if (tiles[0])
		state = "synthesizing";
	else
		state = "ready";
	/* Reconstruire tous les objets. Aucune clé libre ni position dans la réponse. */
	result = json_pack("{s:s,s:s,s:f,s:s,s:s?,s:o,s:o,s:o,s:o,s:f,s:O,s:O,s:{s:o,s:o,s:o}}",
			   "state", state, "position_quality", "unverified", "age_s", fmax(0, age),
			   "reference_generation", id, "requested_generation", requested,
			   "limits", summary(resources, lim), "usage", summary(resources, used),
			   "modes", summary(modes, tiles), "clients_by_mode", summary(modes, clients),
			   "max_observation_age_s", budget, "rejected_stale_epochs", rejects, "inside_hull_required", hull,
			   "capabilities", "zones", capability(cap, "zones"), "live_gnss_age",
			   capability(cap, "live_gnss_age"), "reference_reload", capability(cap, "reference_reload"));
	if (result && json_is_object(json_object_get(r, "metrics"))) {
		static const char *const keys[] = {
			"links", "pending_bytes", "warming_tiles", "rejected_clients", "rejected_tiles",
			"rejected_feeds", "slow_closed", "rejected_order", "rebuilds", "alternate_groups",
			"ewl_attempts", "ewl_fixed", "ewl_ratio_fail", "wl_attempts", "wl_fixed", "wl_ratio_fail",
			"nl_attempts", "nl_fixed", "nl_ratio_fail",
			"gps_three_bands", "gps_incomplete", "max_loop_ms", "max_session_ms", "input_age_s",
			"arrival_gap_s", "alignment_wait_s", "output_age_s", "workers", "healthy_workers", "failovers"
		};
		json_t *metrics = json_object();
		for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
			json_t *v = json_object_get(json_object_get(r, "metrics"), keys[i]);
			if (json_is_number(v) && json_number_value(v) >= 0 && json_number_value(v) < 1e15)
				json_object_set(metrics, keys[i], v);
		}
		if (json_integer_value(json_object_get(metrics, "workers")) >
		    json_integer_value(json_object_get(metrics, "healthy_workers")))
			json_object_set_new(result, "state", json_string("degraded"));
		json_object_set_new(result, "metrics", metrics);
	}
	const char *nl = json_string_value(json_object_get(r, "narrow_lane"));
	if (result && nl && !strcmp(nl, "blocked_by_default_floor"))
		json_object_set_new(result, "narrow_lane", json_string(nl));
done:
	json_decref(r);
	json_decref(manifest);
	return result ? result : state_only(state);
}

/* moteur-etat.json, dans le dossier du chemin `bin` ; nullptr s'il manque (*missing) ou ne se lit pas. */
static json_t *read_engine(const char *bin, bool *missing)
{
	char path[4200];
	const char *slash = strrchr(bin, '/');
	if ((size_t)snprintf(path, sizeof path, "%.*s/moteur-etat.json", slash ? (int)(slash - bin) : 1,
			     slash ? bin : ".") >= sizeof path)
		return nullptr;
	return read_state(path, missing);
}

/* Entier de 0 à 10^12 ; -1 sinon. */
static json_int_t natural(json_t *doc, const char *key)
{
	json_t *v = json_object_get(doc, key);
	json_int_t n = json_is_integer(v) ? json_integer_value(v) : -1;
	return n >= 0 && n <= 1000000000000 ? n : -1;
}

/* Texte fait seulement des caractères `allowed`, non vide et borné ; nullptr sinon. */
static const char *plain(json_t *doc, const char *key, const char *allowed)
{
	json_t *v = json_object_get(doc, key);
	const char *s = json_string_value(v);
	size_t n = s ? json_string_length(v) : 0;
	return n && n <= 100 && strspn(s, allowed) == n ? s : nullptr;
}

static bool one_of(const char *s, const char *const *list)
{
	for (; s && *list; list++)
		if (!strcmp(s, *list))
			return true;
	return false;
}

json_t *mh_vbs_engine(bool executable, const char *bin, double now)
{
	static const char *const orders[] = {"repos", "indisponible", "attente", "demande", "arret", nullptr};
	static const char *const states[] = {"stopped", "waiting", "starting", "running", "failed", nullptr};
	static const char *const causes[] = {"port_busy", "no_ipv6", "cannot_listen", "coordinates_refused",
					     "cache_refused", "frozen", "killed", "crashed", "exited", nullptr};
	if (!executable || !bin)
		return json_pack("{s:s}", "state", "absent");
	bool missing = false;
	json_t *r = read_engine(bin, &missing), *out = nullptr;
	if (!r)
		return json_pack("{s:s}", "state", missing ? "unknown" : "invalid");
	const char *order = json_string_value(json_object_get(r, "order"));
	const char *engine = json_string_value(json_object_get(r, "engine"));
	const char *cause = json_string_value(json_object_get(r, "cause"));
	json_int_t at = natural(r, "at"), since = natural(r, "started_at"), falls = natural(r, "falls");
	double age = now - (double)at;
	if (natural(r, "schema_version") != 1 || at < 0 || since < 0 || falls < 0 || !isfinite(age) || age < -1 ||
	    !one_of(order, orders) || !one_of(engine, states)) {
		json_decref(r);
		return json_pack("{s:s}", "state", "invalid");
	}
	const char *state = engine;
	if (age > MH_VBS_LANCEUR_S || !strcmp(order, "arret"))
		state = "silent";
	else if (!strcmp(engine, "stopped"))
		state = "off";
	else if (!strcmp(engine, "starting") && falls > 0)
		state = "failed";
	/* Objet reconstruit : aucune clé libre dans la réponse. */
	json_int_t code = natural(r, "exit_code");
	static const char hex[] = "0123456789abcdef";
	out = json_pack("{s:s,s:f,s:o,s:I,s:o,s:s?,s:s?,s:s?}", "state", state, "age_s", fmax(0, age), "started_at",
			since ? json_integer(since) : json_null(), "falls", falls, "exit_code",
			code >= 0 && code <= 255 ? json_integer(code) : json_null(), "cause",
			one_of(cause, causes) ? cause : nullptr, "version", plain(r, "version", hex), "mrtklib",
			plain(r, "mrtklib", hex));
	json_decref(r);
	return out;
}

void mh_vbs_engine_mark(const char *bin, char out[256])
{
	out[0] = 0;
	bool missing = false;
	json_t *r = bin ? read_engine(bin, &missing) : nullptr;
	json_int_t since = natural(r, "launched_at");
	const char *address = plain(r, "address", "0123456789abcdef.: ");
	if (since > 0)
		snprintf(out, 256, "# Conteneur du moteur : %s, lancé à %" JSON_INTEGER_FORMAT
			 ". Cette ligne change avec lui : le caster relit alors son adresse.",
			 address ? address : "adresse inconnue", since);
	json_decref(r);
}
