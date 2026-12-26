/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * Une collecte HTTPS explicitement demandée, sans identifiant. Le programme
 * mh-amonts reste hors ligne. Voir mh_amonts.md pour le contrat des copies.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <event2/event.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "meteo_http.h"
#include "mh_amonts_table.h"

#include "mh_common.h"

enum { INACTIVITE_S = 5, DUREE_S = 15, HOTE_MAX = 253 };

/* IPv4 en écriture canonique ou nom DNS ASCII. Ni URL, ni chemin, ni secret.
 * Un dernier label purement numérique ne doit pas servir d'autre écriture d'IP. */
NODISCARD static bool hote_valide(const char *hote)
{
	struct in_addr ip;
	if (inet_pton(AF_INET, hote, &ip) == 1)
		return true;
	if (!*hote || strlen(hote) > HOTE_MAX)
		return false;
	size_t taille = 0;
	bool lettre = false;
	for (const char *p = hote; *p; p++) {
		char c = *p;
		if (c == '.') {
			if (!taille || p[-1] == '-')
				return false;
			taille = 0;
			lettre = false;
			continue;
		}
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
			lettre = true;
		else if (!(c >= '0' && c <= '9') && !(c == '-' && taille))
			return false;
		if (++taille > 63)
			return false;
	}
	return lettre && hote[strlen(hote) - 1] != '-';
}

NODISCARD static bool port_valide(const char *s)
{
	if (!*s || *s == '0')
		return false;
	unsigned port = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || ckd_mul(&port, port, 10u) ||
		    ckd_add(&port, port, (unsigned)(*s - '0')) || port > 65535)
			return false;
	}
	return true;
}

/* Un diagnostic de bibliothèque pourrait reproduire une entrée reçue. */
static void taire_journal(int gravite, const char *texte)
{
	(void)gravite;
	(void)texte;
}

static void expiration(int signal_recu)
{
	(void)signal_recu;
	static const char message[] = "mh-amonts-collecte délai dépassé\n";
	ssize_t resultat = write(STDERR_FILENO, message, sizeof message - 1);
	(void)resultat;
	_Exit(1);
}

/* Le délai de libevent est un délai d'inactivité. L'alarme borne en plus la
 * résolution et les réponses au compte-gouttes. Aucun fichier ouvert ici. */
NODISCARD static bool collecter(const char *url, mh_buf *corps)
{
	struct sigaction action = {.sa_handler = expiration};
	sigset_t masque;
	if (sigemptyset(&action.sa_mask) || sigaction(SIGALRM, &action, nullptr) ||
	    sigemptyset(&masque) || sigaddset(&masque, SIGALRM) || sigprocmask(SIG_UNBLOCK, &masque, nullptr))
		return false;
	event_set_log_callback(taire_journal);
	int statut = 0;
	alarm(DUREE_S);
	int rc = mh_meteo_get_borne(url, "Ntrip-Version", "Ntrip/2.0", INACTIVITE_S, DUREE_S, FICHIER_MAX,
				    &statut, nullptr, nullptr, corps);
	alarm(0);
	return rc == 0 && statut == 200;
}

NODISCARD static bool destination(const char *chemin)
{
	struct stat st;
	if (lstat(chemin, &st) == 0)
		return S_ISREG(st.st_mode);
	return errno == ENOENT;
}

/* Répertoire privé de l'opérateur. Le renommage, dernière opération, publie
 * ensemble le corps exact et son instant de collecte, sans suivre un lien final. */
NODISCARD static const char *enregistrer(const char *chemin, const mh_buf *corps, struct timespec date)
{
	char temporaire[PATH_MAX];
	int n = snprintf(temporaire, sizeof temporaire, "%s.XXXXXX", chemin);
	if (n < 0 || (size_t)n >= sizeof temporaire)
		return "destination trop longue";
	int fd = mkstemp(temporaire);
	if (fd < 0)
		return "création du fichier temporaire impossible";
	size_t pos = 0;
	while (pos < corps->len) {
		ssize_t ecrit = write(fd, corps->data + pos, corps->len - pos);
		if (ecrit < 0 && errno == EINTR)
			continue;
		if (ecrit <= 0)
			break;
		pos += (size_t)ecrit;
	}
	const struct timespec dates[] = {date, date};
	bool ok = pos == corps->len && !fchmod(fd, S_IRUSR | S_IWUSR) && !futimens(fd, dates) && !fsync(fd);
	if (close(fd) == 0 && ok && destination(chemin) && rename(temporaire, chemin) == 0)
		return nullptr;
	return unlink(temporaire) ? "échec d'écriture et de suppression du fichier temporaire" : "écriture impossible";
}

int main(int argc, char **argv)
{
	if (argc != 6 || strcmp(argv[1], "--collecter") || !hote_valide(argv[2]) || !port_valide(argv[3]) ||
	    strcmp(argv[4], "--sortie") || !*argv[5] || !strncmp(argv[5], "--", 2) ||
	    !strncmp(argv[5], "//", 2) || strstr(argv[5], "://")) {
		if (fputs("mh-amonts-collecte --collecter HOTE PORT --sortie FICHIER\n", stderr) < 0)
			return 1;
		return 2;
	}
	char url[HOTE_MAX + 32];
	int n = snprintf(url, sizeof url, "https://%s:%s/", argv[2], argv[3]);
	if (n < 0 || (size_t)n >= sizeof url || signal(SIGPIPE, SIG_IGN) == SIG_ERR ||
	    signal(SIGXFSZ, SIG_IGN) == SIG_ERR)
		return 1;
	mh_buf corps;
	mh_buf_init(&corps, FICHIER_MAX);
	const char *erreur = nullptr;
	struct timespec date;
	size_t ligne;
	if (!destination(argv[5]))
		erreur = "destination refusée";
	else if (!collecter(url, &corps))
		erreur = "échec HTTPS ou réponse refusée";
	else if (clock_gettime(CLOCK_REALTIME, &date))
		erreur = "horloge indisponible";
	else if (mh_amonts_table(corps.data, corps.len, TABLE_STRICTE, DECISIONS_MAX, nullptr, nullptr, &ligne))
		erreur = "table incomplète ou invalide";
	else
		erreur = enregistrer(argv[5], &corps, date);
	if (corps.data)
		mh_wipe(corps.data, corps.len);
	mh_buf_free(&corps);
	if (erreur && fprintf(stderr, "mh-amonts-collecte %s\n", erreur) < 0)
		return 1;
	return erreur ? 1 : 0;
}
