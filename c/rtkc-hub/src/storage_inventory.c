/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Inventaire du stockage de l'hôte (crates/storage_inventory.rs) : voir storage_inventory.h. */
/* posix_spawn_file_actions_addclosefrom_np (glibc ≥ 2.34) : P-11. */
#define _DEFAULT_SOURCE 1
#include "storage_inventory.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <openssl/evp.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "hostfs.h"
#include "http.h"
#include "json.h"
#include "text.h"

#include "mh_common.h"

extern char **environ;

/* read(path) : read_to_string(…).unwrap_or_default().trim() ; alloué (jamais nul sauf mémoire). */
static char *rread(const char *dir, const char *f)
{
	char *p = mh_hf_join(dir, f);
	size_t n = 0;
	char *s = p ? mh_hf_read(p, &n) : nullptr;
	free(p);
	if (!s)
		return strdup("");
	mh_sl t = mh_hf_trim((mh_sl){s, n});
	char *r = strndup(t.p, t.n);
	free(s);
	return r;
}

static json_t *jget(const json_t *o, const char *k)
{
	json_t *v = json_is_object(o) ? json_object_get(o, k) : nullptr;
	return v ? v : json_null();
}

static bool jstr_is(const json_t *v, const char *s)
{
	return json_is_string(v) && json_string_length(v) == strlen(s) && !memcmp(json_string_value(v), s, strlen(s));
}

const char *mh_storage_kind(const char *sys)
{
	char *t = rread(sys, "device/type");
	const char *k = nullptr;
	if (t && !strcmp(t, "SD"))
		k = "SD";
	else if (t && !strcmp(t, "MMC"))
		k = "eMMC";
	free(t);
	if (k)
		return k;
	char *rot = rread(sys, "queue/rotational");
	k = "unknown"; /* un média USB qui ne tourne pas n'est pas forcément un SSD */
	if (rot && !strcmp(rot, "1")) {
		k = "HDD";
	} else if (rot && !strcmp(rot, "0")) {
		char *model = rread(sys, "device/model");
		/* Path::file_name : dernier composant */
		char *norm = mh_hf_norm(sys, nullptr);
		const char *name = norm ? strrchr(norm, '/') : nullptr;
		name = name ? name + 1 : norm;
		bool dotdot = name && !strcmp(name, "..");
		if ((model && strstr(model, "SSD")) || (name && !dotdot && !strncmp(name, "nvme", 4)))
			k = "SSD";
		free(model);
		free(norm);
	}
	free(rot);
	return k;
}

/* Propre au hub C (décision du 16/12) : par quel bus le disque est branché. Le chemin réel
 * de /sys/block/<nom> (lien vers /sys/devices/...) passe par un nœud « usbN » pour un disque
 * USB ; sinon « nvme » ou « mmc » d'après le nom, « unknown » pour le reste. Aucune écriture. */
const char *mh_storage_transport(const char *sys)
{
	char *real = realpath(sys, nullptr);
	const char *t = "unknown";
	if (real) {
		const char *c = real;
		while ((c = strstr(c, "/usb")) != nullptr) {
			c += 4;
			if (*c >= '0' && *c <= '9') {
				t = "usb";
				break;
			}
		}
	}
	if (!strcmp(t, "unknown")) {
		const char *base = real ? strrchr(real, '/') : strrchr(sys, '/');
		base = base ? base + 1 : sys;
		if (!strncmp(base, "nvme", 4))
			t = "nvme";
		else if (!strncmp(base, "mmcblk", 6))
			t = "mmc";
	}
	free(real);
	return t;
}

/* Remplacements successifs de \040, \011, \012 puis \134 (str::replace). */
static char *replace(const char *s, const char *from, char to)
{
	size_t n = strlen(s), fl = strlen(from);
	char *r = malloc(n + 1);
	if (!r)
		return nullptr;
	size_t o = 0;
	for (size_t i = 0; i < n;) {
		if (i + fl <= n && !memcmp(s + i, from, fl)) {
			r[o++] = to;
			i += fl;
		} else {
			r[o++] = s[i++];
		}
	}
	r[o] = 0;
	return r;
}

char *mh_storage_unescape(const char *s)
{
	static const struct {
		const char *f;
		char t;
	} rep[4] = {{"\\040", ' '}, {"\\011", '\t'}, {"\\012", '\n'}, {"\\134", '\\'}};
	char *cur = strdup(s);
	for (size_t i = 0; cur && i < 4; i++) {
		char *nx = replace(cur, rep[i].f, rep[i].t);
		free(cur);
		cur = nx;
	}
	return cur;
}

const char *mh_storage_smart_health(const char *bytes, size_t n, int code)
{
	json_t *v = mh_utf8_valid(bytes, n) ? mh_json_parse_serde(bytes, n) : nullptr;
	if (!v)
		return "unknown";
	const char *r;
	if (code < 0 || (code & 7) != 0) {
		r = "unknown";
	} else {
		json_t *p = jget(jget(v, "smart_status"), "passed");
		if (json_is_false(p))
			r = "failed";
		else if (json_is_true(p))
			r = (code & 248) ? "warning" : "passed";
		else
			r = "unknown";
	}
	json_decref(v);
	return r;
}

/* capacity : statvfs, produits vérifiés (checked_mul). */
static bool capacity(const char *path, uint64_t *total, uint64_t *free_b)
{
	struct statvfs s;
	if (statvfs(path, &s) != 0)
		return false;
	return !ckd_mul(total, (uint64_t)s.f_blocks, (uint64_t)s.f_frsize) &&
	       !ckd_mul(free_b, (uint64_t)s.f_bavail, (uint64_t)s.f_frsize);
}

static bool is_file(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static json_t *jint_opt(bool has, uint64_t v)
{
	return has && v <= (uint64_t)INT64_MAX ? json_integer((json_int_t)v) : json_null();
}

static json_t *jreal(double v)
{
	return isfinite(v) ? json_real(v) : json_null();
}

typedef struct {
	char *dev;
	size_t disk;
} part;

typedef struct {
	char *mount;
	size_t disk;
} mnt;

json_t *mh_storage_collect(const char *sys, const char *mounts, const char *root, const mh_storage_place *imp,
			   size_t nimp)
{
	char *bd = mh_hf_join(sys, "block");
	DIR *d = bd ? opendir(bd) : nullptr;
	if (!d) {
		free(bd);
		return json_pack("{s:b, s:[], s:[], s:s}", "available", false, "disks", "placements", "reason",
				 "inventory_unavailable");
	}
	json_t *disks = json_array();
	part *parts = nullptr;
	size_t nparts = 0, cparts = 0;
	size_t ndisks = 0;
	size_t seen = 0;
	struct dirent *e;
	while (seen < 256 && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		seen++;
		const char *name = e->d_name;
		if (!strncmp(name, "loop", 4) || !strncmp(name, "ram", 3) || !strncmp(name, "zram", 4))
			continue;
		mh_buf lossy;
		mh_buf_init(&lossy, 0);
		mh_utf8_lossy(name, strlen(name), &lossy);
		char *p = mh_hf_join(bd, name);
		if (!p || mh_buf_failed(&lossy)) {
			free(p);
			mh_buf_free(&lossy);
			continue;
		}
		char *sz = rread(p, "size");
		uint64_t sv = 0, bytes = 0;
		bool has_size = sz && mh_hf_u64((mh_sl){sz, strlen(sz)}, &sv) && !ckd_mul(&bytes, sv, (uint64_t)512);
		free(sz);
		const char *typ = mh_storage_kind(p);
		char *dev = rread(p, "dev");
		char *diskseq = rread(p, "diskseq");
#define PUSH_PART(DEV)                                                                    \
	do {                                                                              \
		if (nparts == cparts) {                                                   \
			size_t nc = cparts ? cparts * 2 : 16;                             \
			part *np = realloc(parts, nc * sizeof *parts);                    \
			if (!np)                                                          \
				break;                                                    \
			parts = np;                                                       \
			cparts = nc;                                                      \
		}                                                                         \
		parts[nparts++] = (part){(DEV), ndisks};                                  \
	} while (0)
		PUSH_PART(strdup(dev ? dev : ""));
		DIR *cd = opendir(p);
		if (cd) {
			struct dirent *ce;
			size_t cs = 0;
			while (cs < 256 && (ce = readdir(cd))) {
				if (!strcmp(ce->d_name, ".") || !strcmp(ce->d_name, ".."))
					continue;
				cs++;
				char *cp = mh_hf_join(p, ce->d_name);
				char *pp = cp ? mh_hf_join(cp, "partition") : nullptr;
				if (pp && is_file(pp))
					PUSH_PART(rread(cp, "dev"));
				free(pp);
				free(cp);
			}
			if (closedir(cd) != 0) {
				/* rien : read_dir a déjà rendu ses entrées */
			}
		}
		mh_buf devname;
		mh_buf_init(&devname, 0);
		mh_buf_puts(&devname, "/dev/");
		mh_buf_put(&devname, lossy.data, lossy.len);
		json_t *o = json_pack("{s:s%, s:s, s:o, s:s, s:s, s:s, s:s, s:[], s:s}", "device",
				      devname.data ? devname.data : "", devname.len, "kind", typ, "size_bytes",
				      jint_opt(has_size, bytes), "dev_major_minor", dev ? dev : "", "diskseq",
				      diskseq ? diskseq : "", "smart", "unknown", "smart_reason", "not_collected", "volumes",
				      "transport", mh_storage_transport(p));
		if (o) {
			json_array_append_new(disks, o);
			ndisks++;
		}
		mh_buf_free(&devname);
		mh_buf_free(&lossy);
		free(dev);
		free(diskseq);
		free(p);
	}
	if (closedir(d) != 0) {
		/* rien */
	}
	free(bd);
	/* volumes (mountinfo) */
	mnt *mounted = nullptr;
	size_t nm = 0;
	size_t tl = 0;
	char *text = mh_hf_read(mounts, &tl);
	mh_sl trimmed = text ? mh_hf_trim((mh_sl){text, tl}) : (mh_sl){"", 0};
	mh_sl rest = trimmed, line;
	size_t nl = 0;
	while (nl < 8192 && mh_hf_line(&rest, &line)) {
		nl++;
		mh_sl f[8];
		size_t nf = mh_hf_words(line, f, 8);
		if (nf < 7)
			continue;
		size_t idx = SIZE_MAX;
		for (size_t i = 0; i < nparts; i++)
			if (parts[i].dev && strlen(parts[i].dev) == f[2].n && !memcmp(parts[i].dev, f[2].p, f[2].n)) {
				idx = parts[i].disk;
				break;
			}
		if (idx == SIZE_MAX)
			continue;
		char *raw = strndup(f[4].p, f[4].n);
		char *mount = raw ? mh_storage_unescape(raw) : nullptr;
		free(raw);
		if (!mount)
			continue;
		const char *rel = mount;
		while (*rel == '/')
			rel++;
		char *local = mh_hf_join(root, rel);
		uint64_t total = 0, fr = 0;
		bool has = local && capacity(local, &total, &fr);
		free(local);
		json_t *used = json_null(), *alert;
		if (has && total > 0) {
			double u = 100.0 * (double)(total > fr ? total - fr : 0) / (double)total;
			used = jreal(u);
			alert = json_string(u >= 95.0 ? "critical" : u >= 90.0 ? "warning" : "ok");
		} else {
			alert = json_string("unknown");
		}
		bool writable = false;
		for (size_t i = 0; i < f[5].n;) {
			size_t j = i;
			while (j < f[5].n && f[5].p[j] != ',')
				j++;
			if (j - i == 2 && !memcmp(f[5].p + i, "rw", 2))
				writable = true;
			i = j + 1;
		}
		json_t *vols = json_object_get(json_array_get(disks, idx), "volumes");
		json_array_append_new(vols, json_pack("{s:s, s:o, s:o, s:o, s:o, s:b}", "mount", mount, "total_bytes",
						      jint_opt(has, total), "free_bytes", jint_opt(has, fr), "used_pct",
						      used, "alert", alert, "writable", writable));
		mnt *nmn = realloc(mounted, (nm + 1) * sizeof *mounted);
		if (nmn) {
			mounted = nmn;
			mounted[nm++] = (mnt){mount, idx};
		} else {
			free(mount);
		}
	}
	free(text);
	bool ssd = false;
	for (size_t i = 0; i < json_array_size(disks); i++) {
		const json_t *dk = json_array_get(disks, i);
		if (!jstr_is(jget(dk, "kind"), "SSD"))
			continue;
		const json_t *vs = jget(dk, "volumes");
		for (size_t j = 0; j < json_array_size(vs); j++) {
			const json_t *v = json_array_get(vs, j), *fb = jget(v, "free_bytes");
			if (json_is_true(jget(v, "writable")) && json_is_integer(fb) && json_integer_value(fb) > 0)
				ssd = true;
		}
	}
	json_t *placements = json_array();
	for (size_t k = 0; k < nimp; k++) {
		if (!strcmp(imp[k].label, MH_PLACE_SAUVEGARDES))
			continue;
		char *rel = mh_hf_strip_prefix(imp[k].path, "/");
		char *local = mh_hf_join(root, rel ? rel : imp[k].path);
		free(rel);
		char *canon = local ? mh_hf_canonicalize(local) : nullptr;
		free(local);
		char *resolved = nullptr;
		if (canon) {
			char *r = mh_hf_strip_prefix(canon, root);
			if (r) {
				resolved = mh_hf_join("/", r);
				free(r);
			}
			free(canon);
		}
		const json_t *disk = nullptr;
		if (resolved) {
			size_t best = 0;
			bool found = false;
			for (size_t i = 0; i < nm; i++) {
				if (!mh_hf_starts_with(resolved, mounted[i].mount))
					continue;
				size_t c = 0;
				char *nn = mh_hf_norm(mounted[i].mount, &c);
				free(nn);
				/* max_by_key : le dernier des plus longs */
				if (!found || c >= best) {
					best = c;
					disk = json_array_get(disks, mounted[i].disk);
					found = true;
				}
			}
			free(resolved);
		}
		json_t *dev = disk ? json_incref(jget(disk, "device")) : json_null();
		json_t *kind = disk ? json_incref(jget(disk, "kind")) : json_null();
		bool sd = ssd && disk && jstr_is(jget(disk, "kind"), "SD");
		json_array_append_new(placements, json_pack("{s:s, s:o, s:o, s:b}", "data", imp[k].label, "device", dev,
							    "kind", kind, "sd_with_ssd_available", sd));
	}
	char *boot = rread(root, "proc/sys/kernel/random/boot_id");
	char gen[65] = "";
	if (boot && boot[0]) {
		unsigned char h[32];
		unsigned int hl = 32;
		if (EVP_Digest(boot, strlen(boot), h, &hl, EVP_sha256(), nullptr) == 1 && hl == 32)
			for (size_t i = 0; i < 32; i++)
				snprintf(gen + 2 * i, 3, "%02x", h[i]);
		else
			snprintf(gen, sizeof gen, "%s", "");
	}
	free(boot);
	for (size_t i = 0; i < nparts; i++)
		free(parts[i].dev);
	free(parts);
	for (size_t i = 0; i < nm; i++)
		free(mounted[i].mount);
	free(mounted);
	return json_pack("{s:b, s:s, s:o, s:o, s:s, s:b}", "available", true, "boot_generation", gen, "disks", disks,
			 "placements", placements, "placement_scope", "registered_paths_only", "migration_available", false);
}

static double mono(void)
{
	return mh_hf_mono();
}

/* smartctl lancé (lecture seule), sortie lue au plus 65 537 octets avant `limit` (horloge
 * monotone) ; état de santé, ou nullptr (« unknown » : temps écoulé, sortie trop longue, arrêt par
 * signal). `*spawned` faux si le programme n'a pas pu être lancé. */
const char *mh_storage_smartctl(const char *prog, const char *dev, double limit, bool *spawned)
{
	*spawned = false;
	/* Command::spawn échoue si le programme manque ou n'est pas exécutable ; posix_spawn le dit
	 * aussi (glibc ≥ 2.24), mais pas sous valgrind ni partout : vérifié d'abord. */
	if (access(prog, X_OK) != 0)
		return nullptr;
	int pfd[2];
	if (pipe(pfd) != 0)
		return nullptr;
	posix_spawn_file_actions_t fa;
	if (posix_spawn_file_actions_init(&fa) != 0) {
		(void)mh_hf_close(pfd[0]); /* erreur sans suite possible */
		(void)mh_hf_close(pfd[1]); /* erreur sans suite possible */
		return nullptr;
	}
	bool ok = posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0) == 0 &&
		  posix_spawn_file_actions_adddup2(&fa, pfd[1], 1) == 0 &&
		  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0) == 0 &&
		  posix_spawn_file_actions_addclose(&fa, pfd[0]) == 0 &&
		  /* Rien d'autre n'est hérité par smartctl (P-11). */
		  posix_spawn_file_actions_addclosefrom_np(&fa, 3) == 0;
	char *argv[] = {(char *)prog, (char *)"-j", (char *)"-H", (char *)"-n", (char *)"standby",
			(char *)dev, nullptr};
	pid_t pid = -1;
	int sr = ok ? posix_spawn(&pid, prog, &fa, nullptr, argv, environ) : -1;
	if (posix_spawn_file_actions_destroy(&fa) != 0)
		ok = false;
	(void)mh_hf_close(pfd[1]); /* erreur sans suite possible */
	if (sr != 0) {
		(void)mh_hf_close(pfd[0]); /* erreur sans suite possible */
		if (pid > 0) {
			if (kill(pid, SIGKILL) != 0 && errno != ESRCH)
				abort();
			while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
			}
		}
		return nullptr;
	}
	*spawned = true;
	if (fcntl(pfd[0], F_SETFL, O_NONBLOCK) != 0) {
		/* lecture bloquante possible : bornée par poll de toute façon */
	}
	mh_buf out;
	mh_buf_init(&out, 65537 + 1);
	const char *health = nullptr;
	bool done = false, fail = false;
	while (!done && !fail) {
		double left = limit - mono();
		if (left <= 0) {
			fail = true;
			break;
		}
		struct pollfd p = {pfd[0], POLLIN, 0};
		int pr = poll(&p, 1, (int)(left * 1000) + 1);
		if (pr < 0 && errno == EINTR)
			continue;
		if (pr <= 0) {
			fail = pr < 0 || mono() >= limit;
			continue;
		}
		char tmp[4096];
		ssize_t k = read(pfd[0], tmp, sizeof tmp);
		if (k < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (k <= 0) {
			done = k == 0;
			fail = k < 0;
			break;
		}
		mh_buf_put(&out, tmp, (size_t)k);
		/* plafond du tampon dépassé (l'écriture refusée) ou plus de 65 536 octets : None */
		if (mh_buf_failed(&out) || out.len > 65536)
			fail = true;
	}
	(void)mh_hf_close(pfd[0]); /* erreur sans suite possible */
	int status = 0;
	bool exited = false;
	while (done && !fail) {
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			exited = true;
			break;
		}
		if (w < 0 && errno != EINTR) {
			fail = true;
			break;
		}
		if (mono() >= limit) {
			fail = true;
			break;
		}
		struct timespec ts = {0, 5 * 1000 * 1000}, rem;
		while (nanosleep(&ts, &rem) != 0 && errno == EINTR)
			ts = rem;
	}
	if (!exited) {
		/* ESRCH : déjà fini (le waitpid qui suit le ramasse) */
		if (kill(pid, SIGKILL) != 0 && errno != ESRCH)
			abort();
		while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
		}
	} else if (WIFEXITED(status)) {
		health = mh_storage_smart_health(out.data ? out.data : "", out.len, WEXITSTATUS(status));
	}
	mh_buf_free(&out);
	return health;
}

void mh_storage_enrich_smart(json_t *report, bool native)
{
	if (!native)
		return;
	json_t *disks = jget(report, "disks");
	if (!json_is_array(disks))
		return;
	double deadline = mono() + 8.0;
	for (size_t i = 0; i < json_array_size(disks) && i < 32; i++) {
		json_t *disk = json_array_get(disks, i);
		if (!json_is_object(disk))
			continue;
		json_t *kind = jget(disk, "kind");
		if (jstr_is(kind, "SD") || jstr_is(kind, "eMMC")) {
			json_object_set_new(disk, "smart_reason", json_string("unsupported"));
			continue;
		}
		const json_t *dv = jget(disk, "device");
		const char *dev = json_is_string(dv) ? json_string_value(dv) : "";
		size_t dl = json_is_string(dv) ? json_string_length(dv) : 0;
		bool okname = dl > 5 && !strncmp(dev, "/dev/", 5);
		for (size_t k = 5; okname && k < dl; k++) {
			char c = dev[k];
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'))
				okname = false;
		}
		if (!okname)
			continue;
		if (mono() >= deadline)
			break;
		double limit = deadline < mono() + 2.0 ? deadline : mono() + 2.0;
		bool spawned;
		const char *h = mh_storage_smartctl("/usr/sbin/smartctl", dev, limit, &spawned);
		if (!spawned) {
			json_object_set_new(disk, "smart_reason", json_string("unavailable"));
			continue;
		}
		if (!h)
			h = "unknown";
		json_object_set_new(disk, "smart", json_string(h));
		json_object_set_new(disk, "smart_reason",
				    json_string(!strcmp(h, "unknown") ? "unavailable_or_standby" : "read_only_health"));
	}
}

static bool all_hex(const json_t *v, size_t len)
{
	if (!json_is_string(v) || json_string_length(v) != len)
		return false;
	const char *s = json_string_value(v);
	for (size_t i = 0; i < len; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
			return false;
	return true;
}

void mh_storage_merge_smart(json_t *report, const json_t *snapshot, uint64_t now)
{
	const json_t *schema = jget(snapshot, "schema");
	if (!json_is_integer(schema) || json_integer_value(schema) != 1)
		return;
	const json_t *bg = jget(report, "boot_generation");
	if (!all_hex(bg, 64) || !json_equal((json_t *)bg, jget(snapshot, "boot_generation")))
		return;
	const json_t *atv = jget(snapshot, "captured_unix_s");
	if (!json_is_integer(atv) || json_integer_value(atv) < 0)
		return;
	uint64_t at = (uint64_t)json_integer_value(atv);
	if (at > now || now - at > 360)
		return;
	const json_t *rows = jget(snapshot, "disks");
	if (!json_is_array(rows) || json_array_size(rows) > 32)
		return;
	json_t *disks = jget(report, "disks");
	if (!json_is_array(disks))
		return;
	for (size_t i = 0; i < json_array_size(disks); i++) {
		json_t *disk = json_array_get(disks, i);
		const json_t *row = nullptr;
		size_t nmatch = 0;
		for (size_t j = 0; j < json_array_size(rows); j++) {
			const json_t *r = json_array_get(rows, j);
			if (json_equal(jget(r, "device"), jget(disk, "device"))) {
				row = r;
				nmatch++;
			}
		}
		if (nmatch != 1)
			continue;
		const json_t *ds = jget(disk, "diskseq");
		bool digits = json_is_string(ds) && json_string_length(ds) > 0;
		for (size_t k = 0; digits && k < json_string_length(ds); k++)
			if (json_string_value(ds)[k] < '0' || json_string_value(ds)[k] > '9')
				digits = false;
		if (!digits || !json_equal(jget(row, "diskseq"), (json_t *)ds) ||
		    !json_equal(jget(row, "dev_major_minor"), jget(disk, "dev_major_minor")) ||
		    !json_equal(jget(row, "size_bytes"), jget(disk, "size_bytes")))
			continue;
		const json_t *sm = jget(row, "smart");
		if (jstr_is(sm, "passed") || jstr_is(sm, "failed") || jstr_is(sm, "warning") || jstr_is(sm, "unknown")) {
			json_object_set(disk, "smart", (json_t *)sm);
			json_object_set_new(disk, "smart_reason", json_string("host_read_only_report"));
			json_object_set_new(disk, "smart_at_unix_s", json_integer((json_int_t)at));
		}
	}
}

void mh_storage_load_host_smart(json_t *report, const char *path)
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size > 65536 ||
	    (st.st_mode & 022) != 0 || (st.st_uid != 0 && st.st_uid != geteuid())) {
		(void)mh_hf_close(fd); /* erreur sans suite possible */
		return;
	}
	mh_buf b;
	mh_buf_init(&b, 65537 + 1);
	char tmp[8192];
	bool bad = false;
	for (;;) {
		ssize_t k = read(fd, tmp, sizeof tmp);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			bad = true;
			break;
		}
		if (k == 0)
			break;
		mh_buf_put(&b, tmp, (size_t)k);
		if (mh_buf_failed(&b) || b.len > 65536)
			break;
	}
	(void)mh_hf_close(fd); /* erreur sans suite possible */
	json_t *snap = nullptr;
	if (!bad && !mh_buf_failed(&b) && b.len <= 65536 && mh_utf8_valid(b.data ? b.data : "", b.len))
		snap = mh_json_parse_serde(b.data ? b.data : "", b.len);
	mh_buf_free(&b);
	if (!snap)
		return;
	time_t now = time(nullptr);
	if (now >= 0)
		mh_storage_merge_smart(report, snap, (uint64_t)now);
	json_decref(snap);
}
