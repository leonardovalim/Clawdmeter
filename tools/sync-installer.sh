#!/usr/bin/env bash
# Sincroniza installer/ com o código atual (daemon/ + logo do firmware).
#
# installer/ é uma pasta autossuficiente copiada pra outras máquinas; ela NÃO é
# gerada automaticamente, então ficava defasada (v2.0 enquanto o repo ia pra v4.0,
# sem as correções de link half-open) e o tray quebrava sem o logo.h, que ele lê
# em <raiz>/firmware/src/logo.h (a raiz do instalador é a própria pasta installer/).
#
#   tools/sync-installer.sh           copia daemon/ -> installer/daemon/ e o logo
#   tools/sync-installer.sh --check   só confere; sai com 1 se estiver defasado
set -euo pipefail
cd "$(dirname "$0")/.."

EXCLUDES=(--exclude '__pycache__' --exclude 'tests' --exclude '.DS_Store' --exclude '*.pyc')
LOGO_SRC="firmware/src/logo.h"
LOGO_DST="installer/firmware/src/logo.h"

if [[ "${1:-}" == "--check" ]]; then
    out=$(rsync -a -c --delete --dry-run --itemize-changes "${EXCLUDES[@]}" daemon/ installer/daemon/ | grep -E '^(>f|\*deleting)' || true)
    [[ -n "$out" ]] && { echo "installer/daemon defasado:"; echo "$out"; stale=1; } || stale=0
    cmp -s "$LOGO_SRC" "$LOGO_DST" || { echo "$LOGO_DST ausente ou diferente"; stale=1; }
    [[ "$stale" == 0 ]] && echo "installer/ em dia" || exit 1
    exit 0
fi

rsync -a -c --delete "${EXCLUDES[@]}" daemon/ installer/daemon/
mkdir -p "$(dirname "$LOGO_DST")"
cp "$LOGO_SRC" "$LOGO_DST"
echo "installer/ sincronizado com daemon/ ($(grep -h 'DAEMON_VERSION =' daemon/version.py))"
