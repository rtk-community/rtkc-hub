# Hub de RTK Community (RTK Community Hub)

*[Version française (complète)](README.md) — the French README and documentation are the reference.*

The **RTK Community Hub** is free software to run **your own network of GNSS RTK bases** on your
own server: it receives corrections from the bases, serves them to rovers, and offers a web
interface to watch and manage the network. It is for network operators (associations, farming
cooperatives, local authorities, companies), base owners, and developers; surveyors and farmers
connect their rover to it like to any NTRIP caster.

The base station software lives in its own repository:
[`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).
Before an update: [which Station works with which hub](docs/compatibilite.en.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/captures/hub-accueil-sombre.png">
  <img alt="Vigie home page: 11 of 12 bases streaming, 20 rovers connected, network map and list of bases by country" src="docs/captures/hub-accueil-clair.png">
</picture>

*Real screen of the software, shown in French. The bases and rovers are made up: they come from the
demo mode.*

> **Accuracy.** The hub carries and checks corrections; the accuracy a rover gets depends on the
> bases, the distance, the hardware and the conditions. This repository promises no
> centimetre-level accuracy.

## What it does

Everything runs in Docker (`docker-compose.yml`). The hub itself is written in **C23**
([`c/rtkc-hub`](c/rtkc-hub)): this is the version that `deploy/install.sh` builds and installs.
The former Rust version (`crates/`) is no longer installed; it stays in the repository as the
**comparison reference** during the migration: the parts taken over from Rust are compared with
frozen records of its answers. Features added since (demo mode, map background, rover accounts)
do not exist in Rust and have their own tests.

| Function | State |
| --- | --- |
| NTRIP caster, versions 1 and 2, written in C23 by the project ([`caster/README.md`](caster/README.md), in French), port 2101 | in service; rover access is open until a rover account is created |
| Back-office and **Vigie** web interface: bases, Station pairing and updates, rovers and sessions, accounts (roles, two-factor authentication), alerts (webhook, Telegram), statistics, Prometheus metrics | in service; Station pairing is replayed by the tests only once a week |
| Stream quality control (10-second windows: latency, satellites, messages, position offset, health score) | in service |
| Transforming relay (reference position rewrite, message filtering, republished stream) | in service |
| Backups: nightly database copy at 02:30 (kept 14 days); encrypted archive (`age`) at 03:15, to be configured; restore with `deploy/restore.sh` | in service; the 02:30 copy and the `deploy/restore.sh` script have not been replayed with the C hub yet |
| Demo mode: made-up bases and rovers shown in Vigie while there is no real base and no public caster; never written to the database or sent to the caster | on by default, turns itself off at the first real base |
| PPP of the bases; SSR combination; regional SSR with Ginan (Compose profile `ginan`) | experimental, off by default; the Ginan engine itself is not run by any test in this repository |
| VBS (virtual base station): settings in Vigie; computed by the external `vbsd` service by Philippe Bourcier, **published in its own repository** ([millipede-vbs-service](https://github.com/philippebourcier/millipede-vbs-service)), not in this one; the `tiers/vbsd/` folder holds its recipe and launcher, not its sources: it is downloaded and built during installation when the machine allows it, unless `HUB_VBS=off` | experimental, off by default; the `vbsd` engine itself is not run by any test in this repository |
| `NEAR` (nearest base): a rover that sends its position receives the stream of a base chosen by the caster | in service, published by default in the sourcetable; choosing between several bases and switching base while the rover moves are only tested on demand |

New features ship turned off by default, with three exceptions: demo mode, the Vigie map
background and the VBS administration operations. A new installation connects to **no outside
caster**; the caster relay is off by default.

This does not mean "no outside connection". By default, when a user opens a map, the hub
downloads the map background from `tiles.openfreemap.org`; this can be turned off in Vigie
(System › Data). Other features connect outside when you use or configure them (for example the
IGS and CODE products of a survey, Telegram). The program of the included weather server is
downloaded from `ghcr.io` during installation; `HUB_METEO=off` refuses it: `sudo HUB_METEO=off ./deploy/install.sh`
the first time, in `.env` afterwards. Weather is off by default: once turned on
in Network › Weather and ionosphere, that server reads its data from `openmeteo.s3.amazonaws.com` (Amazon, United States),
without sending any position, and then stays in contact with it until restarted, even with weather turned off. The VBS engine,
also off by default, is downloaded from `github.com` and built during installation; `HUB_VBS=off` refuses it in the same way. The machine's system also fetches the
time and its security updates. The full list of outside connections is not checked by any test.

**Not in this release.** Two work items are in the repository but are not shipped; nothing of
them is turned on:

- **Failover between two machines** ([`deploy/failover/README.md`](deploy/failover/README.md), in
  French): the decision rules are written and tested with stand-ins. Vigie already has the
  System › Standby page, which only prepares and reads: it starts no failover. There is no
  installer, no test on two machines, no test with a real DNS.
- **RTK Community Rover** (`espace-rover/`, `android/`): in development, not tested on a phone.
  The hub already contains the `/rover` page (rover web app), off by default: it answers "404"
  until it is turned on in Vigie.

## The pages

The hub's web interface is called **Vigie**. It is available in French and English, in a dark or
light theme, on computers and phones. Its menu has seven sections:

- **Home**: the state of the network at a glance, with the map, silent bases and alerts.
- **Bases**: list and map of the bases, one page per base, their signal, Station pairing.
- **Rovers**: connected rovers, their map and their NTRIP accounts.
- **Alerts**: what needs your attention, and the thresholds that raise an alert.
- **Statistics**: traffic and rovers over 24 hours, 7 days or 30 days; detailed histories are off by
  default.
- **Network**: the path of the corrections, open sessions and the caster. The VBS page and the SSR and PPP
  (base positions, SSR sources, Ginan) pages are experimental.
- **System**: the server, updates, accounts and rights, stored data.

| | |
| --- | --- |
| ![Bases: filters by region, state and site, map of the bases in France and details of a silent base](docs/captures/hub-bases.png)<br>**Bases › List and map** | ![Map of the rovers in France, one symbol per type: surveyor, farm machine, boat, drone, aircraft](docs/captures/hub-rovers-carte.png)<br>**Rovers › Map** |
| ![Connected rovers: filters, then a table with type, area, altitude, speed, solution and serving base](docs/captures/hub-rovers.png)<br>**Rovers › Connected** | ![Statistics over 24 hours: curve of connected rovers and bars of traffic sent and received](docs/captures/hub-statistiques.png)<br>**Statistics** |
| ![Open sessions: mountpoint, address, duration and volume of each rover, with a button to disconnect it](docs/captures/hub-sessions.png)<br>**Network › Corrections › Connections** | <img alt="Vigie home page on a phone: menu, network state and key figures" src="docs/captures/hub-accueil-telephone.png" width="260"><br>**Home on a phone** |

*Real screens in French, made-up data from the demo mode; click an image to enlarge it. Map background:
© OpenFreeMap, © OpenMapTiles, data © OpenStreetMap contributors.*

## Quick install

The hub runs on a **rented server or a PC**, freshly installed with a minimal **Debian 13**. The Raspberry Pi is for the
[Station](https://github.com/rtk-community/rtkc-station), next to the receiver: it is not meant for the hub.

### Machine configuration

The installer supports **amd64** and **arm64** servers. The Hub, caster and vbsd images are built for verification
every night on amd64 and every Sunday under arm64 emulation. The sizing guidance below is for x86 servers.
For Ginan on arm64, see the [Ginan guide](deploy/ginan/README.md) (in French).

| | Small network | **Nominal** | **Optimal** |
| --- | --- | --- | --- |
| Network size | up to 100 bases | **1,500 bases and 10,000 rovers** | the same size with every computation, and room to grow |
| Processor (64-bit x86) | 4 cores | **8 cores** | **16 physical cores** |
| Memory | 8 GB | **32 GB** | **64 GB** |
| Disk | 250 GB SSD | **1 TB NVMe SSD** | **4 TB NVMe SSD** |
| Network | 100 Mbit/s | **1 Gbit/s** | 1 Gbit/s |
| What runs | caster, back office, quality control, weather | the same | the same, plus VBS, PPP monitoring of every base, Ginan and 14 days of stream archive |

For a simple trial with a few bases, 2 cores, 4 GB of memory and 60 GB of disk are enough.

- **Measured**: 100 bases, 100 rovers and 5 users on a simulated machine with 2 cores and 4 GB, at a quarter of its power.
  On that same small machine, the limit was between 300 and 400 Stations ([capacity](docs/exploitation/capacite.md), in French).
- **Goal, not proven yet**: 1,500 bases and 10,000 rovers. The nominal and optimal columns are calculated; a trial on a real server, with simulated
  bases and rovers, has to confirm them. The table will be corrected from its results.
- **Settings for 1,500 bases**, in `.env`: `QC_DETAIL_DAYS=2` (2 days of detailed quality measurements, then a summary; keeping
  every detail would take about 800 GB in 30 days) and `HUB_DB_MEMORY=8g` (database memory, 1 GB by default).
- **Stream archive**, off by default: about 145 MB per base per day, roughly half that once compressed. For 1,500 bases, count
  110 to 220 GB per day.
- **Traffic**: about 14 kbit/s per connected rover. 10,000 rovers connected all the time make 140 Mbit/s, about 44 TB per month:
  check your provider's quota.

### Install

Over SSH:

```bash
sudo apt-get update && sudo apt-get install -y curl ca-certificates
curl -fsSLO https://github.com/rtk-community/rtkc-hub/raw/main/deploy/installer-debian.sh
sudo bash installer-debian.sh       # rented server: add --vps
```

No `sudo` on the machine: become root with `su -` and type the same lines without `sudo`.

The script [`installer-debian.sh`](deploy/installer-debian.sh) (messages in French) checks the
machine, upgrades Debian once you agree, downloads the latest **published** release, verifies its
signature, then installs it in `/opt/rtkc-hub`. If a reboot is needed, or if the connection drops,
**run the same command again**: it resumes. While no release is published, it says so and stops
without changing anything. `--sans-question` asks nothing, and stops rather than remove a package.

Published releases are on the repository's "Releases" page. First release candidate:
`1.0.0-rc.1`, for testing. To do everything by hand, see
[`docs/publication.md`](docs/publication.md), section 5, in French. To try the current `main`
branch, neither published nor signed: `git clone https://github.com/rtk-community/rtkc-hub`, then
`sudo ./deploy/install.sh` in that folder.

`deploy/install.sh`, which the first script calls, installs Docker, time synchronisation, security updates and WireGuard, sets up a
firewall (`--sans-pare-feu` to skip it), creates the secrets in `.env`, builds the images on the
machine (several minutes the first time; not
measured) and starts everything. It asks for the `admin` password; if you give none, it creates
one and shows it **only once**, at the end, with the back-office address. The firewall removes
itself after 2 minutes unless you confirm it from a new SSH session; without a terminal it is
installed but not applied.

Automated tests only check that the stack starts in Docker, with a `.env` file prepared the way
the script does it, on an x86 machine and without WireGuard. They also play `installer-debian.sh`
in an x86 Debian 13 container, up to the call to `deploy/install.sh`. The full `deploy/install.sh`
(packages, WireGuard, firewall) on Debian 13, and the `--vps` option, are not
replayed by any automated test.

Rented server (x86 VPS): `--vps`, see [`docs/deploiement-vps.md`](docs/deploiement-vps.md) (in
French). Hub updates: `cd /opt/rtkc-hub && sudo ./deploy/update.sh`. A hub
installed from a published release moves to the latest published release; if there is none newer, it
says so and changes nothing. `sudo ./deploy/update.sh main` takes the latest code of `main`,
published or not; after that, or on a hub installed from `main`, the command without an option
follows `main`. It reports pending Debian upgrades without installing them.

## Documentation

- User manual in English: [`docs/manuel/en/manual.md`](docs/manuel/en/manual.md).
- Which Station works with which hub, and in which order to update:
  [`docs/compatibilite.en.md`](docs/compatibilite.en.md).
- Operation, backups and restore (in French): [`docs/exploitation.md`](docs/exploitation.md),
  [`docs/exploitation/restauration.md`](docs/exploitation/restauration.md).
- Release notes (in French): [`docs/notes-de-version/1.0.0-rc.1.md`](docs/notes-de-version/1.0.0-rc.1.md); full change log: [`CHANGELOG.md`](CHANGELOG.md).

## License

**GNU Affero General Public License, version 3 or later** (AGPL-3.0-or-later), see
[`LICENSE`](LICENSE). Components from other projects keep their license and are listed in
[`THIRD_PARTY.md`](THIRD_PARTY.md) and [`caster/THIRD_PARTY.md`](caster/THIRD_PARTY.md).

The bottom of the Vigie pages and of the public pages leads to the source code of the hub. If you
open a hub you have modified to other people, give the address of your code in `HUB_SOURCE_URL`
(`.env`): section 13 of the license requires it.

## Contributing

Issues are welcome (French or English). Outside pull requests are open, as drafts
with one topic each: see [`CONTRIBUTING.md`](CONTRIBUTING.md#english). Never put a password, key or
token in an issue. No guaranteed support: the software is provided as is,
without warranty.

## Security

Never report a vulnerability in a public issue: see [`SECURITY.md`](SECURITY.md) (GitHub private
reporting). Do not expose the hub administration to the internet.
