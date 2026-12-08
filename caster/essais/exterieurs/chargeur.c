// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Générateur de charge NTRIP des essais extérieurs : N sources et M rovers sur 127.0.0.1, un seul
// fil, epoll. Écrit pour ces essais ; ne reprend rien du caster ni de ses outils.
//
//   chargeur --port P --sources N --rovers M --duree S [--montee S] [--near POUR_CENT]
//            [--ntrip2 POUR_CENT] [--session S] [--rapport S] [--pid PID] [--csv FICHIER]
//            [--lot OCTETS] [--muets K] [--tampon-source OCTETS]
//
// Chaque source (B0001, B0002…) envoie un lot par seconde : des trames de remplissage au CRC juste
// et une trame d'horodatage (type 4095 : numéro de source, numéro d'ordre, heure d'envoi en
// nanosecondes). Chaque rover vérifie le CRC de toutes les trames, mesure le délai entre l'envoi
// par la source et sa propre lecture, et compte les numéros d'ordre manquants (pertes).
// --session S : chaque rover se déconnecte après une durée tirée au hasard (moyenne S secondes)
// et se reconnecte : connexions et déconnexions en continu. --near : part des rovers sur NEAR, avec
// une GGA toutes les 10 s. --pid : PID du caster, pour relever sa mémoire et son processeur.
// Le délai mesuré contient le temps passé dans ce générateur : c'est une borne haute.
// Une source dont le lot précédent n'est pas encore parti (le caster ne la lit plus) saute le lot
// suivant : le numéro d'ordre avance quand même, et les rovers voient le trou comme une perte.
// --tampon-source : tampon d'envoi des sources (SO_SNDBUF), pour essayer ce cas sans attendre que
// le grand tampon par défaut se remplisse.

#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MDP_SOURCE "mdp-factice-source"
#define TAMPON 2048
#define CASES 400000 /* histogramme : cases de 50 µs, jusqu'à 20 s */
#define LARGEUR_NS 50000

enum etat { FERME, CONNEXION, ENTETE, FLUX, ATTENTE };

struct pair {
    int fd;
    int numero;          /* indice dans son tableau */
    int est_source;
    enum etat etat;
    int base;            /* rover : base demandée (0..N-1), ou -1 pour NEAR */
    int ntrip2;
    int muet;            /* rover qui ne lit jamais */
    int servi;           /* rover : a reçu une trame horodatée depuis le dernier relevé */
    int derive;          /* rover : octets sautés depuis la dernière trame juste (une seule trame fausse) */
    uint64_t fin_session;   /* ns : heure de déconnexion volontaire (0 : jamais) */
    uint64_t reprise;       /* ns : heure de reconnexion (ATTENTE) */
    uint64_t prochain;      /* source : prochain lot ; rover NEAR : prochaine GGA */
    uint32_t ordre;         /* source : numéro d'ordre du prochain lot */
    int source_vue;         /* rover : dernière source vue (-1 : aucune) */
    uint32_t ordre_vu;
    double lat, lon;        /* rover NEAR */
    size_t n;               /* octets dans tampon */
    unsigned char tampon[TAMPON];
    unsigned char *reste;   /* fin d'écriture pas encore partie (lot d'une source, requête, GGA) */
    size_t reste_n, reste_fait;
};

static int port = 2101, nb_sources = 10, nb_rovers = 100, duree = 30, montee = 5, pc_near = 0, pc_ntrip2 = 0;
static int session = 0, rapport = 5, pid_caster = 0, taille_lot = 450, nb_muets = 0, tampon_source = 0;
static const char *chemin_csv = NULL;
static struct pair *sources, *rovers;
static int ep;
static uint64_t histo[CASES], histo_total[CASES];
static uint64_t n_trames, n_horo, n_perdues, n_crc, n_coupures, n_refus, n_connexions, n_octets, n_bloque, n_saute,
    n_desordre;
static uint64_t t_trames, t_horo, t_perdues, t_crc, t_coupures, t_refus, t_connexions, t_bloque, t_saute, t_desordre,
    t_hors_histo;
static uint64_t pire_ns;
static uint32_t table_crc[256];
static volatile sig_atomic_t arret;

static uint64_t maintenant(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static void faire_table(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i << 16;
        for (int k = 0; k < 8; k++) {
            c <<= 1;
            if (c & 0x1000000) c ^= 0x1864CFB;
        }
        table_crc[i] = c & 0xFFFFFF;
    }
}

static uint32_t crc24q(const unsigned char *d, size_t n) {
    uint32_t c = 0;
    for (size_t i = 0; i < n; i++) c = ((c << 8) & 0xFFFFFF) ^ table_crc[(c >> 16) ^ d[i]];
    return c;
}

/* Écrit une trame RTCM (D3, longueur, charge, CRC) ; rend sa taille. */
static size_t trame(unsigned char *sortie, const unsigned char *charge, size_t n) {
    sortie[0] = 0xD3;
    sortie[1] = (unsigned char)((n >> 8) & 3);
    sortie[2] = (unsigned char)(n & 0xFF);
    memcpy(sortie + 3, charge, n);
    uint32_t c = crc24q(sortie, n + 3);
    sortie[n + 3] = (unsigned char)(c >> 16);
    sortie[n + 4] = (unsigned char)(c >> 8);
    sortie[n + 5] = (unsigned char)c;
    return n + 6;
}

static uint64_t hasard_etat = 88172645463325252ull;
static uint64_t hasard(void) {
    hasard_etat ^= hasard_etat << 13;
    hasard_etat ^= hasard_etat >> 7;
    hasard_etat ^= hasard_etat << 17;
    return hasard_etat;
}
static double hasard01(void) { return (double)(hasard() >> 11) / 9007199254740992.0; }

/* Position de la base i : grille sur la France (41°–51° N, 5° O–8° E). Même formule dans charge.py. */
static void position_base(int i, double *lat, double *lon) {
    int cote = 1;
    while (cote * cote < nb_sources) cote++;
    *lat = 41.0 + 10.0 * (double)(i / cote) / (double)cote;
    *lon = -5.0 + 13.0 * (double)(i % cote) / (double)cote;
}

static void surveiller(struct pair *p, uint32_t evenements, int ajouter) {
    struct epoll_event e = {.events = evenements, .data.ptr = p};
    if (epoll_ctl(ep, ajouter ? EPOLL_CTL_ADD : EPOLL_CTL_MOD, p->fd, &e) < 0) {
        perror("epoll_ctl");
        exit(2);
    }
}

/* Ce qu'un pair attend du caster quand il n'a plus rien à écrire. */
static uint32_t attente_lecture(const struct pair *p) { return p->muet ? 0 : EPOLLIN; }

static void ouvrir(struct pair *p) {
    p->fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (p->fd < 0) {
        perror("socket");
        exit(2);
    }
    int un = 1;
    if (setsockopt(p->fd, IPPROTO_TCP, TCP_NODELAY, &un, sizeof un) < 0) {
        perror("setsockopt");
        exit(2);
    }
    if (p->est_source && tampon_source &&
        setsockopt(p->fd, SOL_SOCKET, SO_SNDBUF, &tampon_source, sizeof tampon_source) < 0) {
        perror("setsockopt SO_SNDBUF");
        exit(2);
    }
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(p->fd, (struct sockaddr *)&a, sizeof a) < 0 && errno != EINPROGRESS) {
        close(p->fd);
        p->fd = -1;
        p->etat = ATTENTE;
        p->reprise = maintenant() + 1000000000ull;
        n_refus++;
        return;
    }
    p->etat = CONNEXION;
    p->n = 0;
    p->derive = 0;
    p->source_vue = -1;
    n_connexions++;
    surveiller(p, EPOLLOUT, 1);
}

static void fermer(struct pair *p, uint64_t pause_ns) {
    if (p->fd >= 0) close(p->fd);
    p->fd = -1;
    p->etat = ATTENTE;
    p->reprise = maintenant() + pause_ns;
    free(p->reste);
    p->reste = NULL;
    p->reste_n = p->reste_fait = 0;
}

/* Écrit d, garde ce qui n'est pas parti dans p->reste (vidé quand le caster lit de nouveau).
   Rend 0, ou -1 si la connexion est perdue. */
[[nodiscard]] static int ecrire_ou_garder(struct pair *p, const void *d, size_t n) {
    ssize_t r = write(p->fd, d, n);
    if (r < 0) {
        if (errno != EAGAIN) return -1;
        r = 0;
    }
    if ((size_t)r < n) {
        p->reste = malloc(n - (size_t)r);
        if (!p->reste) exit(2);
        memcpy(p->reste, (const unsigned char *)d + r, n - (size_t)r);
        p->reste_n = n - (size_t)r;
        p->reste_fait = 0;
        surveiller(p, attente_lecture(p) | EPOLLOUT, 0);
    }
    return 0;
}

static size_t ecrire_gga(char *s, size_t n, double lat, double lon) {
    char corps[160];
    double la = lat < 0 ? -lat : lat, lo = lon < 0 ? -lon : lon;
    int dla = (int)la, dlo = (int)lo;
    snprintf(corps, sizeof corps, "GPGGA,120000.00,%02d%07.4f,%c,%03d%07.4f,%c,1,10,1.0,100.0,M,0.0,M,,", dla,
             (la - dla) * 60.0, lat >= 0 ? 'N' : 'S', dlo, (lo - dlo) * 60.0, lon >= 0 ? 'E' : 'W');
    unsigned somme = 0;
    for (const char *c = corps; *c; c++) somme ^= (unsigned char)*c;
    return (size_t)snprintf(s, n, "$%s*%02X\r\n", corps, somme);
}

static void envoyer_requete(struct pair *p) {
    char r[512];
    int n;
    if (p->est_source) {
        n = snprintf(r, sizeof r, "SOURCE %s /B%04d\r\nSource-Agent: NTRIP chargeur-essais\r\n\r\n", MDP_SOURCE,
                     p->numero + 1);
    } else {
        char point[16];
        if (p->base < 0)
            snprintf(point, sizeof point, "NEAR");
        else
            snprintf(point, sizeof point, "B%04d", p->base + 1);
        if (p->ntrip2)
            n = snprintf(r, sizeof r,
                         "GET /%s HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                         "User-Agent: NTRIP chargeur-essais/2\r\n\r\n",
                         point);
        else
            n = snprintf(r, sizeof r, "GET /%s HTTP/1.0\r\nUser-Agent: NTRIP chargeur-essais/1\r\n\r\n", point);
    }
    if (n < 0 || (size_t)n >= sizeof r) exit(2);
    p->etat = ENTETE;
    surveiller(p, attente_lecture(p), 0);
    /* Une requête qui ne part qu'en partie est finie plus tard ; une connexion déjà fermée est un refus. */
    if (ecrire_ou_garder(p, r, (size_t)n) < 0) {
        n_refus++;
        fermer(p, 1000000000ull);
    }
}

static void noter_delai(uint64_t ns) {
    uint64_t c = ns / LARGEUR_NS;
    if (c >= CASES) {
        c = CASES - 1;
        t_hors_histo++;
    }
    histo[c]++;
    histo_total[c]++;
    if (ns > pire_ns) pire_ns = ns;
}

/* Découpe les trames complètes du tampon d'un rover. */
static void lire_trames(struct pair *p, uint64_t t) {
    size_t i = 0;
    while (p->n - i >= 6) {
        if (p->tampon[i] != 0xD3) {
            if (!p->derive) n_crc++; /* une trame fausse compte une fois, quel que soit le nombre d'octets sautés */
            p->derive = 1;
            i++;
            continue;
        }
        size_t longueur = ((size_t)(p->tampon[i + 1] & 3) << 8) | p->tampon[i + 2];
        if (p->n - i < longueur + 6) break;
        const unsigned char *b = p->tampon + i;
        uint32_t lu = ((uint32_t)b[longueur + 3] << 16) | ((uint32_t)b[longueur + 4] << 8) | b[longueur + 5];
        if (crc24q(b, longueur + 3) != lu) {
            if (!p->derive) n_crc++;
            p->derive = 1;
            i++;
            continue;
        }
        p->derive = 0;
        n_trames++;
        unsigned type = ((unsigned)b[3] << 4) | (b[4] >> 4);
        if (type == 4095 && longueur == 16) {
            int source = (b[5] << 8) | b[6];
            uint32_t ordre = ((uint32_t)b[7] << 24) | ((uint32_t)b[8] << 16) | ((uint32_t)b[9] << 8) | b[10];
            uint64_t envoi = 0;
            for (int k = 0; k < 8; k++) envoi = (envoi << 8) | b[11 + k];
            n_horo++;
            p->servi = 1;
            if (t > envoi) noter_delai(t - envoi);
            if (p->source_vue == source && ordre > p->ordre_vu + 1) n_perdues += ordre - p->ordre_vu - 1;
            if (p->source_vue == source && ordre <= p->ordre_vu) n_desordre++; /* doublon ou retour en arrière */
            p->source_vue = source;
            p->ordre_vu = ordre;
        }
        i += longueur + 6;
    }
    memmove(p->tampon, p->tampon + i, p->n - i);
    p->n -= i;
}

/* Cherche la ligne vide qui finit un en-tête. */
static unsigned char *fin_entete(unsigned char *d, size_t n) {
    for (size_t i = 0; i + 4 <= n; i++)
        if (d[i] == '\r' && d[i + 1] == '\n' && d[i + 2] == '\r' && d[i + 3] == '\n') return d + i;
    return NULL;
}

static uint64_t duree_session(void) {
    if (session <= 0) return 0;
    double u = hasard01();
    if (u < 1e-9) u = 1e-9;
    double s = -(double)session * log(u);
    if (s < 1.0) s = 1.0;
    return maintenant() + (uint64_t)(s * 1e9);
}

static void lire_pair(struct pair *p) {
    for (;;) {
        ssize_t r = read(p->fd, p->tampon + p->n, TAMPON - p->n);
        if (r < 0) {
            if (errno == EAGAIN || errno == EINTR) return;
            r = 0;
        }
        if (r == 0) {
            if (p->etat == FLUX) n_coupures++;
            else n_refus++;
            fermer(p, 1000000000ull + hasard() % 1000000000ull);
            return;
        }
        uint64_t t = maintenant();
        n_octets += (uint64_t)r;
        p->n += (size_t)r;
        if (p->etat == ENTETE) {
            unsigned char *fin = fin_entete(p->tampon, p->n);
            if (!fin) {
                if (p->n == TAMPON) {
                    n_refus++;
                    fermer(p, 1000000000ull);
                    return;
                }
                continue;
            }
            int bon = (p->n >= 10 && memcmp(p->tampon, "ICY 200 OK", 10) == 0) ||
                      (p->n >= 12 && memcmp(p->tampon, "HTTP/1.1 200", 12) == 0);
            if (!bon) {
                n_refus++;
                fermer(p, 2000000000ull);
                return;
            }
            size_t tete = (size_t)(fin - p->tampon) + 4;
            memmove(p->tampon, p->tampon + tete, p->n - tete);
            p->n -= tete;
            p->etat = FLUX;
            if (!p->est_source) {
                p->fin_session = duree_session();
                p->prochain = t; /* GGA tout de suite pour NEAR */
            } else {
                p->prochain = t + hasard() % 1000000000ull;
            }
        }
        if (p->est_source) {
            p->n = 0; /* une source ne reçoit rien d'utile */
        } else {
            lire_trames(p, t);
            if (p->n == TAMPON) p->n = 0;
        }
        if ((size_t)r < TAMPON / 2) return;
    }
}

/* Lot d'une source : remplissage (trames de 150 octets environ) puis la trame d'horodatage. */
static void envoyer_lot(struct pair *p, uint64_t t) {
    unsigned char lot[4096], charge[1024];
    size_t n = 0;
    int reste = taille_lot - 22;
    unsigned graine = (unsigned)p->numero * 7u + p->ordre;
    while (reste > 0 && n + 1030 < sizeof lot) {
        int c = reste > 160 ? 150 : (reste > 6 ? reste - 6 : 1);
        charge[0] = 1074 >> 4;
        charge[1] = (unsigned char)(((1074 & 0xF) << 4) | ((p->numero >> 8) & 0xF));
        charge[2] = (unsigned char)p->numero;
        for (int k = 3; k < c; k++) charge[k] = (unsigned char)(graine * 31u + (unsigned)k * 7u);
        n += trame(lot + n, charge, (size_t)c);
        reste -= c + 6;
    }
    charge[0] = 4095 >> 4;
    charge[1] = (unsigned char)((4095 & 0xF) << 4);
    charge[2] = (unsigned char)(p->numero >> 8);
    charge[3] = (unsigned char)p->numero;
    charge[4] = (unsigned char)(p->ordre >> 24);
    charge[5] = (unsigned char)(p->ordre >> 16);
    charge[6] = (unsigned char)(p->ordre >> 8);
    charge[7] = (unsigned char)p->ordre;
    for (int k = 0; k < 8; k++) charge[8 + k] = (unsigned char)(t >> (56 - 8 * k));
    n += trame(lot + n, charge, 16);
    p->ordre++;
    /* Si le caster ne lit pas assez vite, la fin du lot est gardée pour ne pas casser une trame. */
    if (ecrire_ou_garder(p, lot, n) < 0) {
        n_coupures++;
        fermer(p, 1000000000ull);
        return;
    }
    if (p->reste) n_bloque++;
}

static void vider_reste(struct pair *p) {
    ssize_t r = write(p->fd, p->reste + p->reste_fait, p->reste_n - p->reste_fait);
    if (r < 0) {
        if (errno == EAGAIN) return;
        n_coupures++;
        fermer(p, 1000000000ull);
        return;
    }
    p->reste_fait += (size_t)r;
    if (p->reste_fait == p->reste_n) {
        free(p->reste);
        p->reste = NULL;
        p->reste_n = p->reste_fait = 0;
        surveiller(p, attente_lecture(p), 0);
    }
}

static double centile(const uint64_t *h, double q) {
    uint64_t total = 0;
    for (int i = 0; i < CASES; i++) total += h[i];
    if (!total) return 0.0;
    uint64_t seuil = (uint64_t)((double)total * q), vu = 0;
    if (seuil >= total) seuil = total - 1;
    for (int i = 0; i < CASES; i++) {
        vu += h[i];
        if (vu > seuil) return (double)(i + 1) * LARGEUR_NS / 1e6;
    }
    return (double)CASES * LARGEUR_NS / 1e6;
}

/* Mémoire du caster en ko, ou -1 s'il n'existe plus (un processus fini n'a plus de VmRSS). */
static long lire_rss(int pid) {
    char chemin[64], ligne[256];
    long rss = -1;
    snprintf(chemin, sizeof chemin, "/proc/%d/status", pid);
    FILE *f = fopen(chemin, "r");
    if (!f) return -1;
    while (fgets(ligne, sizeof ligne, f))
        if (strncmp(ligne, "VmRSS:", 6) == 0) rss = strtol(ligne + 6, NULL, 10);
    fclose(f);
    return rss;
}

static double lire_cpu(int pid) {
    char chemin[64], ligne[1024];
    snprintf(chemin, sizeof chemin, "/proc/%d/stat", pid);
    FILE *f = fopen(chemin, "r");
    if (!f) return -1.0;
    if (!fgets(ligne, sizeof ligne, f)) {
        fclose(f);
        return -1.0;
    }
    fclose(f);
    char *p = strrchr(ligne, ')');
    if (!p) return -1.0;
    unsigned long u = 0, s = 0;
    char etat = 0;
    if (sscanf(p + 2, "%c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &etat, &u, &s) != 3) return -1.0;
    if (etat == 'Z' || etat == 'X') return -1.0; /* fini, pas encore ramassé par son parent */
    return (double)(u + s) / (double)sysconf(_SC_CLK_TCK);
}

static double cpu_moi(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
    return (double)r.ru_utime.tv_sec + (double)r.ru_stime.tv_sec +
           ((double)r.ru_utime.tv_usec + (double)r.ru_stime.tv_usec) / 1e6;
}

static void sur_signal(int s) {
    (void)s;
    arret = 1;
}

/* Lit un entier décimal entre min et max, sans rien après ; rend -1 sinon. */
[[nodiscard]] static int entier(const char *s, long min, long max, int *sortie) {
    char *fin;
    errno = 0;
    long v = strtol(s, &fin, 10);
    if (errno || fin == s || *fin || v < min || v > max) return -1;
    *sortie = (int)v;
    return 0;
}

int main(int argc, char **argv) {
    const struct {
        const char *nom;
        int *valeur;
        long min, max;
    } options[] = {
        {"--port", &port, 1, 65535},          {"--sources", &nb_sources, 1, 9999},   {"--rovers", &nb_rovers, 0, 1000000},
        {"--duree", &duree, 1, 31 * 86400},   {"--montee", &montee, 0, 86400},       {"--near", &pc_near, 0, 100},
        {"--ntrip2", &pc_ntrip2, 0, 100},     {"--session", &session, 0, 86400},     {"--rapport", &rapport, 1, 86400},
        {"--pid", &pid_caster, 0, 4194304},   {"--lot", &taille_lot, 30, 3000},      {"--muets", &nb_muets, 0, 1000000},
        {"--tampon-source", &tampon_source, 0, 1 << 24},
    };
    for (int i = 1; i < argc; i += 2) {
        const char *o = argv[i];
        if (i + 1 >= argc) {
            fprintf(stderr, "option sans valeur : %s\n", o);
            return 2;
        }
        const char *v = argv[i + 1];
        if (!strcmp(o, "--csv")) {
            chemin_csv = v;
            continue;
        }
        size_t k = 0;
        while (k < sizeof options / sizeof options[0] && strcmp(o, options[k].nom)) k++;
        if (k == sizeof options / sizeof options[0]) {
            fprintf(stderr, "option inconnue : %s\n", o);
            return 2;
        }
        if (entier(v, options[k].min, options[k].max, options[k].valeur) < 0) {
            fprintf(stderr, "valeur hors bornes pour %s : %s (de %ld à %ld)\n", o, v, options[k].min, options[k].max);
            return 2;
        }
    }
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) < 0) {
        perror("getrlimit");
        return 2;
    }
    lim.rlim_cur = lim.rlim_max;
    if (setrlimit(RLIMIT_NOFILE, &lim) < 0) {
        perror("setrlimit");
        return 2;
    }
    int total_rovers, besoin;
    if (ckd_add(&total_rovers, nb_rovers, nb_muets) || ckd_add(&besoin, total_rovers, nb_sources) ||
        ckd_add(&besoin, besoin, 32) || (rlim_t)besoin > lim.rlim_cur) {
        fprintf(stderr, "limite de fichiers ouverts trop basse (%lu)\n", (unsigned long)lim.rlim_cur);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, sur_signal);
    signal(SIGTERM, sur_signal);
    faire_table();
    ep = epoll_create1(0);
    if (ep < 0) {
        perror("epoll_create1");
        return 2;
    }
    sources = calloc((size_t)nb_sources, sizeof *sources);
    rovers = calloc((size_t)(total_rovers ? total_rovers : 1), sizeof *rovers);
    if (!sources || !rovers) {
        fprintf(stderr, "mémoire insuffisante pour %d sources et %d rovers\n", nb_sources, total_rovers);
        return 2;
    }
    FILE *csv = chemin_csv ? fopen(chemin_csv, "w") : NULL;
    if (chemin_csv && !csv) {
        perror(chemin_csv);
        return 2;
    }
    /* Colonnes ajoutées à la fin (les anciens relevés restent lisibles) : lots partis en retard, lots
       sautés, numéros en désordre, caster vivant (0 : mémoire et processeur du caster non lus). */
    const char *colonnes = "t_s;sources;rovers;servis;trames;p50_ms;p95_ms;p99_ms;max_ms;perdues;coupures;refus;crc_faux;"
                           "connexions;rss_caster_ko;cpu_caster_pc;cpu_chargeur_pc;lots_retardes;lots_sautes;desordre;"
                           "caster_vivant";
    if (csv) fprintf(csv, "%s\n", colonnes);
    printf("%s\n", colonnes);

    uint64_t debut = maintenant();
    for (int i = 0; i < nb_sources; i++) {
        sources[i].numero = i;
        sources[i].est_source = 1;
        sources[i].fd = -1;
        ouvrir(&sources[i]);
    }
    for (int i = 0; i < total_rovers; i++) {
        struct pair *p = &rovers[i];
        p->numero = i;
        p->fd = -1;
        p->muet = i >= nb_rovers;
        p->base = i % nb_sources;
        if ((int)(hasard() % 100) < pc_near && !p->muet) {
            p->base = -1;
            double la, lo;
            position_base((int)(hasard() % (uint64_t)nb_sources), &la, &lo);
            p->lat = la + (hasard01() - 0.5) * 0.3;
            p->lon = lo + (hasard01() - 0.5) * 0.3;
        }
        p->ntrip2 = (int)(hasard() % 100) < pc_ntrip2;
        p->etat = ATTENTE;
        /* Montée : les rovers arrivent régulièrement, après 2 s laissées aux sources. */
        p->reprise = debut + 2000000000ull + (uint64_t)((double)montee * 1e9 * (double)i / (double)(total_rovers ? total_rovers : 1));
    }

    uint64_t prochain_rapport = debut + (uint64_t)rapport * 1000000000ull;
    uint64_t fin = debut + (uint64_t)duree * 1000000000ull;
    double cpu_caster_avant = pid_caster ? lire_cpu(pid_caster) : 0.0, cpu_moi_avant = cpu_moi();
    uint64_t dernier_rapport = debut;
    double cpu_caster_debut = cpu_caster_avant;
    long rss_max = 0;
    struct epoll_event evts[1024];
    while (!arret) {
        int n = epoll_wait(ep, evts, 1024, 1);
        for (int i = 0; i < n; i++) {
            struct pair *p = evts[i].data.ptr;
            if (p->fd < 0) continue;
            if (p->etat == CONNEXION) {
                int err = 0;
                socklen_t l = sizeof err;
                getsockopt(p->fd, SOL_SOCKET, SO_ERROR, &err, &l);
                if (err || (evts[i].events & (EPOLLERR | EPOLLHUP))) {
                    n_refus++;
                    fermer(p, 1000000000ull);
                } else {
                    envoyer_requete(p);
                }
                continue;
            }
            if (evts[i].events & EPOLLOUT && p->reste) vider_reste(p);
            if (p->fd >= 0 && (evts[i].events & (EPOLLIN | EPOLLERR | EPOLLHUP))) lire_pair(p);
        }
        uint64_t t = maintenant();
        for (int i = 0; i < nb_sources; i++) {
            struct pair *p = &sources[i];
            if (p->etat == FLUX && t >= p->prochain) {
                if (p->reste) {
                    /* Le lot précédent n'est pas parti : celui-ci est sauté, et son numéro aussi (les
                       rovers voient le trou). */
                    p->ordre++;
                    n_saute++;
                } else {
                    envoyer_lot(p, t);
                }
                p->prochain += 1000000000ull;
                if (p->prochain < t) p->prochain = t + 1000000000ull;
            } else if (p->etat == ATTENTE && t >= p->reprise) {
                ouvrir(p);
            }
        }
        int ouverts = 0;
        for (int i = 0; i < total_rovers; i++) {
            struct pair *p = &rovers[i];
            if (p->etat == ATTENTE) {
                if (t >= p->reprise && t < fin) ouvrir(p);
            } else if (p->etat == FLUX) {
                ouverts++;
                if (p->fin_session && t >= p->fin_session) {
                    fermer(p, hasard() % 2000000000ull);
                } else if (p->base < 0 && t >= p->prochain && !p->reste) {
                    char g[200];
                    size_t l = ecrire_gga(g, sizeof g, p->lat, p->lon);
                    p->prochain = t + 10000000000ull;
                    if (l >= sizeof g || ecrire_ou_garder(p, g, l) < 0) {
                        n_coupures++;
                        fermer(p, 1000000000ull);
                    }
                }
            }
        }
        if (t >= prochain_rapport || t >= fin) {
            int sources_ok = 0, servis = 0;
            for (int i = 0; i < nb_sources; i++) sources_ok += sources[i].etat == FLUX;
            for (int i = 0; i < total_rovers; i++) {
                servis += rovers[i].servi;
                rovers[i].servi = 0;
            }
            long rss = pid_caster ? lire_rss(pid_caster) : 0;
            double cc = pid_caster ? lire_cpu(pid_caster) : 0.0, cm = cpu_moi();
            int vivant = !pid_caster || (rss >= 0 && cc >= 0.0);
            if (!vivant) { /* caster disparu : rien de faux dans les colonnes, la colonne caster_vivant le dit */
                rss = 0;
                cc = cpu_caster_avant;
            }
            if (rss > rss_max) rss_max = rss;
            /* Durée réelle depuis le relevé précédent (le dernier relevé peut être plus court). */
            double intervalle = (double)(t - dernier_rapport) / 1e9;
            if (intervalle <= 0.0) intervalle = 1e-9;
            dernier_rapport = t;
            char ligne[640];
            snprintf(ligne, sizeof ligne,
                     "%.0f;%d;%d;%d;%llu;%.2f;%.2f;%.2f;%.2f;%llu;%llu;%llu;%llu;%llu;%ld;%.1f;%.1f;%llu;%llu;%llu;%d",
                     (double)(t - debut) / 1e9, sources_ok, ouverts, servis, (unsigned long long)n_horo, centile(histo, 0.50),
                     centile(histo, 0.95), centile(histo, 0.99), centile(histo, 1.0), (unsigned long long)n_perdues,
                     (unsigned long long)n_coupures, (unsigned long long)n_refus, (unsigned long long)n_crc,
                     (unsigned long long)n_connexions, rss, 100.0 * (cc - cpu_caster_avant) / intervalle,
                     100.0 * (cm - cpu_moi_avant) / intervalle, (unsigned long long)n_bloque,
                     (unsigned long long)n_saute, (unsigned long long)n_desordre, vivant);
            printf("%s\n", ligne);
            fflush(stdout);
            if (csv) {
                fprintf(csv, "%s\n", ligne);
                fflush(csv);
            }
            t_trames += n_trames;
            t_horo += n_horo;
            t_perdues += n_perdues;
            t_crc += n_crc;
            t_coupures += n_coupures;
            t_refus += n_refus;
            t_connexions += n_connexions;
            t_bloque += n_bloque;
            t_saute += n_saute;
            t_desordre += n_desordre;
            n_trames = n_horo = n_perdues = n_crc = n_coupures = n_refus = n_connexions = n_bloque = n_saute = n_desordre = 0;
            memset(histo, 0, sizeof histo);
            cpu_caster_avant = cc;
            cpu_moi_avant = cm;
            prochain_rapport += (uint64_t)rapport * 1000000000ull;
            if (t >= fin) break;
        }
    }
    double total_s = (double)(maintenant() - debut) / 1e9;
    printf("BILAN duree_s=%.0f sources=%d rovers=%d muets=%d horodatages=%llu trames=%llu p50_ms=%.2f p95_ms=%.2f "
           "p99_ms=%.2f max_ms=%.2f perdues=%llu coupures=%llu refus=%llu crc_faux=%llu connexions=%llu "
           "source_bloquee=%llu lots_sautes=%llu desordre=%llu hors_histogramme=%llu rss_max_ko=%ld "
           "cpu_caster_moyen_pc=%.1f cpu_chargeur_moyen_pc=%.1f\n",
           total_s, nb_sources, nb_rovers, nb_muets, (unsigned long long)t_horo, (unsigned long long)t_trames,
           centile(histo_total, 0.50), centile(histo_total, 0.95), centile(histo_total, 0.99), (double)pire_ns / 1e6,
           (unsigned long long)t_perdues, (unsigned long long)t_coupures, (unsigned long long)t_refus,
           (unsigned long long)t_crc, (unsigned long long)t_connexions, (unsigned long long)t_bloque,
           (unsigned long long)t_saute, (unsigned long long)t_desordre, (unsigned long long)t_hors_histo, rss_max,
           pid_caster ? 100.0 * (cpu_caster_avant - cpu_caster_debut) / total_s : 0.0, 100.0 * cpu_moi() / total_s);
    if (csv) fclose(csv);
    return 0;
}
