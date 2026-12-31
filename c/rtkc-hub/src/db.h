/*
 * Accès PostgreSQL (libpq) : groupe de connexions borné, requêtes préparées et paramétrées,
 * transactions. Remplace sqlx (crates/hub/src/db.rs).
 *
 * RÈGLE : une requête est TOUJOURS un littéral de chaîne du code source. La macro mh_q l'impose
 * à la compilation (« "" SQL "" » ne compile qu'avec un littéral) : impossible de lui passer un
 * tampon construit par snprintf ou par concaténation. Les valeurs passent en paramètres ($1, $2…).
 * Seule exception : les fichiers de migration, exécutés tels quels par migrate.c
 * (mh_db_exec_script), comme sqlx.
 *
 * Propriété : mh_db_acquire prête une connexion, mh_db_release la rend (une transaction restée
 * ouverte est annulée). Chaque PGresult rendu appartient à l'appelant (PQclear).
 */
#ifndef MH_DB_H
#define MH_DB_H

#include "compat.h"
#include <libpq-fe.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "attentes.h"

typedef struct mh_db_pool mh_db_pool;
typedef struct mh_db mh_db;

/* Ouvre le groupe (au plus `size` connexions) ; la première connexion est tentée 30 fois avec
 * reprise (1 s, doublée jusqu'à 10 s), comme db::connect. NULL si la base reste injoignable. */
NODISCARD mh_db_pool *mh_db_pool_open(const char *url, unsigned size);
void mh_db_pool_close(mh_db_pool *p);
const mh_attentes_sql *mh_db_attentes(const mh_db_pool *p);

/* Prête une connexion ; attend au plus `timeout_ms` (sqlx : 10 s). NULL si aucune. */
NODISCARD mh_db *mh_db_acquire(mh_db_pool *p, int timeout_ms);
void mh_db_release(mh_db_pool *p, mh_db *db);
PGconn *mh_db_conn(mh_db *db);

/* Paramètre texte (NULL = SQL NULL). Les types sont déduits par PostgreSQL ; `types` (OID) peut
 * les imposer quand la déduction est ambiguë. */
NODISCARD PGresult *mh_db_exec_(mh_db *db, const char *sql, int n, const char *const *vals,
		      const int *lens, const unsigned *types);

#define mh_q(db, SQL, n, vals, lens) mh_db_exec_((db), "" SQL "", (n), (vals), (lens), nullptr)
#define mh_qt(db, SQL, n, vals, lens, types) mh_db_exec_((db), "" SQL "", (n), (vals), (lens), (types))
/* Requête trop longue pour un littéral (plus de 4 000 octets) : tableau constant de src/sql_rust.h,
 * produit depuis le Rust et vérifié par make sql-rust-check. Le tableau de taille négative refuse un pointeur
 * (donc un texte construit à l'exécution) : seul un tableau de taille connue passe. */
#define mh_qa(db, ARR, n, vals, lens, types) \
	mh_db_exec_((db), (ARR) + 0 * sizeof(char[sizeof(ARR) > 4000 ? 1 : -1]), (n), (vals), (lens), (types))

/* Vrai si la requête a réussi (lignes ou commande). */
NODISCARD bool mh_db_ok(const PGresult *r);
/* Vrai si une écriture a été refusée faute de place (53100) depuis moins de 5 min, dans ce programme. */
NODISCARD bool mh_db_place_refusee(void);
/* SQLSTATE de l'erreur (« 23505 »…) ou "" */
const char *mh_db_state(const PGresult *r);

NODISCARD int mh_db_begin(mh_db *db);
NODISCARD int mh_db_commit(mh_db *db);
void mh_db_rollback(mh_db *db);

/* Script SQL de plusieurs instructions (protocole simple), réservé aux migrations. */
NODISCARD PGresult *mh_db_exec_script(mh_db *db, const char *script);

/* Une connexion hors du groupe (migrations, verrou consultatif) ; NULL si échec. */
NODISCARD mh_db *mh_db_connect_single(const char *url);
/* Même serveur et mêmes droits, base provisoire de restore.sh exclusivement. */
NODISCARD mh_db *mh_db_connect_restore(const char *url);
/* Idem, abandon si une adresse ne répond pas en `secondes` (2 au moins pour libpq). */
NODISCARD mh_db *mh_db_connect_single_delai(const char *url, unsigned secondes);
/* Idem, avec le même délai pour chaque requête (mh_q, mh_qt, mh_qa ; pas les transactions ni les
 * scripts) : une base qui ne répond plus rend NULL au bout de `secondes`, et la connexion est perdue
 * (mh_db_perdue, à fermer). La résolution du nom de la base, elle, n'a pas de délai dans libpq : ne
 * jamais l'appeler dans le fil réseau. */
NODISCARD mh_db *mh_db_connect_borne(const char *url, unsigned secondes);
NODISCARD bool mh_db_perdue(const mh_db *db);
void mh_db_close_single(mh_db *db);

/* Tableau PostgreSQL en texte (« {"a","b"} ») pour un paramètre text[] (OID 1009) : chaque
 * élément entre guillemets, « " » et « \\ » échappés. Erreur collante du tampon. */
void mh_pg_text_array(char *const *v, const size_t *len, size_t n, mh_buf *out);
/* Idem pour int8[] (OID 1016). */
void mh_pg_i64_array(const int64_t *v, size_t n, mh_buf *out);
#define MH_OID_TEXT_ARRAY 1009u
#define MH_OID_INT8_ARRAY 1016u

/* Écoute du canal « hub_events » (alerts::CHANNEL) sur une connexion hors du groupe : LISTEN,
 * descripteur à surveiller (libevent), puis lecture des notifications reçues (rappel pour chaque
 * charge utile). 0, ou -1 si la connexion est perdue (à rouvrir). */
NODISCARD int mh_db_listen(mh_db *db);
NODISCARD int mh_db_socket(mh_db *db);
NODISCARD int mh_db_notifications(mh_db *db, void (*cb)(const char *payload, void *arg), void *arg);

/* Valeurs : entier 64 bits d'une cellule (0 si NULL ou illisible). */
int64_t mh_db_i64(const PGresult *r, int row, int col);
bool mh_db_bool(const PGresult *r, int row, int col);

#endif
