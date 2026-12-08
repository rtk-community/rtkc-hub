// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Prise des événements vers caster-nats (docs/contrats/evenements.md § 2).
//
// Hors POSIX.1-2008, justifié : SO_PEERCRED (Linux) pour vérifier le programme d'en face.
// glibc ne le montre qu'avec sa macro d'extensions GNU, interdite (AGENTS.md § 2) : la constante
// vient de l'en-tête du noyau <asm/socket.h>, et la structure (pid, uid, gid sur 32 bits chacun, ABI
// stable du noyau) est décrite ici. SIOCOUTQ (Linux, <linux/sockios.h>) et ioctl (<sys/ioctl.h>,
// hors POSIX.1-2008 pour les prises) : octets en attente dans la file d'envoi de la prise, pour la
// page des métriques (docs/contrats/metrics.md § 3.4) ; un échec rend 0, rien d'autre n'en dépend.

#define _POSIX_C_SOURCE 200809L

#include "evt/prise.h"

#include <asm/socket.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sockios.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "journal/journal.h"

struct identite_pair {
	int32_t pid;
	uint32_t uid;
	uint32_t gid;
};
static_assert(sizeof(struct identite_pair) == 12, "struct ucred du noyau Linux");

enum { AVIS_ESPACE_S = 60 };

[[nodiscard]] bool evt_prise_init(struct evt_prise *p, const char *chemin)
{
	*p = (struct evt_prise){.fd = -1};
	size_t n = chemin != nullptr ? strlen(chemin) : 0;
	if (n == 0 || n > EVT_PRISE_CHEMIN_MAX) {
		return false;
	}
	memcpy(p->chemin, chemin, n + 1);
	return true;
}

[[nodiscard]] bool evt_prise_connectee(const struct evt_prise *p)
{
	return p->fd >= 0;
}

void evt_prise_remettre_jetes(struct evt_prise *p)
{
	p->jetes = 0;
}

void evt_prise_jeter(struct evt_prise *p, enum evt_jet raison)
{
	if ((unsigned int)raison >= EVT_JETS) {
		raison = EVT_JET_INVALIDE;
	}
	p->jetes++;
	p->jetes_total++;
	p->jetes_raison[raison]++;
}

[[nodiscard]] uint64_t evt_prise_en_attente(const struct evt_prise *p)
{
	int n = 0;
	if (p->fd < 0 || ioctl(p->fd, SIOCOUTQ, &n) != 0 || n < 0) {
		return 0;
	}
	return (uint64_t)n;
}

static void perdue(struct evt_prise *p, const char *raison)
{
	if (!p->perte_dite) {
		journal_ecrire(NIVEAU_WARNING, "Events: socket %s unavailable (%s), events dropped until it comes back",
			       p->chemin, raison);
		p->perte_dite = true;
	}
}

void evt_prise_fermer(struct evt_prise *p)
{
	if (p->fd >= 0) {
		close(p->fd);
		p->fd = -1;
	}
}

// Dossier de la prise à l'utilisateur effectif, sans droit pour le groupe ni les autres.
[[nodiscard]] static bool dossier_sur(const struct evt_prise *p)
{
	char d[EVT_PRISE_CHEMIN_MAX + 1];
	const char *b = strrchr(p->chemin, '/');
	if (b == nullptr) {
		snprintf(d, sizeof d, ".");
	} else if (b == p->chemin) {
		snprintf(d, sizeof d, "/");
	} else {
		snprintf(d, sizeof d, "%.*s", (int)(b - p->chemin), p->chemin);
	}
	struct stat st;
	return stat(d, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() && (st.st_mode & 077) == 0;
}

[[nodiscard]] bool evt_prise_essayer(struct evt_prise *p, time_t maintenant)
{
	if (p->fd >= 0) {
		return false;
	}
	if (!dossier_sur(p)) {
		if (p->dernier_avis_dossier == 0 || maintenant - p->dernier_avis_dossier >= AVIS_ESPACE_S) {
			journal_ecrire(NIVEAU_WARNING,
				       "Events: directory of %s must belong to the caster user with mode 0700", p->chemin);
			p->dernier_avis_dossier = maintenant;
		}
		perdue(p, "unsafe directory");
		return false;
	}
	int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	if (fd < 0) {
		perdue(p, strerror(errno));
		return false;
	}
	if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
		perdue(p, strerror(errno));
		close(fd);
		return false;
	}
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	memcpy(a.sun_path, p->chemin, strlen(p->chemin) + 1);
	if (connect(fd, (const struct sockaddr *)&a, sizeof a) != 0) {
		// Une prise Unix se connecte tout de suite ou pas : EAGAIN (file d'attente pleine) et
		// EINPROGRESS se retentent à l'appel suivant, comme une prise absente.
		perdue(p, strerror(errno));
		close(fd);
		return false;
	}
	struct identite_pair id = {};
	socklen_t l = sizeof id;
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &id, &l) != 0 || l != sizeof id) {
		perdue(p, "peer identity unknown");
		close(fd);
		return false;
	}
	if (id.uid != (uint32_t)geteuid()) {
		if (p->dernier_avis_pair == 0 || maintenant - p->dernier_avis_pair >= AVIS_ESPACE_S) {
			journal_ecrire(NIVEAU_WARNING, "Events: peer of %s runs as uid %lu, not ours, closed", p->chemin,
				       (unsigned long)id.uid);
			p->dernier_avis_pair = maintenant;
		}
		perdue(p, "foreign peer");
		close(fd);
		return false;
	}
	p->fd = fd;
	p->perte_dite = false;
	journal_ecrire(NIVEAU_INFO, "Events: connected to %s", p->chemin);
	return true;
}

[[nodiscard]] bool evt_prise_envoyer(struct evt_prise *p, const char *message, size_t n)
{
	if (p->fd < 0) {
		evt_prise_jeter(p, EVT_JET_NON_CONNECTEE);
		return false;
	}
	ssize_t e;
	do {
		e = send(p->fd, message, n, MSG_NOSIGNAL);
	} while (e < 0 && errno == EINTR);
	if (e == (ssize_t)n) {
		p->envoyes_total++;
		return true;
	}
	if (e < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS)) {
		evt_prise_jeter(p, EVT_JET_PLEINE);
		return false; // pleine : la prise reste, seul ce message est jeté
	}
	evt_prise_jeter(p, EVT_JET_ERREUR);
	// Fermée en face, ou erreur : reconnexion à la minuterie suivante.
	perdue(p, e < 0 ? strerror(errno) : "short write");
	evt_prise_fermer(p);
	return false;
}
