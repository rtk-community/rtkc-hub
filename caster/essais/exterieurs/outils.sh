#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Installe les logiciels libres qui servent de clients aux essais extérieurs, à des versions
# figées, dans essais/exterieurs/.outils (hors de Git). Ils ne servent que de clients : rien de
# leur code n'entre dans le caster.
#
#   sh essais/exterieurs/outils.sh          # tout installer (réseau : dépôts Ubuntu, GitHub, PyPI)
#
# Demande : git, make, gcc, python3 (venv), et le paquet Ubuntu `rtklib` (str2str, rtkrcv 2.4.3 b34)
# installé à part : `apt-get install -y rtklib`.
set -eu

ici=$(cd "$(dirname "$0")" && pwd)
dest=${ESSAIS_OUTILS:-$ici/.outils}
mkdir -p "$dest"
cd "$dest"

# depot URL REVISION DOSSIER : copie d'une seule révision, vérifiée par son empreinte Git.
depot() {
    if [ ! -d "$3/.git" ]; then
        rm -rf "$3"
        git init -q "$3"
        git -C "$3" remote add origin "$1"
    fi
    if [ "$(git -C "$3" rev-parse -q --verify HEAD 2>/dev/null || true)" != "$2" ]; then
        git -C "$3" fetch -q --depth 1 origin "$2"
        git -C "$3" checkout -q --detach FETCH_HEAD
    fi
    [ "$(git -C "$3" rev-parse HEAD)" = "$2" ]
}

# RTKLIB 2.4.2 p13 (T. Takasu, BSD-2-Clause) : str2str et rtkrcv.
depot https://github.com/tomojitakasu/RTKLIB 71db0ffa0d9735697c6adfd06fdf766d0e5ce807 src-rtklib-2.4.2
mkdir -p rtklib-2.4.2
if [ ! -x rtklib-2.4.2/str2str ] || [ ! -x rtklib-2.4.2/rtkrcv ]; then
    make -s -C src-rtklib-2.4.2/app/str2str/gcc >/dev/null 2>&1
    make -s -C src-rtklib-2.4.2/app/rtkrcv/gcc >/dev/null 2>&1
    cp src-rtklib-2.4.2/app/str2str/gcc/str2str src-rtklib-2.4.2/app/rtkrcv/gcc/rtkrcv rtklib-2.4.2/
fi

# RTKLIB-EX 2.5.1 (rtklibexplorer, BSD-2-Clause) : la branche la plus employée aujourd'hui.
depot https://github.com/rtklibexplorer/RTKLIB 38875383435046c3011d60811ee3749072ad72f2 src-rtklib-ex
mkdir -p rtklib-ex
if [ ! -x rtklib-ex/str2str ] || [ ! -x rtklib-ex/rtkrcv ]; then
    make -s -C src-rtklib-ex/app/consapp/str2str/gcc >/dev/null 2>&1
    make -s -C src-rtklib-ex/app/consapp/rtkrcv/gcc >/dev/null 2>&1
    cp src-rtklib-ex/app/consapp/str2str/gcc/str2str src-rtklib-ex/app/consapp/rtkrcv/gcc/rtkrcv rtklib-ex/
fi

# ntripclient 1.51 de BKG (GPL-2.0-or-later), copie publique de ses sources.
depot https://github.com/nunojpg/ntripclient dcfb2cb3e6f31b7291a94e7f86379c78ffc0d44e src-bkg-ntripclient
mkdir -p bkg
if [ ! -x bkg/ntripclient ]; then
    make -s -C src-bkg-ntripclient >/dev/null 2>&1
    cp src-bkg-ntripclient/ntripclient bkg/
fi

# pygnssutils (BSD-3-Clause) : trois versions, chacune dans son environnement Python.
for v in 1.3.2 1.2.9 1.1.9; do
    if [ ! -x "pygnssutils-$v/bin/gnssntripclient" ]; then
        python3 -m venv "pygnssutils-$v"
        "pygnssutils-$v/bin/pip" install -q --disable-pip-version-check "pygnssutils==$v"
    fi
done

echo "outils prêts dans $dest"
