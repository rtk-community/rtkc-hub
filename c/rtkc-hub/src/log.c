#include "log.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mh_common.h"

static mh_log_level level = MH_LOG_INFO;
static bool off; /* mh_log_off : rien sur stderr */

void mh_log_off(void)
{
	off = true;
}

void mh_log_init(void)
{
	const char *v = getenv("MH_LOG");
	if (!v)
		return;
	if (!strncmp(v, "error", 5))
		level = MH_LOG_ERROR;
	else if (!strncmp(v, "warn", 4))
		level = MH_LOG_WARN;
	else if (!strncmp(v, "info", 4))
		level = MH_LOG_INFO;
	else if (!strncmp(v, "debug", 5) || !strncmp(v, "trace", 5))
		level = MH_LOG_DEBUG;
}

int mh_log_enabled(mh_log_level l)
{
	return !off && l <= level;
}

static void (*_Atomic hook)(mh_log_level, const char *, const char *);

void mh_log_set_hook(void (*h)(mh_log_level l, const char *file, const char *msg))
{
	atomic_store(&hook, h);
}

__attribute__((format(printf, 3, 0))) static void vlog(mh_log_level l, const char *file, const char *fmt, va_list ap)
{
	static const char *names[] = {"ERROR", " WARN", " INFO", "DEBUG"};
	void (*h)(mh_log_level, const char *, const char *) = file ? atomic_load(&hook) : nullptr;
	if ((l > level || off) && !(h && l <= MH_LOG_WARN))
		return;
	struct timespec ts;
	struct tm tm;
	clock_gettime(CLOCK_REALTIME, &ts);
	gmtime_r(&ts.tv_sec, &tm);
	char msg[8192];
	vsnprintf(msg, sizeof msg, fmt, ap);
	if (h && l <= MH_LOG_WARN)
		h(l, file, msg);
	if (l > level || off)
		return;
	/* Caractères de contrôle remplacés : une valeur venue du réseau ne forge pas de ligne. */
	for (char *p = msg; *p; p++)
		if ((unsigned char)*p < 0x20)
			*p = '?';
	fprintf(stderr, "%04d-%02d-%02dT%02d:%02d:%02d.%06ldZ %s %.*s\n", tm.tm_year + 1900,
		tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000,
		names[l], 2047, msg);
}

void mh_log(mh_log_level l, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vlog(l, nullptr, fmt, ap);
	va_end(ap);
}

void mh_log_at(mh_log_level l, const char *file, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vlog(l, file, fmt, ap);
	va_end(ap);
}
