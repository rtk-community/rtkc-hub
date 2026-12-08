#!/usr/bin/env bash
# Local disposable fixture only: no service, receiver, network or release signing key.
set -euo pipefail
cd "$(dirname "$0")/.."
fixture_dir=$(mktemp -d)
trap 'rm -rf -- "$fixture_dir"' EXIT
cat > "$fixture_dir/version.c" <<'EOF'
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--version")) return 1;
    puts("Station de RTK Community 9.9.9");
    return 0;
}
EOF
cc -O2 -o "$fixture_dir/candidate" "$fixture_dir/version.c"
STATION_TEST_UPDATE_BINARY="$fixture_dir/candidate" cargo test --locked -p station-core installation_signee_fixture_locale --lib -- --ignored
