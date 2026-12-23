# Hub de RTK Community (RTK Community Hub)

*[Version française (complète)](README.md) — the French README and documentation are the reference.*

The **RTK Community Hub** is free software to run **your own network of GNSS RTK bases** on your
own server: it receives corrections from the bases, serves them to rovers, and offers a web
interface to watch and manage the network. It is for network operators (associations, farming
cooperatives, local authorities, companies), base owners, and developers; surveyors and farmers
connect their rover to it like to any NTRIP caster.

The base station software lives in its own repository:
[`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).

> **Accuracy.** The hub carries and checks corrections; the accuracy a rover gets depends on the
> bases, the distance, the hardware and the conditions. This repository promises no
> centimetre-level accuracy.

## What it does

Everything runs in Docker (`docker-compose.yml`). The hub itself is written in **C23**
([`c/rtkc-hub`](c/rtkc-hub)): this is the version that `deploy/install.sh` builds and installs.
The former Rust version (`crates/`) is no longer installed; it stays in the repository as the
**comparison reference** during the migration.

| Function | State |
| --- | --- |
| NTRIP caster, versions 1 and 2, written in C23 by the project ([`caster/README.md`](caster/README.md), in French), port 2101 | in service |
| Back-office and **Vigie** web interface: bases, Station pairing and updates, rovers and sessions, accounts (roles, two-factor authentication), alerts (webhook, Telegram), statistics, Prometheus metrics | in service |
| Stream quality control (10-second windows: latency, satellites, messages, position offset, health score) | in service |
| Transforming relay (reference position rewrite, message filtering, republished stream) | in service |
| Backups: nightly database copy at 02:30 (kept 14 days); encrypted archive (`age`) at 03:15, to be configured; restore with `deploy/restore.sh` | in service |
| Demo mode: made-up bases and rovers shown in Vigie while there is no real base and no public caster; never written to the database or sent to the caster | on by default, turns itself off at the first real base |
| PPP of the bases; SSR combination; regional SSR with Ginan (Compose profile `ginan`) | experimental |
| VBS (virtual base station): settings in Vigie; computed by the external `vbsd` service by Philippe Bourcier, **published in its own repository** ([millipede-vbs-service](https://github.com/philippebourcier/millipede-vbs-service)), not in this one; the `deploy/docker/vbsd.Dockerfile` recipe downloads and builds it on request (Compose profile `vbs`) | experimental, off by default |
| `NEAR` (nearest base) in the caster | being built |
| Failover between two machines ([`deploy/failover/README.md`](deploy/failover/README.md)) | in development, not ready to deploy |
| RTK Community Rover (`espace-rover/`, `android/`) | in development |

New features ship turned off by default. A new installation connects to **no outside caster**.

## Quick install

There is no published release yet: install from the repository, on a small ARM64 server (for
example a Raspberry Pi 5) running a minimal **Debian 13**:

```bash
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/rtk-community/rtkc-hub && cd rtkc-hub
sudo ./deploy/install.sh            # options: sudo ./deploy/install.sh --help
```

The script installs Docker, time synchronisation, security updates and WireGuard, sets up a
firewall (`--sans-pare-feu` to skip it), creates the secrets in `.env`, builds the images on the
machine (15 to 30 minutes the first time on a Raspberry Pi) and starts everything. At the end it
shows the back-office address and the `admin` password **only once**. Rented server (x86 VPS):
`--vps`, see [`docs/deploiement-vps.md`](docs/deploiement-vps.md) (in French). Updates:
`sudo ./deploy/update.sh`.

## Documentation

- User manual in English: [`docs/manuel/en/manual.md`](docs/manuel/en/manual.md).
- Operation, backups and restore (in French): [`docs/exploitation.md`](docs/exploitation.md),
  [`docs/exploitation/restauration.md`](docs/exploitation/restauration.md).
- Release notes (in French): [`CHANGELOG.md`](CHANGELOG.md).

## License

**GNU Affero General Public License, version 3 or later** (AGPL-3.0-or-later), see
[`LICENSE`](LICENSE). Components from other projects keep their license and are listed in
[`THIRD_PARTY.md`](THIRD_PARTY.md) and [`caster/THIRD_PARTY.md`](caster/THIRD_PARTY.md).

## Contributing

Issues are welcome (French or English). Outside pull requests are not accepted yet: please
report the problem or idea in an issue instead. Never put
a password, key or token in an issue. No guaranteed support: the software is provided as is,
without warranty.

## Security

Never report a vulnerability in a public issue: see [`SECURITY.md`](SECURITY.md) (GitHub private
reporting). Do not expose the hub administration to the internet.
