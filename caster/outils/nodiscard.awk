# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# AGENTS.md § 2 : toute fonction qui rend une valeur porte [[nodiscard]]. Signale :
# - dans un .c, toute définition de fonction (signature commençant en colonne 0, « { » seul en
#   colonne 0 sur une ligne suivante) qui ne rend pas void et n'a pas [[nodiscard]] ;
# - dans un .h, toute déclaration de fonction en colonne 0 dans le même cas (l'attribut peut être
#   sur la ligne précédente).
# Exception explicite : un commentaire « nodiscard: non, raison » sur la ligne de la signature.
# Usage : awk -f outils/nodiscard.awk FICHIERS… (code de sortie 1 s'il y a un oubli).

function rend_void(sig,    s) {
	s = sig
	gsub(/\[\[[^]]*\]\][[:space:]]*/, "", s)   # attributs
	sub(/^(static[[:space:]]+)?(inline[[:space:]]+)?/, "", s)
	return s ~ /^void[[:space:]]+[A-Za-z_]/
}

function accepte(sig, avant) {
	return sig ~ /\[\[nodiscard\]\]/ || avant ~ /\[\[nodiscard\]\]/ || sig ~ /nodiscard: non,/ || rend_void(sig)
}

FNR == 1 { sig = ""; avant = ""; prec = "" }

FILENAME ~ /\.c$/ {
	if ($0 ~ /^\{/) {
		if (sig != "" && !accepte(sig, "")) {
			print FILENAME ":" ligne_sig ": fonction sans [[nodiscard]] : " sig
			oubli = 1
		}
		sig = ""
	} else if ($0 ~ /^[A-Za-z_\[]/ && $0 !~ /^(typedef|#)/) {
		sig = $0
		ligne_sig = FNR
	}
	next
}

FILENAME ~ /\.h$/ {
	if ($0 ~ /^[A-Za-z_\[]/ && $0 ~ /\(/ && $0 !~ /^\[\[[^]]*\]\][[:space:]]*$/ && $0 !~ /^(typedef|#)/ &&
	    $0 !~ /^(struct|enum|union)[^(]*\{/) {
		if (!accepte($0, prec)) {
			print FILENAME ":" FNR ": déclaration sans [[nodiscard]] : " $0
			oubli = 1
		}
	}
	prec = $0
	next
}

END { exit oubli ? 1 : 0 }
