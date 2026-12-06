# Contrail

A live, animated world map of your computer's network connections, in the terminal.

Each remote host your machine is talking to gets an arc from your location to theirs.
Packets travel along the arcs: outward for connections you opened, inward for ones made
to you. New hosts flash with a shockwave as they appear. Closed connections fade out.
Arc colour shows the kind of service: web, ssh, dns, mail/chat, voice/game, data, other.

```
 ◆ CONTRAIL  live network map                 17 conns  14 hosts  ↓2.2 KB/s  ↑1.6 KB/s
        ⣀⣠⣤⣤⣀⣀⣀⣀⣀⡀⢀⣀⣀⣀⣀⣛⣋⠻⠾⣶⣶⣮⣾⣀   ⢀⣀⣀⣀⠤⠤⠤⠤⠤⣀⣀⣀⡀   ⢀⣀⣠⣄⣄⣀⣀ ⡀⠒⠧ │ YOU
   ⠬⠭⢿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣶⣮⣿⣶⣶⣾⣶⣿⣟⡷⣺⣓ ⢀⣠⠤⠔⠒⠊⠉⠉ ⠸⣿⣿⣿⣿⡿⠟⠛⠉⠁  ⠤⣠⣤⡄⣿⣿⠟⣿⣿ │ ...
                ●⣿Seattle⣤⣤⡤⠤⢤⣀⡀⣿⡿⣟⡛⠟⣫⣧⡀ Frankfurt●●Amsterdam⣿⣿⣿⣿⣿⣿⣿⣿⣿ │ TRAFFIC
            Chico ◈⠁San Francisco          ⠘⢻⡛⣃⣠⣠⣤ ⠜ ⠉⣃⠻⠿⡟⣿⣿⣿⣿⣧⣨⣿⣿⣿⣿⣿⣿ │ COUNTRIES ...
── CONNECTIONS 14 ─────────────────────────────────────────────────────────────
  PROTO   PROCESS      REMOTE                 SERVICE  LOCATION           NETWORK
  tcp6 →  firefox      [2607:f8b0:…]:443      https    Montreal, CA       Google LLC
```

## Build

Needs a C++17 compiler, `ncursesw`, and `libcurl` (on Arch: `pacman -S ncurses curl`).

```sh
make               # builds ./contrail
./contrail         # live mode
./contrail --demo  # simulated traffic, no network access
```

## Usage

```
--demo           simulated traffic (no network access at all)
--no-geo         never send addresses to ip-api.com (uses the local cache only)
--home LAT,LON   pin your location instead of looking up your public IP
--interval MS    how often to poll connections (default 100)
--ascii          plain ASCII rendering for terminals without UTF-8
--lan            list LAN / loopback connections too
```

Keys: `↑↓`/`j k` select a connection (its arc is highlighted and its details shown),
`esc` clear the selection, `s` sidebar, `l` connection list, `p` pause, `a` show LAN,
`?` help, `q` quit.

Run it as root (`sudo ./contrail`) to see the process name for every connection, not just
your own processes.

## How it works

- **Connections**: read from `/proc/net/{tcp,tcp6,udp,udp6}` ten times a second (bandwidth
  and the sidebar graphs update once a second). Direction is
  decided by whether the local port is a listening port. Processes are matched by socket
  inode through `/proc/<pid>/fd`. A connection that opens and closes between two polls (a
  quick HTTP request, a half-open port scan) is still caught from its closing state, which
  the kernel keeps listed for up to a minute (TIME_WAIT). It shows up once, already closed,
  and fades out.
- **Locations**: looked up on a background thread through the free
  [ip-api.com](https://ip-api.com) batch API (up to 100 IPs per request), following its
  rate-limit headers. Results are cached for 30 days in `~/.cache/contrail/geo.tsv`. Note
  that this sends the public IPs you talk to to ip-api.com over plain HTTP. Use
  `--no-geo` to avoid that.
- **Map**: Natural Earth 1:50m land polygons (public domain), rasterized to a 0.5° mask
  and drawn with braille characters, so each terminal cell holds 2×4 map pixels. Arcs are
  Bézier curves that take the short way across the date line.

## Layout

```
src/main.cpp      options, main loop
src/app.cpp       connection tracking, map/arc rendering, panels
src/net.cpp       /proc scanner, service names and categories
src/geo.cpp       ip-api.com client, rate limiting, disk cache
src/demo.cpp      fake traffic for --demo
src/worldmap.cpp  land mask decoder (data in worldmap_data.h)
```
