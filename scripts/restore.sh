#!/usr/bin/env bash
# MagmaPay PITR restore (Phase 9, NFR-16). Restores a pg_basebackup taken by
# scripts/backup.sh into a NEW datadir and replays archived WAL from the
# archive directory to the latest available point (or a target time).
#
# Usage: scripts/restore.sh <backup-dir> <target-datadir> <port> \
#          <wal-archive-dir> [target-time-utc]
#   backup-dir       directory produced by backup.sh (contains base.tar.gz)
#   wal-archive-dir  directory with archived WAL segments (%f files), e.g.
#                    the compose `backups` volume at /backups/wal
#   target-time-utc  optional ISO timestamp; recovery stops there
#                    (recovery_target_action=promote ends recovery cleanly)
#
# The target datadir must not exist or be empty. Set PGBIN when server
# binaries (pg_ctl, pg_isready, psql) are not on PATH.
set -euo pipefail

BACKUP_DIR="${1:?usage: restore.sh <backup-dir> <target-datadir> <port> <wal-archive-dir> [target-time]}"
TARGET="${2:?missing target datadir}"
PORT="${3:?missing port}"
WAL_DIR="${4:?missing wal archive dir}"
TARGET_TIME="${5:-}"
PGBIN="${PGBIN:-}"
PGCTL="${PGBIN:+$PGBIN/}pg_ctl"
PGISREADY="${PGBIN:+$PGBIN/}pg_isready"
PSQL="${PGBIN:+$PGBIN/}psql"

[ -f "$BACKUP_DIR/base.tar.gz" ] || { echo "no base.tar.gz in $BACKUP_DIR" >&2; exit 1; }
mkdir -p "$TARGET"
[ -z "$(ls -A "$TARGET")" ] || { echo "target datadir $TARGET is not empty" >&2; exit 1; }
chmod 700 "$TARGET"  # postgres requires 0700/0750 on the datadir

echo "extracting base backup into $TARGET"
tar -xzf "$BACKUP_DIR/base.tar.gz" -C "$TARGET"
# pg_basebackup -Ft stores pg_wal separately; the streamed WAL is required
# for the cluster to reach its consistency point during recovery.
if [ -f "$BACKUP_DIR/pg_wal.tar.gz" ]; then
  tar -xzf "$BACKUP_DIR/pg_wal.tar.gz" -C "$TARGET/pg_wal"
fi

# Recovery settings ride in postgresql.auto.conf so the restored cluster is
# self-describing; pg_ctl start then replays WAL via restore_command.
{
  echo "port = $PORT"
  echo "restore_command = 'cp $WAL_DIR/%f %p'"
  echo "recovery_target_timeline = 'latest'"
  if [ -n "$TARGET_TIME" ]; then
    echo "recovery_target_time = '$TARGET_TIME'"
  fi
} >> "$TARGET/postgresql.auto.conf"
touch "$TARGET/recovery.signal"

echo "starting recovery on port $PORT (log: $TARGET/recovery.log)"
"$PGCTL" -D "$TARGET" -l "$TARGET/recovery.log" -w start

for _ in $(seq 1 120); do
  if "$PGISREADY" -h 127.0.0.1 -p "$PORT" >/dev/null 2>&1; then
    break
  fi
  sleep 1
done

echo "verifying restored cluster"
"$PSQL" "postgresql://postgres@127.0.0.1:$PORT/postgres" -t -A \
  -c "SELECT 'recovered', count(*) FROM pg_stat_database WHERE datname IS NOT NULL" \
  -c "SELECT 'in_recovery', pg_is_in_recovery()"

MERCHANTS="$("$PSQL" "postgresql://postgres@127.0.0.1:$PORT/magmapay" -t -A \
  -c "SELECT count(*) FROM merchant" 2>/dev/null || echo "?")"
echo "merchant rows in restored magmapay DB: $MERCHANTS"
echo "restore complete; server running on port $PORT (datadir $TARGET)"
echo "stop with: $PGCTL -D $TARGET stop"
