#!/bin/bash
set -euo pipefail
dir=${RTKC_STORAGE_LOCK_DIR:?}
ids=${RTKC_STORAGE_DATASETS:?}
[[ $ids =~ ^[a-zA-Z0-9_-]{1,64}(,[a-zA-Z0-9_-]{1,64})*$ && ${#ids} -le 8192 ]]
[[ ! -L $dir && $(stat -c '%u:%a' "$dir") == "$(id -u):700" ]]
lock() {
    local path=$dir/$1.lock
    [[ -f $path && ! -L $path && $(stat -c '%u:%a:%h' "$path") == "$(id -u):600:1" ]] || return 1
    exec {lease}<"$path"
    flock -sn "$lease"
}
lock maintenance-gate
gate=$lease
IFS=, read -r -a datasets <<< "$ids"
(( ${#datasets[@]} <= 128 ))
for dataset in "${datasets[@]}"; do
    [[ $dataset != maintenance-gate ]]
    lock "$dataset"
done
exec {gate}<&-
case "${1:-} ${2:-} ${3:-}" in
    "/bin/bash /opt/rtkc/lanceur.sh /bin/bash")
        for volume in /ginan/products /ginan/outputs; do
            [[ -d $volume && -w $volume && -x $volume ]] ||
                { echo "Ginan write volume unavailable: $volume" >&2; exit 1; }
        done ;;
    "/bin/bash /opt/rtkc/lanceur.sh /usr/local/bin/docker-entrypoint.sh")
        [[ -d /data/db && -w /data/db && -x /data/db ]] ||
            { echo "MongoDB data directory is not writable" >&2; exit 1; } ;;
esac
exec "$@"
