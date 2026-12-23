#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
PORT="${SF33_RELAY_PORT:-33135}"

if [ "$(id -u)" -ne 0 ]; then
    echo "Run this installer with sudo: sudo $0" >&2
    exit 1
fi

if [ -x "$SCRIPT_DIR/sf33-relay" ]; then
    echo "Installing prebuilt sf33-relay binary..."
    install -m 0755 "$SCRIPT_DIR/sf33-relay" /usr/local/bin/sf33-relay
elif [ -f "$SCRIPT_DIR/sf33_relay.c" ] && [ -f "$REPO_ROOT/src/port/relay_wire.c" ]; then
    echo "Compiling sf33-relay from source..."
    if ! command -v gcc >/dev/null 2>&1; then
        echo "gcc not found. Install gcc (sudo apt install gcc) or use a release tarball." >&2
        exit 1
    fi
    gcc -O2 -std=c11 -Wall -Wextra -Werror \
        -I"$REPO_ROOT/src" \
        "$SCRIPT_DIR/sf33_relay.c" \
        "$REPO_ROOT/src/port/relay_wire.c" \
        "$REPO_ROOT/src/port/net_wire.c" \
        -o /usr/local/bin/sf33-relay
else
    echo "Neither a prebuilt binary nor repository sources were found." >&2
    exit 1
fi

if [ -f "$SCRIPT_DIR/sf33-stats.sh" ]; then
    install -m 0755 "$SCRIPT_DIR/sf33-stats.sh" /usr/local/bin/sf33-stats
fi

install -m 0644 "$SCRIPT_DIR/sf33-relay.service" /etc/systemd/system/sf33-relay.service
if [ "$PORT" != "33135" ]; then
    sed -i "s/-p 33135/-p ${PORT}/g; s/--http-port 33135/--http-port ${PORT}/g" /etc/systemd/system/sf33-relay.service
fi

systemctl daemon-reload
systemctl enable sf33-relay.service
systemctl restart sf33-relay.service
systemctl status sf33-relay.service --no-pager
