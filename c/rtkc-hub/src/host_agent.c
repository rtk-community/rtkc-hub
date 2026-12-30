/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Relevés de l'agent serveur (hub_host.rs) : voir host_agent.h. */
#include "host_agent.h"
#include "versions_etiquette.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "disque_reserve.h"
#include "hostfs.h"
#include "http.h"
#include "json.h"
#include "text.h"

#include "mh_common.h"

#define DOCKER_TIMEOUT_S 10.0

json_t *mh_ha_real(double v)
{
	return isfinite(v) ? json_real(v) : json_null();
}

static json_t *ju64(uint64_t v)
{
	/* au-delà de i64::MAX, jansson n'a pas d'entier : réel (jamais atteint par des compteurs) */
	return v <= (uint64_t)INT64_MAX ? json_integer((json_int_t)v) : json_real((double)v);
}

static json_t *jget(const json_t *o, const char *k)
{
	json_t *v = json_is_object(o) ? json_object_get(o, k) : nullptr;
	return v ? v : json_null();
}

static json_t *jidx(const json_t *a, size_t i)
{
	json_t *v = json_is_array(a) ? json_array_get(a, i) : nullptr;
	return v ? v : json_null();
}

/* Value::as_f64 : nombre (entier ou réel), sinon faux. */
static bool as_f64(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static bool jstr_is(const json_t *v, const char *s)
{
	return json_is_string(v) && json_string_length(v) == strlen(s) && !memcmp(json_string_value(v), s, strlen(s));
}

/* read(dir/f) : read_to_string(…).ok() ; alloué ou nullptr. */
static char *rd(const char *dir, const char *f, size_t *n)
{
	char *p = mh_hf_join(dir, f);
	char *s = p ? mh_hf_read(p, n) : nullptr;
	free(p);
	return s;
}

json_t *mh_ha_read_json(const char *dir, const char *f)
{
	size_t n;
	char *s = rd(dir, f, &n);
	json_t *v = s ? mh_json_parse_serde(s, n) : nullptr;
	free(s);
	return v;
}

/* ------------------------------------------------------------------ processeurs en ligne */

json_t *mh_ha_online_cpus(const char *text, size_t n)
{
	if (n > 32768)
		return json_null();
	mh_sl t = mh_hf_trim((mh_sl){text, n});
	unsigned char *seen = calloc(65536, 1);
	if (!seen)
		return json_null();
	size_t count = 0;
	bool ok = true;
	for (size_t i = 0; ok && i <= t.n;) {
		size_t j = i;
		while (j < t.n && t.p[j] != ',')
			j++;
		mh_sl part = {t.p + i, j - i}, a = part, b = part;
		const char *dash = memchr(part.p, '-', part.n);
		if (dash) {
			a = (mh_sl){part.p, (size_t)(dash - part.p)};
			b = (mh_sl){dash + 1, part.n - a.n - 1};
		}
		uint32_t first, last;
		if (!mh_hf_u32(a, &first) || !mh_hf_u32(b, &last) || last < first || last > 65535 || last - first >= 4096) {
			ok = false;
			break;
		}
		for (uint32_t k = first; k <= last; k++) {
			if (seen[k] || ++count > 4096) {
				ok = false;
				break;
			}
			seen[k] = 1;
		}
		i = j + 1;
	}
	json_t *r = json_null();
	if (ok && count > 0) {
		r = json_array();
		for (size_t k = 0; r && k < 65536; k++)
			if (seen[k])
				json_array_append_new(r, json_integer((json_int_t)k));
	}
	free(seen);
	return r;
}

/* ------------------------------------------------------------------ processeur, mémoire */

void mh_ha_cpu(const mh_ha_paths *p, mh_ha_prev *prev, json_t **pct, json_t **load)
{
	*pct = json_null();
	size_t n;
	char *stat = rd(p->proc, "stat", &n);
	mh_sl rest = {stat ? stat : "", stat ? n : 0}, line;
	if (stat && mh_hf_line(&rest, &line)) {
		size_t nw = mh_hf_words(line, nullptr, 0);
		mh_sl *w = calloc(nw ? nw : 1, sizeof *w);
		uint64_t *v = calloc(nw ? nw : 1, sizeof *v);
		size_t nv = 0;
		if (w && v) {
			(void)mh_hf_words(line, w, nw);
			for (size_t i = 1; i < nw; i++)
				if (mh_hf_u64(w[i], &v[nv]))
					nv++;
		}
		if (nv >= 4) {
			uint64_t idle = v[3] + (nv > 4 ? v[4] : 0); /* u64 du Rust en release : en boucle */
			uint64_t total = 0;
			for (size_t i = 0; i < nv; i++)
				total += v[i];
			if (prev->has_cpu) {
				uint64_t dt = total > prev->cpu_total ? total - prev->cpu_total : 0;
				if (dt > 0) {
					uint64_t di = idle > prev->cpu_idle ? idle - prev->cpu_idle : 0;
					if (di > dt)
						di = dt;
					json_decref(*pct);
					*pct = mh_ha_real(round((double)(dt - di) / (double)dt * 1000.0) / 10.0);
				}
			}
			prev->has_cpu = true;
			prev->cpu_total = total;
			prev->cpu_idle = idle;
		}
		free(w);
		free(v);
	}
	free(stat);
	*load = json_null();
	char *la = rd(p->proc, "loadavg", &n);
	if (la) {
		mh_sl w[1];
		double d;
		if (mh_hf_words((mh_sl){la, n}, w, 1) >= 1 && mh_hf_f64(w[0], &d)) {
			json_decref(*load);
			*load = mh_ha_real(d);
		}
	}
	free(la);
}

static bool read_f64(const char *dir, const char *f, double *v)
{
	size_t n;
	char *s = rd(dir, f, &n);
	bool ok = s && mh_hf_f64(mh_hf_trim((mh_sl){s, n}), v);
	free(s);
	return ok;
}

json_t *mh_ha_temperature(const mh_ha_paths *p)
{
	bool has = false;
	double best = 0;
	char *td = mh_hf_join(p->sys, "class/thermal");
	DIR *d = td ? opendir(td) : nullptr;
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (!strncmp(e->d_name, "thermal_zone", 12)) {
				char *z = mh_hf_join(td, e->d_name);
				double t;
				if (z && read_f64(z, "temp", &t)) {
					double c = t / 1000.0;
					if (c > -40.0 && c < 150.0) {
						best = has ? fmax(best, c) : c;
						has = true;
					}
				}
				free(z);
			}
		}
		if (closedir(d) != 0) {
			/* rien : les entrées sont déjà lues */
		}
	}
	free(td);
	if (!has) {
		char *hd = mh_hf_join(p->sys, "class/hwmon");
		d = hd ? opendir(hd) : nullptr;
		if (d) {
			struct dirent *e;
			while ((e = readdir(d))) {
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				char *z = mh_hf_join(hd, e->d_name);
				double t;
				if (z && read_f64(z, "temp1_input", &t)) {
					best = has ? fmax(best, t / 1000.0) : t / 1000.0;
					has = true;
				}
				free(z);
			}
			if (closedir(d) != 0) {
				/* rien : les entrées sont déjà lues */
			}
		}
		free(hd);
	}
	return has ? mh_ha_real(round(best * 10.0) / 10.0) : json_null();
}

bool mh_ha_meminfo(const mh_ha_paths *p, const char *key, uint64_t *out)
{
	size_t n;
	char *s = rd(p->proc, "meminfo", &n);
	if (!s)
		return false;
	bool found = false;
	mh_sl rest = {s, n}, line;
	while (mh_hf_line(&rest, &line)) {
		/* l.split(':') : clé, puis le premier mot du deuxième morceau */
		const char *c1 = memchr(line.p, ':', line.n);
		if (!c1)
			continue;
		mh_sl k = mh_hf_trim((mh_sl){line.p, (size_t)(c1 - line.p)});
		const char *c2 = memchr(c1 + 1, ':', line.n - (size_t)(c1 + 1 - line.p));
		mh_sl seg = {c1 + 1, c2 ? (size_t)(c2 - (c1 + 1)) : line.n - (size_t)(c1 + 1 - line.p)};
		mh_sl w[1];
		uint64_t v;
		if (mh_hf_words(seg, w, 1) < 1 || !mh_hf_u64(w[0], &v))
			continue;
		/* HashMap : la dernière ligne d'une clé l'emporte */
		if (k.n == strlen(key) && !memcmp(k.p, key, k.n)) {
			*out = v * 1024;
			found = true;
		}
	}
	free(s);
	return found;
}

static json_t *pct_of(uint64_t used, uint64_t total)
{
	return total > 0 ? mh_ha_real(round((double)used / (double)total * 1000.0) / 10.0) : json_null();
}

void mh_ha_memory(const mh_ha_paths *p, json_t **mem, json_t **swap)
{
	uint64_t total = 0, avail = 0, st = 0, sf = 0;
	if (!mh_ha_meminfo(p, "MemTotal", &total))
		total = 0;
	if (!mh_ha_meminfo(p, "MemAvailable", &avail))
		avail = 0;
	if (!mh_ha_meminfo(p, "SwapTotal", &st))
		st = 0;
	if (!mh_ha_meminfo(p, "SwapFree", &sf))
		sf = 0;
	*mem = pct_of(total > avail ? total - avail : 0, total);
	*swap = st > 0 ? pct_of(st - sf, st) : json_real(0.0);
}

json_t *mh_ha_uptime(const mh_ha_paths *p)
{
	size_t n;
	char *s = rd(p->proc, "uptime", &n);
	json_t *r = json_null();
	mh_sl w[1];
	double d;
	if (s && mh_hf_words((mh_sl){s, n}, w, 1) >= 1 && mh_hf_f64(w[0], &d))
		r = mh_ha_real(d);
	free(s);
	return r;
}

/* ------------------------------------------------------------------ disques, réseau */

json_t *mh_ha_disks(const mh_ha_paths *p)
{
	json_t *out = json_array(), *later = json_array();
	size_t n;
	char *mounts = rd(p->proc, "mounts", &n);
	char **seen = nullptr;
	size_t nseen = 0;
	mh_sl rest = {mounts ? mounts : "", mounts ? n : 0}, line;
	while (mh_hf_line(&rest, &line)) {
		mh_sl f[3];
		if (mh_hf_words(line, f, 3) < 3)
			continue;
		mh_sl dev = f[0], mnt = f[1], fs = f[2];
		bool fs_ok = false;
		static const char *const fss[] = {"ext4", "ext3", "xfs", "btrfs", "vfat", "f2fs"};
		for (size_t i = 0; i < 6; i++)
			if (fs.n == strlen(fss[i]) && !memcmp(fs.p, fss[i], fs.n))
				fs_ok = true;
		bool is_host = mnt.n == 5 && !memcmp(mnt.p, "/host", 5);
		bool under_host = mnt.n >= 5 && !memcmp(mnt.p, "/host", 5);
		if (!(dev.n >= 5 && !memcmp(dev.p, "/dev/", 5)) || !fs_ok || (under_host && !is_host))
			continue;
		char *m = strndup(mnt.p, mnt.n);
		if (!m)
			continue;
		char *local;
		if (!strcmp(m, "/") || is_host) {
			local = strdup(p->root);
		} else {
			const char *rel = m;
			while (*rel == '/')
				rel++;
			local = mh_hf_join(p->root, rel);
		}
		const char *key = is_host ? "/" : m;
		bool dup = false;
		for (size_t i = 0; i < nseen; i++)
			if (!strcmp(seen[i], key))
				dup = true;
		if (!dup) {
			char **ns = realloc(seen, (nseen + 1) * sizeof *seen);
			if (ns) {
				seen = ns;
				seen[nseen++] = strdup(key);
			}
		}
		struct statvfs st;
		if (!dup && local && statvfs(local, &st) == 0) {
			/* u64 du Rust en release : produits et différence en boucle */
			uint64_t total = (uint64_t)st.f_blocks * (uint64_t)st.f_frsize;
			uint64_t fr = (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
			if (total > 0) {
				json_t *o = json_pack("{s:s, s:s%, s:s%, s:o, s:o, s:o}", "mount", key, "device", dev.p, dev.n,
						      "fs", fs.p, fs.n, "total_bytes", ju64(total), "free_bytes", ju64(fr),
						      "used_pct",
						      mh_ha_real(round((double)(total - fr) / (double)total * 1000.0) / 10.0));
				/* tri stable : « / » d'abord */
				json_array_append_new(!strcmp(key, "/") ? out : later, o);
			}
		}
		free(local);
		free(m);
	}
	json_array_extend(out, later);
	json_decref(later);
	for (size_t i = 0; i < nseen; i++)
		free(seen[i]);
	free(seen);
	free(mounts);
	return out;
}

void mh_ha_network(const mh_ha_paths *p, mh_ha_prev *prev, double now, json_t **rx, json_t **tx, json_t **ifaces)
{
	*ifaces = json_array();
	size_t n;
	char *dev = rd(p->proc, "net/dev", &n);
	uint64_t rxt = 0, txt = 0;
	mh_sl rest = {dev ? dev : "", dev ? n : 0}, line;
	size_t ln = 0;
	char *nd = mh_hf_join(p->sys, "class/net");
	while (mh_hf_line(&rest, &line)) {
		if (ln++ < 2)
			continue;
		const char *c = memchr(line.p, ':', line.n);
		if (!c)
			continue;
		mh_sl name = mh_hf_trim((mh_sl){line.p, (size_t)(c - line.p)});
		mh_sl after = {c + 1, line.n - (size_t)(c + 1 - line.p)};
		if ((name.n == 2 && !memcmp(name.p, "lo", 2)) || (name.n >= 4 && !memcmp(name.p, "veth", 4)) ||
		    (name.n >= 3 && !memcmp(name.p, "br-", 3)) || (name.n == 7 && !memcmp(name.p, "docker0", 7)))
			continue;
		size_t nw = mh_hf_words(after, nullptr, 0);
		mh_sl *w = calloc(nw ? nw : 1, sizeof *w);
		uint64_t *vv = calloc(nw ? nw : 1, sizeof *vv);
		size_t nv = 0;
		if (w && vv) {
			(void)mh_hf_words(after, w, nw);
			for (size_t i = 0; i < nw; i++)
				if (mh_hf_u64(w[i], &vv[nv]))
					nv++;
		}
		uint64_t v[16] = {0};
		if (nv >= 16)
			memcpy(v, vv, sizeof v);
		free(w);
		free(vv);
		if (nv < 16)
			continue;
		rxt += v[0];
		txt += v[8];
		char *nm = strndup(name.p, name.n);
		char *ifd = nm && nd ? mh_hf_join(nd, nm) : nullptr;
		size_t ol;
		char *op = ifd ? rd(ifd, "operstate", &ol) : nullptr;
		json_t *state = json_null();
		if (op) {
			mh_sl t = mh_hf_trim((mh_sl){op, ol});
			state = json_stringn(t.p, t.n);
		}
		json_array_append_new(*ifaces, json_pack("{s:s%, s:o, s:o, s:o, s:o, s:o, s:o}", "name", name.p, name.n,
							 "rx_bytes", ju64(v[0]), "tx_bytes", ju64(v[8]), "rx_errors",
							 ju64(v[2]), "tx_errors", ju64(v[10]), "rx_dropped", ju64(v[3]),
							 "state", state));
		free(op);
		free(ifd);
		free(nm);
	}
	free(nd);
	free(dev);
	if (prev->has_net) {
		double dt = now - prev->net_t;
		if (dt < 0.001)
			dt = 0.001;
		*rx = mh_ha_real(round((double)(rxt > prev->rx ? rxt - prev->rx : 0) / dt));
		*tx = mh_ha_real(round((double)(txt > prev->tx ? txt - prev->tx : 0) / dt));
	} else {
		*rx = json_null();
		*tx = json_null();
	}
	prev->has_net = true;
	prev->rx = rxt;
	prev->tx = txt;
	prev->net_t = now;
}

json_t *mh_ha_throttled(const mh_ha_paths *p)
{
	json_t *v = mh_ha_read_json(p->state, "updates.json");
	json_t *t = jget(v, "throttled");
	json_t *r = json_is_boolean(t) ? json_boolean(json_is_true(t)) : json_null();
	json_decref(v);
	return r;
}

/* ------------------------------------------------------------------ Docker */

static double mono(void)
{
	return mh_hf_mono();
}

void mh_ha_dechunk(const char *s, size_t n, mh_buf *out)
{
	mh_sl rest = {s, n};
	for (;;) {
		const char *crlf = nullptr;
		for (size_t i = 0; i + 1 < rest.n; i++)
			if (rest.p[i] == '\r' && rest.p[i + 1] == '\n') {
				crlf = rest.p + i;
				break;
			}
		if (!crlf)
			break;
		mh_sl len = mh_hf_trim((mh_sl){rest.p, (size_t)(crlf - rest.p)});
		const char *semi = memchr(len.p, ';', len.n);
		if (semi)
			len.n = (size_t)(semi - len.p);
		uint64_t k = 0;
		if (!mh_hf_hex(len, &k))
			k = 0;
		mh_sl after = {crlf + 2, rest.n - (size_t)(crlf + 2 - rest.p)};
		if (k == 0 || after.n < k)
			break;
		/* le Rust coupe &after[..n] : hors d'une frontière de caractère, il panique (voir suivi.md) */
		mh_buf_put(out, after.p, (size_t)k);
		rest = (mh_sl){after.p + k, after.n - (size_t)k};
		while (rest.n >= 2 && rest.p[0] == '\r' && rest.p[1] == '\n') {
			rest.p += 2;
			rest.n -= 2;
		}
	}
}

int mh_ha_docker_get(const mh_ha_paths *p, const char *path, json_t **out)
{
	*out = nullptr;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	if (strlen(p->docker) >= sizeof sa.sun_path)
		return -1;
	memcpy(sa.sun_path, p->docker, strlen(p->docker) + 1);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	int rc = -1;
	mh_buf req, resp, lossy, body;
	mh_buf_init(&req, 0);
	mh_buf_init(&resp, (size_t)64 * 1024 * 1024);
	mh_buf_init(&lossy, (size_t)192 * 1024 * 1024);
	mh_buf_init(&body, (size_t)192 * 1024 * 1024);
	if (connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0)
		goto out;
	mh_buf_putf(&req, "GET %s HTTP/1.1\r\nHost: docker\r\nConnection: close\r\n\r\n", path);
	if (mh_buf_failed(&req))
		goto out;
	for (size_t off = 0; off < req.len;) {
		ssize_t k = send(fd, req.data + off, req.len - off, MSG_NOSIGNAL);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			goto out;
		off += (size_t)k;
	}
	/* lecture jusqu'à la fin, 10 s au plus */
	double limit = mono() + DOCKER_TIMEOUT_S;
	for (;;) {
		double left = limit - mono();
		if (left <= 0)
			goto out;
		struct pollfd pf = {fd, POLLIN, 0};
		int pr = poll(&pf, 1, (int)(left * 1000) + 1);
		if (pr < 0 && errno == EINTR)
			continue;
		if (pr < 0)
			goto out;
		if (pr == 0)
			continue;
		char tmp[16384];
		ssize_t k = recv(fd, tmp, sizeof tmp, 0);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0)
			goto out;
		if (k == 0)
			break;
		mh_buf_put(&resp, tmp, (size_t)k);
		if (mh_buf_failed(&resp))
			goto out;
	}
	mh_utf8_lossy(resp.data ? resp.data : "", resp.len, &lossy);
	if (mh_buf_failed(&lossy))
		goto out;
	const char *t = lossy.data ? lossy.data : "";
	const char *sep = nullptr;
	for (size_t i = 0; i + 3 < lossy.len; i++)
		if (!memcmp(t + i, "\r\n\r\n", 4)) {
			sep = t + i;
			break;
		}
	if (!sep)
		goto out;
	size_t hl = (size_t)(sep - t);
	bool chunked = false;
	static const char needle[] = "transfer-encoding: chunked";
	for (size_t i = 0; i + sizeof needle - 1 <= hl && !chunked; i++) {
		size_t k = 0;
		while (k < sizeof needle - 1) {
			char c = t[i + k];
			if (c >= 'A' && c <= 'Z')
				c = (char)(c - 'A' + 'a');
			if (c != needle[k])
				break;
			k++;
		}
		chunked = k == sizeof needle - 1;
	}
	const char *b = sep + 4;
	size_t bl = lossy.len - hl - 4;
	if (chunked) {
		mh_ha_dechunk(b, bl, &body);
		if (mh_buf_failed(&body))
			goto out;
		b = body.data ? body.data : "";
		bl = body.len;
	}
	*out = mh_json_parse_serde(b, bl);
	rc = *out ? 0 : -1;
out:
	(void)mh_hf_close(fd); /* erreur sans suite possible */
	mh_buf_free(&req);
	mh_buf_free(&resp);
	mh_buf_free(&lossy);
	mh_buf_free(&body);
	return rc;
}

static json_t *docker_version(const mh_ha_paths *p)
{
	json_t *v;
	if (mh_ha_docker_get(p, "/version", &v) != 0)
		return json_null();
	json_t *s = jget(v, "Version");
	json_t *r = json_is_string(s) ? json_stringn(json_string_value(s), json_string_length(s)) : json_null();
	json_decref(v);
	return r;
}

char *mh_ha_data_mount(const json_t *info, const char *key, const char *dflt)
{
	size_t kl = strlen(key);
	const json_t *env = jget(jget(info, "Config"), "Env");
	const char *setting = nullptr;
	size_t sl = 0, count = 0;
	for (size_t i = 0; json_is_array(env) && i < json_array_size(env); i++) {
		const json_t *v = json_array_get(env, i);
		if (!json_is_string(v))
			continue;
		const char *s = json_string_value(v);
		size_t l = json_string_length(v);
		if (l > kl && !memcmp(s, key, kl) && s[kl] == '=') {
			if (count++ == 0) {
				setting = s + kl + 1;
				sl = l - kl - 1;
			}
		}
	}
	if (count > 1)
		return nullptr;
	if (!setting) {
		setting = dflt;
		sl = strlen(dflt);
	}
	if (sl > 4096 || memchr(setting, 0, sl))
		return nullptr;
	char *target = strndup(setting, sl);
	if (!target || !mh_hf_ordinary(target)) {
		free(target);
		return nullptr;
	}
	typedef struct {
		size_t depth;
		char *path;
	} hit;
	hit *m = nullptr;
	size_t nm = 0;
	char *res = nullptr;
	bool abort_none = false;
	const json_t *mounts = jget(info, "Mounts");
	for (size_t i = 0; json_is_array(mounts) && i < json_array_size(mounts) && i < 256; i++) {
		const json_t *mt = json_array_get(mounts, i);
		const json_t *ty = jget(mt, "Type");
		if (!(jstr_is(ty, "bind") || jstr_is(ty, "volume")))
			continue;
		const json_t *dv = jget(mt, "Destination"), *sv = jget(mt, "Source");
		/* mount["Destination"].as_str()? : la fonction entière rend None */
		if (!json_is_string(dv)) {
			abort_none = true;
			break;
		}
		if (!json_is_string(sv)) {
			abort_none = true;
			break;
		}
		if (memchr(json_string_value(dv), 0, json_string_length(dv)) ||
		    memchr(json_string_value(sv), 0, json_string_length(sv)))
			continue;
		const char *dest = json_string_value(dv), *src = json_string_value(sv);
		if (!mh_hf_ordinary(dest) || !mh_hf_ordinary(src))
			continue;
		char *rel = mh_hf_strip_prefix(target, dest);
		if (!rel)
			continue;
		size_t depth = 0;
		char *nd = mh_hf_norm(dest, &depth);
		free(nd);
		char *srcn = mh_hf_norm(src, nullptr);
		char *joined = srcn ? (rel[0] ? mh_hf_join(srcn, rel) : strdup(srcn)) : nullptr;
		free(srcn);
		free(rel);
		hit *nm2 = joined ? realloc(m, (nm + 1) * sizeof *m) : nullptr;
		if (!nm2) {
			free(joined);
			continue;
		}
		m = nm2;
		m[nm++] = (hit){depth, joined};
	}
	if (!abort_none && nm > 0) {
		/* sort_by_key (stable) puis pop : le dernier des plus profonds ; égalité : None */
		size_t best = 0;
		for (size_t i = 1; i < nm; i++)
			if (m[i].depth >= m[best].depth)
				best = i;
		size_t same = 0;
		for (size_t i = 0; i < nm; i++)
			if (m[i].depth == m[best].depth)
				same++;
		if (same == 1)
			res = strdup(m[best].path);
	}
	for (size_t i = 0; i < nm; i++)
		free(m[i].path);
	free(m);
	free(target);
	return res;
}

json_t *mh_ha_volumes(const mh_ha_paths *p, const mh_storage_place *pl, size_t n)
{
	static const char *const noms[][2] = {
		{"local_database_volume", "PostgreSQL"}, {"archives", "data/archive"}};
	json_t *out = json_array();
	for (size_t i = 0; i < n; i++) {
		const char *rel = pl[i].path, *nom = pl[i].label;
		while (*rel == '/')
			rel++;
		for (size_t k = 0; k < sizeof noms / sizeof *noms; k++)
			if (!strcmp(noms[k][0], nom))
				nom = noms[k][1];
		char *local = mh_hf_join(p->root, rel);
		mh_place v;
		struct stat st;
		bool lu = local && stat(local, &st) == 0 && mh_place_chemin(local, &v) == 0;
		free(local);
		if (!lu)
			continue;
		json_t *e = nullptr, *x;
		size_t k;
		json_array_foreach(out, k, x)
			if ((uint64_t)json_integer_value(json_object_get(x, "dev")) == v.dev)
				e = json_object_get(x, "data");
		if (e)
			(void)json_array_append_new(e, json_string(nom));
		else
			(void)json_array_append_new(out, json_pack("{s:[s], s:I, s:I, s:I}", "data", nom, "dev", (json_int_t)v.dev,
								   "total_bytes", (json_int_t)v.total, "free_bytes",
								   (json_int_t)v.libre));
	}
	return out;
}

void mh_ha_places_free(mh_storage_place *pl, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(pl[i].path);
	free(pl);
}

static int cmp_name(const void *a, const void *b)
{
	const json_t *x = *(json_t *const *)a, *y = *(json_t *const *)b;
	const json_t *nx = jget(x, "name"), *ny = jget(y, "name");
	/* Option<&str>::cmp : None d'abord, puis l'ordre des octets */
	if (!json_is_string(nx) || !json_is_string(ny))
		return json_is_string(nx) - json_is_string(ny);
	size_t lx = json_string_length(nx), ly = json_string_length(ny);
	int c = memcmp(json_string_value(nx), json_string_value(ny), lx < ly ? lx : ly);
	return c ? c : (lx > ly) - (lx < ly);
}

typedef struct {
	json_t *v;
	size_t i;
} keyed;

static int cmp_keyed(const void *a, const void *b)
{
	const keyed *x = a, *y = b;
	int c = cmp_name(&x->v, &y->v);
	return c ? c : (x->i > y->i) - (x->i < y->i);
}

int mh_ha_docker_stats(const mh_ha_paths *p, json_t **containers, mh_storage_place **places, size_t *nplaces)
{
	*containers = nullptr;
	*places = nullptr;
	*nplaces = 0;
	json_t *list;
	if (mh_ha_docker_get(p, "/containers/json?all=true", &list) != 0)
		return -1;
	json_t *out = json_array();
	mh_storage_place *pl = nullptr;
	size_t npl = 0;
	for (size_t ci = 0; json_is_array(list) && ci < json_array_size(list); ci++) {
		const json_t *c = json_array_get(list, ci);
		const json_t *idv = jget(c, "Id");
		const char *id = json_is_string(idv) ? json_string_value(idv) : "";
		size_t idl = json_is_string(idv) ? json_string_length(idv) : 0;
		bool hex = idl == 64;
		for (size_t k = 0; hex && k < 64; k++)
			hex = (id[k] >= '0' && id[k] <= '9') || (id[k] >= 'a' && id[k] <= 'f') || (id[k] >= 'A' && id[k] <= 'F');
		if (!hex)
			continue;
		const json_t *nv = jidx(jget(c, "Names"), 0);
		const char *name = json_is_string(nv) ? json_string_value(nv) : "";
		size_t nl = json_is_string(nv) ? json_string_length(nv) : 0;
		while (nl > 0 && name[0] == '/') {
			name++;
			nl--;
		}
		const json_t *sv = jget(jget(c, "Labels"), "com.docker.compose.service");
		json_t *service = json_is_string(sv) ? json_stringn(json_string_value(sv), json_string_length(sv)) : json_null();
		const json_t *stv = jget(c, "State");
		bool running = jstr_is(stv, "running");
		json_t *item = json_pack("{s:s%, s:O, s:s%, s:O, s:O}", "name", name, nl, "service", service, "state",
					 json_is_string(stv) ? json_string_value(stv) : "",
					 json_is_string(stv) ? json_string_length(stv) : (size_t)0, "status",
					 jget(c, "Status"), "image", jget(c, "Image"));
		if (!item) {
			json_decref(service);
			continue;
		}
		/* Propre au hub C (décision du 16/12) : version annoncée par l'image (étiquette OCI,
		 * héritée par le conteneur), bornée ; null si l'image n'en annonce pas. */
		const json_t *ivl = jget(jget(c, "Labels"), "org.opencontainers.image.version");
		bool ivok = json_is_string(ivl) && json_string_length(ivl) > 0 && json_string_length(ivl) <= 128;
		json_object_set_new(item, "image_version",
				    ivok ? json_stringn(json_string_value(ivl), json_string_length(ivl)) : json_null());
		if (running) {
			char path[256];
			snprintf(path, sizeof path, "/containers/%.64s/stats?stream=false&one-shot=false", id);
			json_t *st;
			if (mh_ha_docker_get(p, path, &st) == 0) {
				double a = 0, b = 0, sa = 0, sb = 0, ncpu = 1, mu = 0, mi = 0;
				if (!as_f64(jget(jget(jget(st, "cpu_stats"), "cpu_usage"), "total_usage"), &a))
					a = 0;
				if (!as_f64(jget(jget(jget(st, "precpu_stats"), "cpu_usage"), "total_usage"), &b))
					b = 0;
				if (!as_f64(jget(jget(st, "cpu_stats"), "system_cpu_usage"), &sa))
					sa = 0;
				if (!as_f64(jget(jget(st, "precpu_stats"), "system_cpu_usage"), &sb))
					sb = 0;
				if (!as_f64(jget(jget(st, "cpu_stats"), "online_cpus"), &ncpu))
					ncpu = 1;
				double cd = a - b, sd = sa - sb;
				double cpu_pct = sd > 0.0 ? round(cd / sd * ncpu * 1000.0) / 10.0 : 0.0;
				if (!as_f64(jget(jget(st, "memory_stats"), "usage"), &mu))
					mu = 0;
				if (!as_f64(jget(jget(jget(st, "memory_stats"), "stats"), "inactive_file"), &mi))
					mi = 0;
				double mem = fmax(mu - mi, 0.0);
				json_object_set_new(item, "cpu_pct", mh_ha_real(cpu_pct));
				json_object_set_new(item, "mem_bytes", mh_ha_real(mem));
				json_object_set(item, "mem_limit_bytes", jget(jget(st, "memory_stats"), "limit"));
				json_decref(st);
			}
		}
		char path[128];
		snprintf(path, sizeof path, "/containers/%.64s/json", id);
		json_t *info;
		if (mh_ha_docker_get(p, path, &info) == 0) {
			char *where = nullptr;
			const char *label = nullptr;
			if (jstr_is(service, "db") || jstr_is(service, "postgres")) {
				where = mh_ha_data_mount(info, "PGDATA", "/var/lib/postgresql/data");
				label = "local_database_volume";
			} else if (jstr_is(service, "backoffice")) {
				where = mh_ha_data_mount(info, "HUB_ARCHIVE_DIR", "/var/lib/hub/archive");
				label = "archives";
			} else if (jstr_is(service, "backup")) {
				where = mh_ha_data_mount(info, "BACKUP_DIR", "/backups");
				label = MH_PLACE_SAUVEGARDES;
			}
			if (where && npl < 256) {
				mh_storage_place *np = realloc(pl, (npl + 1) * sizeof *pl);
				if (np) {
					pl = np;
					pl[npl++] = (mh_storage_place){label, where};
					where = nullptr;
				}
			}
			free(where);
			const json_t *hc = jget(info, "HostConfig");
			double nano = 0, quota = 0, period = 0;
			bool hn = as_f64(jget(hc, "NanoCpus"), &nano) && nano > 0.0;
			bool hq = as_f64(jget(hc, "CpuQuota"), &quota) && quota > 0.0;
			bool hp = as_f64(jget(hc, "CpuPeriod"), &period) && period > 0.0;
			json_object_set_new(item, "cpu_limit",
					    hn ? mh_ha_real(nano / 1e9) : hq && hp ? mh_ha_real(quota / period) : json_null());
			json_object_set(item, "cpuset", jget(hc, "CpusetCpus"));
			json_object_set(item, "restarts", jget(info, "RestartCount"));
			json_object_set(item, "started_at", jget(jget(info, "State"), "StartedAt"));
			json_object_set(item, "health", jget(jget(jget(info, "State"), "Health"), "Status"));
			json_decref(info);
		}
		json_decref(service);
		json_array_append_new(out, item);
	}
	json_decref(list);
	/* tri stable par nom */
	size_t n = json_array_size(out);
	keyed *k = calloc(n ? n : 1, sizeof *k);
	json_t *sorted = json_array();
	if (k && sorted) {
		for (size_t i = 0; i < n; i++)
			k[i] = (keyed){json_array_get(out, i), i};
		qsort(k, n, sizeof *k, cmp_keyed);
		for (size_t i = 0; i < n; i++)
			json_array_append(sorted, k[i].v);
	}
	free(k);
	json_decref(out);
	*containers = sorted;
	*places = pl;
	*nplaces = npl;
	return 0;
}

/* ------------------------------------------------------------------ inventaire */

static json_t *trimmed(char *s, size_t n, bool nul)
{
	if (!s)
		return json_null();
	mh_sl t = {s, n};
	if (nul)
		while (t.n > 0 && t.p[t.n - 1] == 0)
			t.n--;
	t = mh_hf_trim(t);
	json_t *r = json_stringn(t.p, t.n);
	free(s);
	return r;
}

json_t *mh_ha_inventory(const mh_ha_paths *p)
{
	size_t n;
	json_t *os = json_null();
	char *rel = rd(p->root, "etc/os-release", &n);
	if (rel) {
		mh_sl rest = {rel, n}, line;
		while (mh_hf_line(&rest, &line)) {
			if (line.n >= 12 && !memcmp(line.p, "PRETTY_NAME=", 12)) {
				mh_sl v = {line.p + 12, line.n - 12};
				while (v.n > 0 && v.p[0] == '"') {
					v.p++;
					v.n--;
				}
				while (v.n > 0 && v.p[v.n - 1] == '"')
					v.n--;
				os = json_stringn(v.p, v.n);
				break;
			}
		}
		free(rel);
	}
	/* rd() avant trimmed() : l'ordre d'évaluation des arguments n'est pas fixé en C */
	char *m = rd(p->proc, "device-tree/model", &n);
	if (!m)
		m = rd(p->sys, "firmware/devicetree/base/model", &n);
	json_t *model = trimmed(m, n, true);
	char *kr = rd(p->proc, "sys/kernel/osrelease", &n);
	json_t *kernel = trimmed(kr, n, false);
	char *hn = rd(p->proc, "sys/kernel/hostname", &n);
	json_t *host = trimmed(hn, n, false);
	size_t ncpu = 0;
	char *ci = rd(p->proc, "cpuinfo", &n);
	if (ci) {
		mh_sl rest = {ci, n}, line;
		while (mh_hf_line(&rest, &line))
			if (line.n >= 9 && !memcmp(line.p, "processor", 9))
				ncpu++;
		free(ci);
	}
	uint64_t mt;
	json_t *mem = mh_ha_meminfo(p, "MemTotal", &mt) ? ju64(mt) : json_null();
#if defined(__x86_64__)
	const char *arch = "x86_64";
#elif defined(__aarch64__)
	const char *arch = "aarch64";
#elif defined(__arm__)
	const char *arch = "arm";
#elif defined(__riscv) && __riscv_xlen == 64
	const char *arch = "riscv64";
#else
	const char *arch = "unknown";
#endif
	return json_pack("{s:o, s:o, s:o, s:o, s:I, s:o, s:o, s:s, s:s}", "hostname", host, "os", os, "kernel", kernel,
			 "model", model, "cpus", (json_int_t)ncpu, "mem_total_bytes", mem, "docker", docker_version(p),
			 "hub_version", MH_VERSION, "arch", arch);
}

/* ------------------------------------------------------------------ demande d'action (propre au C) */

static bool demande_retirer(const char *state, const char *nom)
{
	char *f = mh_hf_join(state, nom);
	bool fait = f && unlink(f) == 0;
	free(f);
	return fait;
}

static bool demande_mot(const json_t *v, size_t max, const char *permis)
{
	if (!json_is_string(v))
		return false;
	const char *s = json_string_value(v);
	size_t n = json_string_length(v);
	if (n == 0 || n > max || strlen(s) != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!strchr(permis, s[i]))
			return false;
	return true;
}

int mh_ha_demande(const char *state, const json_t *demande, char *dernier, size_t n)
{
	static const char DATE[] = "0123456789-:.TZ";
	if (!state || !dernier || n == 0)
		return -1;
	if (!json_is_object(demande)) {
		bool a = demande_retirer(state, "request.json");
		bool b = demande_retirer(state, "request");
		return demande && !json_is_null(demande) ? -1 : (a || b) ? 2 : 0;
	}
	const json_t *action = json_object_get(demande, "action"), *id = json_object_get(demande, "id");
	const char *act = json_string_value(action);
	bool connue = act && (!strcmp(act, "upgrade") || !strcmp(act, "prune") || !strcmp(act, "hub-update") ||
			      !strcmp(act, "reboot") || !strcmp(act, MH_VH_RECHERCHE) || mh_vh_demandee(act));
	const json_t *qui = json_object_get(demande, "requested_by");
	if (!connue || !demande_mot(id, 40, DATE) || !demande_mot(json_object_get(demande, "requested_at"), 40, DATE) ||
	    !demande_mot(json_object_get(demande, "not_after"), 40, DATE) ||
	    (qui && !json_is_null(qui) && (!json_is_string(qui) || json_string_length(qui) > 128))) {
		/* Illisible : rien n'est exécuté sur la foi d'un ancien fichier. */
		demande_retirer(state, "request.json");
		demande_retirer(state, "request");
		return -1;
	}
	demande_retirer(state, "request");
	if (!strcmp(dernier, json_string_value(id)))
		return 0;
	json_t *copie = json_pack("{s:s, s:O, s:O, s:O, s:O}", "action", act, "id", id, "requested_at",
				  json_object_get(demande, "requested_at"), "not_after", json_object_get(demande, "not_after"),
				  "requested_by", qui && json_is_string(qui) ? qui : json_null());
	char *texte = copie ? json_dumps(copie, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(copie);
	char *tmp = mh_hf_join(state, ".request.json.tmp");
	char *fin = mh_hf_join(state, "request.json");
	int rc = -1;
	if (texte && tmp && fin) {
		unlink(tmp);
		int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
		if (fd >= 0) {
			size_t len = strlen(texte), off = 0;
			bool ok = true;
			while (ok && off < len) {
				ssize_t k = write(fd, texte + off, len - off);
				if (k < 0 && errno == EINTR)
					continue;
				ok = k > 0;
				if (ok)
					off += (size_t)k;
			}
			ok = ok && fsync(fd) == 0;
			ok = close(fd) == 0 && ok;
			if (ok && rename(tmp, fin) == 0) {
				snprintf(dernier, n, "%s", json_string_value(id));
				rc = 1;
			} else {
				unlink(tmp);
			}
		}
	}
	if (rc != 1)
		demande_retirer(state, "request.json"); /* jamais une demande périmée à la place */
	free(texte);
	free(tmp);
	free(fin);
	return rc;
}
