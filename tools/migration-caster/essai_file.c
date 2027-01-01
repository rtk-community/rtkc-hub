// SPDX-License-Identifier: AGPL-3.0-or-later
// Une écriture reste en attente jusqu'au signal de l'essai. Aucun vrai disque ralenti.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <semaphore.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "journal/journal.h"

static sem_t en_cours, reprendre;

ssize_t __real_write(int fd, const void *p, size_t n);
ssize_t __wrap_write(int fd, const void *p, size_t n);

ssize_t __wrap_write(int fd, const void *p, size_t n)
{
	const char *texte = p;
	if (n == 30 && memcmp(texte + 24, "debut\n", 6) == 0) {
		assert(sem_post(&en_cours) == 0);
		assert(sem_wait(&reprendre) == 0);
	}
	return __real_write(fd, p, n);
}

// La place en octets peut aussi manquer avant les emplacements de lignes.
static void longs(struct erreur *err)
{
	assert(journal_ouvrir("longs.log", nullptr, NIVEAU_INFO, err));
	assert(journal_demarrer());
	journal_ecrire(NIVEAU_INFO, "debut");
	assert(sem_wait(&en_cours) == 0);
	for (int i = 0; i < 4096; i++) {
		journal_ecrire(NIVEAU_INFO, "%0999d", i); // date (24), texte (999), fin de ligne (1)
	}
	assert(sem_post(&reprendre) == 0);
	journal_terminer();
	journal_fermer();
	FILE *f = fopen("longs.log", "r");
	char ligne[JOURNAL_LIGNE_MAX];
	assert(f != nullptr);
	assert(fgets(ligne, sizeof ligne, f) != nullptr && strcmp(ligne + 24, "debut\n") == 0);
	assert(fgets(ligne, sizeof ligne, f) != nullptr && strcmp(ligne + 24, "Log: 1 lines lost\n") == 0);
	for (int i = 0; i < 4095; i++) {
		char attendue[1024];
		assert(snprintf(attendue, sizeof attendue, "%0999d\n", i) == 1000);
		assert(fgets(ligne, sizeof ligne, f) && strcmp(ligne + 24, attendue) == 0);
	}
	assert(fgets(ligne, sizeof ligne, f) == nullptr && feof(f));
	assert(fclose(f) == 0);
	puts("4 Mio, 4095 lignes de 1 Kio après le premier message, une perte annoncée.");
}

int main(void)
{
	alarm(10);
	struct erreur err = {};
	assert(sem_init(&en_cours, 0, 0) == 0);
	assert(sem_init(&reprendre, 0, 0) == 0);
	longs(&err);
	assert(journal_ouvrir("initial.log", nullptr, NIVEAU_INFO, &err));
	assert(journal_demarrer());
	journal_ecrire(NIVEAU_INFO, "debut");
	assert(sem_wait(&en_cours) == 0);
	// La première ligne attend encore. Les autres franchissent le retour au début du tampon.
	for (int i = 0; i < 16383; i++) {
		journal_ecrire(NIVEAU_INFO, "initial %d", i);
	}
	assert(journal_ouvrir("nouveau.log", nullptr, NIVEAU_INFO, &err));
	for (int i = 0; i < 17; i++) {
		journal_ecrire(NIVEAU_INFO, "refuse %d", i);
	}
	assert(sem_post(&reprendre) == 0);
	journal_terminer();
	assert(journal_demarrer());
	journal_ecrire(NIVEAU_INFO, "reprise");
	journal_terminer();
	journal_fermer();
	char ligne[JOURNAL_LIGNE_MAX];
	int annonces = 0, numero = 0;
	FILE *f = fopen("initial.log", "r");
	assert(f != nullptr);
	assert(fgets(ligne, sizeof ligne, f) != nullptr && strcmp(ligne + 24, "debut\n") == 0);
	while (fgets(ligne, sizeof ligne, f) != nullptr) {
		if (strcmp(ligne + 24, "Log: 17 lines lost\n") == 0) {
			annonces++;
			continue;
		}
		char attendue[64];
		assert(snprintf(attendue, sizeof attendue, "initial %d\n", numero) > 0);
		assert(strcmp(ligne + 24, attendue) == 0);
		numero++;
	}
	assert(feof(f) && fclose(f) == 0);
	assert(annonces == 1 && numero == 16383);
	f = fopen("nouveau.log", "r");
	assert(f != nullptr);
	assert(fgets(ligne, sizeof ligne, f) != nullptr && strcmp(ligne + 24, "reprise\n") == 0);
	assert(fgets(ligne, sizeof ligne, f) == nullptr && feof(f));
	assert(fclose(f) == 0);
	assert(sem_destroy(&en_cours) == 0 && sem_destroy(&reprendre) == 0);
	puts("Journal immobilisé, 16 384 lignes ordonnées, 17 pertes annoncées une fois, réouverture vérifiée.");
	return 0;
}
