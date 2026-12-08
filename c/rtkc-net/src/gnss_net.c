/* Frontière C du cœur réseau.
 * Mêmes noms, mêmes signatures et même disposition que include/gnss_net.h,
 * l'en-tête public de crates/gnss-net-ffi (branche travail/moteur-reseau-c).
 * Le rejeu lit un dossier de gnss-sim et rend les enregistrements de
 * gnss_net_state comme fabrique --etat. Le contexte direct (mesures poussées,
 * RTCM, ANTEX) n'est pas porté par ce cœur : ces appels renvoient
 * GNSS_NET_ERR_ORDER. */
#include "gnss_net.h"
#include "liaison.h"

#include <pthread.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define NCTX 64

typedef struct Ctx {
    uint64_t id;
    pthread_mutex_t mu;
    int ref;
    int mort;
    int rejeu;
    MnetPoint *pts;
    int npts;
    int cap;
    int debut;
    int fin;
    int suivant;
    int epoques;
    int nsta;
    char noms[8][GNSS_NET_NAME_MAX];
} Ctx;

static Ctx *slots[NCTX];
static uint64_t prochain = 1;
static pthread_mutex_t registre = PTHREAD_MUTEX_INITIALIZER;
static thread_local char dernier[512];

static void noter(const char *m)
{
    snprintf(dernier, sizeof dernier, "%s", m ? m : "");
}

static void noter_f(const char *fmt, unsigned long long a)
{
    snprintf(dernier, sizeof dernier, fmt, a);
}

static int frontiere_utf8(const char *s, int n)
{
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

uint32_t gnss_net_api_version(void) { return GNSS_NET_API_VERSION; }

const char *gnss_net_status_text(int32_t status)
{
    switch (status) {
    case GNSS_NET_OK: return "ok";
    case GNSS_NET_END: return "end of replay";
    case GNSS_NET_ERR_NULL: return "nullptr pointer";
    case GNSS_NET_ERR_ARGUMENT: return "invalid argument";
    case GNSS_NET_ERR_VERSION: return "interface version mismatch";
    case GNSS_NET_ERR_HANDLE: return "unknown or destroyed context";
    case GNSS_NET_ERR_ORDER: return "call not valid now";
    case GNSS_NET_ERR_IO: return "file not readable";
    case GNSS_NET_ERR_DATA: return "data not decodable";
    case GNSS_NET_ERR_BUFFER: return "buffer too small";
    case GNSS_NET_ERR_PANIC: return "internal error";
    default: return "unknown status";
    }
}

int32_t gnss_net_last_error(char *buf, size_t cap, size_t *len)
{
    size_t n = strlen(dernier);
    if (len) *len = n;
    if (cap == 0) return n == 0 ? GNSS_NET_OK : GNSS_NET_ERR_BUFFER;
    if (!buf) return GNSS_NET_ERR_NULL;
    if (n >= cap) {
        int k = frontiere_utf8(dernier, (int)cap - 1);
        memcpy(buf, dernier, (size_t)k);
        buf[k] = '\0';
        return GNSS_NET_ERR_BUFFER;
    }
    memcpy(buf, dernier, n + 1);
    return GNSS_NET_OK;
}

static int32_t version(uint32_t api_version)
{
    if (api_version != GNSS_NET_API_VERSION) {
        snprintf(dernier, sizeof dernier,
                 "interface version %u requested, this library implements version %u",
                 api_version, GNSS_NET_API_VERSION);
        return GNSS_NET_ERR_VERSION;
    }
    return GNSS_NET_OK;
}

static int32_t direct_refuse(const char *fn)
{
    snprintf(dernier, sizeof dernier,
             "%s: direct context is not implemented in this build; use gnss_net_replay_open", fn);
    return GNSS_NET_ERR_ORDER;
}

int32_t gnss_net_create(uint32_t api_version, GnssNetCtx *out)
{
    int32_t v;
    noter("");
    if (!out) {
        noter("out is nullptr");
        return GNSS_NET_ERR_NULL;
    }
    v = version(api_version);
    if (v != GNSS_NET_OK) return v;
    return direct_refuse("gnss_net_create");
}

int32_t gnss_net_add_station(GnssNetCtx ctx, const struct GnssNetStationDesc *desc, int32_t *index)
{
    (void)ctx;
    (void)desc;
    (void)index;
    noter("");
    return direct_refuse("gnss_net_add_station");
}

int32_t gnss_net_load_antex(GnssNetCtx ctx, const char *text, size_t len)
{
    (void)ctx;
    (void)text;
    (void)len;
    noter("");
    return direct_refuse("gnss_net_load_antex");
}

int32_t gnss_net_load_nav_rinex(GnssNetCtx ctx, const char *text, size_t len, size_t *count)
{
    (void)ctx;
    (void)text;
    (void)len;
    (void)count;
    noter("");
    return direct_refuse("gnss_net_load_nav_rinex");
}

int32_t gnss_net_push_nav_rtcm(GnssNetCtx ctx, const uint8_t *bytes, size_t len,
                              struct GnssNetTime now, size_t *count)
{
    (void)ctx;
    (void)bytes;
    (void)len;
    (void)now;
    (void)count;
    noter("");
    return direct_refuse("gnss_net_push_nav_rtcm");
}

int32_t gnss_net_push_obs(GnssNetCtx ctx, int32_t base, struct GnssNetTime t,
                         const struct GnssNetSignal *signals, size_t n)
{
    (void)ctx;
    (void)base;
    (void)t;
    (void)signals;
    (void)n;
    noter("");
    return direct_refuse("gnss_net_push_obs");
}

int32_t gnss_net_step(GnssNetCtx ctx, struct GnssNetTime t)
{
    (void)ctx;
    (void)t;
    noter("");
    return direct_refuse("gnss_net_step");
}

int32_t gnss_net_selftest_panic(void)
{
    /* Le garde de la bibliothèque Rust rattrape la panique et rend
     * GNSS_NET_ERR_PANIC. Ce cœur n'a pas de runtime qui panique : le code
     * et le message sont les mêmes, le processus ne s'arrête pas. */
    noter("internal error (Rust panic caught at the boundary): (no message)");
    return GNSS_NET_ERR_PANIC;
}

static void empiler(void *ud, const MnetPoint *p)
{
    Ctx *c = ud;
    if (c->npts == c->cap) {
        int cap;
        size_t octets;
        MnetPoint *n;
        /* Le nombre de lignes vient des fichiers lus : doublement et taille
         * vérifiés (ckd_*), refus au-delà d'un int. */
        if (c->cap == 0)
            cap = 256;
        else if (ckd_mul(&cap, c->cap, 2))
            return;
        if (ckd_mul(&octets, (size_t)cap, sizeof *c->pts)) return;
        n = realloc(c->pts, octets);
        if (!n) return;
        c->pts = n;
        c->cap = cap;
    }
    c->pts[c->npts++] = *p;
}

static void trim(char *s)
{
    char *a = s, *b;
    while (*a == ' ' || *a == '\t') a++;
    if (a != s) memmove(s, a, strlen(a) + 1);
    b = s + strlen(s);
    while (b > s && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) *--b = '\0';
}

/* Noms de coordonnees.csv, dans l'ordre du fichier (celui du rejeu Rust). */
static int lire_stations(const char *dir, char noms[][GNSS_NET_NAME_MAX], int max)
{
    char chemin[576], ligne[256];
    FILE *f;
    int n = 0, premiere = 1;
    size_t ndir = strlen(dir);
    if (ndir + 17 >= sizeof chemin) return -1;
    memcpy(chemin, dir, ndir);
    memcpy(chemin + ndir, "/coordonnees.csv", 17);
    f = fopen(chemin, "r");
    if (!f) return -1;
    while (fgets(ligne, sizeof ligne, f)) {
        char *v;
        trim(ligne);
        if (!ligne[0]) continue;
        if (premiere) {
            premiere = 0;
            continue;
        }
        v = strchr(ligne, ',');
        if (v) *v = '\0';
        trim(ligne);
        {
            size_t L = strlen(ligne);
            if (!ligne[0] || L >= GNSS_NET_NAME_MAX) {
                fclose(f);
                return -2;
            }
            if (n >= max) {
                fclose(f);
                return -3;
            }
            memset(noms[n], 0, GNSS_NET_NAME_MAX);
            memcpy(noms[n], ligne, L);
        }
        n++;
    }
    fclose(f);
    return n;
}

static int dans_liste(char demande[][GNSS_NET_NAME_MAX], int nd, const char *nom)
{
    int i;
    for (i = 0; i < nd; i++)
        if (strcmp(demande[i], nom) == 0) return 1;
    return 0;
}

static Ctx *trouver(uint64_t id)
{
    int i;
    for (i = 0; i < NCTX; i++)
        if (slots[i] && slots[i]->id == id && !slots[i]->mort) return slots[i];
    return nullptr;
}

static int32_t entrer(GnssNetCtx h, Ctx **out)
{
    Ctx *c;
    if (h == 0) {
        noter("null context handle");
        return GNSS_NET_ERR_NULL;
    }
    pthread_mutex_lock(&registre);
    c = trouver(h);
    if (!c) {
        pthread_mutex_unlock(&registre);
        noter_f("context %llu is unknown or already destroyed", (unsigned long long)h);
        return GNSS_NET_ERR_HANDLE;
    }
    c->ref++;
    pthread_mutex_unlock(&registre);
    pthread_mutex_lock(&c->mu);
    *out = c;
    return GNSS_NET_OK;
}

static void detruire(Ctx *c)
{
    pthread_mutex_destroy(&c->mu);
    free(c->pts);
    free(c);
}

static void sortir(Ctx *c)
{
    int libere = 0;
    pthread_mutex_unlock(&c->mu);
    pthread_mutex_lock(&registre);
    c->ref--;
    if (c->mort && c->ref == 0) libere = 1;
    pthread_mutex_unlock(&registre);
    if (libere) detruire(c);
}

int32_t gnss_net_replay_open(uint32_t api_version, const char *dir, size_t dir_len,
                            const char *bases, size_t bases_len, GnssNetCtx *out)
{
    char dossier[512];
    char toutes[8][GNSS_NET_NAME_MAX];
    char demande[8][GNSS_NET_NAME_MAX];
    char gardees[8][GNSS_NET_NAME_MAX];
    char liste[256];
    struct stat st;
    int nt, nd = 0, ng = 0, i, slot = -1, code, v;
    Ctx *c;
    noter("");
    if (!out) {
        noter("out is nullptr");
        return GNSS_NET_ERR_NULL;
    }
    if (!dir || (bases_len > 0 && !bases)) {
        noter("nullptr pointer");
        return GNSS_NET_ERR_NULL;
    }
    v = version(api_version);
    if (v != GNSS_NET_OK) return v;
    if (dir_len == 0 || dir_len >= sizeof dossier) {
        noter(dir_len == 0 ? "dir is empty" : "dir is too long");
        return GNSS_NET_ERR_ARGUMENT;
    }
    memcpy(dossier, dir, dir_len);
    dossier[dir_len] = '\0';
    if (stat(dossier, &st) != 0 || !S_ISDIR(st.st_mode)) {
        char court[160];
        size_t n = strlen(dossier);
        if (n >= sizeof court) n = sizeof court - 1;
        memcpy(court, dossier, n);
        court[n] = '\0';
        snprintf(dernier, sizeof dernier, "%s: not a readable directory", court);
        return GNSS_NET_ERR_IO;
    }
    nt = lire_stations(dossier, toutes, 8);
    if (nt < 0) {
        noter(nt == -1 ? "coordonnees.csv: file not readable" : "coordonnees.csv: data not decodable");
        return nt == -1 ? GNSS_NET_ERR_IO : GNSS_NET_ERR_DATA;
    }
    if (bases_len > 0) {
        size_t k = 0;
        while (k < bases_len) {
            size_t d = 0;
            char nom[GNSS_NET_NAME_MAX];
            while (k < bases_len && (bases[k] == ' ' || bases[k] == '\t')) k++;
            while (k < bases_len && bases[k] != ',') {
                if (d + 1 >= sizeof nom) {
                    noter("bases: name too long");
                    return GNSS_NET_ERR_ARGUMENT;
                }
                nom[d++] = bases[k++];
            }
            while (d > 0 && (nom[d - 1] == ' ' || nom[d - 1] == '\t')) d--;
            nom[d] = '\0';
            if (k < bases_len && bases[k] == ',') k++;
            if (!nom[0]) continue;
            if (nd >= 8) {
                noter("bases: too many names");
                return GNSS_NET_ERR_ARGUMENT;
            }
            snprintf(demande[nd], GNSS_NET_NAME_MAX, "%s", nom);
            nd++;
        }
        for (i = 0; i < nd; i++) {
            int j, vu = 0;
            for (j = 0; j < nt; j++)
                if (strcmp(toutes[j], demande[i]) == 0) vu = 1;
            if (!vu) {
                char court[160];
                size_t nc = strlen(dossier);
                if (nc >= sizeof court) nc = sizeof court - 1;
                memcpy(court, dossier, nc);
                court[nc] = '\0';
                snprintf(dernier, sizeof dernier, "bases: %s is not a station of %s", demande[i],
                         court);
                return GNSS_NET_ERR_ARGUMENT;
            }
        }
    }
    for (i = 0; i < nt && ng < 8; i++) {
        if (nd > 0 && !dans_liste(demande, nd, toutes[i])) continue;
        memcpy(gardees[ng], toutes[i], GNSS_NET_NAME_MAX);
        ng++;
    }
    if ((nd == 0 && nt > 8) || (nd > 0 && nd > 8)) {
        noter("this build holds eight stations");
        return GNSS_NET_ERR_ARGUMENT;
    }
    if (ng < 3) {
        noter("the network needs at least three bases");
        return GNSS_NET_ERR_ARGUMENT;
    }
    liste[0] = '\0';
    for (i = 0; i < ng; i++) {
        if (i) strncat(liste, ",", sizeof liste - strlen(liste) - 1);
        strncat(liste, gardees[i], sizeof liste - strlen(liste) - 1);
    }
    c = calloc(1, sizeof *c);
    if (!c) {
        noter("out of memory");
        return GNSS_NET_ERR_DATA;
    }
    pthread_mutex_init(&c->mu, nullptr);
    c->rejeu = 1;
    c->nsta = ng;
    for (i = 0; i < ng; i++) memcpy(c->noms[i], gardees[i], GNSS_NET_NAME_MAX);
    code = mnet_reseau_ex(dossier, gardees[0], liste, 0, 24, nullptr, empiler, c);
    if (c->npts == 0) {
        detruire(c);
        noter(code == 2 ? "file not readable" : "data not decodable");
        return code == 2 ? GNSS_NET_ERR_IO : GNSS_NET_ERR_DATA;
    }
    pthread_mutex_lock(&registre);
    for (i = 0; i < NCTX; i++) {
        if (!slots[i]) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&registre);
        detruire(c);
        noter("too many contexts");
        return GNSS_NET_ERR_ARGUMENT;
    }
    c->id = prochain++;
    slots[slot] = c;
    pthread_mutex_unlock(&registre);
    *out = c->id;
    noter("");
    return GNSS_NET_OK;
}

int32_t gnss_net_free(GnssNetCtx ctx)
{
    Ctx *c = nullptr;
    int i, libere = 0;
    noter("");
    if (ctx == 0) {
        noter("null context handle");
        return GNSS_NET_ERR_NULL;
    }
    pthread_mutex_lock(&registre);
    for (i = 0; i < NCTX; i++) {
        if (slots[i] && slots[i]->id == ctx && !slots[i]->mort) {
            c = slots[i];
            slots[i] = nullptr;
            c->mort = 1;
            libere = c->ref == 0;
            break;
        }
    }
    pthread_mutex_unlock(&registre);
    if (!c) {
        noter_f("context %llu is unknown or already destroyed", (unsigned long long)ctx);
        return GNSS_NET_ERR_HANDLE;
    }
    if (libere) detruire(c);
    return GNSS_NET_OK;
}

static int meme_instant(const MnetPoint *a, const MnetPoint *b)
{
    return a->y == b->y && a->mo == b->mo && a->d == b->d && a->h == b->h && a->mi == b->mi
        && a->sec == b->sec;
}

int32_t gnss_net_replay_next(GnssNetCtx ctx, struct GnssNetTime *t)
{
    Ctx *c;
    int32_t rc = entrer(ctx, &c);
    int i;
    if (rc != GNSS_NET_OK) return rc;
    noter("");
    if (!c->rejeu) {
        noter("gnss_net_replay_next: direct context, use gnss_net_step");
        sortir(c);
        return GNSS_NET_ERR_ORDER;
    }
    if (c->suivant >= c->npts) {
        sortir(c);
        return GNSS_NET_END;
    }
    c->debut = c->suivant;
    i = c->debut + 1;
    while (i < c->npts && meme_instant(&c->pts[c->debut], &c->pts[i])) i++;
    c->fin = i;
    c->suivant = i;
    c->epoques++;
    if (t) {
        t->gps_sec = c->pts[c->debut].gps_sec;
        t->frac = c->pts[c->debut].frac;
    }
    sortir(c);
    return GNSS_NET_OK;
}

int32_t gnss_net_station_count(GnssNetCtx ctx, int32_t *count)
{
    Ctx *c;
    int32_t rc = entrer(ctx, &c);
    if (rc != GNSS_NET_OK) return rc;
    noter("");
    if (!count) {
        noter("count is nullptr");
        sortir(c);
        return GNSS_NET_ERR_NULL;
    }
    *count = c->nsta;
    sortir(c);
    return GNSS_NET_OK;
}

int32_t gnss_net_station_index(GnssNetCtx ctx, const char *name, size_t len, int32_t *index)
{
    Ctx *c;
    int32_t rc = entrer(ctx, &c);
    int i;
    if (rc != GNSS_NET_OK) return rc;
    noter("");
    if (!name || !index) {
        noter("nullptr pointer");
        sortir(c);
        return GNSS_NET_ERR_NULL;
    }
    for (i = 0; i < c->nsta; i++) {
        if (strlen(c->noms[i]) == len && memcmp(c->noms[i], name, len) == 0) {
            *index = i;
            sortir(c);
            return GNSS_NET_OK;
        }
    }
    noter("unknown name");
    sortir(c);
    return GNSS_NET_ERR_ARGUMENT;
}

int32_t gnss_net_info(GnssNetCtx ctx, struct GnssNetInfo *info)
{
    Ctx *c;
    int32_t rc = entrer(ctx, &c);
    if (rc != GNSS_NET_OK) return rc;
    noter("");
    if (!info) {
        noter("info is nullptr");
        sortir(c);
        return GNSS_NET_ERR_NULL;
    }
    info->stations = c->nsta;
    info->links = c->nsta >= 2 ? (c->nsta * (c->nsta - 1)) / 2 : 0;
    info->triangles = c->nsta >= 3 ? 1 : 0;
    info->replay = 1;
    info->epochs = c->epoques;
    sortir(c);
    return GNSS_NET_OK;
}

int32_t gnss_net_state(GnssNetCtx ctx, int32_t master, struct GnssNetRecord *out, size_t cap,
                      size_t *count)
{
    Ctx *c;
    int32_t rc = entrer(ctx, &c);
    size_t n = 0, i;
    if (rc != GNSS_NET_OK) return rc;
    noter("");
    if (master < 0 || master >= c->nsta) {
        snprintf(dernier, sizeof dernier, "master %d: %d stations", master, c->nsta);
        sortir(c);
        return GNSS_NET_ERR_ARGUMENT;
    }
    for (i = (size_t)c->debut; i < (size_t)c->fin; i++) {
        if (c->pts[i].base < 0) continue;
        if (c->pts[i].maitre == master) n++;
    }
    if (count) *count = n;
    if (n > cap) {
        snprintf(dernier, sizeof dernier, "%zu records, room for %zu", n, cap);
        sortir(c);
        return GNSS_NET_ERR_BUFFER;
    }
    if (n && !out) {
        noter("out is nullptr");
        sortir(c);
        return GNSS_NET_ERR_NULL;
    }
    n = 0;
    for (i = (size_t)c->debut; i < (size_t)c->fin; i++) {
        const MnetPoint *p = &c->pts[i];
        struct GnssNetRecord *r;
        if (p->base < 0 || p->maitre != master) continue;
        r = &out[n++];
        memset(r, 0, sizeof *r);
        r->time.gps_sec = p->gps_sec;
        r->time.frac = p->frac;
        r->year = p->y;
        r->month = p->mo;
        r->day = p->d;
        r->hour = p->h;
        r->minute = p->mi;
        r->second = p->sec;
        r->base = p->base;
        snprintf(r->base_name, sizeof r->base_name, "%s", c->noms[p->base]);
        r->hops = p->hops;
        r->sys = p->sys;
        r->prn = p->prn;
        snprintf(r->sat_id, sizeof r->sat_id, "%s%02d", p->sys == GNSS_NET_SYS_GPS ? "G" : "E",
                 p->prn);
        r->closed = p->ferme;
        r->wl = p->wl;
        r->n1 = p->n1;
        r->iono_m = p->iono;
        /* Même addition que le fichier : la colonne nondisp est le tout,
         * modèle compris. tropo_model_m en est la part. */
        r->nondisp_m = p->nondisp + p->tropo;
        r->tropo_model_m = p->tropo;
        r->sigma_iono_m = p->sig_i;
        r->sigma_nondisp_m = p->sig_n;
        r->el_deg = p->el;
    }
    sortir(c);
    return GNSS_NET_OK;
}
