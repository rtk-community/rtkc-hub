/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Serveur hôte : constats sur le stockage, suggestions, sauvegarde (api/host.rs). Voir host.h.
 * Les valeurs JSON sont lues comme serde_json::Value : `v["a"]["b"]` rend Null sur une clé
 * absente ou un non-objet (ici nullptr), as_u64 n'accepte qu'un entier positif, as_f64 tout
 * nombre, as_bool un booléen ; réels écrits comme `{:.N}` de Rust (printf : même arrondi exact).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "chrono.h"
#include "host.h"

#include "mh_common.h"

static const json_t *at(const json_t *v, const char *k)
{
	return json_is_object(v) ? json_object_get(v, k) : nullptr;
}

static bool as_u64(const json_t *v, uint64_t *out)
{
	if (!json_is_integer(v) || json_integer_value(v) < 0)
		return false;
	*out = (uint64_t)json_integer_value(v);
	return true;
}

static bool as_f64(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static const char *as_str(const json_t *v)
{
	return json_is_string(v) ? json_string_value(v) : nullptr;
}

/* Texte d'une valeur JSON (octets nuls compris), ou `dflt` (unwrap_or). */
static void put_jstr(mh_buf *b, const json_t *v, const char *dflt)
{
	if (json_is_string(v))
		mh_buf_put(b, json_string_value(v), json_string_length(v));
	else
		mh_buf_puts(b, dflt);
}

static void push_n(json_t *a, const char *category, const char *level, const char *title, const char *detail,
		   size_t dl)
{
	json_t *o = category ? json_pack("{s:s, s:s, s:s, s:s%}", "category", category, "level", level, "title", title,
					 "detail", detail, dl)
			     : json_pack("{s:s, s:s, s:s%}", "level", level, "title", title, "detail", detail, dl);
	if (o)
		json_array_append_new(a, o);
}

static void push(json_t *a, const char *category, const char *level, const char *title, const char *detail)
{
	push_n(a, category, level, title, detail, strlen(detail));
}

static void push_buf(json_t *a, const char *category, const char *level, const char *title, mh_buf *m)
{
	if (!mh_buf_failed(m))
		push_n(a, category, level, title, m->data ? m->data : "", m->len);
	mh_buf_free(m);
}

json_t *mh_host_storage_findings(const json_t *storage)
{
	json_t *out = json_array();
	if (!out)
		return nullptr;
	if (!json_is_true(at(storage, "available"))) {
		push(out, "fill", "info", "Inventaire disque incomplet",
		     "La capacité et la santé des disques ne sont pas vérifiées.");
		return out;
	}
	const json_t *disks = at(storage, "disks");
	if (!json_is_array(disks) || json_array_size(disks) == 0 || json_array_size(disks) > 64) {
		push(out, "fill", "info", "Inventaire disque incomplet", "Liste des disques absente ou au-delà de la limite.");
		push(out, "smart", "info", "SMART inconnu", "Liste des disques incomplète.");
	}
	for (size_t i = 0; json_is_array(disks) && i < json_array_size(disks) && i < 64; i++) {
		const json_t *d = json_array_get(disks, i);
		const json_t *dv = at(d, "device");
		const char *device = json_is_string(dv) ? json_string_value(dv) : "disque";
		size_t devl = json_is_string(dv) ? json_string_length(dv) : strlen("disque");
		const json_t *sm = at(d, "smart");
		const char *smart = as_str(sm);
		size_t sl = json_is_string(sm) ? json_string_length(sm) : 0;
		if (smart && sl == 6 && !memcmp(smart, "failed", 6))
			push_n(out, "smart", "crit", "Défaut SMART", device, devl);
		else if (smart && sl == 7 && !memcmp(smart, "warning", 7))
			push_n(out, "smart", "warn", "Avertissement SMART", device, devl);
		else if (!smart || sl != 6 || memcmp(smart, "passed", 6) != 0)
			push_n(out, "smart", "info", "SMART inconnu", device, devl);
		const json_t *vols = at(d, "volumes");
		if (!json_is_array(vols) || json_array_size(vols) == 0 || json_array_size(vols) > 256)
			push_n(out, "fill", "info", "Capacité disque inconnue", device, devl);
		for (size_t k = 0; json_is_array(vols) && k < json_array_size(vols) && k < 256; k++) {
			const json_t *vol = json_array_get(vols, k);
			uint64_t total, free_;
			if (as_u64(at(vol, "total_bytes"), &total) && as_u64(at(vol, "free_bytes"), &free_) && total > 0 &&
			    free_ <= total) {
				double used = 100.0 * (double)(total - free_) / (double)total;
				if (used >= 90.0) {
					mh_buf m;
					mh_buf_init(&m, 0);
					mh_buf_put(&m, device, devl);
					mh_buf_putf(&m, " : %.1f %%", used);
					push_buf(out, "fill", used >= 95.0 ? "crit" : "warn", "Disque presque plein", &m);
				}
			} else {
				push_n(out, "fill", "info", "Capacité disque inconnue", device, devl);
			}
		}
	}
	const json_t *pl = at(storage, "placements");
	for (size_t i = 0; json_is_array(pl) && i < json_array_size(pl) && i < 256; i++) {
		const json_t *p = json_array_get(pl, i);
		if (json_is_true(at(p, "sd_with_ssd_available"))) {
			mh_buf d;
			mh_buf_init(&d, 0);
			put_jstr(&d, at(p, "data"), "données");
			mh_buf_puts(&d, " : un SSD est disponible");
			push_buf(out, "placement", "warn", "Données sur carte SD", &d);
		}
	}
	return out;
}

/* ------------------------------------------------------------------ dates */

static bool dig(const char *s, size_t i, int *v)
{
	if (s[i] < '0' || s[i] > '9')
		return false;
	*v = s[i] - '0';
	return true;
}

static bool two(const char *s, size_t i, int *v)
{
	int a, b;
	if (!dig(s, i, &a) || !dig(s, i + 1, &b))
		return false;
	*v = a * 10 + b;
	return true;
}

bool mh_rfc3339_strict(const char *s, size_t n, int64_t *secs, int32_t *nanos)
{
	int y1, y2, mo, d, h, mi, se;
	if (n < 19 || !two(s, 0, &y1) || !two(s, 2, &y2) || s[4] != '-' || !two(s, 5, &mo) || s[7] != '-' ||
	    !two(s, 8, &d) || (s[10] != 'T' && s[10] != 't' && s[10] != ' ') || !two(s, 11, &h) || s[13] != ':' ||
	    !two(s, 14, &mi) || s[16] != ':' || !two(s, 17, &se))
		return false;
	int y = y1 * 100 + y2;
	static const int ML[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	if (mo < 1 || mo > 12 || d < 1 || d > ML[mo - 1] + (mo == 2 && leap))
		return false;
	bool intercalaire = se == 60;
	if (intercalaire)
		se = 59;
	size_t i = 19;
	int64_t nano = 0;
	if (i < n && s[i] == '.') {
		i++;
		size_t k = 0;
		int64_t v = 0;
		while (i < n && k < 9 && s[i] >= '0' && s[i] <= '9') {
			v = v * 10 + (s[i] - '0');
			i++;
			k++;
		}
		if (k == 0)
			return false;
		static const int64_t SC[] = {0, 100000000, 10000000, 1000000, 100000, 10000, 1000, 100, 10, 1};
		nano = v * SC[k];
		while (i < n && s[i] >= '0' && s[i] <= '9')
			i++;
	}
	/* horodate (time) : une seconde intercalaire est lue 59,999999999, fraction ignorée. */
	if (intercalaire)
		nano = 999999999;
	if (h >= 24 || mi >= 60 || se >= 60 || nano >= 2000000000 || (nano >= 1000000000 && se != 59))
		return false;
	/* décalage : Z, z, ou signe (+, -, U+2212) HH:MM */
	int off = 0;
	if (i < n && (s[i] == 'Z' || s[i] == 'z')) {
		i++;
	} else {
		bool neg;
		if (i < n && s[i] == '+') {
			neg = false;
			i++;
		} else if (i < n && s[i] == '-') {
			neg = true;
			i++;
		} else if (i + 3 <= n && !memcmp(s + i, "\xe2\x88\x92", 3)) {
			neg = true;
			i += 3;
		} else {
			return false;
		}
		int oh, om;
		if (i + 2 > n || !two(s, i, &oh))
			return false;
		i += 2;
		if (i >= n || s[i] != ':')
			return false;
		i++;
		if (i + 2 > n || s[i] < '0' || s[i] > '5' || s[i + 1] < '0' || s[i + 1] > '9')
			return false;
		om = (s[i] - '0') * 10 + (s[i + 1] - '0');
		i += 2;
		off = oh * 3600 + om * 60;
		if (neg)
			off = -off;
	}
	if (i != n || off <= -86400 || off >= 86400)
		return false;
	*secs = mh_days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se - off;
	*nanos = (int32_t)nano;
	return true;
}

/* Durée chrono `now - at` normalisée (secondes, nanosecondes dans [0, 10⁹[), sans débordement. */
static void since(int64_t now_ns, int64_t as, int32_t an, int64_t *ds, int64_t *dn)
{
	int64_t ns_ = now_ns / 1000000000, nn = now_ns % 1000000000;
	if (nn < 0) {
		nn += 1000000000;
		ns_--;
	}
	*ds = ns_ - as;
	*dn = nn - an;
	while (*dn < 0) {
		*dn += 1000000000;
		(*ds)--;
	}
}

int64_t mh_since_secs(int64_t now_ns, int64_t as, int32_t an)
{
	int64_t ds, dn;
	since(now_ns, as, an, &ds, &dn);
	return ds;
}

int64_t mh_since_nanos(int64_t now_ns, int64_t as, int32_t an)
{
	int64_t ds, dn;
	since(now_ns, as, an, &ds, &dn);
	return dn;
}

/* format("%d/%m/%Y %H:%M UTC") */
static void dmy_hm(int64_t secs, char out[64])
{
	int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
	int64_t rem = secs - days * 86400, y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	char ys[32];
	if (y < 0)
		snprintf(ys, sizeof ys, "-%04" PRId64, -y);
	else if (y > 9999)
		snprintf(ys, sizeof ys, "+%" PRId64, y);
	else
		snprintf(ys, sizeof ys, "%04" PRId64, y);
	snprintf(out, 64, "%02" PRId64 "/%02" PRId64 "/%s %02" PRId64 ":%02" PRId64 " UTC", d, m, ys, rem / 3600,
		 rem % 3600 / 60);
}

/* backup_advice */
static void backup_advice(json_t *v, const json_t *b, int64_t now_ns)
{
	static const char T[] = "Sauvegarde chiffrée";
	if (!b || json_is_null(b))
		return;
	if (!json_is_true(at(b, "configured"))) {
		push(v, nullptr, "info", T,
		     "non configurée : déposer les clés publiques age du propriétaire dans data/backup/recipients.txt (copie locale et dépôt distant dans data/backup/backup.conf, docs/exploitation.md).");
		return;
	}
	const char *a = as_str(at(b, "at_utc"));
	int64_t as = 0;
	int32_t an = 0;
	bool has_at = a && mh_rfc3339_strict(a, strlen(a), &as, &an);
	mh_buf m;
	mh_buf_init(&m, 0);
	if (!json_is_true(at(b, "ok"))) {
		mh_buf_puts(&m, "dernière tentative en échec : ");
		put_jstr(&m, at(b, "error"), "?");
		mh_buf_puts(&m, " (journalctl -u rtkc-hub-backup).");
		push_buf(v, nullptr, "crit", T, &m);
	} else if (has_at && mh_since_secs(now_ns, as, an) >= 48 * 3600 &&
		   !(mh_since_secs(now_ns, as, an) == 48 * 3600 && mh_since_nanos(now_ns, as, an) == 0)) {
		/* now - at > Duration::hours(48), à la nanoseconde */
		char d[64];
		dmy_hm(as, d);
		mh_buf_putf(&m, "dernière sauvegarde le %s : vérifier systemctl status rtkc-hub-backup.timer.", d);
		push_buf(v, nullptr, "warn", T, &m);
	}
	mh_buf_free(&m);
}

/* Seuil de la copie hors machine : offsite_max_hours entier de 1 à 8 760 (un an), sinon le défaut. */
static int64_t hors_machine_heures(const json_t *b)
{
	const json_t *v = at(b, "offsite_max_hours");
	if (json_is_integer(v) && json_integer_value(v) >= 1 && json_integer_value(v) <= 8760)
		return (int64_t)json_integer_value(v);
	return MH_HORS_MACHINE_HEURES;
}

static const char BOUTON[] =
	"Dans Vigie, Système › Sauvegarde et restauration, cliquer « Sauvegarder sur mon ordinateur » (à refaire"
	" tous les 30 jours). ";
static const char RISQUE[] =
	" Un disque qui lâche, un vol ou un incendie emporterait le hub et ses sauvegardes en même temps"
	" (une clé USB branchée sur ce serveur ne compte pas : elle part avec lui). Que faire pour une copie"
	" automatique : ";
static const char REGLER[] =
	"régler une copie hors de ce serveur dans data/backup/backup.conf : BACKUP_REMOTE (dépôt rclone :"
	" stockage en ligne, autre serveur) ou BACKUP_DIR vers le disque d'une autre machine avec"
	" BACKUP_DIR_OFFSITE=1, puis lancer « sudo systemctl start rtkc-hub-backup » (docs/exploitation.md,"
	" « Sauvegarde chiffrée »).";

int mh_host_hors_machine(const json_t *inventory, int64_t now_ns, mh_buf *msg)
{
	if (!json_is_object(inventory) || !json_object_get(inventory, "backup"))
		return MH_HORS_MACHINE_INCONNU;
	const json_t *b = json_object_get(inventory, "backup");
	if (!json_is_object(b)) {
		mh_buf_puts(msg, BOUTON);
		mh_buf_puts(msg, "Les sauvegardes du hub n'existent que sur ce serveur : la sauvegarde chiffrée de la"
				 " nuit n'a jamais tourné (minuteur rtkc-hub-backup.timer absent ou jamais lancé).");
		mh_buf_puts(msg, RISQUE);
		mh_buf_puts(msg, "installer le minuteur (sudo ./deploy/update.sh), déposer la clé publique age du"
				 " propriétaire dans data/backup/recipients.txt, puis ");
		mh_buf_puts(msg, REGLER);
		return MH_HORS_MACHINE_ALERTE;
	}
	if (!json_is_true(at(b, "configured"))) {
		mh_buf_puts(msg, BOUTON);
		mh_buf_puts(msg, "Les sauvegardes du hub n'existent que sur ce serveur : la sauvegarde chiffrée n'est pas"
				 " configurée.");
		mh_buf_puts(msg, RISQUE);
		mh_buf_puts(msg, "déposer la clé publique age du propriétaire dans data/backup/recipients.txt, puis ");
		mh_buf_puts(msg, REGLER);
		return MH_HORS_MACHINE_ALERTE;
	}
	/* Dernière copie hors machine réussie : offsite_at_utc ; à défaut (script d'avant ce champ),
	 * la dernière sauvegarde si elle a réussi et a été envoyée au dépôt distant. */
	const char *a = as_str(at(b, "offsite_at_utc"));
	if (!a && json_is_true(at(b, "ok")) && json_is_true(at(b, "remote")))
		a = as_str(at(b, "at_utc"));
	int64_t as = 0;
	int32_t an = 0;
	bool date = a && mh_rfc3339_strict(a, strlen(a), &as, &an);
	bool reglee = json_is_true(at(b, "offsite_configured")) || json_is_true(at(b, "remote")) || date;
	if (!reglee) {
		mh_buf_puts(msg, BOUTON);
		mh_buf_puts(msg, "Les sauvegardes chiffrées du hub restent sur ce serveur : aucune copie hors machine"
				 " n'est réglée.");
		mh_buf_puts(msg, RISQUE);
		mh_buf_puts(msg, REGLER);
		return MH_HORS_MACHINE_ALERTE;
	}
	if (!date) {
		mh_buf_puts(msg, BOUTON);
		mh_buf_puts(msg, "Aucune copie hors machine des sauvegardes n'a encore réussi : elles n'existent que sur"
				 " ce serveur.");
		mh_buf_puts(msg, RISQUE);
		mh_buf_puts(msg, "lire « journalctl -u rtkc-hub-backup » (dépôt rclone joignable ? disque de l'autre"
				 " machine monté ?), corriger, puis lancer « sudo systemctl start rtkc-hub-backup ».");
		return MH_HORS_MACHINE_ALERTE;
	}
	int64_t h = hors_machine_heures(b);
	int64_t ds = mh_since_secs(now_ns, as, an);
	if (ds > h * 3600 || (ds == h * 3600 && mh_since_nanos(now_ns, as, an) > 0)) {
		char d[64];
		dmy_hm(as, d);
		mh_buf_puts(msg, BOUTON);
		mh_buf_putf(msg,
			    "La dernière copie hors machine des sauvegardes date du %s, il y a plus de %" PRId64
			    " h : depuis, elles n'existent que sur ce serveur.",
			    d, h);
		mh_buf_puts(msg, RISQUE);
		mh_buf_puts(msg, "lire « journalctl -u rtkc-hub-backup » (dépôt rclone joignable ? disque de l'autre"
				 " machine monté ?), corriger, puis lancer « sudo systemctl start rtkc-hub-backup ». Seuil"
				 " réglable : BACKUP_OFFSITE_MAX_HOURS dans data/backup/backup.conf.");
		return MH_HORS_MACHINE_ALERTE;
	}
	return MH_HORS_MACHINE_OK;
}

json_t *mh_host_suggest(const json_t *last, const json_t *state, bool avg_row, const double avg[5], const bool has[5],
			const json_t *db, int64_t retention, int64_t now_ns)
{
	json_t *v = json_array();
	if (!v)
		return nullptr;
	char d[1024];
	if (!last) {
		push(v, nullptr, "info", "Agent serveur absent",
		     "Aucun relevé : vérifier le service « host » (docker compose ps host) et HOST_AGENT_TOKEN dans .env.");
		return v;
	}
	json_t *sf = mh_host_storage_findings(at(at(last, "data"), "storage"));
	if (sf)
		json_array_extend(v, sf);
	json_decref(sf);
	/* unwrap_or_default : aucune ligne → tout à None */
	bool h[5];
	for (int k = 0; k < 5; k++)
		h[k] = avg_row && has[k];
	if (h[1] && avg[1] >= 75.0) {
		snprintf(d, sizeof d,
			 "température maximale %.0f °C sur 24 h : ajouter un ventilateur ou un dissipateur, dégager le boîtier (le Pi se bride à 80–85 °C).",
			 avg[1]);
		push(v, nullptr, "warn", "Refroidissement", d);
	}
	const json_t *up = at(state, "updates");
	if (json_is_true(at(up, "throttled")))
		push(v, nullptr, "crit", "Alimentation ou bridage",
		     "vcgencmd signale une sous-tension ou une limitation : utiliser l'alimentation officielle 27 W (Pi 5) et un câble court.");
	if (h[3] && avg[3] >= 30.0) {
		snprintf(d, sizeof d,
			 "swap utilisé jusqu'à %.0f %% : réduire shared_buffers de PostgreSQL ou le nombre de bases suivies en QC/PPP, ou passer à un Pi avec plus de mémoire.",
			 avg[3]);
		push(v, nullptr, "warn", "Mémoire vive", d);
	}
	if (h[0] && h[4] && avg[4] >= 85.0) {
		snprintf(d, sizeof d,
			 "charge à %.0f %% en moyenne, %.0f %% au 95ᵉ centile : limiter le PPP temps réel aux bases utiles (il coûte environ 3 %% de processeur par base à 1 Hz) ou réduire la cadence des flux.",
			 avg[0], avg[4]);
		push(v, nullptr, "warn", "Processeur", d);
	}
	double dk;
	if (as_f64(at(last, "disk_used_pct"), &dk) && dk >= 80.0) {
		snprintf(d, sizeof d,
			 "disque rempli à %.0f %% : réduire RETENTION_DAYS (actuellement %" PRId64
			 "), lancer le nettoyage Docker, purger les enregistrements RTCM de data/records.",
			 dk, retention);
		push(v, nullptr, "warn", "Disque", d);
	}
	uint64_t size;
	if (as_u64(at(db, "size_bytes"), &size) && size > (uint64_t)4 * 1024 * 1024 * 1024) {
		snprintf(d, sizeof d,
			 "%.1f Go : la rétention de %" PRId64
			 " jours pèse surtout sur stream_qc (les traces GGA des rovers sont effacées après ROVER_TRACK_HOURS heures) ; RETENTION_DAYS=14 divise l'espace par deux.",
			 (double)size / 1e9, retention);
		push(v, nullptr, "info", "Base de données", d);
	}
	if (h[2] && avg[2] < 40.0) {
		snprintf(d, sizeof d,
			 "mémoire utilisée à %.0f %% en moyenne : PostgreSQL peut recevoir shared_buffers=512MB (docker-compose.yml) pour accélérer les requêtes d'historique.",
			 avg[2]);
		push(v, nullptr, "info", "Marge mémoire", d);
	}
	const json_t *cs = at(at(last, "data"), "containers");
	for (size_t i = 0; json_is_array(cs) && i < json_array_size(cs); i++) {
		const json_t *c = json_array_get(cs, i);
		uint64_t r;
		if (!as_u64(at(c, "restarts"), &r))
			r = 0;
		if (r >= 3) {
			mh_buf m;
			mh_buf_init(&m, 0);
			put_jstr(&m, at(c, "name"), "?");
			mh_buf_putf(&m, " redémarré %" PRIu64 " fois : consulter docker compose logs ", r);
			put_jstr(&m, at(c, "service"), "");
			mh_buf_putc(&m, '.');
			push_buf(v, nullptr, "warn", "Conteneur instable", &m);
		}
	}
	backup_advice(v, at(at(state, "inventory"), "backup"), now_ns);
	uint64_t n;
	if (as_u64(at(up, "apt_count"), &n) && n > 0) {
		snprintf(d, sizeof d,
			 "%" PRIu64 " paquet%s à mettre à jour : bouton « Mettre à jour le système » (apt-get upgrade par l'hôte).",
			 n, n > 1 ? "s" : "");
		push(v, nullptr, "info", "Mises à jour système", d);
	}
	if (json_is_true(at(up, "reboot_required")))
		push(v, nullptr, "warn", "Redémarrage requis",
		     "Un noyau ou une bibliothèque système mis à jour attend un redémarrage (à faire hors des créneaux d'usage).");
	/* Un hôte qui lit les versions publiées : c'est la version qui s'annonce (routes_versions.c), pas
	 * chaque commit. Le retard sur la branche reste écrit dans Système › Mises à jour. Code local modifié
	 * (versions « divergentes ») : aucune version ne s'annonce, le conseil d'avant reste. */
	bool par_version = json_is_object(at(up, "hub_releases"));
	size_t k;
	const json_t *e;
	json_array_foreach(at(at(up, "hub_releases"), "items"), k, e) {
		const char *etat = json_string_value(at(e, "state"));
		par_version = par_version && !(etat && !strcmp(etat, "divergente"));
	}
	if (!par_version && as_u64(at(up, "hub_behind"), &n) && n > 0) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m, "%" PRIu64 " commit%s en retard sur la branche ", n, n > 1 ? "s" : "");
		put_jstr(&m, at(up, "hub_branch"), "");
		mh_buf_puts(&m, " : bouton « Mettre à jour le hub » (deploy/update.sh).");
		push_buf(v, nullptr, "info", "Mise à jour du hub", &m);
	}
	if (json_array_size(v) == 0)
		push(v, nullptr, "good", "Rien à signaler",
		     "Aucun dépassement détecté dans les mesures disponibles ; les données absentes ne sont pas validées.");
	return v;
}

/* Champs du relevé propres à l'agent du hub C (commit 1ae526d92, décision du 16/12/2026) :
 * data.clock, data.containers[].image_version, data.storage.disks[].transport. Règle du hub C : un
 * champ propre au C ne sort qu'avec un paramètre de requête, ici « detail=c » ; sans lui, la
 * réponse garde la forme de celle du hub Rust. Le paramètre est lu à la main (le Rust n'avait pas
 * d'extracteur Query sur cette route : aucune chaîne de requête n'y donne 400). */
bool mh_host_detail_c(const char *q, size_t n)
{
	if (!q)
		return false;
	size_t i = 0;
	while (i <= n) {
		size_t j = i;
		while (j < n && q[j] != '&')
			j++;
		if (j - i == 8 && memcmp(q + i, "detail=c", 8) == 0)
			return true;
		i = j + 1;
	}
	return false;
}

void mh_host_sans_detail_c(json_t *last)
{
	json_t *d = json_object_get(last, "data");
	if (!json_is_object(d))
		return;
	json_object_del(d, "clock");
	size_t i;
	json_t *x;
	json_array_foreach(json_object_get(d, "containers"), i, x)
		if (json_is_object(x))
			json_object_del(x, "image_version");
	json_array_foreach(json_object_get(json_object_get(d, "storage"), "disks"), i, x)
		if (json_is_object(x))
			json_object_del(x, "transport");
}

/* Les titres historiques restent inchangés. Seule la vue détaillée reçoit les codes. */
void mh_host_codes(json_t *suggestions)
{
	static const struct {
		const char *titre, *code;
	} table[] = {
		{"Agent serveur absent", "agent_absent"},
		{"Refroidissement", "refroidissement"},
		{"Alimentation ou bridage", "bridage"},
		{"Mémoire vive", "memoire_vive"},
		{"Processeur", "processeur"},
		{"Disque", "disque"},
		{"Base de données", "base_donnees"},
		{"Marge mémoire", "marge_memoire"},
		{"Conteneur instable", "service_instable"},
		{"Sauvegarde chiffrée", "sauvegarde"},
		{"Mises à jour système", "maj_systeme"},
		{"Redémarrage requis", "redemarrage"},
		{"Mise à jour du hub", "maj_hub"},
		{"Rien à signaler", "rien"},
		{"Disque presque plein", "stockage_plein"},
		{"Inventaire disque incomplet", "stockage_inventaire"},
		{"Capacité disque inconnue", "stockage_inventaire"},
		{"Défaut SMART", "stockage_smart"},
		{"Avertissement SMART", "stockage_smart"},
		{"SMART inconnu", "stockage_smart"},
		{"Données sur carte SD", "stockage_place"},
	};
	size_t i;
	json_t *s;
	json_array_foreach(suggestions, i, s) {
		const char *titre = json_string_value(json_object_get(s, "title"));
		if (!titre)
			continue;
		for (size_t j = 0; j < sizeof table / sizeof table[0]; j++)
			if (strcmp(titre, table[j].titre) == 0) {
				json_object_set_new(s, "code", json_string(table[j].code));
				break;
			}
	}
}
