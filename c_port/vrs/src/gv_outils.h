/* Outils internes des commandes de gnss-vrs (lot 3b) : formats Rust qui manquent à ge_text.h,
 * chemins (`Path::join`, `display`), fichiers (`fs::read`, `fs::write`, `is_file`) et texte des
 * erreurs d'entrée/sortie de la bibliothèque standard Rust (« … (os error N) »), options
 * `--cle valeur` rangées comme un `BTreeMap<String, String>`. */
#ifndef GV_OUTILS_H
#define GV_OUTILS_H

#include <stddef.h>
#include <stdint.h>

#include "../../engine/src/ge_text.h"
#include "gnss_engine/ge_products.h" /* ge_string */

/* `{:.p}` d'un f64, sans largeur. */
void gv_ds_f(ge_ds *d, double v, int prec);
/* `{:+.p}` : « + » devant tout ce qui n'est ni négatif ni NaN. */
void gv_ds_plus(ge_ds *d, double v, int prec);
/* `{:?}` d'un f64 (`Debug`) : la représentation la plus courte, « .0 » ajouté à un entier,
 * notation exponentielle (« 1e-5 », « 1.5e16 ») sous 1e-4 et dès 1e16 en valeur absolue. */
void gv_ds_dbg(ge_ds *d, double v);
/* `{}` d'un entier. */
void gv_ds_u(ge_ds *d, uint64_t v);
void gv_ds_i(ge_ds *d, int64_t v);
/* Chaîne C, ou tranche. */
static inline void gv_ds_s(ge_ds *d, const char *s) { ge_ds_cat(d, s); }
/* Rend la chaîne à l'appelant (GC_ERR_NOMEM et libère si la chaîne a manqué de mémoire). */
[[nodiscard]] int gv_ds_give(ge_ds *d, ge_string *out);
/* Remplace le contenu de *d par celui de *src (src est vidé). */
void gv_ds_move(ge_ds *d, ge_ds *src);

/* `Path::join(base, comp)` : `comp` absolu remplace, sinon « / » ajouté si `base` n'en finit
 * pas déjà (et n'est pas vide). */
void gv_chemin_joindre(ge_ds *out, ge_sv base, ge_sv comp);
/* `Path::is_file` (stat qui suit les liens, fichier ordinaire). */
bool gv_est_fichier(const char *chemin);
/* `{e}` d'une `std::io::Error` d'origine système : « texte (os error N) ». */
void gv_ds_io(ge_ds *d, int errnum);

/* `fs::read` puis `String::from_utf8_lossy` : GC_OK (*texte) ou GC_ERR_DOMAIN, *err =
 * « chemin : erreur ». `chemin` en UTF-8, terminé par NUL. */
[[nodiscard]] int gv_lire_texte(const char *chemin, ge_string *texte, ge_ds *err);
/* `fs::write` : GC_OK ou GC_ERR_DOMAIN (*err = « chemin : erreur »). */
[[nodiscard]] int gv_ecrire_fichier(const char *chemin, const char *data, size_t n, ge_ds *err);

/* Fichier ouvert en écriture (`File::create`), écritures dont l'erreur est ignorée
 * (`let _ = writeln!(f, …)`). */
typedef struct {
    int fd;
} gv_fichier;
[[nodiscard]] int gv_fichier_creer(gv_fichier *f, const char *chemin, ge_ds *err);
void gv_fichier_ecrire(gv_fichier *f, const char *data, size_t n);
void gv_fichier_fermer(gv_fichier *f);

/* Options `--cle valeur` (dernière valeur gardée), dans l'ordre des clés. */
typedef struct {
    ge_sv cle, valeur;
} gv_option;
typedef struct {
    gv_option *v;
    size_t n, cap;
} gv_options;
void gv_options_free(gv_options *o);
/* Insère ou remplace. GC_OK ou GC_ERR_NOMEM. */
[[nodiscard]] int gv_options_mettre(gv_options *o, ge_sv cle, ge_sv valeur);
/* nullptr si absente. */
const ge_sv *gv_options_lire(const gv_options *o, const char *cle);

/* Fin de ligne : écrit `d` sur la sortie standard (ou d'erreur) d'un seul tenant. */
void gv_sortie(const ge_ds *d);
void gv_sortie_erreur(const ge_ds *d);

#endif
