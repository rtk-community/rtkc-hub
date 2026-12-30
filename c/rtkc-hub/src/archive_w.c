/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Écriture de l'archive RTCM (crates/hub/src/archive.rs : Archiver, purge, compress_closed),
 * voir archive.h. Les appels système suivent ceux de la bibliothèque standard de Rust
 * (create_dir_all, OpenOptions, remove_dir_all, fs::read, File::create, sync_all, rename), les
 * erreurs sont écrites comme io::Error (« No such file or directory (os error 2) »), les chemins
 * comme Path::display (from_utf8_lossy) ; les noms de jour sont lus comme
 * horodate::parse_date(nom, "%Y%m%d") (chrono) et les heures comme str::parse::<u32>.
 */
#include "archive.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "chrono.h"
#include "disque_reserve.h"
#include "gz.h"
#include "text.h"

/* Bornes de horodate (années −262 143 à 262 142). */
#define ANNEE_MIN (-262143)
#define ANNEE_MAX 262142
#define BORNE_MIN_S (-8334601228800LL)
#define BORNE_MAX_S 8210266876799LL

/* ------------------------------------------------------------------ chemins */

/* Path::join : `b` relatif, sans « / » de tête. Rend un texte alloué (ou nullptr). */
static char *join(const char *a, const char *b)
{
	mh_buf o;
	mh_buf_init(&o, 0);
	size_t n = strlen(a);
	mh_buf_puts(&o, a);
	if (n && a[n - 1] != '/')
		mh_buf_putc(&o, '/');
	mh_buf_puts(&o, b);
	if (mh_buf_failed(&o) || !o.data) {
		mh_buf_free(&o);
		return nullptr;
	}
	return mh_buf_steal(&o, nullptr);
}

/* io::Error d'un code errno, comme Display de Rust. */
static void io_err(int e, char *out, size_t n)
{
	snprintf(out, n, "%s (os error %d)", strerror(e), e);
}

static void warn(mh_arch_warn_fn fn, void *ctx, const char *fmt_prefix, const char *path, const char *err)
{
	if (!fn)
		return;
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_puts(&m, fmt_prefix);
	if (path)
		mh_utf8_lossy(path, strlen(path), &m); /* Path::display */
	mh_buf_puts(&m, " : ");
	mh_buf_puts(&m, err);
	if (!mh_buf_failed(&m) && m.data)
		fn(ctx, m.data);
	mh_buf_free(&m);
}

/* hour_path : <dir>/<mp>/AAAAMMJJ/HH.rtcm3, date et heure UTC de `t` (secondes Unix). */
static char *hour_path(const char *dir, const char *mp, int64_t t)
{
	int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
	int64_t y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	int64_t h = (t - days * 86400) / 3600;
	char tail[96];
	/* format!("{:04}{:02}{:02}") : largeur avec le signe, comme printf */
	snprintf(tail, sizeof tail, "%04lld%02lld%02lld/%02lld.rtcm3", (long long)y, (long long)m, (long long)d,
		 (long long)h);
	char *a = join(dir, mp);
	char *p = a ? join(a, tail) : nullptr;
	free(a);
	return p;
}

/* Path::parent (lexical) : rend un texte alloué ; *none si le chemin n'a pas de parent. */
static char *parent_of(const char *p, bool *none)
{
	size_t n = strlen(p);
	*none = false;
	while (n > 1 && p[n - 1] == '/')
		n--;
	if ((n == 1 && p[0] == '/') || n == 0) {
		*none = true;
		return nullptr;
	}
	while (n > 0 && p[n - 1] != '/')
		n--;
	while (n > 1 && p[n - 1] == '/')
		n--;
	char *r = malloc(n + 1);
	if (r) {
		memcpy(r, p, n);
		r[n] = 0;
	}
	return r;
}

static bool is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* fs::create_dir_all (DirBuilder::create_dir_all, mode 0777) : 0, ou -1 et errno (ou *uncat :
 * « failed to create whole tree »). */
static int create_dir_all(const char *p, bool *uncat)
{
	if (!*p)
		return 0;
	if (mkdir(p, 0777) == 0)
		return 0;
	if (errno != ENOENT) {
		int e = errno;
		if (is_dir(p))
			return 0;
		errno = e;
		return -1;
	}
	bool none;
	char *par = parent_of(p, &none);
	if (none) {
		*uncat = true;
		return -1;
	}
	if (!par) {
		errno = ENOMEM;
		return -1;
	}
	int r = create_dir_all(par, uncat);
	free(par);
	if (r)
		return -1;
	if (mkdir(p, 0777) == 0)
		return 0;
	int e = errno;
	if (is_dir(p))
		return 0;
	errno = e;
	return -1;
}

/* write_all : 0, ou -1 et errno (0 : « failed to write whole buffer »). */
static int write_all(int fd, const void *d, size_t n)
{
	const char *p = d;
	while (n) {
		ssize_t k = write(fd, p, n);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (k == 0) {
			errno = 0;
			return -1;
		}
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

/* ------------------------------------------------------------------ Archiver */

bool mh_archiver_new(mh_archiver *a, const char *dir, const char *mp)
{
	memset(a, 0, sizeof *a);
	a->fd = -1;
	if (!mh_archive_safe_mount(mp, strlen(mp)))
		return false;
	a->dir = strdup(dir);
	a->mp = strdup(mp);
	if (!a->dir || !a->mp) {
		mh_archiver_free(a);
		return false;
	}
	return true;
}

void mh_archiver_free(mh_archiver *a)
{
	if (a->fd >= 0)
		close(a->fd);
	free(a->dir);
	free(a->mp);
	free(a->cur);
	memset(a, 0, sizeof *a);
	a->fd = -1;
}

void mh_archiver_quitter(mh_archiver *a)
{
	if (a->fd >= 0)
		close(a->fd);
	a->fd = -1;
}

void mh_archiver_fermer(mh_archiver *a)
{
	mh_archiver_quitter(a);
	free(a->cur);
	a->cur = nullptr;
}

bool mh_archiver_effacee(const mh_archiver *a)
{
	struct stat st;
	if (a->fd >= 0)
		return fstat(a->fd, &st) == 0 && st.st_nlink == 0;
	if (!a->cur || stat(a->cur, &st) == 0 || errno != ENOENT)
		return false;
	mh_buf gz;
	mh_buf_init(&gz, 0);
	mh_buf_puts(&gz, a->cur);
	mh_buf_puts(&gz, ".gz");
	bool parti = !mh_buf_failed(&gz) && stat(gz.data, &st) != 0 && errno == ENOENT;
	mh_buf_free(&gz);
	return parti;
}

void mh_archiver_push(mh_archiver *a, const void *data, size_t n, int64_t now_s, mh_arch_warn_fn fn, void *ctx)
{
	char *p = hour_path(a->dir, a->mp, now_s);
	if (!p) {
		a->errors++;
		return;
	}
	if (a->fd < 0 || !a->cur || strcmp(a->cur, p)) {
		mh_archiver_fermer(a);
		bool none, uncat = false;
		char *par = parent_of(p, &none);
		int rc = 0, e = 0;
		if (!none) {
			if (!par) {
				rc = -1;
				e = ENOMEM;
			} else if (create_dir_all(par, &uncat) != 0) {
				rc = -1;
				e = errno;
			}
		}
		free(par);
		int fd = -1;
		if (rc == 0) {
			fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
			if (fd < 0) {
				rc = -1;
				e = errno;
			}
		}
		if (rc != 0) {
			a->errors++;
			if (a->errors % 100 == 1) {
				char err[256];
				if (uncat)
					snprintf(err, sizeof err, "failed to create whole tree");
				else
					io_err(e, err, sizeof err);
				char pre[128];
				snprintf(pre, sizeof pre, "archive %s", a->mp);
				warn(fn, ctx, pre, nullptr, err);
			}
			free(p);
			return;
		}
		a->fd = fd;
		a->cur = p;
		p = nullptr;
	}
	free(p);
	if (a->fd >= 0) {
		if (write_all(a->fd, data, n) == 0) {
			a->bytes += n;
		} else {
			char err[256];
			if (errno == 0)
				snprintf(err, sizeof err, "failed to write whole buffer");
			else
				io_err(errno, err, sizeof err);
			mh_archiver_fermer(a);
			a->errors++;
			if (a->errors % 100 == 1) {
				char pre[128];
				snprintf(pre, sizeof pre, "archive %s", a->mp);
				warn(fn, ctx, pre, nullptr, err);
			}
		}
	}
}

/* ------------------------------------------------------------------ purge */

/* remove_dir_all_recursive de std (unix) : 0, ou -1 et errno. */
static int rm_rec(int parent, const char *name, bool root)
{
	int fd = openat(parent, name, O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOTDIR || errno == ELOOP) {
			if (root)
				return -1;
			return unlinkat(parent, name, 0);
		}
		return -1;
	}
	DIR *d = fdopendir(fd);
	if (!d) {
		int e = errno;
		close(fd);
		errno = e;
		return -1;
	}
	struct dirent *de;
	for (;;) {
		errno = 0;
		de = readdir(d);
		if (!de) {
			if (errno) {
				int e = errno;
				closedir(d);
				errno = e;
				return -1;
			}
			break;
		}
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		/* is_dir(&child) : d_type n'est pas POSIX, fstatat sans suivre les liens le remplace ;
		 * type inconnu : on descend (rm_rec efface un non-dossier) */
		int r;
		struct stat cs;
		if (fstatat(dirfd(d), de->d_name, &cs, AT_SYMLINK_NOFOLLOW) != 0 || S_ISDIR(cs.st_mode))
			r = rm_rec(dirfd(d), de->d_name, false);
		else
			r = unlinkat(dirfd(d), de->d_name, 0);
		if (r != 0 && errno != ENOENT) {
			int e = errno;
			closedir(d);
			errno = e;
			return -1;
		}
	}
	closedir(d);
	if (unlinkat(parent, name, AT_REMOVEDIR) != 0 && errno != ENOENT)
		return -1;
	return 0;
}

/* fs::remove_dir_all : un lien symbolique est effacé lui-même, sans être suivi. */
static int remove_dir_all(const char *p)
{
	struct stat st;
	if (lstat(p, &st) != 0)
		return -1;
	if (S_ISLNK(st.st_mode))
		return unlink(p);
	return rm_rec(AT_FDCWD, p, true);
}

/* Instant `t` (secondes) en AAAAMMJJ, comme format("%Y%m%d") de horodate. */
static void ymd(int64_t t, char out[32])
{
	int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
	int64_t y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	if (y >= 0 && y < 10000)
		snprintf(out, 32, "%04lld%02lld%02lld", (long long)y, (long long)m, (long long)d);
	else
		snprintf(out, 32, "%+05lld%02lld%02lld", (long long)y, (long long)m, (long long)d);
}

int mh_archive_purge(const char *dir, int64_t days, int64_t now_s, size_t *removed)
{
	*removed = 0;
	/* Duration::days(days) puis now - durée : le Rust s'arrête en erreur hors bornes */
	int64_t span, lim;
	if (__builtin_mul_overflow(days, (int64_t)86400, &span) || __builtin_sub_overflow(now_s, span, &lim) ||
	    lim < BORNE_MIN_S || lim > BORNE_MAX_S)
		return MH_ARCH_PANIC;
	char limit[32];
	ymd(lim, limit);
	DIR *bases = opendir(dir);
	if (!bases)
		return 0;
	struct dirent *b;
	while ((b = readdir(bases))) {
		if (!strcmp(b->d_name, ".") || !strcmp(b->d_name, ".."))
			continue;
		char *bp = join(dir, b->d_name);
		DIR *dd = bp ? opendir(bp) : nullptr;
		if (!dd) {
			free(bp);
			continue;
		}
		struct dirent *d;
		while ((d = readdir(dd))) {
			const char *nm = d->d_name;
			if (strlen(nm) != 8 || strspn(nm, "0123456789") != 8 || strcmp(nm, limit) >= 0)
				continue;
			char *dp = join(bp, nm);
			if (dp && remove_dir_all(dp) == 0)
				(*removed)++;
			free(dp);
		}
		closedir(dd);
		free(bp);
	}
	closedir(bases);
	return 0;
}

/* ------------------------------------------------------------------ compress_closed */

/* nombre de lecture.rs (scan::number) : de min à max chiffres ASCII ; 0 ou -1. */
static int nombre(const char **s, const char *end, size_t mn, size_t mx, int64_t *v)
{
	size_t len = (size_t)(end - *s);
	if (len < mn)
		return -1;
	int64_t n = 0;
	size_t i = 0;
	for (; i < mx && i < len; i++) {
		char c = (*s)[i];
		if (c < '0' || c > '9') {
			if (i < mn)
				return -1;
			break;
		}
		if (__builtin_mul_overflow(n, (int64_t)10, &n) || __builtin_add_overflow(n, (int64_t)(c - '0'), &n))
			return -1;
	}
	*s += i;
	*v = n;
	return 0;
}

/* str::trim_start (propriété Unicode White_Space), texte UTF-8 valide. */
static const char *trim_start(const char *s, const char *end)
{
	while (s < end) {
		const unsigned char *u = (const unsigned char *)s;
		uint32_t c;
		size_t k;
		if (u[0] < 0x80) {
			c = u[0];
			k = 1;
		} else if (u[0] < 0xe0) {
			c = (uint32_t)(u[0] & 0x1f) << 6 | (u[1] & 0x3f);
			k = 2;
		} else if (u[0] < 0xf0) {
			c = (uint32_t)(u[0] & 0x0f) << 12 | (uint32_t)(u[1] & 0x3f) << 6 | (u[2] & 0x3f);
			k = 3;
		} else {
			c = (uint32_t)(u[0] & 0x07) << 18 | (uint32_t)(u[1] & 0x3f) << 12 | (uint32_t)(u[2] & 0x3f) << 6 |
			    (u[3] & 0x3f);
			k = 4;
		}
		if (!mh_uni_space(c))
			break;
		s += k;
	}
	return s;
}

/* UTF-8 valide (sinon to_string_lossy y met U+FFFD, et la lecture échoue). */
static bool utf8_ok(const char *s)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	size_t n = strlen(s);
	mh_utf8_lossy(s, n, &b);
	bool ok = !mh_buf_failed(&b) && b.len == n && (n == 0 || !memcmp(b.data, s, n));
	mh_buf_free(&b);
	return ok;
}

static bool leap(int64_t y)
{
	return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
}

/* parse_date(nom, "%Y%m%d") : vrai et la date si le nom en est une. */
static bool parse_day(const char *nm, int64_t *y, int64_t *m, int64_t *d)
{
	if (!utf8_ok(nm))
		return false;
	const char *s = nm, *end = nm + strlen(nm);
	s = trim_start(s, end);
	int64_t a;
	if (s < end && *s == '-') {
		s++;
		if (nombre(&s, end, 1, SIZE_MAX, &a) != 0)
			return false;
		a = -a;
	} else if (s < end && *s == '+') {
		s++;
		if (nombre(&s, end, 1, SIZE_MAX, &a) != 0)
			return false;
	} else if (nombre(&s, end, 1, 4, &a) != 0) {
		return false;
	}
	if (a < INT32_MIN || a > INT32_MAX)
		return false;
	int64_t mo, j;
	s = trim_start(s, end);
	if (nombre(&s, end, 1, 2, &mo) != 0 || mo < 1 || mo > 12)
		return false;
	s = trim_start(s, end);
	if (nombre(&s, end, 1, 2, &j) != 0 || j < 1 || j > 31)
		return false;
	if (s != end)
		return false;
	if (a < ANNEE_MIN || a > ANNEE_MAX)
		return false;
	static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	int64_t lim = dm[mo - 1] + (mo == 2 && leap(a));
	if (j > lim)
		return false;
	*y = a;
	*m = mo;
	*d = j;
	return true;
}

/* nom.strip_suffix(".rtcm3") puis parse::<u32>() < 24 */
static bool parse_hour(const char *nm, int64_t *h)
{
	if (!utf8_ok(nm))
		return false;
	size_t n = strlen(nm);
	if (n < 6 || strcmp(nm + n - 6, ".rtcm3"))
		return false;
	const char *s = nm, *end = nm + n - 6;
	if (s < end && *s == '+')
		s++;
	if (s == end)
		return false;
	uint64_t v = 0;
	for (; s < end; s++) {
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (uint64_t)(*s - '0');
		if (v > UINT32_MAX)
			return false;
	}
	if (v >= 24)
		return false;
	*h = (int64_t)v;
	return true;
}

/* fs::read : 0, ou -1 et errno. */
static int read_all(const char *p, mh_buf *out)
{
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	char tmp[65536];
	for (;;) {
		ssize_t k = read(fd, tmp, sizeof tmp);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			int e = errno;
			close(fd);
			errno = e;
			return -1;
		}
		if (k == 0)
			break;
		mh_buf_put(out, tmp, (size_t)k);
	}
	close(fd);
	if (mh_buf_failed(out)) {
		errno = ENOMEM;
		return -1;
	}
	return 0;
}

/* La fermeture de compress_closed pour une heure : 0 et les octets gagnés, ou -1 et l'erreur. */
static int compress_one(const char *src, const char *dst, const char *tmp, uint64_t *saved, char *err, size_t el)
{
	mh_buf raw, gz;
	mh_buf_init(&raw, MH_ARCHIVE_HOUR_MAX);
	mh_buf_init(&gz, MH_ARCHIVE_HOUR_MAX);
	int rc = -1, fd = -1;
	if (read_all(src, &raw) != 0) {
		io_err(errno, err, el);
		goto out;
	}
	if (mh_gzip_flate2(raw.data ? raw.data : "", raw.len, &gz) != 0) {
		io_err(ENOMEM, err, el);
		goto out;
	}
	/* Les deux fichiers existent ensemble un instant : l'heure attend que la place revienne. */
	if (!mh_reserve_permet(tmp, gz.len)) {
		snprintf(err, el, "%s", MH_RESERVE_TEXTE);
		goto out;
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
	if (fd < 0) {
		io_err(errno, err, el);
		goto out;
	}
	if (write_all(fd, gz.data ? gz.data : "", gz.len) != 0) {
		/* flate2 (zio::Writer::dump) : ErrorKind::WriteZero, écrit « write zero » */
		if (errno == 0)
			snprintf(err, el, "write zero");
		else
			io_err(errno, err, el);
		goto out;
	}
	if (fsync(fd) != 0) {
		io_err(errno, err, el);
		goto out;
	}
	close(fd);
	fd = -1;
	if (rename(tmp, dst) != 0 || unlink(src) != 0) {
		io_err(errno, err, el);
		goto out;
	}
	struct stat st;
	if (stat(dst, &st) != 0) {
		io_err(errno, err, el);
		goto out;
	}
	uint64_t after = (uint64_t)st.st_size;
	*saved = raw.len > after ? raw.len - after : 0;
	rc = 0;
out:
	if (fd >= 0)
		close(fd);
	mh_buf_free(&raw);
	mh_buf_free(&gz);
	return rc;
}

int mh_archive_compress_closed(const char *dir, int64_t now_s, size_t *count, uint64_t *saved_total, mh_arch_warn_fn fn,
			       void *ctx)
{
	*count = 0;
	*saved_total = 0;
	/* now - 2 h */
	int64_t limit;
	if (__builtin_sub_overflow(now_s, (int64_t)7200, &limit) || limit < BORNE_MIN_S)
		return MH_ARCH_PANIC;
	DIR *bases = opendir(dir);
	if (!bases)
		return 0;
	int rc = 0;
	struct dirent *b;
	while (rc == 0 && (b = readdir(bases))) {
		if (!strcmp(b->d_name, ".") || !strcmp(b->d_name, ".."))
			continue;
		char *bp = join(dir, b->d_name);
		DIR *days = bp ? opendir(bp) : nullptr;
		if (!days) {
			free(bp);
			continue;
		}
		struct dirent *d;
		while (rc == 0 && (d = readdir(days))) {
			if (!strcmp(d->d_name, ".") || !strcmp(d->d_name, ".."))
				continue;
			int64_t y, m, dd;
			if (!parse_day(d->d_name, &y, &m, &dd))
				continue;
			char *dp = join(bp, d->d_name);
			DIR *files = dp ? opendir(dp) : nullptr;
			if (!files) {
				free(dp);
				continue;
			}
			struct dirent *f;
			while ((f = readdir(files))) {
				if (!strcmp(f->d_name, ".") || !strcmp(f->d_name, ".."))
					continue;
				int64_t h;
				if (!parse_hour(f->d_name, &h))
					continue;
				/* start + 1 h : le Rust s'arrête en erreur au-delà de la borne haute */
				if (y == ANNEE_MAX && m == 12 && dd == 31 && h == 23) {
					rc = MH_ARCH_PANIC;
					break;
				}
				int64_t start = mh_days_from_civil(y, m, dd) * 86400 + h * 3600;
				if (start + 3600 > limit)
					continue;
				char *src = join(dp, f->d_name);
				mh_buf nb;
				mh_buf_init(&nb, 0);
				mh_buf_puts(&nb, src ? src : "");
				mh_buf_puts(&nb, ".gz");
				char *dst = (!src || mh_buf_failed(&nb)) ? nullptr : mh_buf_steal(&nb, nullptr);
				mh_buf_free(&nb);
				char *tmp = nullptr;
				if (dst) {
					size_t l = strlen(dst);
					tmp = malloc(l + 5);
					if (tmp)
						snprintf(tmp, l + 5, "%s.tmp", dst); /* with_extension("gz.tmp") */
				}
				if (!src || !dst || !tmp) {
					free(src);
					free(dst);
					free(tmp);
					rc = -1;
					break;
				}
				struct stat st;
				if (stat(dst, &st) == 0) {
					/* compressé puis interrompu avant l'effacement : la copie est complète */
					(void)unlink(src);
				} else {
					uint64_t s = 0;
					char err[512];
					if (compress_one(src, dst, tmp, &s, err, sizeof err) == 0) {
						(*count)++;
						*saved_total += s;
					} else {
						(void)unlink(tmp);
						if (strcmp(err, MH_RESERVE_TEXTE) != 0) /* dit une fois par mh-qc */
							warn(fn, ctx, "archive : compression de ", src, err);
					}
				}
				free(src);
				free(dst);
				free(tmp);
			}
			closedir(files);
			free(dp);
		}
		closedir(days);
		free(bp);
	}
	closedir(bases);
	return rc;
}
