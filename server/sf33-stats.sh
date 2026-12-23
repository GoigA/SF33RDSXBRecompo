#!/usr/bin/env bash
set -euo pipefail

HTTP_PORT="${SF33_RELAY_HTTP_PORT:-33135}"
URL="http://127.0.0.1:${HTTP_PORT}/stats.json"

python3 - "$URL" <<'PY'
import datetime
import json
import sys
import urllib.request

url = sys.argv[1]
try:
    with urllib.request.urlopen(url, timeout=5) as resp:
        d = json.loads(resp.read().decode("utf-8"))
except Exception as exc:
    print(f"Cannot reach sf33-relay stats at {url}: {exc}", file=sys.stderr)
    sys.exit(1)

def fmt_ts(ts):
    if not ts:
        return "never"
    return datetime.datetime.fromtimestamp(ts).strftime("%Y-%m-%d %H:%M:%S")

up = int(d.get("uptime_sec", 0))
days, rem = divmod(up, 86400)
hours, rem = divmod(rem, 3600)
mins, _ = divmod(rem, 60)

print(f"SF33RDSXB Relay v{d.get('server_version', '?')}")
print(f"  Uptime:              {days}d {hours}h {mins}m")
print(f"  Tracking since:      {fmt_ts(d.get('since_unix', 0))}")
print(f"  Last match:          {fmt_ts(d.get('last_match_unix', 0))}")
print(f"  Live waiting rooms:  {d.get('active_waiting_rooms', 0)}")
print(f"  Live active matches: {d.get('active_paired_matches', 0)}")
print(f"  Match players (all): {d.get('unique_match_players', 0)}")
print(f"  Match players (24h): {d.get('unique_match_24h', 0)}")
print(f"  Online visitors:     {d.get('unique_online_players', 0)} (7d: {d.get('unique_online_7d', 0)}, 24h: {d.get('unique_online_24h', 0)})")
print(f"  Matches played:      {d.get('total_matches_paired', 0)} (P2P: {d.get('total_p2p_matches', 0)}, Relayed: {d.get('total_relayed_matches', 0)})")
print(f"  Rooms opened:        {d.get('total_rooms_opened', 0)}")
PY
