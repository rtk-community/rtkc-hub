/* Fichiers du caster et rechargement (castercfg.rs) : voir castercfg.c. */
#ifndef MH_CASTERCFG_H
#define MH_CASTERCFG_H

#include <stddef.h>

#include "buf.h"
#include "castreg_reglages.h"
#include "compat.h"
#include "config.h"
#include "db.h"

#include "nom_flux.h"

void mh_str_line(const char *mp, const char *identifier, const char *network, const char *country,
		 double lat, double lon, mh_buf *out);
void mh_mark_ssr(const char *line, size_t n, mh_buf *out);
void mh_mark_no_near(const char *line, size_t n, mh_buf *out);
/* mark_set_aside(table, parse_set_aside(liste)) : lignes STR des bases mises de côté par le
 * service VRS (fichier VRS_BASES_ECARTEES, un nom par ligne, « # » commentaire) marquées
 * « no-near » ; le reste de la table tel quel. Résultat ajouté à out. */
void mh_mark_set_aside(const char *table, size_t tn, const char *list, size_t ln, mh_buf *out);
/* SHA-512 crypt (Drepper) : 0 et les 86 caractères de l'empreinte dans out, ou -1. */
NODISCARD int mh_sha512_crypt(const unsigned char *pw, size_t pl, const unsigned char *salt, size_t sl,
			      unsigned rounds, char out[87]);
void mh_auth_secret(bool hashed, const char *key, const char *user, const char *clear, mh_buf *out);
/* normalize_prefix : vrai et le préfixe canonique ajouté à out, ou faux. Les bits au-delà de la longueur
 * sont mis à zéro, et une IPv4 écrite en IPv6 (::ffff:a.b.c.d) redevient IPv4 (écarts voulus avec le Rust). */
NODISCARD bool mh_normalize_prefix(const char *p, size_t n, mh_buf *out);
/* prefix_contains */
NODISCARD bool mh_prefix_contains(const char *prefix, size_t pn, const char *ip, size_t in);

/* Quota d'ip_blocks d'une adresse sans limite et jamais bannie en entier par le caster, écrit « -1 »
 * dans la blocklist. La base et l'API refusent les nombres négatifs. */
#define MH_BLOC_SANS_LIMITE 2147483647
/* render, render_blocklist : 0, ou -1 et un message dans err. */
NODISCARD int mh_caster_render(mh_db *db, const mh_config *cfg, mh_buf *st, mh_buf *auth, char *err,
			       size_t el);
NODISCARD int mh_caster_render_blocklist(mh_db *db, const mh_config *cfg, mh_buf *out, char *err,
					 size_t el);
/* Mapi::reload : 0, ou -1 et le message du Rust dans err. */
NODISCARD int mh_caster_reload(const mh_config *cfg, char *err, size_t el);
/* Heure du dernier rechargement réussi gardée en base (settings « caster:dernier_rechargement »,
 * propre au hub C). */
void mh_caster_note_reload(mh_db *db);
/* Rechargement en attente (RELOAD_PENDING = true au démarrage du Rust) : 0, ou -1. */
NODISCARD int mh_caster_mark_pending(const mh_config *cfg);
/* Le caster n'a pas encore repris la dernière configuration écrite. */
NODISCARD bool mh_caster_pending(const mh_config *cfg);
/* Bloc « journal détaillé » du caster.yaml en service, propre au hub C : entre ses deux balises
 * (deploy/caster/caster.yaml, relu par deploy/caster/entrypoint.sh), la clé log_detail_file pour « 24 h »,
 * suivie de log_detail_keep pour « en permanence », rien s'il est éteint. `out` nullptr : contrôle seul.
 * 0, 1 (balises absentes, en double, ou autre chose entre elles) ou -1 (mémoire). */
#define MH_JOURNAL_DEBUT "# début : bloc du journal détaillé géré par le hub"
#define MH_JOURNAL_FIN "# fin : bloc du journal détaillé géré par le hub"
#define MH_JOURNAL_FICHIER "journal-detaille.log"
#define MH_JOURNAL_CLE "log_detail_file:  " MH_JOURNAL_FICHIER
#define MH_JOURNAL_GARDER "log_detail_keep:  true"
NODISCARD int mh_caster_bloc_journal(const char *yaml, size_t n, mh_detail d, mh_buf *out);
/* Bloc « correction GPS L2 » du même fichier, entre ses deux balises : la clé gps_l2py_correction si elle est
 * allumée, rien sinon. Mêmes retours que mh_caster_bloc_journal. */
#define MH_L2_DEBUT "# début : bloc de la correction GPS L2 géré par le hub"
#define MH_L2_FIN "# fin : bloc de la correction GPS L2 géré par le hub"
#define MH_L2_CLE "gps_l2py_correction: true"
NODISCARD int mh_caster_bloc_l2(const char *yaml, size_t n, bool allumee, mh_buf *out);
/* Journal détaillé demandé dans Vigie et encore en vigueur (mh_detail), ou -1 (base). */
NODISCARD int mh_caster_detail(mh_db *db);
/* Efface les fichiers de ce journal que `d` ne permet pas : ceux d'une autre forme, ceux ouverts il y a 28
 * jours ou plus (une ligne n'en passe ainsi pas 30, même si l'horloge a reculé de deux jours), et tous si l'un
 * d'eux est daté de plus d'un jour dans le futur : l'horloge a reculé, plus aucun âge n'est sûr. Le caster
 * le fait lui-même ; ceci vaut aussi quand il est arrêté. Rend le nombre d'effacements refusés. */
NODISCARD size_t mh_caster_journal_menage(const mh_config *cfg, mh_detail d, time_t maintenant);
/* castercfg::sync : 1 si rechargé, 0 si rien à faire, -1 et le message dans err. */
/* Faux si le dernier passage n'a pas pu régénérer rover.auth (l'ancien reste en service). */
bool mh_caster_rover_auth_ok(void);
/* Fichiers que le caster a refusés au dernier passage de ce fil, en clair ; vide sinon. Il garde alors
 * les anciens, le rechargement échoue et reste à refaire. */
const char *mh_caster_refuses(void);

/* État du dernier lot de ce fil. Une lecture incomplète ne résout pas une alerte en cours. */
typedef struct {
	bool mesure, refus;
	char texte[512];
} mh_caster_volume;
const mh_caster_volume *mh_caster_dernier_volume(void);

/* Déjà sous les verrous de synchronisation. Aucun fichier préparé avant le contrôle du lot. */
NODISCARD int mh_caster_publier_lot(const mh_config *cfg, const mh_buf *st, const mh_buf *auth, const mh_buf *bl,
				   const mh_buf *rauth, char *err, size_t el);

/* `fichier` (« blocklist », « source.auth », « rover_auth »…) est en service après un passage de ce fil
 * qui a rendu `sync` : vrai aussi quand le caster n'en a refusé que d'autres. */
NODISCARD bool mh_caster_repris(int sync, const char *fichier);
NODISCARD int mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t el);
/* Idem dans un programme neuf (hubctl caster-sync) : RELOAD_PENDING vaut true au démarrage d'un
 * processus Rust, donc le caster est rechargé même si aucun fichier n'a changé ; le fichier
 * « reload-pending » du dossier privé (prive.h) n'est retiré qu'après un rechargement réussi. */
NODISCARD int mh_caster_sync_forced(mh_db *db, const mh_config *cfg, char *err, size_t el);

#endif
