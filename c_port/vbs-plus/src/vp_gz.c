/* Lecture gzip / deflate (RFC 1952, RFC 1951). Voir vp_gz.h. */
#include "vbs_plus/vp_gz.h"

#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"

#define MAX_BITS 15
#define MAX_LITT 288
#define MAX_DIST 30
#define MAX_LONG 19

typedef struct {
    const uint8_t *in;
    size_t n, pos;
    uint32_t reserve; /* bits lus de l'entrée, pas encore consommés (poids faible d'abord) */
    unsigned n_reserve;
    uint8_t *out;
    size_t n_out, cap_out, limite;
} flux;

/* Table de Huffman canonique : nombre de codes par longueur, symboles rangés par code. */
typedef struct {
    uint16_t nombre[MAX_BITS + 1];
    uint16_t symbole[MAX_LITT];
} table;

bool vp_gz_est(const uint8_t *in, size_t n)
{
    return in && n >= 2 && in[0] == 0x1f && in[1] == 0x8b;
}

uint32_t vp_gz_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    static uint32_t t[256];
    static bool pret = false;
    if (!pret) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1u) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        pret = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = t[(crc ^ p[i]) & 0xffu] ^ (crc >> 8);
    return ~crc;
}

/* `nb` bits (au plus 16) de l'entrée : GC_OK ou GC_ERR_DOMAIN (entrée épuisée). */
static int bits(flux *f, unsigned nb, uint32_t *v)
{
    while (f->n_reserve < nb) {
        if (f->pos >= f->n) return GC_ERR_DOMAIN;
        f->reserve |= (uint32_t)f->in[f->pos++] << f->n_reserve;
        f->n_reserve += 8;
    }
    *v = nb ? f->reserve & ((1u << nb) - 1u) : 0u;
    f->reserve >>= nb;
    f->n_reserve -= nb;
    return GC_OK;
}

static int ecrire(flux *f, uint8_t c)
{
    if (f->n_out >= f->limite) return GC_ERR_BUF;
    if (f->n_out + 1 >= f->cap_out) {
        size_t cap = f->cap_out ? f->cap_out * 2 : 65536;
        if (cap > f->limite + 1) cap = f->limite + 1;
        if (cap <= f->n_out + 1) return GC_ERR_BUF;
        uint8_t *p = realloc(f->out, cap);
        if (!p) return GC_ERR_NOMEM;
        f->out = p;
        f->cap_out = cap;
    }
    f->out[f->n_out++] = c;
    return GC_OK;
}

/* Construit la table des longueurs `l[0..n)`. `complet` : la table doit couvrir tout l'espace des
 * codes (sauf le cas permis d'un seul code d'un bit). GC_OK ou GC_ERR_DOMAIN. */
static int construire(table *t, const uint8_t *l, size_t n, bool *vide)
{
    uint16_t debut[MAX_BITS + 2];
    memset(t, 0, sizeof *t);
    for (size_t i = 0; i < n; i++) t->nombre[l[i]]++;
    *vide = t->nombre[0] == n;
    if (*vide) return GC_OK;
    int reste = 1;
    for (int b = 1; b <= MAX_BITS; b++) {
        reste <<= 1;
        reste -= t->nombre[b];
        if (reste < 0) return GC_ERR_DOMAIN; /* plus de codes que la longueur ne le permet */
    }
    /* Table incomplète : permise seulement pour un code unique (RFC 1951, § 3.2.7). */
    if (reste > 0 && !(n - t->nombre[0] == 1 && t->nombre[1] == 1)) return GC_ERR_DOMAIN;
    debut[1] = 0;
    for (int b = 1; b <= MAX_BITS; b++) debut[b + 1] = (uint16_t)(debut[b] + t->nombre[b]);
    for (size_t i = 0; i < n; i++)
        if (l[i] != 0) t->symbole[debut[l[i]]++] = (uint16_t)i;
    return GC_OK;
}

static int decoder(flux *f, const table *t, uint32_t *sym)
{
    int code = 0, premier = 0, rang = 0;
    for (int b = 1; b <= MAX_BITS; b++) {
        uint32_t v;
        int rc = bits(f, 1, &v);
        if (rc != GC_OK) return rc;
        code |= (int)v;
        int nb = t->nombre[b];
        if (code - nb < premier) {
            *sym = t->symbole[rang + (code - premier)];
            return GC_OK;
        }
        rang += nb;
        premier += nb;
        premier <<= 1;
        code <<= 1;
    }
    return GC_ERR_DOMAIN;
}

static const uint16_t LONG_BASE[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LONG_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DIST_BASE[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                       193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* Bloc compressé : `debut_membre` est le rang, dans la sortie, du premier octet du membre gzip
 * (une distance ne remonte pas plus loin). */
static int bloc(flux *f, const table *tl, const table *td, bool dist_vide, size_t debut_membre)
{
    for (;;) {
        uint32_t sym;
        int rc = decoder(f, tl, &sym);
        if (rc != GC_OK) return rc;
        if (sym < 256) {
            rc = ecrire(f, (uint8_t)sym);
            if (rc != GC_OK) return rc;
            continue;
        }
        if (sym == 256) return GC_OK;
        sym -= 257;
        if (sym >= 29 || dist_vide) return GC_ERR_DOMAIN;
        uint32_t extra;
        rc = bits(f, LONG_EXTRA[sym], &extra);
        if (rc != GC_OK) return rc;
        size_t longueur = (size_t)LONG_BASE[sym] + extra;
        uint32_t ds;
        rc = decoder(f, td, &ds);
        if (rc != GC_OK) return rc;
        if (ds >= 30) return GC_ERR_DOMAIN;
        rc = bits(f, DIST_EXTRA[ds], &extra);
        if (rc != GC_OK) return rc;
        size_t distance = (size_t)DIST_BASE[ds] + extra;
        if (distance > f->n_out - debut_membre) return GC_ERR_DOMAIN;
        for (size_t i = 0; i < longueur; i++) {
            rc = ecrire(f, f->out[f->n_out - distance]);
            if (rc != GC_OK) return rc;
        }
    }
}

static int bloc_fixe(flux *f, size_t debut_membre)
{
    uint8_t l[MAX_LITT];
    table tl, td;
    bool vide;
    for (int i = 0; i < 144; i++) l[i] = 8;
    for (int i = 144; i < 256; i++) l[i] = 9;
    for (int i = 256; i < 280; i++) l[i] = 7;
    for (int i = 280; i < 288; i++) l[i] = 8;
    int rc = construire(&tl, l, 288, &vide);
    if (rc != GC_OK) return rc;
    /* Les 30 codes de distance de 5 bits (les codes 30 et 31 n'existent pas : table incomplète
     * par construction, lue directement). */
    memset(&td, 0, sizeof td);
    td.nombre[5] = 32;
    for (uint16_t i = 0; i < 32; i++) td.symbole[i] = i;
    return bloc(f, &tl, &td, false, debut_membre);
}

static int bloc_dynamique(flux *f, size_t debut_membre)
{
    static const uint8_t ordre[MAX_LONG] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint32_t nl, nd, nc;
    int rc = bits(f, 5, &nl);
    if (rc == GC_OK) rc = bits(f, 5, &nd);
    if (rc == GC_OK) rc = bits(f, 4, &nc);
    if (rc != GC_OK) return rc;
    nl += 257;
    nd += 1;
    nc += 4;
    if (nl > 286 || nd > MAX_DIST) return GC_ERR_DOMAIN;
    uint8_t l[MAX_LITT + MAX_DIST];
    memset(l, 0, sizeof l);
    for (uint32_t i = 0; i < nc; i++) {
        uint32_t v;
        rc = bits(f, 3, &v);
        if (rc != GC_OK) return rc;
        l[ordre[i]] = (uint8_t)v;
    }
    table tc;
    bool vide;
    rc = construire(&tc, l, MAX_LONG, &vide);
    if (rc != GC_OK) return rc;
    if (vide) return GC_ERR_DOMAIN;
    memset(l, 0, sizeof l);
    uint32_t i = 0;
    while (i < nl + nd) {
        uint32_t sym;
        rc = decoder(f, &tc, &sym);
        if (rc != GC_OK) return rc;
        if (sym < 16) {
            l[i++] = (uint8_t)sym;
            continue;
        }
        uint8_t valeur = 0;
        uint32_t fois;
        if (sym == 16) {
            if (i == 0) return GC_ERR_DOMAIN;
            valeur = l[i - 1];
            rc = bits(f, 2, &fois);
            fois += 3;
        } else if (sym == 17) {
            rc = bits(f, 3, &fois);
            fois += 3;
        } else {
            rc = bits(f, 7, &fois);
            fois += 11;
        }
        if (rc != GC_OK) return rc;
        if (i + fois > nl + nd) return GC_ERR_DOMAIN;
        while (fois--) l[i++] = valeur;
    }
    if (l[256] == 0) return GC_ERR_DOMAIN; /* pas de code de fin de bloc */
    table tl, td;
    bool dist_vide;
    rc = construire(&tl, l, nl, &vide);
    if (rc != GC_OK) return rc;
    rc = construire(&td, l + nl, nd, &dist_vide);
    if (rc != GC_OK) return rc;
    return bloc(f, &tl, &td, dist_vide, debut_membre);
}

static int deflate(flux *f)
{
    size_t debut_membre = f->n_out;
    for (;;) {
        uint32_t dernier, type;
        int rc = bits(f, 1, &dernier);
        if (rc == GC_OK) rc = bits(f, 2, &type);
        if (rc != GC_OK) return rc;
        if (type == 0) {
            /* Bloc non compressé : on repart d'un octet entier. */
            f->reserve = 0;
            f->n_reserve = 0;
            if (f->n - f->pos < 4) return GC_ERR_DOMAIN;
            unsigned len = (unsigned)f->in[f->pos] | ((unsigned)f->in[f->pos + 1] << 8);
            unsigned nlen = (unsigned)f->in[f->pos + 2] | ((unsigned)f->in[f->pos + 3] << 8);
            f->pos += 4;
            if ((len ^ nlen) != 0xffffu || f->n - f->pos < len) return GC_ERR_DOMAIN;
            for (unsigned i = 0; i < len; i++) {
                rc = ecrire(f, f->in[f->pos++]);
                if (rc != GC_OK) return rc;
            }
        } else if (type == 1) {
            rc = bloc_fixe(f, debut_membre);
        } else if (type == 2) {
            rc = bloc_dynamique(f, debut_membre);
        } else {
            rc = GC_ERR_DOMAIN;
        }
        if (rc != GC_OK) return rc;
        if (dernier) return GC_OK;
    }
}

/* En-tête d'un membre gzip : avance f->pos jusqu'aux données. */
static int entete(flux *f)
{
    if (f->n - f->pos < 10) return GC_ERR_DOMAIN;
    const uint8_t *h = f->in + f->pos;
    if (h[0] != 0x1f || h[1] != 0x8b || h[2] != 8 || (h[3] & 0xe0u) != 0) return GC_ERR_DOMAIN;
    uint8_t drapeaux = h[3];
    f->pos += 10;
    if (drapeaux & 4u) { /* champ supplémentaire */
        if (f->n - f->pos < 2) return GC_ERR_DOMAIN;
        size_t xlen = (size_t)f->in[f->pos] | ((size_t)f->in[f->pos + 1] << 8);
        f->pos += 2;
        if (f->n - f->pos < xlen) return GC_ERR_DOMAIN;
        f->pos += xlen;
    }
    for (unsigned q = 0; q < 2; q++) /* nom, puis commentaire : chaînes terminées par un nul */
        if (drapeaux & (q == 0 ? 8u : 16u)) {
            while (f->pos < f->n && f->in[f->pos] != 0) f->pos++;
            if (f->pos >= f->n) return GC_ERR_DOMAIN;
            f->pos++;
        }
    if (drapeaux & 2u) { /* CRC de l'en-tête */
        if (f->n - f->pos < 2) return GC_ERR_DOMAIN;
        f->pos += 2;
    }
    return GC_OK;
}

int vp_gz_lire(const uint8_t *in, size_t n, size_t limite, uint8_t **out, size_t *n_out)
{
    if (!in || !out || !n_out) return GC_ERR_NULL;
    *out = nullptr;
    *n_out = 0;
    flux f = {.in = in, .n = n, .limite = limite};
    int rc = GC_OK;
    bool un = false;
    while (rc == GC_OK && f.pos < f.n) {
        /* Des zéros après le dernier membre sont tolérés (bourrage de bande). */
        if (un && f.in[f.pos] == 0) {
            f.pos++;
            continue;
        }
        rc = entete(&f);
        if (rc != GC_OK) break;
        size_t debut = f.n_out;
        f.reserve = 0;
        f.n_reserve = 0;
        rc = deflate(&f);
        if (rc != GC_OK) break;
        /* Les bits non consommés du dernier octet sont perdus ; la fin du membre est alignée. */
        if (f.n - f.pos < 8) {
            rc = GC_ERR_DOMAIN;
            break;
        }
        const uint8_t *q = f.in + f.pos;
        uint32_t crc = (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
        uint32_t taille = (uint32_t)q[4] | ((uint32_t)q[5] << 8) | ((uint32_t)q[6] << 16) | ((uint32_t)q[7] << 24);
        f.pos += 8;
        size_t ecrit = f.n_out - debut;
        if ((uint32_t)(ecrit & 0xffffffffu) != taille || vp_gz_crc32(0, f.out ? f.out + debut : in, ecrit) != crc) {
            rc = GC_ERR_DOMAIN;
            break;
        }
        un = true;
    }
    if (rc == GC_OK && !un) rc = GC_ERR_DOMAIN;
    if (rc == GC_OK && !f.out) {
        f.out = malloc(1);
        if (!f.out) rc = GC_ERR_NOMEM;
    }
    if (rc != GC_OK) {
        free(f.out);
        return rc;
    }
    f.out[f.n_out] = 0;
    *out = f.out;
    *n_out = f.n_out;
    return GC_OK;
}

/* ---- Fichiers « .Z » (LZW de la commande `compress`) ------------------------------------- */

bool vp_z_est(const uint8_t *in, size_t n)
{
    return in && n >= 3 && in[0] == 0x1f && in[1] == 0x9d;
}

#define Z_BITS_MAX 16
#define Z_EFFACER 256

int vp_z_lire(const uint8_t *in, size_t n, size_t limite, uint8_t **out, size_t *n_out)
{
    if (!in || !out || !n_out) return GC_ERR_NULL;
    *out = nullptr;
    *n_out = 0;
    if (!vp_z_est(in, n)) return GC_ERR_DOMAIN;
    unsigned bits_max = in[2] & 0x1fu;
    bool par_blocs = (in[2] & 0x80u) != 0;
    if (bits_max < 9 || bits_max > Z_BITS_MAX || (in[2] & 0x60u) != 0) return GC_ERR_DOMAIN;
    uint32_t code_max_max = (uint32_t)1 << bits_max;
    uint16_t *prefixe = calloc((size_t)1 << Z_BITS_MAX, sizeof *prefixe);
    uint8_t *suffixe = malloc((size_t)1 << Z_BITS_MAX), *pile = malloc(((size_t)1 << Z_BITS_MAX) + 1);
    flux f = {.limite = limite};
    int rc = prefixe && suffixe && pile ? GC_OK : GC_ERR_NOMEM;
    for (unsigned i = 0; rc == GC_OK && i < 256; i++) suffixe[i] = (uint8_t)i;
    unsigned nb = 9;
    uint32_t code_max = ((uint32_t)1 << nb) - 1, libre = par_blocs ? 257 : 256;
    /* Les codes vont par groupes de huit : à chaque changement de taille (ou effacement), le reste
     * du groupe en cours est sauté. `base` : bit où commence la série de groupes en cours. */
    uint64_t pos = 24, base = 24, total = (uint64_t)n * 8;
    long ancien = -1;
    uint8_t dernier = 0;
    while (rc == GC_OK) {
        if (libre > code_max) {
            uint64_t g = (uint64_t)nb * 8, r = (pos - base) % g;
            if (r) pos += g - r;
            nb++;
            code_max = nb == bits_max ? code_max_max : ((uint32_t)1 << nb) - 1;
            base = pos;
        }
        if (pos + nb > total) break;
        uint32_t code = 0;
        for (unsigned b = 0; b < nb; b++) {
            uint64_t q = pos + b;
            code |= (uint32_t)((in[q >> 3] >> (q & 7u)) & 1u) << b;
        }
        pos += nb;
        if (ancien < 0) {
            if (code >= 256) {
                rc = GC_ERR_DOMAIN;
                break;
            }
            ancien = (long)code;
            dernier = (uint8_t)code;
            rc = ecrire(&f, dernier);
            continue;
        }
        if (code == Z_EFFACER && par_blocs) {
            memset(prefixe, 0, 256 * sizeof *prefixe);
            libre = 256; /* le premier code suivant occupe la case 256, jamais relue : comme `compress` */
            uint64_t g = (uint64_t)nb * 8, r = (pos - base) % g;
            if (r) pos += g - r;
            nb = 9;
            code_max = ((uint32_t)1 << nb) - 1;
            base = pos;
            continue;
        }
        uint32_t lu = code;
        size_t np = 0;
        if (code >= libre) {
            /* Cas « chaîne + son premier caractère » : seul le prochain code libre est permis. */
            if (code > libre) {
                rc = GC_ERR_DOMAIN;
                break;
            }
            pile[np++] = dernier;
            code = (uint32_t)ancien;
        }
        while (code >= 256) {
            if (np >= ((size_t)1 << Z_BITS_MAX)) {
                rc = GC_ERR_DOMAIN; /* chaîne en boucle : table abîmée */
                break;
            }
            pile[np++] = suffixe[code];
            code = prefixe[code];
        }
        if (rc != GC_OK) break;
        dernier = suffixe[code];
        pile[np++] = dernier;
        while (np > 0 && rc == GC_OK) rc = ecrire(&f, pile[--np]);
        if (libre < code_max_max) {
            prefixe[libre] = (uint16_t)ancien;
            suffixe[libre] = dernier;
            libre++;
        }
        ancien = (long)lu;
    }
    free(prefixe);
    free(suffixe);
    free(pile);
    if (rc == GC_OK && !f.out) {
        f.out = malloc(1);
        if (!f.out) rc = GC_ERR_NOMEM;
    }
    if (rc != GC_OK) {
        free(f.out);
        return rc;
    }
    f.out[f.n_out] = 0;
    *out = f.out;
    *n_out = f.n_out;
    return GC_OK;
}
