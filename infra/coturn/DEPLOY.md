# Deploying coturn for the Phase 7 WAN test

`turnserver.conf` in this directory is set up for **local verification only**
(`listening-ip`/`relay-ip`/`external-ip` all `127.0.0.1`). Phase 5 (ICE
orchestration on-device) and Phase 7 (two-board WAN validation) need coturn
reachable from the public Internet, since both ESP32 boards will sit behind
NAT on separate networks.

## Steps for a public deploy

1. Provision a small VPS with a public IPv4 address (1 vCPU / 512MB is
   plenty for two-device dev/test traffic).
2. Install coturn: `apt install coturn` (Debian/Ubuntu) or build from
   source.
3. Copy `turnserver.conf` to the server and edit:
   - `listening-ip` → `0.0.0.0` (or omit to listen on all interfaces)
   - `relay-ip` / `external-ip` → the VPS's public IP
   - `realm` → a real domain/hostname if you have one, otherwise the IP
   - `user` → replace the `peerlink:devsecret` placeholder credential
4. Open firewall/security-group ports:
   - `3478/udp` and `3478/tcp` (STUN/TURN control)
   - `49152-65535/udp` (TURN relay range — matches `min-port`/`max-port`
     in `turnserver.conf`)
5. Run coturn as a service (systemd unit or `run-local.sh`-style wrapper
   pointed at the edited config) and confirm reachability from an
   **external** network:
   ```
   turnutils_stunclient <vps-public-ip>
   ```
   Run this from a machine NOT on the VPS's own network — that's the point
   of the check listed in the Phase 0 checklist ("verify reachability with
   an external STUN client").
6. Feed `<vps-public-ip>:3478` + the `user`/`realm` credentials into the
   libjuice STUN/TURN server config in Phase 5.

## Not yet decided

- Hosting provider / region.
- Whether the RS and coturn end up on the same host or separate ones.
- Long-term credential management (the static `user=` line is a v0.1
  placeholder, not meant to survive past the WAN proof-of-concept).
