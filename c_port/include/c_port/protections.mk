# SPDX-License-Identifier: AGPL-3.0-or-later
# Le Hub assemble aussi des objets de c_port. Garder les mêmes options sur toute la chaîne.
# Interroger le compilateur cible, y compris lors d'une compilation croisée.
CIBLE_COMPILATEUR := $(shell $(CC) -dumpmachine)
HARDEN := -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE
LDHARDEN := -pie -Wl,-z,relro,-z,now,-z,noexecstack
ifneq (,$(filter x86_64-%,$(CIBLE_COMPILATEUR)))
HARDEN += -fstack-clash-protection -fcf-protection=full
else ifneq (,$(filter aarch64-%,$(CIBLE_COMPILATEUR)))
HARDEN += -fstack-clash-protection -mbranch-protection=standard
endif
