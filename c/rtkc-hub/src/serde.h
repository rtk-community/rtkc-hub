/*
 * Lecture d'un corps JSON comme l'extracteur Json d'axum 0.8 (serde_json + serde_path_to_error)
 * dans une structure plate (#[derive(Deserialize)] du hub) : mêmes acceptations, mêmes refus,
 * même message d'erreur au caractère près (« missing field `password` at line 1 column 16 »,
 * « username: invalid type: integer `5`, expected a string at line 1 column 13 »…).
 *
 * Les routes s'en servent par mh_body() (routes.h), qui produit aussi la réponse 400 du hub
 * (« corps de requête invalide : … », error.rs : Body<T>).
 */
#ifndef MH_SERDE_H
#define MH_SERDE_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>
#include <jansson.h>

#include "buf.h"

typedef enum {
	MH_T_STR,     /* String : obligatoire */
	MH_T_OPT_STR, /* Option<String> : absent ou null → absent */
	MH_T_I64,     /* i64 obligatoire */
	MH_T_OPT_I64,
	MH_T_BOOL,
	MH_T_OPT_BOOL,
	MH_T_OPT_I32,    /* Option<i32> → i */
	MH_T_OPT_F64,    /* Option<f64> → d (entier accepté, converti comme `as f64`) */
	MH_T_F64,        /* f64 obligatoire → d */
	MH_T_OPT_STRVEC, /* Option<Vec<String>> → sv, svl, nsv */
	MH_T_OPT_VALUE,  /* Option<serde_json::Value> → j (null → absent) */
	MH_T_STRUCT,     /* sous-structure obligatoire : sub, nsub, sub_name */
	MH_T_OPT_STRUCT, /* Option<sous-structure> */
	MH_T_U32,        /* u32 → i (obligatoire, ou défaut si dflt) */
	MH_T_U8,         /* u8 → i */
	MH_T_OPT_U8,     /* Option<u8> → i */
	MH_T_OPT_F64X3,  /* Option<[f64; 3]> → j (tableau de 3 réels) */
	MH_T_U16SET,     /* BTreeSet<u16> → j (tableau trié, sans doublon) */
	MH_T_U16U32MAP,  /* BTreeMap<u16, u32> (clés en texte) → j (objet clé texte → entier) */
	MH_T_OPT_VALUEVEC, /* Option<Vec<serde_json::Value>> → j (tableau) */
	MH_T_STRVEC,       /* Vec<String> (obligatoire, ou défaut si dflt) → sv, svl, nsv */
	MH_T_UTC,          /* DateTime<Utc> (chrono, lecture souple) → i (secondes), ns */
	MH_T_OPT_UTC,      /* Option<DateTime<Utc>> */
	MH_T_OPT_UUID,     /* Option<uuid::Uuid> → s (forme canonique, 36 caractères) */
	MH_T_STRUCTVEC,    /* Vec<sous-structure> (sub, nsub, sub_name, deny) → j : tableau d'objets
			    * {champ: valeur} (texte, liste de textes, entier, réel, booléen, valeur ;
			    * DateTime<Utc> : {"s": secondes, "ns": nanosecondes}) */
	MH_T_I32,          /* i32 obligatoire → i */
	MH_T_U64,          /* u64 obligatoire → u */
	MH_T_UUID,         /* uuid::Uuid obligatoire → s (forme canonique) */
	MH_T_U32VEC,       /* Vec<u32> obligatoire → j (tableau d'entiers) */
	MH_T_VALUE,        /* serde_json::Value obligatoire (null permis) → j */
	MH_T_ENUM,         /* énumération de variantes unitaires (rename_all) obligatoire : variants,
			    * nvariants → i (rang de la variante) */
	MH_T_U16,          /* u16 obligatoire → u */
	MH_T_USIZE,        /* usize obligatoire (64 bits) → u */
	MH_T_OPT_USIZE,    /* Option<usize> → u */
	MH_T_OPT_U32,      /* Option<u32> → u */
	MH_T_OPT_U64,      /* Option<u64> → u */
	MH_T_USIZEVEC,     /* Vec<usize> obligatoire → j (tableau d'entiers, u64 rangés tels quels dans
			    * json_int_t) */
	MH_T_F64X2,        /* [f64; 2] obligatoire → dv */
} mh_field_type;

typedef struct mh_field {
	const char *name;
	mh_field_type type;
	bool dflt; /* #[serde(default)] : peut manquer aussi dans la forme liste */
	bool c_seul; /* clé propre au hub C, en fin de tableau : hors de la forme liste, qui reste celle du Rust */
	bool deny; /* sous-structure en #[serde(deny_unknown_fields)] */
	/* sous-structure (MH_T_STRUCT, MH_T_OPT_STRUCT) : champs fournis par l'appelant */
	struct mh_field *sub;
	size_t nsub;
	const char *sub_name;
	/* MH_T_ENUM : noms des variantes (sérialisés), dans l'ordre de l'énumération Rust */
	const char *const *variants;
	size_t nvariants;
	/* résultats */
	bool present; /* présent et non null */
	bool null;    /* champ facultatif présent avec la valeur null (Option<Option<T>> de
		       * deserialize_with : absent → None, null → Some(None)) */
	char *s;      /* chaîne décodée (UTF-8 valide, peut contenir \0 : voir len), à libérer */
	size_t len;
	int64_t i;
	uint64_t u;   /* MH_T_U64 */
	bool b;
	double d;
	char **sv;    /* liste de chaînes (nsv éléments, longueurs dans svl), à libérer */
	size_t *svl;
	size_t nsv;
	json_t *j;    /* valeur JSON (relue comme serde_json::Value), à libérer */
	int32_t ns;   /* MH_T_UTC : nanosecondes */
	double dv[2]; /* MH_T_F64X2 */
} mh_field;

/* 0 si le corps se lit ; sinon -1 et le texte de l'erreur (body_text du rejet d'axum, sans le
 * préfixe du hub) dans `err`. `struct_name` sert au message d'un corps qui n'est pas un objet. */
NODISCARD int mh_serde_struct(const char *body, size_t n, const char *struct_name, mh_field *f, size_t nf,
		    mh_buf *err);
/* Idem pour une structure en #[serde(deny_unknown_fields)]. */
NODISCARD int mh_serde_struct_deny(const char *body, size_t n, const char *struct_name, mh_field *f, size_t nf,
				   mh_buf *err);
/* serde_json::from_slice::<T> seul (sans serde_path_to_error ni axum) : message de serde_json
 * tel quel (« missing field `x` at line 1 column 2 ») dans `err`. */
NODISCARD int mh_serde_struct_plain(const char *body, size_t n, const char *struct_name, mh_field *f, size_t nf,
				    bool deny, mh_buf *err);
/* Structure avec un champ #[serde(flatten)] : objet seulement ; les clés inconnues sont gardées,
 * dans l'ordre, en paires [clé, valeur] (Content de serde), et `flat` les lit après le contrôle
 * des champs obligatoires (0, ou -1 et le message de serde dans `msg`, rendu sans chemin à la
 * position de la fin de l'objet). */
NODISCARD int mh_serde_struct_flat(const char *body, size_t n, const char *struct_name, mh_field *f, size_t nf,
				   int (*flat)(const json_t *pairs, void *arg, mh_buf *msg), void *arg, mh_buf *err);
/* Body<serde_json::Value> : 0 et la valeur (à libérer), ou -1 et le texte de l'erreur. */
NODISCARD int mh_serde_value(const char *body, size_t n, json_t **out, mh_buf *err);
/* serde_json::from_value::<T>(v) pour une structure (sans position ni chemin dans le message ;
 * objets lus clés triées, comme une BTreeMap). Types de champs : ceux des règles du relais
 * (STR, OPT_STR, BOOL, OPT_F64, U32, U8, OPT_U8, OPT_F64X3, U16SET, U16U32MAP, STRUCT,
 * OPT_STRUCT). 0, ou -1 et le message dans `err` (résultats libérés). */
NODISCARD int mh_serde_struct_value(const json_t *v, const char *sname, mh_field *f, size_t nf, bool deny,
				    mh_buf *err);
/* serde_json::from_slice::<Value> seul (sans serde_path_to_error ni axum) : 0 et la valeur (à
 * libérer), ou -1 et le message de serde_json tel quel (« expected value at line 1 column 1 »). */
NODISCARD int mh_serde_value_plain(const char *body, size_t n, json_t **out, mh_buf *err);
/* Résultats d'une structure en objet JSON {champ: valeur} (comme les éléments de
 * MH_T_STRUCTVEC) ; nullptr si la mémoire manque. */
json_t *mh_fields_json(const mh_field *f, size_t nf);
/* Debug de &str (sans les guillemets), ajouté à `out`. */
void mh_str_debug(const char *p, size_t n, mh_buf *out);
/* Libère les résultats (récursivement pour les sous-structures). */
void mh_fields_free(mh_field *f, size_t nf);

/* axum : Content-Type « application/json » ou « application/<x>+json ». */
NODISCARD bool mh_json_content_type(const char *v, size_t n);

#endif
