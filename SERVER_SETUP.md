# FOURM Dedicated Server Setup Guide

## Running Locally or on a Separate Machine
1. Copy `dist\FourM-Server\` to your Windows host.
2. Edit `server.cfg`:
   ```cfg
   sv_hostname "My FourM Server"
   sv_gamemode "Freeroam"
   sv_tags "gta4,freeroam,fourm"
   sv_port 30120
   sv_maxclients 32
   sv_logLevel "info"
   ensure chat
   ensure freeroam
   ensure admin
   ```
3. Run `start_server.bat` (or `FourMServer.exe server.cfg`).
4. For Internet hosting, forward **UDP 30120** (gameplay) and **TCP 30120** (HTTP `/info.json` discovery) on your router and Windows Firewall.

## Console Commands
* `help` — List console commands
* `status` — Show player, vehicle, and resource counts
* `players` — List connected players, IPs, and RTT pings
* `say <message>` — Broadcast server message to all players
* `kick <id> [reason]` / `ban <id> [reason]` / `unban <ip>`
* `ensure <resource>` / `restart <resource>` / `stop <resource>`
* `quit` — Gracefully notify clients and shut down
