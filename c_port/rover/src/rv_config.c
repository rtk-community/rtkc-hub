/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : config.rs (voir rv_config.h). Désérialisation : transcription du `Deserialize`
 * dérivé par serde (structures, `deny_unknown_fields`, `#[serde(default)]`, énumérations
 * étiquetées `tag = "kind"` lues par `TaggedContentVisitor` puis `ContentDeserializer`) sur le
 * document de rv_toml, avec les règles d'étendue de toml_edit::de (value.rs, table.rs, array.rs). */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_config.h"

#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rover/rv_json.h"
#include "gnss_codec/gc_rs.h"
#include "rover/rv_net.h"
#include "rover/rv_rt.h"
#include "rover/rv_toml.h"

/* ---- Erreurs de désérialisation ---------------------------------------------------------- */
typedef struct {
    ge_ds msg;
    tspan span;
    int nospan;   /* > 0 : lecture d'un `Content` de serde (aucune étendue) */
    bool content; /* erreur de la seconde phase d'une énumération étiquetée (hors deserialize_any) */
    bool json;    /* valeur serde_json (rv_config_from_json) plutôt qu'un document TOML */
} terr;

static bool fix(terr *e, tspan s)
{
    if (!e->span.has && e->nospan == 0) e->span = s;
    return false;
}

static tspan item_span(const tv *v) { return v->k == TV_TABLE ? v->t->span : v->span; }

void rv_debug_str(ge_ds *d, const char *p, size_t n)
{
    ge_ds_ch(d, '"');
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)p[i];
        uint32_t cp = c;
        size_t w = 1;
        if (c >= 0x80) {
            w = gc_utf8_decode((const uint8_t *)p + i, n - i, &cp);
            if (!w) {
                w = 1;
                cp = 0xFFFD;
            }
        }
        switch (cp) {
        case '\t': ge_ds_cat(d, "\\t"); break;
        case '\r': ge_ds_cat(d, "\\r"); break;
        case '\n': ge_ds_cat(d, "\\n"); break;
        case '\\': ge_ds_cat(d, "\\\\"); break;
        case '"': ge_ds_cat(d, "\\\""); break;
        case 0: ge_ds_cat(d, "\\0"); break;
        default:
            if (cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) {
                char b[16];
                snprintf(b, sizeof b, "\\u{%x}", (unsigned)cp);
                ge_ds_cat(d, b);
            } else
                ge_ds_catn(d, p + i, w);
        }
        i += w;
    }
    ge_ds_ch(d, '"');
}

/* `serde::de::Unexpected` d'une valeur TOML (affichage de serde, flottants `{}` + « .0 »). */
static void unexpected(ge_ds *d, const tv *v)
{
    switch (v->k) {
    case TV_STR:
        ge_ds_cat(d, "string ");
        rv_debug_str(d, v->s, v->n);
        break;
    case TV_INT:
        ge_ds_cat(d, "integer `");
        if (v->big)
            ge_ds_uint(d, v->u, 0, false);
        else
            ge_ds_int(d, v->i, 0, false);
        ge_ds_ch(d, '`');
        break;
    case TV_NULL: ge_ds_cat(d, "null"); break; /* serde_json écrit `Unexpected::Unit` « null » */
    case TV_FLOAT:
        ge_ds_cat(d, "floating point `");
        if (isnan(v->f))
            ge_ds_cat(d, "NaN");
        else if (isinf(v->f))
            ge_ds_cat(d, v->f > 0 ? "inf" : "-inf");
        else {
            size_t from = d->len;
            ge_ds_disp(d, v->f);
            if (!memchr(d->s + from, '.', d->len - from)) ge_ds_cat(d, ".0");
        }
        ge_ds_ch(d, '`');
        break;
    case TV_BOOL: ge_ds_cat(d, v->b ? "boolean `true`" : "boolean `false`"); break;
    case TV_ARRAY:
    case TV_AOT: ge_ds_cat(d, "sequence"); break;
    default: ge_ds_cat(d, "map"); break;
    }
}

static bool invalid_type(terr *e, const tv *v, const char *exp)
{
    ge_ds_cat(&e->msg, "invalid type: ");
    if (e->json && v->k == TV_FLOAT) {
        /* serde_json (JsonUnexpected) : flottant écrit par zmij, comme dans un texte JSON */
        ge_ds_cat(&e->msg, "floating point `");
        rj_write_f64(&e->msg, v->f);
        ge_ds_ch(&e->msg, '`');
    } else
        unexpected(&e->msg, v);
    ge_ds_cat(&e->msg, ", expected ");
    ge_ds_cat(&e->msg, exp);
    return fix(e, item_span(v));
}

static void one_of(ge_ds *d, const char *const *names, size_t n)
{
    if (n == 0) {
        ge_ds_cat(d, "there are no fields");
        return;
    }
    if (n == 1) {
        ge_ds_cat(d, "expected `");
        ge_ds_cat(d, names[0]);
        ge_ds_ch(d, '`');
        return;
    }
    if (n == 2) {
        ge_ds_cat(d, "expected `");
        ge_ds_cat(d, names[0]);
        ge_ds_cat(d, "` or `");
        ge_ds_cat(d, names[1]);
        ge_ds_ch(d, '`');
        return;
    }
    ge_ds_cat(d, "expected one of ");
    for (size_t i = 0; i < n; i++) {
        if (i) ge_ds_cat(d, ", ");
        ge_ds_ch(d, '`');
        ge_ds_cat(d, names[i]);
        ge_ds_ch(d, '`');
    }
}

/* ---- Types primitifs ------------------------------------------------------------------------ */
static bool de_uint(const tv *v, uint64_t max, const char *ty, uint64_t *out, terr *e)
{
    if (v->k != TV_INT) return invalid_type(e, v, ty);
    if (v->big) {
        if (v->u > max) {
            ge_ds_cat(&e->msg, "invalid value: integer `");
            ge_ds_uint(&e->msg, v->u, 0, false);
            ge_ds_cat(&e->msg, "`, expected ");
            ge_ds_cat(&e->msg, ty);
            return fix(e, item_span(v));
        }
        *out = v->u;
        return true;
    }
    if (v->i < 0 || (uint64_t)v->i > max) {
        ge_ds_cat(&e->msg, "invalid value: integer `");
        ge_ds_int(&e->msg, v->i, 0, false);
        ge_ds_cat(&e->msg, "`, expected ");
        ge_ds_cat(&e->msg, ty);
        return fix(e, item_span(v));
    }
    *out = (uint64_t)v->i;
    return true;
}

static bool de_u8(const tv *v, uint8_t *o, terr *e)
{
    uint64_t u;
    if (!de_uint(v, 255, "u8", &u, e)) return false;
    *o = (uint8_t)u;
    return true;
}

static bool de_u16(const tv *v, uint16_t *o, terr *e)
{
    uint64_t u;
    if (!de_uint(v, 65535, "u16", &u, e)) return false;
    *o = (uint16_t)u;
    return true;
}

static bool de_u32(const tv *v, uint32_t *o, terr *e)
{
    uint64_t u;
    if (!de_uint(v, UINT32_MAX, "u32", &u, e)) return false;
    *o = (uint32_t)u;
    return true;
}

static bool de_bool(const tv *v, bool *o, terr *e)
{
    if (v->k != TV_BOOL) return invalid_type(e, v, "a boolean");
    *o = v->b;
    return true;
}

static bool de_string(const tv *v, char **s, size_t *n, terr *e, const char *exp)
{
    if (v->k != TV_STR) return invalid_type(e, v, exp);
    free(*s);
    *s = rv_xstrndup(v->s, v->n);
    *n = v->n;
    return true;
}

static bool de_ostr(const tv *v, rv_ostr *o, terr *e, const char *exp)
{
    if (!de_string(v, &o->s, &o->n, e, exp)) return false;
    o->has = true;
    return true;
}

static void set_str(char **s, size_t *n, const char *lit)
{
    free(*s);
    *n = strlen(lit);
    *s = rv_xstrndup(lit, *n);
}

/* ---- Structures ------------------------------------------------------------------------------ */
/* Champ : rang, valeur ; rend faux et l'erreur (sans étendue : rattachée par l'appelant). */
typedef bool (*field_fn)(void *obj, int f, const tv *v, terr *e);

typedef struct {
    const char *name;       /* `struct X` */
    const char *const *fields;
    size_t n_fields;
    const bool *required;   /* champs sans valeur par défaut */
    bool deny_unknown;
    field_fn set;
    const bool *optional; /* champs `Option<…>` : `null` (JSON) vaut None ; nullptr : aucun */
} sdesc;

/* `null` pour un champ `Option<…>` : `deserialize_option` rend None (valeur par défaut). */
static bool null_none(const sdesc *d, int f, const tv *v) { return v->k == TV_NULL && d->optional && d->optional[f]; }

static int field_index(const sdesc *d, const char *k, size_t kn)
{
    for (size_t i = 0; i < d->n_fields; i++)
        if (strlen(d->fields[i]) == kn && memcmp(d->fields[i], k, kn) == 0) return (int)i;
    return -1;
}

static bool missing(terr *e, const char *f)
{
    ge_ds_cat(&e->msg, "missing field `");
    ge_ds_cat(&e->msg, f);
    ge_ds_ch(&e->msg, '`');
    return false;
}

static bool unknown_field(terr *e, const sdesc *d, const char *k, size_t kn)
{
    ge_ds_cat(&e->msg, "unknown field `");
    ge_ds_catn(&e->msg, k, kn);
    ge_ds_cat(&e->msg, "`, ");
    one_of(&e->msg, d->fields, d->n_fields);
    return false;
}

static bool invalid_length(terr *e, size_t len, const char *exp_prefix, const char *exp_rest)
{
    ge_ds_cat(&e->msg, "invalid length ");
    ge_ds_uint(&e->msg, len, 0, false);
    ge_ds_cat(&e->msg, ", expected ");
    ge_ds_cat(&e->msg, exp_prefix);
    if (exp_rest) ge_ds_cat(&e->msg, exp_rest);
    return false;
}

/* Structure lue directement depuis un nœud TOML (chemin de toml_edit::de, étendues). */
static bool de_struct(const tv *v, const sdesc *d, void *obj, terr *e)
{
    if (v->k == TV_TABLE || v->k == TV_ITABLE) {
        const tt *t = v->t;
        bool seen[16] = {false};
        for (size_t i = 0; i < t->n; i++) {
            const tkv *kv = &t->kv[i];
            int f = field_index(d, kv->k, kv->kn);
            if (f < 0) {
                if (!d->deny_unknown) continue;
                unknown_field(e, d, kv->k, kv->kn);
                return fix(e, kv->kspan);
            }
            if (!null_none(d, f, &kv->v) && !d->set(obj, f, &kv->v, e)) {
                tspan s = item_span(&kv->v);
                return fix(e, s.has ? s : kv->kspan);
            }
            seen[f] = true;
        }
        for (size_t i = 0; i < d->n_fields; i++)
            if (d->required[i] && !seen[i]) {
                missing(e, d->fields[i]);
                return fix(e, item_span(v));
            }
        return true;
    }
    if (v->k == TV_ARRAY || v->k == TV_AOT) {
        for (size_t i = 0; i < d->n_fields; i++) {
            if (i >= v->n_items) {
                if (!d->required[i]) continue;
                char b[64];
                snprintf(b, sizeof b, " with %zu element%s", d->n_fields, d->n_fields == 1 ? "" : "s");
                invalid_length(e, i, d->name, b);
                return fix(e, item_span(v));
            }
            if (!null_none(d, (int)i, &v->items[i]) && !d->set(obj, (int)i, &v->items[i], e)) {
                fix(e, item_span(&v->items[i]));
                return fix(e, item_span(v));
            }
        }
        return true;
    }
    return invalid_type(e, v, d->name);
}

/* ---- Récepteur et sorties : énumérations étiquetées (Content) --------------------------------- */
typedef struct {
    const char *name; /* `internally tagged enum X` */
    const char *const *variants;
    size_t n_variants;
    const sdesc *descs; /* un par variante */
} edesc;

/* Variante depuis un « Content » (le nœud TOML lu sans étendue) : `skip_tag` ignore la clé
 * `kind` (carte) ou le premier élément (séquence). */
static bool content_struct(const tv *v, const sdesc *d, void *obj, terr *e, bool map_skip_kind, size_t seq_from)
{
    if (map_skip_kind) {
        const tt *t = v->t;
        bool seen[16] = {false};
        for (size_t i = 0; i < t->n; i++) {
            const tkv *kv = &t->kv[i];
            if (kv->kn == 4 && memcmp(kv->k, "kind", 4) == 0) continue;
            int f = field_index(d, kv->k, kv->kn);
            if (f < 0) {
                if (!d->deny_unknown) continue;
                return unknown_field(e, d, kv->k, kv->kn);
            }
            if (!null_none(d, f, &kv->v) && !d->set(obj, f, &kv->v, e)) return false;
            seen[f] = true;
        }
        for (size_t i = 0; i < d->n_fields; i++)
            if (d->required[i] && !seen[i]) return missing(e, d->fields[i]);
        return true;
    }
    size_t n = v->n_items - seq_from;
    for (size_t i = 0; i < d->n_fields; i++) {
        if (i >= n) {
            if (!d->required[i]) continue;
            char b[64];
            snprintf(b, sizeof b, " with %zu element%s", d->n_fields, d->n_fields == 1 ? "" : "s");
            return invalid_length(e, i, d->name, b);
        }
        if (!null_none(d, (int)i, &v->items[seq_from + i]) && !d->set(obj, (int)i, &v->items[seq_from + i], e))
            return false;
    }
    if (n > d->n_fields) {
        char b[64];
        snprintf(b, sizeof b, "%zu element%s in sequence", d->n_fields, d->n_fields == 1 ? "" : "s");
        return invalid_length(e, n, b, nullptr);
    }
    return true;
}

/* Identifiant de variante lu depuis la valeur de `kind` (ValueDeserializer). */
static bool variant_id(const tv *v, const edesc *d, int *out, terr *e)
{
    if (v->k != TV_STR) return invalid_type(e, v, "variant identifier");
    for (size_t i = 0; i < d->n_variants; i++)
        if (strlen(d->variants[i]) == v->n && memcmp(d->variants[i], v->s, v->n) == 0) {
            *out = (int)i;
            return true;
        }
    ge_ds_cat(&e->msg, "unknown variant `");
    ge_ds_catn(&e->msg, v->s, v->n);
    ge_ds_cat(&e->msg, "`, ");
    if (d->n_variants == 0)
        ge_ds_cat(&e->msg, "there are no variants");
    else
        one_of(&e->msg, d->variants, d->n_variants);
    return fix(e, item_span(v));
}

static bool de_tagged(const tv *v, const edesc *d, int *variant, void *obj, terr *e)
{
    if (v->k == TV_TABLE || v->k == TV_ITABLE) {
        const tt *t = v->t;
        const tkv *tag = nullptr;
        for (size_t i = 0; i < t->n; i++)
            if (t->kv[i].kn == 4 && memcmp(t->kv[i].k, "kind", 4) == 0) {
                tag = &t->kv[i];
                if (!variant_id(&tag->v, d, variant, e)) {
                    tspan s = item_span(&tag->v);
                    return fix(e, s.has ? s : tag->kspan);
                }
            }
        if (!tag) {
            missing(e, "kind");
            return fix(e, item_span(v));
        }
        /* Seconde phase (ContentDeserializer), après le retour de deserialize_any : l'erreur
         * reçoit l'étendue de l'appelant (valeur du champ, ou tableau entier). */
        e->nospan++;
        bool ok = content_struct(v, &d->descs[*variant], obj, e, true, 0);
        e->nospan--;
        if (!ok) e->content = true;
        return ok;
    }
    if (v->k == TV_ARRAY || v->k == TV_AOT) {
        if (v->n_items == 0) {
            /* TaggedContentVisitor::visit_seq : pas de premier élément → champ `kind` manquant
             * (serde_json) ; le lecteur TOML rend, lui, une longueur invalide */
            if (e->json) return missing(e, "kind");
            invalid_length(e, 0, d->name, nullptr);
            return fix(e, item_span(v));
        }
        if (!variant_id(&v->items[0], d, variant, e)) {
            fix(e, item_span(&v->items[0]));
            return fix(e, item_span(v));
        }
        e->nospan++;
        bool ok = content_struct(v, &d->descs[*variant], obj, e, false, 1);
        e->nospan--;
        if (!ok) e->content = true;
        return ok;
    }
    return invalid_type(e, v, d->name);
}

/* Receiver */
static const char *const RX_VARIANTS[] = {"serial", "tcp", "mavlink"};
static const char *const RX_SERIAL_F[] = {"device", "baud"};
static const bool RX_SERIAL_R[] = {true, false};
static const char *const RX_TCP_F[] = {"address"};
static const bool RX_TCP_R[] = {true};
static const char *const RX_MAV_F[] = {"device", "baud", "address", "system_id", "component_id", "target_system", "second_gps"};
static const bool RX_MAV_R[] = {false, false, false, false, false, false, false};

static bool rx_serial(void *o, int f, const tv *v, terr *e)
{
    rv_receiver *r = o;
    if (f == 0) return de_string(v, &r->device, &r->device_n, e, "a string");
    return de_u32(v, &r->baud, e);
}

static bool rx_tcp(void *o, int f, const tv *v, terr *e)
{
    rv_receiver *r = o;
    (void)f;
    return de_string(v, &r->address, &r->address_n, e, "a string");
}

static bool rx_mav(void *o, int f, const tv *v, terr *e)
{
    rv_receiver *r = o;
    switch (f) {
    case 0: return de_ostr(v, &r->mdevice, e, "a string");
    case 1: return de_u32(v, &r->baud, e);
    case 2: return de_ostr(v, &r->maddress, e, "a string");
    case 3: return de_u8(v, &r->system_id, e);
    case 4: return de_u8(v, &r->component_id, e);
    case 5: return de_u8(v, &r->target_system, e);
    default: return de_bool(v, &r->second_gps, e);
    }
}

static const bool RX_MAV_O[] = {true, false, true, false, false, false, false};
static const sdesc RX_DESCS[] = {
    {"struct variant Receiver::Serial", RX_SERIAL_F, 2, RX_SERIAL_R, true, rx_serial, nullptr},
    {"struct variant Receiver::Tcp", RX_TCP_F, 1, RX_TCP_R, true, rx_tcp, nullptr},
    {"struct variant Receiver::Mavlink", RX_MAV_F, 7, RX_MAV_R, true, rx_mav, RX_MAV_O},
};
static const edesc RX_ENUM = {"internally tagged enum Receiver", RX_VARIANTS, 3, RX_DESCS};

/* NmeaOutput */
static const char *const OUT_VARIANTS[] = {"tcp_server", "gpsd", "tcp_client", "udp"};
static const char *const OUT_LISTEN_F[] = {"listen", "max_clients"};
static const bool OUT_LISTEN_R[] = {false, false};
static const char *const OUT_CLIENT_F[] = {"address"};
static const bool OUT_CLIENT_R[] = {true};
static const char *const OUT_UDP_F[] = {"target", "bind"};
static const bool OUT_UDP_R[] = {false, false};

static bool out_listen(void *o, int f, const tv *v, terr *e)
{
    rv_nmea_out *r = o;
    if (f == 0) return de_string(v, &r->listen, &r->listen_n, e, "a string");
    return de_uint(v, UINT64_MAX, "usize", &r->max_clients, e);
}

static bool out_client(void *o, int f, const tv *v, terr *e)
{
    rv_nmea_out *r = o;
    (void)f;
    return de_string(v, &r->listen, &r->listen_n, e, "a string");
}

static bool out_udp(void *o, int f, const tv *v, terr *e)
{
    rv_nmea_out *r = o;
    if (f == 0) return de_string(v, &r->listen, &r->listen_n, e, "a string");
    return de_ostr(v, &r->bind, e, "a string");
}

static const bool OUT_UDP_O[] = {false, true};
static const sdesc OUT_DESCS[] = {
    {"struct variant NmeaOutput::TcpServer", OUT_LISTEN_F, 2, OUT_LISTEN_R, true, out_listen, nullptr},
    {"struct variant NmeaOutput::Gpsd", OUT_LISTEN_F, 2, OUT_LISTEN_R, true, out_listen, nullptr},
    {"struct variant NmeaOutput::TcpClient", OUT_CLIENT_F, 1, OUT_CLIENT_R, true, out_client, nullptr},
    {"struct variant NmeaOutput::Udp", OUT_UDP_F, 2, OUT_UDP_R, true, out_udp, OUT_UDP_O},
};
static const edesc OUT_ENUM = {"internally tagged enum NmeaOutput", OUT_VARIANTS, 4, OUT_DESCS};

/* NtripConfig */
static const char *const NT_F[] = {"host", "port", "mountpoint", "version", "user", "password_file", "password_env",
                                   "send_gga", "gga_interval_s", "wait_position_s", "tls"};
static const bool NT_R[] = {true, false, true, false, false, false, false, false, false, false, false};

static bool nt_set(void *o, int f, const tv *v, terr *e)
{
    rv_ntrip_cfg *n = o;
    switch (f) {
    case 0: return de_string(v, &n->host, &n->host_n, e, "a string");
    case 1: return de_u16(v, &n->port, e);
    case 2: return de_string(v, &n->mountpoint, &n->mountpoint_n, e, "a string");
    case 3: return de_u8(v, &n->version, e);
    case 4: return de_ostr(v, &n->user, e, "a string");
    case 5: return de_ostr(v, &n->password_file, e, "path string");
    case 6: return de_ostr(v, &n->password_env, e, "a string");
    case 7: return de_bool(v, &n->send_gga, e);
    case 8: return de_uint(v, UINT64_MAX, "u64", &n->gga_interval_s, e);
    case 9: return de_uint(v, UINT64_MAX, "u64", &n->wait_position_s, e);
    default: return de_bool(v, &n->tls, e);
    }
}
static const bool NT_O[] = {false, false, false, false, true, true, true, false, false, false, false};
static const sdesc NT_DESC = {"struct NtripConfig", NT_F, 11, NT_R, true, nt_set, NT_O};

/* NtripServerConfig */
static const char *const NS_F[] = {"host", "port", "mountpoint", "version", "user", "password_file", "password_env",
                                   "tls", "raw"};
static const bool NS_R[] = {true, false, true, false, false, false, false, false, false};

static bool ns_set(void *o, int f, const tv *v, terr *e)
{
    rv_ntrip_server_cfg *n = o;
    switch (f) {
    case 0: return de_string(v, &n->host, &n->host_n, e, "a string");
    case 1: return de_u16(v, &n->port, e);
    case 2: return de_string(v, &n->mountpoint, &n->mountpoint_n, e, "a string");
    case 3: return de_u8(v, &n->version, e);
    case 4: return de_ostr(v, &n->user, e, "a string");
    case 5: return de_ostr(v, &n->password_file, e, "path string");
    case 6: return de_ostr(v, &n->password_env, e, "a string");
    case 7: return de_bool(v, &n->tls, e);
    default: return de_bool(v, &n->raw, e);
    }
}
static const bool NS_O[] = {false, false, false, false, true, true, true, false, false};
static const sdesc NS_DESC = {"struct NtripServerConfig", NS_F, 9, NS_R, true, ns_set, NS_O};

/* NtripLocalConfig */
static const char *const NL_F[] = {"listen", "mountpoint", "max_clients", "password_file", "password_env"};
static const bool NL_R[] = {true, false, false, false, false};

static bool nl_set(void *o, int f, const tv *v, terr *e)
{
    rv_ntrip_local_cfg *n = o;
    switch (f) {
    case 0: return de_string(v, &n->listen, &n->listen_n, e, "a string");
    case 1: return de_string(v, &n->mountpoint, &n->mountpoint_n, e, "a string");
    case 2: return de_uint(v, UINT64_MAX, "usize", &n->max_clients, e);
    case 3: return de_ostr(v, &n->password_file, e, "path string");
    default: return de_ostr(v, &n->password_env, e, "a string");
    }
}
static const bool NL_O[] = {false, false, false, true, true};
static const sdesc NL_DESC = {"struct NtripLocalConfig", NL_F, 5, NL_R, true, nl_set, NL_O};

/* ApiConfig */
static const char *const API_F[] = {"enabled", "listen", "allowed_origins"};
static const bool API_R[] = {false, false, false};

static void api_origins_free(rv_api_cfg *a)
{
    for (size_t i = 0; i < a->n_origins; i++) free(a->origins[i]);
    free(a->origins);
    free(a->origins_n);
    a->origins = nullptr;
    a->origins_n = nullptr;
    a->n_origins = 0;
}

static bool api_set(void *o, int f, const tv *v, terr *e)
{
    rv_api_cfg *a = o;
    switch (f) {
    case 0: return de_bool(v, &a->enabled, e);
    case 1: return de_string(v, &a->listen, &a->listen_n, e, "a string");
    default:
        if (v->k != TV_ARRAY && v->k != TV_AOT) return invalid_type(e, v, "a sequence");
        api_origins_free(a);
        a->origins = rv_xmalloc((v->n_items + 1) * sizeof *a->origins);
        a->origins_n = rv_xmalloc((v->n_items + 1) * sizeof *a->origins_n);
        for (size_t i = 0; i < v->n_items; i++) {
            a->origins[i] = nullptr;
            if (!de_string(&v->items[i], &a->origins[i], &a->origins_n[i], e, "a string")) {
                a->n_origins = i;
                return fix(e, item_span(&v->items[i]));
            }
            a->n_origins = i + 1;
        }
        return true;
    }
}
static const sdesc API_DESC = {"struct ApiConfig", API_F, 3, API_R, true, api_set, nullptr};

/* HubConfig */
static const char *const HUB_F[] = {"url", "token_file", "ca_file", "events"};
static const bool HUB_R[] = {true, true, false, false};

static bool hub_set(void *o, int f, const tv *v, terr *e)
{
    rv_hub_cfg *h = o;
    switch (f) {
    case 0: return de_string(v, &h->url, &h->url_n, e, "a string");
    case 1: return de_string(v, &h->token_file, &h->token_file_n, e, "path string");
    case 2: return de_ostr(v, &h->ca_file, e, "path string");
    default: return de_bool(v, &h->events, e);
    }
}
static const bool HUB_O[] = {false, false, true, false};
static const sdesc HUB_DESC = {"struct HubConfig", HUB_F, 4, HUB_R, true, hub_set, HUB_O};

/* ---- Valeurs par défaut ------------------------------------------------------------------- */
static void receiver_defaults(rv_receiver *r, int variant)
{
    memset(r, 0, sizeof *r);
    r->kind = (rv_rx_kind)variant;
    r->baud = variant == RV_RX_MAVLINK ? 57600 : 115200;
    r->system_id = 255;
    r->component_id = 191;
    r->target_system = 1;
}

static void out_defaults(rv_nmea_out *o, int variant)
{
    memset(o, 0, sizeof *o);
    o->kind = (rv_out_kind)variant;
    o->max_clients = 8;
    if (variant == RV_OUT_TCP_SERVER || variant == RV_OUT_UDP) set_str(&o->listen, &o->listen_n, "127.0.0.1:10110");
    if (variant == RV_OUT_GPSD) set_str(&o->listen, &o->listen_n, "127.0.0.1:2947");
}

static void ostr_free(rv_ostr *o)
{
    free(o->s);
    memset(o, 0, sizeof *o);
}

static void receiver_free(rv_receiver *r)
{
    free(r->device);
    free(r->address);
    ostr_free(&r->mdevice);
    ostr_free(&r->maddress);
}

static void out_free(rv_nmea_out *o)
{
    free(o->listen);
    ostr_free(&o->bind);
}

/* Config (racine) */
static const char *const CFG_F[] = {"version", "receiver", "ntrip", "nmea", "api", "hub", "ntrip_server", "ntrip_local"};
static const bool CFG_R[] = {false, true, false, false, false, false, false, false};

static bool de_receiver(const tv *v, rv_receiver *r, terr *e)
{
    int variant = 0;
    rv_receiver tmp;
    receiver_defaults(&tmp, 0);
    /* La variante n'est connue qu'après la lecture de `kind` : les champs sont lus dans une
     * structure aux défauts de la variante (Serial et Mavlink diffèrent par `baud`). */
    if ((v->k == TV_TABLE || v->k == TV_ITABLE)) {
        for (size_t i = 0; i < v->t->n; i++)
            if (v->t->kv[i].kn == 4 && memcmp(v->t->kv[i].k, "kind", 4) == 0 && v->t->kv[i].v.k == TV_STR) {
                const tv *k = &v->t->kv[i].v;
                for (int j = 0; j < 3; j++)
                    if (strlen(RX_VARIANTS[j]) == k->n && memcmp(RX_VARIANTS[j], k->s, k->n) == 0) variant = j;
            }
    } else if ((v->k == TV_ARRAY || v->k == TV_AOT) && v->n_items && v->items[0].k == TV_STR) {
        const tv *k = &v->items[0];
        for (int j = 0; j < 3; j++)
            if (strlen(RX_VARIANTS[j]) == k->n && memcmp(RX_VARIANTS[j], k->s, k->n) == 0) variant = j;
    }
    receiver_defaults(&tmp, variant);
    int got = 0;
    if (!de_tagged(v, &RX_ENUM, &got, &tmp, e)) {
        receiver_free(&tmp);
        return false;
    }
    tmp.kind = (rv_rx_kind)got;
    receiver_free(r);
    *r = tmp;
    return true;
}

static bool de_out(const tv *v, rv_nmea_out *o, terr *e)
{
    int variant = 0;
    if (v->k == TV_TABLE || v->k == TV_ITABLE) {
        for (size_t i = 0; i < v->t->n; i++)
            if (v->t->kv[i].kn == 4 && memcmp(v->t->kv[i].k, "kind", 4) == 0 && v->t->kv[i].v.k == TV_STR) {
                const tv *k = &v->t->kv[i].v;
                for (int j = 0; j < 4; j++)
                    if (strlen(OUT_VARIANTS[j]) == k->n && memcmp(OUT_VARIANTS[j], k->s, k->n) == 0) variant = j;
            }
    } else if ((v->k == TV_ARRAY || v->k == TV_AOT) && v->n_items && v->items[0].k == TV_STR) {
        const tv *k = &v->items[0];
        for (int j = 0; j < 4; j++)
            if (strlen(OUT_VARIANTS[j]) == k->n && memcmp(OUT_VARIANTS[j], k->s, k->n) == 0) variant = j;
    }
    out_defaults(o, variant);
    int got = 0;
    if (!de_tagged(v, &OUT_ENUM, &got, o, e)) return false;
    o->kind = (rv_out_kind)got;
    return true;
}

static void ntrip_defaults(rv_ntrip_cfg *n)
{
    memset(n, 0, sizeof *n);
    n->port = 2101;
    n->version = 2;
    n->send_gga = true;
    n->gga_interval_s = 10;
    n->wait_position_s = 30;
}

static void ntrip_free(rv_ntrip_cfg *n)
{
    free(n->host);
    free(n->mountpoint);
    ostr_free(&n->user);
    ostr_free(&n->password_file);
    ostr_free(&n->password_env);
}

static void ns_defaults(rv_ntrip_server_cfg *n)
{
    memset(n, 0, sizeof *n);
    n->port = 2101;
    n->version = 2;
}

static void ns_free(rv_ntrip_server_cfg *n)
{
    free(n->host);
    free(n->mountpoint);
    ostr_free(&n->user);
    ostr_free(&n->password_file);
    ostr_free(&n->password_env);
}

static void nl_defaults(rv_ntrip_local_cfg *n)
{
    memset(n, 0, sizeof *n);
    set_str(&n->mountpoint, &n->mountpoint_n, "ROVER");
    n->max_clients = 4;
}

static void nl_free(rv_ntrip_local_cfg *n)
{
    free(n->listen);
    free(n->mountpoint);
    ostr_free(&n->password_file);
    ostr_free(&n->password_env);
}

static void api_defaults(rv_api_cfg *a)
{
    memset(a, 0, sizeof *a);
    a->enabled = true;
    set_str(&a->listen, &a->listen_n, "127.0.0.1:8090");
}

static void hub_defaults(rv_hub_cfg *h)
{
    memset(h, 0, sizeof *h);
    h->events = true;
}

static void hub_free(rv_hub_cfg *h)
{
    free(h->url);
    free(h->token_file);
    ostr_free(&h->ca_file);
}

static void nmea_list_free(rv_config *c)
{
    for (size_t i = 0; i < c->n_nmea; i++) out_free(&c->nmea[i]);
    free(c->nmea);
    c->nmea = nullptr;
    c->n_nmea = 0;
}

static bool cfg_set(void *o, int f, const tv *v, terr *e)
{
    rv_config *c = o;
    switch (f) {
    case 0: return de_u32(v, &c->version, e);
    case 1: return de_receiver(v, &c->receiver, e);
    case 2:
        ntrip_free(&c->ntrip);
        ntrip_defaults(&c->ntrip);
        c->has_ntrip = true;
        return de_struct(v, &NT_DESC, &c->ntrip, e);
    case 3: {
        if (v->k != TV_ARRAY && v->k != TV_AOT) return invalid_type(e, v, "a sequence");
        nmea_list_free(c);
        c->nmea = rv_xmalloc((v->n_items + 1) * sizeof *c->nmea);
        for (size_t i = 0; i < v->n_items; i++) {
            if (!de_out(&v->items[i], &c->nmea[i], e)) {
                out_free(&c->nmea[i]);
                c->n_nmea = i;
                if (!e->content) fix(e, item_span(&v->items[i]));
                return fix(e, item_span(v));
            }
            c->n_nmea = i + 1;
        }
        return true;
    }
    case 4:
        free(c->api.listen);
        api_origins_free(&c->api);
        api_defaults(&c->api);
        return de_struct(v, &API_DESC, &c->api, e);
    case 5:
        hub_free(&c->hub);
        hub_defaults(&c->hub);
        c->has_hub = true;
        return de_struct(v, &HUB_DESC, &c->hub, e);
    case 6:
        ns_free(&c->ntrip_server);
        ns_defaults(&c->ntrip_server);
        c->has_ntrip_server = true;
        return de_struct(v, &NS_DESC, &c->ntrip_server, e);
    default:
        nl_free(&c->ntrip_local);
        nl_defaults(&c->ntrip_local);
        c->has_ntrip_local = true;
        return de_struct(v, &NL_DESC, &c->ntrip_local, e);
    }
}
static const bool CFG_O[] = {false, false, true, false, false, true, true, true};
static const sdesc CFG_DESC = {"struct Config", CFG_F, 8, CFG_R, true, cfg_set, CFG_O};

void rv_config_free(rv_config *c)
{
    receiver_free(&c->receiver);
    ntrip_free(&c->ntrip);
    nmea_list_free(c);
    free(c->api.listen);
    api_origins_free(&c->api);
    hub_free(&c->hub);
    ns_free(&c->ntrip_server);
    nl_free(&c->ntrip_local);
    memset(c, 0, sizeof *c);
}

static void config_defaults(rv_config *c)
{
    memset(c, 0, sizeof *c);
    c->version = RV_CONFIG_VERSION;
    receiver_defaults(&c->receiver, 0);
    ntrip_defaults(&c->ntrip);
    api_defaults(&c->api);
    hub_defaults(&c->hub);
    ns_defaults(&c->ntrip_server);
    nl_defaults(&c->ntrip_local);
    c->nmea = rv_xmalloc(sizeof *c->nmea);
    out_defaults(&c->nmea[0], RV_OUT_TCP_SERVER);
    c->n_nmea = 1;
}

bool rv_config_parse(const char *text, size_t n, rv_config *c, ge_ds *err)
{
    tdoc doc;
    ge_ds perr = {0};
    config_defaults(c);
    if (!rv_toml_parse(text, n, &doc, &perr)) {
        rv_config_free(c);
        ge_ds_cat(err, "rover.toml invalide" RV_SEP);
        ge_ds_catn(err, perr.s ? perr.s : "", perr.len);
        ge_ds_ch(err, '\n');
        ge_ds_free(&perr);
        return false;
    }
    terr e = {0};
    tv root = {.k = TV_TABLE, .t = doc.root};
    bool ok = de_struct(&root, &CFG_DESC, c, &e);
    if (!ok) {
        ge_ds_cat(err, "rover.toml invalide" RV_SEP);
        rv_toml_render(err, text, n, e.span, e.msg.s ? e.msg.s : "", e.msg.len);
        rv_config_free(c);
    }
    ge_ds_free(&e.msg);
    rv_toml_free(&doc);
    return ok;
}

bool rv_config_load(const char *path, rv_config *c, ge_ds *err)
{
    memset(c, 0, sizeof *c);
    FILE *f = fopen(path, "rb");
    ge_ds d = {0};
    int saved = 0;
    if (f) {
        char buf[8192];
        size_t k;
        while ((k = fread(buf, 1, sizeof buf, f)) > 0) ge_ds_catn(&d, buf, k);
        if (ferror(f)) saved = errno ? errno : EIO;
        fclose(f);
    } else
        saved = errno;
    if (saved || !ge_utf8_valid(d.s ? d.s : "", d.len)) {
        ge_ds_cat(err, "lecture de ");
        ge_ds_cat(err, path);
        ge_ds_cat(err, RV_SEP);
        if (saved) {
            ge_ds_cat(err, strerror(saved));
            ge_ds_cat(err, " (os error ");
            ge_ds_int(err, saved, 0, false);
            ge_ds_ch(err, ')');
        } else
            ge_ds_cat(err, "stream did not contain valid UTF-8");
        ge_ds_free(&d);
        return false;
    }
    bool ok = rv_config_parse(d.s ? d.s : "", d.len, c, err);
    ge_ds_free(&d);
    return ok;
}

/* ---- Configuration en JSON (pont Android) ------------------------------------------------- */
/* Valeur JSON vue comme un nœud de la lecture TOML, sans étendue : mêmes règles de serde que
 * `serde_json::from_value` (clés déjà rangées comme `Map`, `null`, entiers au-delà de i64). */
static void json_tv(const rj *j, tv *out)
{
    memset(out, 0, sizeof *out);
    switch (j->k) {
    case RJ_NULL: out->k = TV_NULL; break;
    case RJ_BOOL:
        out->k = TV_BOOL;
        out->b = j->b;
        break;
    case RJ_U64:
        out->k = TV_INT;
        if (j->u > (uint64_t)INT64_MAX) {
            out->big = true;
            out->u = j->u;
        } else
            out->i = (int64_t)j->u;
        break;
    case RJ_I64:
        out->k = TV_INT;
        out->i = j->i;
        break;
    case RJ_F64:
        out->k = TV_FLOAT;
        out->f = j->f;
        break;
    case RJ_STR:
        out->k = TV_STR;
        out->s = rv_xstrndup(j->s.p, j->s.n);
        out->n = j->s.n;
        break;
    case RJ_ARR:
        out->k = TV_ARRAY;
        out->items = rv_xmalloc((j->a.n + 1) * sizeof *out->items);
        out->n_items = out->cap_items = j->a.n;
        for (size_t i = 0; i < j->a.n; i++) json_tv(&j->a.v[i], &out->items[i]);
        break;
    case RJ_OBJ:
        out->k = TV_TABLE;
        out->t = rv_xmalloc(sizeof *out->t);
        memset(out->t, 0, sizeof *out->t);
        out->t->kv = rv_xmalloc((j->o.n + 1) * sizeof *out->t->kv);
        out->t->n = out->t->cap = j->o.n;
        for (size_t i = 0; i < j->o.n; i++) {
            tkv *kv = &out->t->kv[i];
            memset(kv, 0, sizeof *kv);
            kv->k = rv_xstrndup(j->o.kv[i].k, j->o.kv[i].kn);
            kv->kn = j->o.kv[i].kn;
            json_tv(&j->o.kv[i].v, &kv->v);
        }
        break;
    }
}

static void json_tv_free(tv *v)
{
    free(v->s);
    for (size_t i = 0; i < v->n_items; i++) json_tv_free(&v->items[i]);
    free(v->items);
    if (v->t) {
        for (size_t i = 0; i < v->t->n; i++) {
            free(v->t->kv[i].k);
            json_tv_free(&v->t->kv[i].v);
        }
        free(v->t->kv);
        free(v->t);
    }
    memset(v, 0, sizeof *v);
}

bool rv_config_from_json(const rj *v, rv_config *c, ge_ds *err)
{
    config_defaults(c);
    tv root;
    json_tv(v, &root);
    terr e = {0};
    e.json = true;
    bool ok = de_struct(&root, &CFG_DESC, c, &e);
    if (!ok) {
        ge_ds_catn(err, e.msg.s ? e.msg.s : "", e.msg.len);
        rv_config_free(c);
    }
    ge_ds_free(&e.msg);
    json_tv_free(&root);
    return ok;
}

/* ---- Libellés -------------------------------------------------------------------------------- */
void rv_receiver_label(ge_ds *d, const rv_receiver *r)
{
    switch (r->kind) {
    case RV_RX_SERIAL:
        ge_ds_cat(d, "série ");
        ge_ds_catn(d, r->device, r->device_n);
        ge_ds_cat(d, " à ");
        ge_ds_uint(d, r->baud, 0, false);
        ge_ds_cat(d, " bauds");
        break;
    case RV_RX_TCP:
        ge_ds_cat(d, "tcp ");
        ge_ds_catn(d, r->address, r->address_n);
        break;
    case RV_RX_MAVLINK:
        if (r->mdevice.has) {
            ge_ds_cat(d, "mavlink série ");
            ge_ds_catn(d, r->mdevice.s, r->mdevice.n);
            ge_ds_cat(d, " à ");
            ge_ds_uint(d, r->baud, 0, false);
            ge_ds_cat(d, " bauds");
        } else {
            ge_ds_cat(d, "mavlink tcp ");
            if (r->maddress.has)
                ge_ds_catn(d, r->maddress.s, r->maddress.n);
            else
                ge_ds_ch(d, '?');
        }
        break;
    }
}

void rv_ntrip_label(ge_ds *d, const rv_ntrip_cfg *n)
{
    ge_ds_cat(d, "ntrip v");
    ge_ds_uint(d, n->version, 0, false);
    ge_ds_ch(d, ' ');
    ge_ds_catn(d, n->host, n->host_n);
    ge_ds_ch(d, ':');
    ge_ds_uint(d, n->port, 0, false);
    ge_ds_ch(d, '/');
    ge_ds_catn(d, n->mountpoint, n->mountpoint_n);
}

void rv_ntrip_server_label(ge_ds *d, const rv_ntrip_server_cfg *n)
{
    ge_ds_cat(d, "serveur ntrip v");
    ge_ds_uint(d, n->version, 0, false);
    ge_ds_ch(d, ' ');
    ge_ds_catn(d, n->host, n->host_n);
    ge_ds_ch(d, ':');
    ge_ds_uint(d, n->port, 0, false);
    ge_ds_ch(d, '/');
    ge_ds_catn(d, n->mountpoint, n->mountpoint_n);
    if (n->raw) ge_ds_cat(d, " (flux brut)");
}

void rv_nmea_out_label(ge_ds *d, const rv_nmea_out *o)
{
    static const char *const P[] = {"serveur nmea tcp ", "serveur gpsd ", "client nmea tcp vers ", "nmea udp vers "};
    ge_ds_cat(d, P[o->kind]);
    ge_ds_catn(d, o->listen, o->listen_n);
}

static size_t trim_slashes(const char *s, size_t n)
{
    while (n && s[n - 1] == '/') n--;
    return n;
}

void rv_hub_label(ge_ds *d, const rv_hub_cfg *h)
{
    ge_ds_cat(d, "hub ");
    ge_ds_catn(d, h->url, trim_slashes(h->url, h->url_n));
}

bool rv_hub_check_url(const char *url, size_t n, bool *tls, ge_ds *base, ge_ds *err)
{
    const char *rest;
    size_t rn;
    if (n >= 8 && memcmp(url, "https://", 8) == 0) {
        *tls = true;
        rest = url + 8;
        rn = n - 8;
    } else if (n >= 7 && memcmp(url, "http://", 7) == 0) {
        *tls = false;
        rest = url + 7;
        rn = n - 7;
    } else
        return ge_ds_cat(err, "hub : l'adresse doit commencer par https://"), false;
    size_t hp = 0;
    while (hp < rn && rest[hp] != '/') hp++;
    if (hp == 0) return ge_ds_cat(err, "hub : adresse sans hôte"), false;
    if (!*tls) {
        const char *host = rest;
        size_t hn = hp;
        if (rest[0] == '[') {
            host = rest + 1;
            hn = 0;
            while (hn < hp - 1 && host[hn] != ']') hn++;
        } else {
            for (size_t k = hp; k-- > 0;)
                if (rest[k] == ':') {
                    hn = k;
                    break;
                }
        }
        rv_sockaddr a;
        bool loop = (hn == 9 && memcmp(host, "localhost", 9) == 0) || (rv_ip_parse(host, hn, &a) && rv_ip_is_loopback(&a));
        if (!loop) return ge_ds_cat(err, "hub : http:// n'est accepté que sur la boucle locale ; utiliser https://"), false;
    }
    if (base) ge_ds_catn(base, url, trim_slashes(url, n));
    return true;
}

bool rv_hub_validate(const rv_hub_cfg *h, ge_ds *err)
{
    bool tls;
    if (!rv_hub_check_url(h->url, h->url_n, &tls, nullptr, err)) return false;
    if (!tls && h->ca_file.has) return ge_ds_cat(err, "hub : ca_file sans https://"), false;
    return true;
}

/* ---- Validation ----------------------------------------------------------------------------- */
static bool is_blank(const char *s, size_t n)
{
    ge_sv t = ge_sv_trim(ge_sv_of(s, n));
    return t.n == 0;
}

static bool has_char(const char *s, size_t n, char c) { return memchr(s, c, n) != nullptr; }

static bool bad_mount(const char *s, size_t n)
{
    if (n == 0) return true;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' || c == ' ' || c == '\r' || c == '\n' || c >= 0x80) return true;
    }
    return false;
}

bool rv_secret_is_set(const rv_ostr *file, const rv_ostr *env) { return file->has || env->has; }

typedef struct {
    rv_sockaddr *v;
    size_t n, cap;
} addrs;

static bool socket_of(addrs *l, const char *what, const char *s, size_t n, ge_ds *err)
{
    rv_sockaddr a;
    if (!rv_sockaddr_parse(s, n, &a)) {
        ge_ds_cat(err, what);
        ge_ds_cat(err, " : adresse invalide ");
        rv_debug_str(err, s, n);
        ge_ds_cat(err, " (attendu ip:port)" RV_SEP "invalid socket address syntax");
        return false;
    }
    if (l) {
        if (l->n == l->cap) {
            l->cap = l->cap ? l->cap * 2 : 8;
            l->v = rv_xrealloc(l->v, l->cap * sizeof *l->v);
        }
        l->v[l->n++] = a;
    }
    return true;
}

static bool vfail(ge_ds *err, const char *m)
{
    ge_ds_cat(err, m);
    return false;
}

static bool validate_inner(const rv_config *c, ge_ds *err, addrs *L)
{
    if (c->version != RV_CONFIG_VERSION) {
        ge_ds_cat(err, "rover.toml version ");
        ge_ds_uint(err, c->version, 0, false);
        ge_ds_cat(err, " non prise en charge (attendu 1)");
        return false;
    }
    const rv_receiver *r = &c->receiver;
    switch (r->kind) {
    case RV_RX_SERIAL:
        if (is_blank(r->device, r->device_n)) return vfail(err, "récepteur : `device` vide");
        if (r->baud == 0) return vfail(err, "récepteur : débit nul");
        break;
    case RV_RX_MAVLINK:
        if (r->mdevice.has && !r->maddress.has && !is_blank(r->mdevice.s, r->mdevice.n)) break;
        if (!r->mdevice.has && r->maddress.has && has_char(r->maddress.s, r->maddress.n, ':')) break;
        if (r->mdevice.has && r->maddress.has) return vfail(err, "récepteur mavlink : `device` ou `address`, pas les deux");
        return vfail(err, "récepteur mavlink : `device` (port série) ou `address` (hôte:port) requis");
    case RV_RX_TCP:
        if (!has_char(r->address, r->address_n, ':')) {
            ge_ds_cat(err, "récepteur : adresse TCP invalide ");
            rv_debug_str(err, r->address, r->address_n);
            ge_ds_cat(err, " (attendu hôte:port)");
            return false;
        }
        break;
    }
    if (c->has_ntrip) {
        const rv_ntrip_cfg *n = &c->ntrip;
        if (is_blank(n->host, n->host_n)) return vfail(err, "ntrip : `host` vide");
        if (n->version != 1 && n->version != 2) {
            ge_ds_cat(err, "ntrip : version ");
            ge_ds_uint(err, n->version, 0, false);
            ge_ds_cat(err, " inconnue (1 ou 2)");
            return false;
        }
        if (bad_mount(n->mountpoint, n->mountpoint_n)) return vfail(err, "ntrip : point de montage invalide");
        if (n->password_file.has && n->password_env.has)
            return vfail(err, "ntrip : donner `password_file` ou `password_env`, pas les deux");
        if (n->user.has && !rv_secret_is_set(&n->password_file, &n->password_env))
            return vfail(err, "ntrip : utilisateur sans mot de passe (password_file ou password_env)");
        if (n->gga_interval_s < 1 || n->gga_interval_s > 600) return vfail(err, "ntrip : gga_interval_s hors de 1 à 600 s");
        if (n->wait_position_s > 600) return vfail(err, "ntrip : wait_position_s au-delà de 600 s");
    }
    if (c->has_ntrip_server) {
        const rv_ntrip_server_cfg *n = &c->ntrip_server;
        if (is_blank(n->host, n->host_n)) return vfail(err, "ntrip_server : `host` vide");
        if (n->version != 1 && n->version != 2) {
            ge_ds_cat(err, "ntrip_server : version ");
            ge_ds_uint(err, n->version, 0, false);
            ge_ds_cat(err, " inconnue (1 ou 2)");
            return false;
        }
        if (bad_mount(n->mountpoint, n->mountpoint_n)) return vfail(err, "ntrip_server : point de montage invalide");
        if (n->password_file.has && n->password_env.has)
            return vfail(err, "ntrip_server : donner `password_file` ou `password_env`, pas les deux");
        if (!rv_secret_is_set(&n->password_file, &n->password_env))
            return vfail(err, "ntrip_server : mot de passe de la source requis (password_file ou password_env)");
        if (n->version == 2 && (!n->user.has || is_blank(n->user.s, n->user.n)))
            return vfail(err, "ntrip_server : utilisateur requis en NTRIP 2");
    }
    for (size_t i = 0; i < c->n_nmea; i++) {
        const rv_nmea_out *o = &c->nmea[i];
        switch (o->kind) {
        case RV_OUT_TCP_SERVER:
        case RV_OUT_GPSD: {
            const char *what = o->kind == RV_OUT_GPSD ? "nmea gpsd" : "nmea tcp_server";
            if (!socket_of(L, what, o->listen, o->listen_n, err)) return false;
            if (o->max_clients == 0) {
                ge_ds_cat(err, what);
                ge_ds_ch(err, ' ');
                ge_ds_catn(err, o->listen, o->listen_n);
                ge_ds_cat(err, " : max_clients nul");
                return false;
            }
            break;
        }
        case RV_OUT_UDP:
            if (!socket_of(nullptr, "nmea udp", o->listen, o->listen_n, err)) return false;
            if (o->bind.has && !socket_of(nullptr, "nmea udp bind", o->bind.s, o->bind.n, err)) return false;
            break;
        case RV_OUT_TCP_CLIENT: {
            bool ok = false;
            for (size_t k = o->listen_n; k-- > 0;)
                if (o->listen[k] == ':') {
                    uint64_t p;
                    ok = k > 0 && ge_parse_uint(ge_sv_of(o->listen + k + 1, o->listen_n - k - 1), 65535, &p) && p > 0;
                    break;
                }
            if (!ok) {
                ge_ds_cat(err, "nmea tcp_client : adresse ");
                rv_debug_str(err, o->listen, o->listen_n);
                ge_ds_cat(err, " invalide (attendu hôte:port)");
                return false;
            }
            break;
        }
        }
    }
    if (c->api.enabled && !socket_of(L, "api", c->api.listen, c->api.listen_n, err)) return false;
    if (c->has_ntrip_local) {
        const rv_ntrip_local_cfg *n = &c->ntrip_local;
        if (!socket_of(L, "ntrip_local", n->listen, n->listen_n, err)) return false;
        bool bad = n->mountpoint_n == 0;
        for (size_t i = 0; i < n->mountpoint_n; i++) {
            char ch = n->mountpoint[i];
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_')) bad = true;
        }
        if (bad) {
            ge_ds_cat(err, "ntrip_local : point de montage invalide (");
            ge_ds_catn(err, n->mountpoint, n->mountpoint_n);
            ge_ds_ch(err, ')');
            return false;
        }
        if (n->max_clients == 0) return vfail(err, "ntrip_local : max_clients nul");
        if (n->password_file.has && n->password_env.has)
            return vfail(err, "ntrip_local : donner password_file ou password_env, pas les deux");
    }
    if (c->has_hub && !rv_hub_validate(&c->hub, err)) return false;
    for (size_t i = 0; i < L->n; i++) {
        if (L->v[i].port == 0) continue;
        for (size_t k = 0; k < i; k++)
            if (rv_sockaddr_eq(&L->v[k], &L->v[i])) {
                ge_ds_cat(err, "adresse d'écoute en double : ");
                rv_sockaddr_display(err, &L->v[i]);
                return false;
            }
    }
    return true;
}

bool rv_config_validate(const rv_config *c, ge_ds *err)
{
    addrs L = {0};
    bool ok = validate_inner(c, err, &L);
    free(L.v);
    return ok;
}

static void check_open(ge_ds *out, size_t *n, ge_ds *label, const char *s, size_t sn)
{
    rv_sockaddr a;
    if (rv_sockaddr_parse(s, sn, &a) && !rv_ip_is_loopback(&a)) {
        ge_ds_catn(out, label->s, label->len);
        ge_ds_ch(out, '\n');
        (*n)++;
    }
    ge_ds_free(label);
}

size_t rv_config_open_to_network(const rv_config *c, ge_ds *out)
{
    size_t n = 0;
    for (size_t i = 0; i < c->n_nmea; i++) {
        const rv_nmea_out *o = &c->nmea[i];
        if (o->kind != RV_OUT_TCP_SERVER && o->kind != RV_OUT_GPSD) continue;
        ge_ds l = {0};
        rv_nmea_out_label(&l, o);
        check_open(out, &n, &l, o->listen, o->listen_n);
    }
    if (c->api.enabled) {
        ge_ds l = {0};
        ge_ds_cat(&l, "api ");
        ge_ds_catn(&l, c->api.listen, c->api.listen_n);
        check_open(out, &n, &l, c->api.listen, c->api.listen_n);
    }
    if (c->has_ntrip_local) {
        ge_ds l = {0};
        ge_ds_cat(&l, "ntrip local ");
        ge_ds_catn(&l, c->ntrip_local.listen, c->ntrip_local.listen_n);
        check_open(out, &n, &l, c->ntrip_local.listen, c->ntrip_local.listen_n);
    }
    return n;
}

/* ---- Secret ------------------------------------------------------------------------------- */
bool rv_secret_load(const rv_ostr *file, const rv_ostr *env, const char *base, bool *has, ge_ds *value, ge_ds *err)
{
    *has = false;
    if (file->has) {
        ge_ds p = {0};
        if (file->n && file->s[0] == '/')
            ge_ds_catn(&p, file->s, file->n);
        else {
            size_t bl = strlen(base);
            ge_ds_cat(&p, base);
            if (bl && base[bl - 1] != '/' && file->n) ge_ds_ch(&p, '/');
            ge_ds_catn(&p, file->s, file->n);
        }
        char *path = rv_ds_take(&p, nullptr);
        struct stat st;
        if (stat(path, &st) == 0 && (st.st_mode & 077))
            rv_log(RV_WARN, "station_core::config",
                   "le fichier de secret %s est lisible par d'autres comptes (chmod 600 conseillé)", path);
        FILE *f = fopen(path, "rb");
        int saved = 0;
        ge_ds d = {0};
        if (f) {
            char buf[4096];
            size_t k;
            while ((k = fread(buf, 1, sizeof buf, f)) > 0) ge_ds_catn(&d, buf, k);
            if (ferror(f)) saved = EIO;
            fclose(f);
            cp_memzero_secure(buf, sizeof buf);
        } else
            saved = errno;
        if (saved || !ge_utf8_valid(d.s ? d.s : "", d.len)) {
            ge_ds_cat(err, "lecture du fichier de secret ");
            ge_ds_cat(err, path);
            ge_ds_cat(err, RV_SEP);
            if (saved) {
                ge_ds_cat(err, strerror(saved));
                ge_ds_cat(err, " (os error ");
                ge_ds_int(err, saved, 0, false);
                ge_ds_ch(err, ')');
            } else
                ge_ds_cat(err, "stream did not contain valid UTF-8");
            if (d.s) cp_memzero_secure(d.s, d.len);
            ge_ds_free(&d);
            free(path);
            return false;
        }
        free(path);
        size_t len = d.len;
        while (len && (d.s[len - 1] == '\r' || d.s[len - 1] == '\n')) len--;
        ge_ds_catn(value, d.s ? d.s : "", len);
        if (d.s) cp_memzero_secure(d.s, d.len);
        ge_ds_free(&d);
        *has = true;
        return true;
    }
    if (env->has) {
        char *name = rv_xstrndup(env->s, env->n);
        const char *v = (strlen(name) == env->n && env->n && !strchr(name, '=')) ? getenv(name) : nullptr;
        if (!v) {
            ge_ds_cat(err, "variable ");
            ge_ds_catn(err, env->s, env->n);
            ge_ds_cat(err, " absente" RV_SEP "environment variable not found");
            free(name);
            return false;
        }
        free(name);
        ge_ds_cat(value, v);
        *has = true;
        return true;
    }
    return true;
}

void rv_err_alt(ge_ds *e)
{
    for (size_t i = 0; i < e->len; i++)
        if (e->s[i] == RV_SEP[0]) {
            ge_ds t = {0};
            ge_ds_catn(&t, e->s, i);
            ge_ds_cat(&t, ": ");
            ge_ds_catn(&t, e->s + i + 1, e->len - i - 1);
            ge_ds_free(e);
            *e = t;
            i++;
        }
}

void rv_err_debug(ge_ds *out, const char *e, size_t n)
{
    size_t parts = 1;
    for (size_t i = 0; i < n; i++) parts += e[i] == RV_SEP[0];
    const char *sep = memchr(e, RV_SEP[0], n);
    size_t first = sep ? (size_t)(sep - e) : n;
    ge_ds_catn(out, e, first);
    if (parts == 1) return;
    ge_ds_cat(out, "\n\nCaused by:");
    size_t k = 0, a = first + 1;
    while (a <= n) {
        const char *nx = memchr(e + a, RV_SEP[0], n - a);
        size_t b = nx ? (size_t)(nx - e) : n;
        ge_ds_cat(out, "\n");
        if (parts > 2) {
            char num[24];
            snprintf(num, sizeof num, "%5zu: ", k);
            ge_ds_cat(out, num);
        } else
            ge_ds_cat(out, "    ");
        for (size_t i = a; i < b; i++) {
            ge_ds_ch(out, e[i]);
            if (e[i] == '\n') ge_ds_cat(out, parts > 2 ? "       " : "    ");
        }
        k++;
        a = b + 1;
    }
}
