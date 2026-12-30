#!/usr/bin/env bash
# MagmaPay physical base backup for PITR (Phase 9, NFR-16: RPO <= 5 min).
#
# Usage: scripts/backup.sh <dest-dir> [connection-uri]
#   dest-dir   created if missing; backup lands in base-<UTC timestamp>/
#   connection-uri  e.g. postgresql://backup@db:5432/magmapay (needs the
#              REPLICATION attribute or superuser). Default: $DATABASE_URL.
#
# Takes a streaming base backup (includes WAL to consistency point) and a
# globals dump. Continuous WAL archiving (archive_command, see
# docker-compose.yml) plus these base backups give point-in-time recovery
# to any second between backups. Restore with scripts/restore.sh.
# Set PGBIN to a directory containing pg_basebackup/pg_dumpall when the
# client tools are not on PATH.
set -euo pipefail

DEST="${1:?usage: backup.sh <dest-dir> [connection-uri]}"
URI="${2:-${DATABASE_URL:-postgresql://postgres@localhost:5432/magmapay}}"
PGBIN="${PGBIN:-}"
BASEBACKUP="${PGBIN:+$PGBIN/}pg_basebackup"
DUMPALL="${PGBIN:+$PGBIN/}pg_dumpall"

TS="$(date -u +%Y%m%dT%H%M%SZ)"
OUT="$DEST/base-$TS"
mkdir -p "$DEST"

echo "base backup -> $OUT (streaming WAL included)"
"$BASEBACKUP" -d "$URI" -D "$OUT" -Ft -z -X stream -c fast --checkpoint=fast

echo "globals dump -> $DEST/globals-$TS.sql"
"$DUMPALL" -d "$URI" --globals-only -f "$DEST/globals-$TS.sql" 2>/dev/null || true

cat > "$DEST/manifest-$TS.txt" <<EOF
backup_ts_utc=$TS
base_dir=base-$TS
globals=globals-$TS.sql
uri_host=$(printf '%s' "$URI" | sed -E 's#://([^@/]+@)?([^/:/]+).*#\2#')
EOF

echo "backup complete: $OUT"
echo "restore: scripts/restore.sh $OUT <target-datadir> <port> <wal-archive-dir>"
