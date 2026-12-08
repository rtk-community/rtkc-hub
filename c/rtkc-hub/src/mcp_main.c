/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-mcp : le programme `rtkc-mcp` du hub (crates/hub/src/bin/mcp.rs) en C. Voir mcp.h.
 * Lignes de l'entrée lues comme BufRead::lines (fin « \n » ou « \r\n » retirée ; une ligne qui
 * n'est pas de l'UTF-8 arrête la lecture), réponses écrites ligne par ligne et vidées.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "mcp.h"

static void put(const mh_buf *b)
{
	/* `let _ = writeln!(…)` : une écriture refusée n'arrête rien */
	if (b->len && fwrite(b->data, 1, b->len, stdout) != b->len)
		clearerr(stdout);
	if (fflush(stdout) != 0)
		clearerr(stdout);
}

int main(int argc, char **argv)
{
	/* Rust ignore SIGPIPE : une sortie fermée donne une erreur d'écriture, pas un arrêt */
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = SIG_IGN;
	if (sigemptyset(&sa.sa_mask) != 0 || sigaction(SIGPIPE, &sa, nullptr) != 0)
		return 1;
	for (int i = 0; i < argc; i++)
		if (!strcmp(argv[i], "--list-tools")) {
			mh_buf b;
			mh_buf_init(&b, 0);
			mcp_list_tools(&b);
			put(&b);
			mh_buf_free(&b);
			return 0;
		}
	mcp_hub hub;
	mh_buf err;
	mh_buf_init(&err, 0);
	bool ok = mcp_hub_from_env(&hub, &err) == 0;
	if (!ok) {
		fprintf(stderr, "rtkc-mcp : %s (les outils répondront par une erreur)\n", err.data ? err.data : "");
		if (fflush(stderr) != 0)
			clearerr(stderr);
	}
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		size_t len = (size_t)n;
		if (!mh_utf8_valid(line, len))
			break;
		if (len && line[len - 1] == '\n') {
			len--;
			if (len && line[len - 1] == '\r')
				len--;
		}
		mh_buf out;
		mh_buf_init(&out, 0);
		mcp_line(ok ? &hub : nullptr, ok ? nullptr : err.data, line, len, &out);
		if (!mh_buf_failed(&out))
			put(&out);
		mh_buf_free(&out);
	}
	free(line);
	mh_buf_free(&err);
	if (ok)
		mcp_hub_free(&hub);
	return 0;
}
