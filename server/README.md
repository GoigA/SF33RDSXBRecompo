# sf33-relay Server

`sf33-relay` lets two `SF33RDSXBRecompo` players connect across the internet, mobile networks (4G/5G), and home Wi-Fi without configuring VPNs or typing raw peer IP addresses.

Because the game uses deterministic rollback netplay, the server runs no emulation or rendering. It tracks open 4-character room codes in memory, assists direct UDP hole punching between players, and forwards small UDP packets (~10 KB/s per active match) when carrier NAT blocks a direct peer path. A Raspberry Pi 3B handles dozens of concurrent matches with negligible CPU and RAM usage.

## Option 1: Prebuilt Binary on Raspberry Pi 3B

1. Download the release archive for your OS architecture (`sf33-relay-linux-arm64.tar.gz` for 64-bit Raspberry Pi OS, or `sf33-relay-linux-armv7.tar.gz` for 32-bit) from [Releases](https://github.com/GoigA/SF33RDSXBRecompo/releases).
2. Extract and install the `systemd` service:
   ```bash
   tar xzf sf33-relay-linux-arm64.tar.gz
   cd sf33-relay-linux-arm64
   sudo install -m 0755 sf33-relay /usr/local/bin/sf33-relay
   sudo cp sf33-relay.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now sf33-relay
   ```
3. Check logs:
   ```bash
   journalctl -u sf33-relay -f
   ```

## Option 2: Build from Source on Raspberry Pi

```bash
git clone https://github.com/GoigA/SF33RDSXBRecompo.git
cd SF33RDSXBRecompo
sudo ./server/install-rpi.sh
```

To build manually without `systemd`:

```bash
gcc -O2 -std=c11 -Wall -Wextra -Werror -Isrc \
  server/sf33_relay.c src/port/relay_wire.c src/port/net_wire.c \
  -o sf33-relay
./sf33-relay -p 33135
```

## Option 3: Docker Compose

From `server/`:

```bash
docker compose up -d
```

## Router and DNS Setup

1. Assign a static local IP to your Raspberry Pi 3B on your router (for example, `192.168.1.50`).
2. Forward **UDP port `33135`** on your router to the Raspberry Pi (`192.168.1.50:33135`). If you use UFW on the Pi, run `sudo ufw allow 33135/udp`.
3. Point a dynamic DNS hostname (such as DuckDNS or Cloudflare DDNS) to your home address so players enter a short hostname instead of a changing IP.
4. Note for home CGNAT connections: if your ISP places home IPv4 behind CGNAT and provides public IPv6, `sf33-relay` listens dual-stack on `::` by default so IPv6 clients (including most 5G mobile networks) reach it directly.

## Online Stats & Dashboard

`sf33-relay` tracks anonymized player and match counters without storing raw IP addresses:

- `-s, --stats-file <path>` (or `SF33_RELAY_STATS_FILE`): persists counters and salted player hashes in a binary file (flushed at most once per minute when dirty and on shutdown).
- `-H, --http-port <port>` (or `SF33_RELAY_HTTP_PORT`): serves a read-only HTML status page at `/`, JSON metrics at `/stats.json`, and a plain health check at `/healthz`.

The `systemd` unit enables both automatically on port `33135/tcp` and stores state in `/var/lib/sf33-relay/stats.dat`. On the Raspberry Pi, run `sf33-stats` to print a summary in the terminal.

## Client Setup

1. Open `NETWORK -> SERVER` in `SF33RDSXBRecompo` and enter your hostname or IP (for example `myroom.duckdns.org` or `myroom.duckdns.org:33135`).
2. **Player 1:** choose `HOST MATCH`. The screen shows a 4-character `ROOM CODE` (`ONLINE`) while also remaining joinable on LAN.
3. **Player 2:** either select the room under `LOBBY` (`NET  XXXX`) or type the 4-character code in `ADDR / CODE` and select `JOIN MATCH`.
