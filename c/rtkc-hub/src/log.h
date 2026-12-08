/*
 * Journal du hub C (stderr), sans secret : on ne journalise jamais une requête entière, un corps,
 * un en-tête Authorization ou Cookie, ni les paramètres de requête (position d'un rover, R10 ;
 * jeton ?token=) ; seulement la méthode et le chemin, comme le TraceLayer du hub Rust.
 * Niveau : MH_LOG (error, warn, info, debug ; défaut info).
 */
#ifndef MH_LOG_H
#define MH_LOG_H

typedef enum { MH_LOG_ERROR = 0, MH_LOG_WARN, MH_LOG_INFO, MH_LOG_DEBUG } mh_log_level;

void mh_log_init(void);
/* Plus rien sur stderr (hubctl : le Rust n'y installe aucun journal, tracing reste muet). */
void mh_log_off(void);
int mh_log_enabled(mh_log_level l);
void mh_log(mh_log_level l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Idem, avec le fichier source : les erreurs et avertissements sont aussi remis au journal en base
 * (journal.c, reports.rs : origine « hub ») quand il est lancé. */
void mh_log_at(mh_log_level l, const char *file, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* Destinataire des erreurs et avertissements (message brut, avant le remplacement des caractères
 * de contrôle) ; nullptr : aucun. Appelé dans le fil qui journalise : ne doit pas journaliser. */
void mh_log_set_hook(void (*hook)(mh_log_level l, const char *file, const char *msg));

#define mh_error(...) mh_log_at(MH_LOG_ERROR, __FILE__, __VA_ARGS__)
#define mh_warn(...) mh_log_at(MH_LOG_WARN, __FILE__, __VA_ARGS__)
#define mh_info(...) mh_log(MH_LOG_INFO, __VA_ARGS__)
#define mh_debug(...) mh_log(MH_LOG_DEBUG, __VA_ARGS__)

#endif
