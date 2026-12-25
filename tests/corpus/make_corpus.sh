#!/bin/sh
# Makes the logami test corpus in samples/ (not in git: the private part holds real logs).
#
# usage: make_corpus.sh [private] [public] [edge]     (no argument = all three)
#   LOGS=/var/log/remote      source of the private logs
#   TACACS=.../auth.log.gz    source of the TACACS log
#   LIMIT=32000000            largest size of one file, in bytes (whole lines only)
#
# The private logs use closed days only, so each run gives the same bytes.
# Lines from the host honeypi00 are removed: the honeypi logs are not in the corpus.
set -eu
umask 077
export LC_ALL=C

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
OUT=$ROOT/samples
LOGS=${LOGS:-/var/log/remote}
TACACS=${TACACS:-$HOME/git/ATT-network_authentication_info/docs/auth.log.gz}
LIMIT=${LIMIT:-32000000}
ZENODO=https://zenodo.org/api/records/8196385/files

# Copy whole lines from stdin until LIMIT. Remove honeypi00 lines.
# The host is word 2 after an ISO timestamp and word 4 after a "Mmm dd" timestamp.
take() {
    awk -v n="$LIMIT" '
        { h = ($1 ~ /^[0-9]/) ? $2 : $4; if (h == "honeypi00") next
          b += length($0) + 1; if (b > n) exit; print }'
}

private() {
    mkdir -p "$OUT/private"
    cd "$LOGS/2026"
    for f in daemon mail cron authpriv user local0 local5; do
        cat 11/*/$f.log 12/0?/$f.log 12/1?/$f.log 12/2[0-3]/$f.log | take > "$OUT/private/$f.log" &
    done
    # January 2026 has the "Mmm dd hh:mm:ss" header.
    for f in daemon mail; do
        cat 01/1?/$f.log | take > "$OUT/private/${f}_bsd.log" &
    done
    take < 12/15/local7.log > "$OUT/private/firewall.log" &
    { gzip -dc "$TACACS" 2>/dev/null || :; } | LIMIT=16000000 take > "$OUT/private/tacacs.log" &
    wait
    cd "$ROOT"
}

# get NAME MD5 MEMBER OUTFILE: one Loghub log from Zenodo record 8196385
get() {
    t=$(mktemp -d)
    curl -fsS --retry 3 -m 120 -o "$t/a.tar.gz" "$ZENODO/$1/content"
    echo "$2  $t/a.tar.gz" | md5sum -c --quiet -
    tar -xzOf "$t/a.tar.gz" "$3" | take > "$OUT/public/$4"
    rm -r "$t"
}

public() {
    mkdir -p "$OUT/public"
    get Linux.tar.gz  6d1802d7778126f21c001c6aa7b6b106 Linux.log  linux.log
    get SSH.tar.gz    a44e40b4348697dabf2bba56885e0a38 SSH.log    openssh.log
    get Apache.tar.gz de9a42d12f9b60612631c67a5a9f8628 Apache.log apache.log
}

edge() { python3 "$HERE/edge_cases.py" "$OUT/edge"; }

[ $# -gt 0 ] || set -- private public edge
for part in "$@"; do
    case $part in
        private|public|edge) $part ;;
        *) echo "unknown part: $part" >&2; exit 2 ;;
    esac
done
for f in $(find "$OUT" -type f -name '*.log' ! -path '*/edge/*'); do
    [ -s "$f" ] || { echo "ERROR: $f is empty" >&2; exit 1; }
done
echo "Compare with the manifest: (cd samples && sha256sum -c ../tests/corpus/manifest.sha256)"
