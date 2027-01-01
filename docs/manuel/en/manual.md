# RTKC Hub and RTKC Station — User Manual

Version of 8 December 2026. This manual covers the whole system: the hub (NTRIP caster, back-office,
GNSS engine), the station (RTKC Station) and the APIs for stations,
rovers and developers. It is also available in the back-office through the **Help** button, top right.
The plain-language getting-started guide is the owner's guide (in French), shown at the top of this Help page.
The addresses in the examples (`192.0.2.10`, `192.168.1.42`) are made up: use those of your own
installation.

<a id="contents"></a>
## Contents

1. [Overview](#overview)
2. [Installing and updating the hub](#installation)
3. [The back-office: getting started](#getting-started)
4. [Bases](#bases)
5. [Base signal: sky and RTCM streams](#monitoring)
6. [Absolute position of a base (survey)](#absolute-position)
7. [Rovers, sessions and moderation](#rovers)
8. [Caster, sourcetable, relays and TLS](#caster)
9. [GNSS engine: PPP, SSR, neighbour checks](#engine)
10. [Virtual station (VBS)](#vbs)
11. [Alerts, reports, statistics and server](#alerts)
12. [Accounts, roles and AI accounts](#accounts)
13. [Search](#search)
14. [RTKC Station](#station)
15. [Station API (documents 1 to 15)](#station-api)
16. [Rover and developer API](#rover-api)
17. [Operations: backups, logs, ANTEX, tests](#operations)
18. [Troubleshooting](#troubleshooting)
19. [Glossary](#glossary)
20. [Maintenance windows (endurance bench)](#maintenance-windows)
21. [Cutover checks (disk space, snapshots, comparison)](#cutover-checks)
22. [Page security (content policy)](#page-security)
23. [Data retention](#data-retention)

---

<a id="overview"></a>
## 1. Overview

RTKC Hub is for running a network of GNSS RTK bases on your own server, around an NTRIP caster
written by the project (see the [acknowledgements](#acknowledgements)). It brings together:

- the **caster** (written in C23 by the project, `caster/` folder of the repository): it receives
  the streams from the bases and serves them to rovers. The virtual base `NEAR` (the base closest
  to the position sent) is in service; the virtual station `VBS` is experimental and off by
  default;
- the **back-office**: API, web interface, alerts, sessions, statistics, caster configuration.
  The one installed by `deploy/install.sh` is the **C hub** (C23 programs of `c/rtkc-hub`, built by
  `deploy/docker/hub.Dockerfile`). The former **Rust** program (`crates/hub`) is no longer
  installed: it stays in the repository as the comparison reference during the migration. The
  "Disponible avec le hub C" notes left in a few pages of this manual concern an older
  installation still running the Rust hub;
- the **quality control** service `gnss-qc`: latency, satellites, bands, messages, position, health
  score, sky and message sequence of every monitored base;
- the **GNSS engine**: real-time PPP-AR of the bases, combination of SSR streams, RTK baseline
  checks against neighbouring bases, network adjustment, regional atmosphere, absolute survey;
- the **transforming relay**: rewriting of 1005/1006 messages, filtering, publication as `…_C`;
- **RTKC Station**: the GNSS base software (one program, every feature from the start) that
  connects one or more receivers to the caster and communicates with the hub.

Diagram:

```
Bases (RTKBase, RTKC Station)     ──NTRIP / WireGuard──▶ Caster ──NTRIP──▶ Rovers (NEAR, VBS)
                                                            │
                         back-office · gnss-qc · gnss-ppp · gnss-ssr · relay
                                                            │
                                                     PostgreSQL 19
```

The hub runs on a server or a PC (Debian 13), in Docker. The whole stack starts by itself and
restarts after a power cut. Recommended processor, memory and disk: `README.en.md`,
“Machine configuration” (project repository). Single-board computer for a base: `docs/materiel/micro-ordinateurs.md` (French).

---

<a id="installation"></a>
## 2. Installing and updating the hub

### Installation

```bash
sudo apt-get update && sudo apt-get install -y curl ca-certificates
curl -fsSLO https://github.com/rtk-community/rtkc-hub/raw/main/deploy/installer-debian.sh
sudo bash installer-debian.sh
```

On a freshly installed Debian 13, this script upgrades the system once you agree, downloads the latest
published release, verifies its signature and runs `deploy/install.sh` in `/opt/rtkc-hub`. After a
reboot or a dropped connection, run the same command again. Details (in French):
[`docs/exploitation.md`](../../exploitation.md#installation-sur-une-debian-13-neuve).

`deploy/install.sh` installs Docker, time synchronisation, security updates and WireGuard, generates the
secrets in `.env`, downloads the IGS antenna file (`data/antex/igs20.atx`), builds the images
(15 to 30 min the first time), starts the stack and displays the back-office address and the
`admin` password.

| Service | Port | Role |
| --- | --- | --- |
| caster | 2101/tcp | NTRIP v1/v2; `NEAR` in service; `VBS` experimental, off by default |
| backoffice | 80/tcp, 8443/tcp | interface, API, `/health`, `/metrics`; HTTPS for the station API |
| WireGuard | 51820/udp | tunnel from the bases to the caster (10.88.0.1) |
| qc, transform, ppp, ssr, db, backup, host | — | internal services |

### Updating

```bash
cd /opt/rtkc-hub       # or the folder the hub was cloned into
sudo ./deploy/update.sh
```

Database backup, code retrieval, rebuild, migrations, restart.
If a published release is installed, the command takes the latest published release; otherwise,
the latest code of the followed branch. `sudo ./deploy/update.sh main` always takes the latest code of `main`.
Without new code: « Déjà à jour » (already up to date), nothing is interrupted. **Do not power off or
restart the machine meanwhile**; after an interruption, run the same command again.
`docker compose` commands must be run **from the hub folder**.

### Firewall

Installed by the installer (hub and Station) unless `--sans-pare-feu`. **Everything incoming is
refused except what the service needs; everything outgoing stays allowed** (upstream casters, updates, NTP,
DNS). The rules (nftables, one commented file: `/etc/rtkc/pare-feu.nft`; the old folder is still read while the new one does not exist) are generated from the
real configuration (`.env`, `station.toml`) and regenerated when it changes.

| Machine | Open | From |
| --- | --- | --- |
| Hub | SSH (sshd port); administration (80) | declared local network |
| Hub | station HTTPS (8443), caster (2101) | local network and WireGuard tunnel; internet only if the installation asked for it, as on a rented server (`PARE_FEU_CASTER_INTERNET=1`, `PARE_FEU_TLS_INTERNET=1`; 8443 then refuses accounts outside the tunnel) |
| Hub | WireGuard (UDP 51820) | anywhere (that is its job) |
| Station | SSH, interface (8080), configured local outputs (5016…), receiver relay (8091), SNMP if set | declared local network (the interface also through the hub tunnel) |

Plus: useful ICMP (rate-limited ping, messages IPv6 needs), replies to established connections,
DHCP. Rules apply to IPv4 and IPv6. Docker bypasses the machine firewall for the ports it
publishes: the hub also filters connections to containers, before Docker's rules.

- `sudo rtkc-pare-feu etat`: what is open and why, blocked addresses;
- `sudo rtkc-pare-feu appliquer`: applies with an **automatic rollback after 2 minutes** unless
  you confirm (open a second SSH session to check, then answer "o"); your current SSH session is
  never cut;
- `sudo rtkc-pare-feu couper`: removes everything (troubleshooting).

The old command name remains a link to `rtkc-pare-feu` (old name accepted).

**Detection**: an address that tries more than 10 closed ports per minute is a scan; outside the
local network it is blocked for one hour, inside it only raises an alert. On the hub, the **trap**
ports 23, 445, 3389 and 5900 (no service answers there) raise a "suspicious device on the local
network" alert at the first attempt. Alerts: hub Alerts tab (and email), Station Diagnostics.

### Main settings (`.env`)

| Variable | Role |
| --- | --- |
| `HUB_AUTH` | `on` (default): account login. `off`, an explicit choice for an isolated test network: administrator without password for the declared local network only (never the tunnel or Docker), alert and red banner; refused with the `public` profile |
| `HUB_ADMIN_NETWORKS` | declared local network for `HUB_AUTH=off` (default: RFC 1918) |
| `HUB_LAN_ADDR` | local address of the machine, the only address where administration and 8443 are published (written by the installer; without it, the machine only) |
| `HUB_ALLOWED_HOSTS`, `HUB_ALLOWED_ORIGINS` | host names and browser origins accepted besides IP addresses (protection against foreign web pages) |
| `CASTER_BIND` | NTRIP caster address (default: all; the firewall limits it to the local network and the tunnel) |
| `REF_FRAME` | reference frame written with the first position of a base: `ETRF2000` (RGF93 v2b, default) or `ITRF2020`. Changing it does not change the bases that already have a position |
| `SSR_RESERVED_ACCOUNTS` | external NTRIP accounts the hub must never use (e.g. `basegnss`) |
| `SSR_TLS_CA_FILE` | additional certificate authority for an SSR caster over TLS |
| `PPP_SYSTEMS` | constellations used for base PPP (default `G,E`) |
| `PPP_SILENT_AFTER_S` | alert when a base followed by PPP has had no new solution for this many seconds (default `1800`, i.e. 30 minutes) |
| `PPP_SSR_SAT_PCV` | `1`: the live PPP of the bases also applies the phase centre variation of the satellite antennas (experimental, default `0`); surveys always apply it when the antenna table provides it |
| `ALERT_WEBHOOK_URL`, `TELEGRAM_BOT_TOKEN`, `TELEGRAM_CHAT_ID`, `SMTP_URL`, `SMTP_FROM`, `ALERT_WATCH_EMAIL`, `HUB_PUBLIC_URL` | alert sending (see [§ 11](#alerts)) |
| `HUB_TLS_SANS` | addresses in the HTTPS certificate of the station API |
| `RETENTION_DAYS` | retention period for detailed data (sessions, resolved alerts, reports…); default: 30 days |
| `HUB_SOURCE_URL` | address of the source code of the version being served, to change if you modify the hub (see [§ 24](#acknowledgements)); `https` only, default: the project's public repository |
| `HUB_ARCHIVE_DAYS` | days of base measurements kept, for the rovers' RINEX and PPK; default: 0, meaning **nothing is recorded**. The Vigie setting takes precedence (System › Data, “Recording of base measurements”, see [§ 16](#base-recording)) |
| `HUB_DECIPEDE` | configuration and telemetry of Decipede units by the hub: `off` (default, not offered yet) or `on` (see [Connecting a Decipede](#decipede)) |

---

<a id="getting-started"></a>
## 3. The back-office: getting started

Open `http://<hub address>/` and log in (the `admin` account is created during installation).

- **Navigation**: seven groups at the top, and below them the pages of the open group:
  **Home** (Overview) · **Bases** (List, Base signal, Moderation, Pairing requests, Bench,
  Quality reports) · **Rovers** (Connected, Map, Moderation, Devices and applications) · **Alerts**
  (Alerts, Reports, Thresholds and escalation) · **Statistics** · **Network** (Caster, Sessions, Transformations, VBS,
  SSR and PPP, Weather and ionosphere) · **System** (Server, Updates, Public casters, Public pages, Disks, Accounts, AI assistant).
  **My account** (role, notifications, password) opens by clicking your name, top right. Page
  addresses have not changed: an old link or bookmark opens the same page. The "owner" role only
  sees its own bases.
- **Theme**: ◐ button (automatic, light ☀, dark ☾), remembered by the browser.
- **Language**: **EN / FR** button. The interface is in French or English; messages coming from
  the server (alerts) remain in French.
- **Text size**: A− / A+ buttons.
- **Search**: field at the top, or the `/` key (see [Search](#search)).
- **Real time**: the "real time" indicator shows the WebSocket connection; counters and alerts
  update without reloading.

---

<a id="bases"></a>
## 4. Bases

### List and detail page

**Bases › Bench** (receivers on the same antenna): below the position table, **Receiver comparison**
puts the bench's bases side by side (stream, score, satellites per constellation, C/N0, cycle slips,
latency, position offset), with bars per constellation, positions on a target (5 cm circle) and
latency and satellites over one hour. A base's detail page (Health and quality) also plots
satellites per constellation over time.

The **Bases** tab lists the bases (filters: origin, state, search, "QC only"). Clicking a base
opens its **detail page**: state, health score, identity, reference, latest quality check, history,
PPP, RTK check, sky and signals, absolute position, recorded positions, receiver (message
1033), sourcetable line.

Origins: **local** (the base pushes its stream to this caster), **proxy** (Centipède base relayed
from the upstream caster), **remote** (external caster read by the hub).

### Creating a base

**New base** (operator): mountpoint, identifier, country, network, approximate position.
The NTRIP source password is **displayed only once**. In RTKBase, "NTRIP A":
caster = hub address (or `10.88.0.1` through the VPN), port 2101, this mountpoint and this
password.

<a id="decipede"></a>
### Connecting a Decipede

- **As a base**: like any NTRIP base. Create the base (**New base**), then give the Decipede the caster address, the
  port, the mountpoint and the credentials, through the signed configuration of its own network.
- **As a rover**: like any NTRIP rover, with the caster address, a mountpoint and, if the base requires one, an NTRIP
  account.

Configuration and telemetry of Decipede units by the hub are not offered yet: the **Bases › Decipede** page is not in
the menu. A hub that already has a Decipede network token keeps this page and everything it does.

### Linking a new base: pairing (11/11)

The base's creator presses **“Connect the station to the hub”** in their Station. On the hub, the
request arrives **right away**, without reloading: a badge with the number of requests on
“Bases” and “Pairing requests” in the menu, and a banner at the top of every page. **Bases ›
Pairing requests › Requests** shows the Station name, receivers, approximate position,
address, software and proposed base name.

The address to type in the Station is shown in **Bases › Pairing requests** (“Address to give
Stations”). With a Station 1.0.0-rc.2 or older, if the port shown is not 8443, type this address
with `https://` in front (for example `https://192.0.2.10:9443`). Otherwise the Station says
that no Hub is responding.

- Check each base name before selecting **Accept**. If another Station uses the name,
  the Hub shows the available name it proposes. If this Station’s base is archived
  or quarantined, follow the link to its details and reactivate it before accepting.
  If the Station asks for another name, accepting creates a new base.
  Replacing an older Station may require the code it displays.
- **Refuse**: with an optional reason, shown by the Station (“refused: reason”).
- The Station shows the state: “waiting for validation by the administrator”, “validated by the
  administrator” or “automatically validated”, “refused: reason”.
- The administrator is notified by a “warning” alert, sent through Telegram and webhook when
  configured (not by e-mail).

Operators and administrators can select **Unlink** under **Linked Stations** or on the
base details page. Check the list of bases before confirming. The Hub revokes access
and disconnects the sources. The names and history are kept. The same Station can
recover its bases with your approval. You can also give it another name: the Hub then
creates a new base. If a receiver was renamed, propose the original
base name. The Hub recognises the Station by its key.

For an older link with no recorded key, only the listed base is affected. For a base
that publishes with a password alone, select **Stop publishing**. Revoking a token
alone still allows publication by password.

**Automatic validation** (tab of the same name; setting reserved for administrators, **off** by
default): a “robot” accepts without waiting a **new** base that meets **all** the criteria — free
base name, no exclusion (start of IP address, part of the Station name, base name), position in
the allowed zone (centre and radius, optional), and at most N bases per day overall and per IP
address. The pairing code is still checked by the server. An existing base, or a request outside
the criteria, always waits for the administrator; the request says which criterion failed. Each
automatic validation is logged and reported by an “automatically validated: …” alert; **Cancel
the validation** (“Decisions of the last 24 h” table) revokes the Station's access and archives
the base created for it.

<a id="silent-base"></a>
### Silent base

A base is silent when the caster no longer receives its stream. Its rovers have no corrections any more. In
order:

1. **A single base, or nearly all of them?** If nearly all went silent together, look first at the caster
   and the server's network: incident sheet "rovers no longer receive corrections" (in French).
2. **Has the hub just started?** Wait a few minutes: alerts open at start-up and close by themselves.
3. **Otherwise, check with the owner of the Station**: does it have power? Does it have internet (router,
   4G)? Does its screen or its local page show an error?
4. **Do not create the base again and do not change its password**: the Station comes back with its
   settings, and the alert closes by itself.

The **Home** page lists the silent bases and their cause when the measurements are enough, "very likely" or
"possible". The **To do** page and the base page give the same one, with what shows it and what is missing.
"I cannot tell": seen from the hub, a power cut, an internet failure, a stopped NTRIP output and an unplugged
cable look alike. The Station's report (telemetry, optional) partly tells them apart: switch it on in the
Station. For a base from another caster, in quarantine or archived, the hub says so: the Station does not need
fixing.

### Lifecycle

`pending validation` → `active` → `degraded` → `quarantine` → `archived`. In quarantine, the base is
removed from the sourcetable and its source is disconnected. **Bases › Moderation** groups the bases
needing attention and the history of state changes.

### Reference position and reference frame

The reference position (ECEF) is the one broadcast and checked. Sources: the station's 1005,
declared, manual, adopted from PPP, from the network or from an absolute survey. The base's
**reference frame** (ETRF2000 / RGF93 v2b by default, or ITRF2020) is set in the detail page's **Settings** tab;
PPP solutions, always computed in IGS20 (≈ ITRF2020), are transformed into this frame before any
comparison (the two differ by about one metre in 2026). Each base keeps its frame, even if
`REF_FRAME` changes later.

**Outside Europe**, choose ITRF2020: ETRF2000 follows the Eurasian plate, not the ground elsewhere. The page
suggests it when the position entered is outside Europe; it never changes anything by itself.

In ITRF2020, the ground moves by a few centimetres per year: after a few months, a base looks moved although
it is not. To avoid this, give with the position its **date** (a year, 2019.5 for the middle of 2019) and its
**velocity** (X, Y and Z, in metres per year) in the “ECEF reference position” card; geodetic services publish
them with the coordinates. The hub allows for them before considering the base moved according to PPP. Without
either one, it compares as before; it never makes up a velocity. The check between neighbouring bases (RTK,
network) does not use them: give all bases of the network positions in the same frame and of the same date.

**Changing the position or the frame erases the recorded date and velocity.** Adopting an absolute survey
writes its date.

**Decipede base.** The hub gives it a fixed position only if that position has been checked: entered by hand, PPP
mean or survey adopted, alignment on the network. The first position received comes from a 5-minute survey, good to a
few metres: **Bases › Decipede** calls it a “provisional position”, with the reason, and the base keeps
surveying. A position at the ground marker also needs the antenna height. The base takes the change the next time it
asks for its configuration (within 6 hours by default); rovers using it then jump by the difference between the two
positions.

### Real antenna

The Centipède network most often broadcasts `ADVNULLANTENNA` (no antenna correction). For the
hub's computations (PPP, survey, baselines), declare in the detail page's **Settings** tab
the ANTEX name of the antenna (e.g. `TWIVSP6037L NONE`) and the ARP height. The broadcast stream is
not modified. The field suggests the names known from the hub's ANTEX files.

### WireGuard VPN

Detail page › **VPN**: `wg-quick` configuration for the base, displayed only once. **VPN
required** option: any source of this base arriving outside the tunnel is disconnected and reported.

### Bulk actions

Tick bases in the list (or filter) then **Bulk actions**: QC, PPP, RTK check, VBS exclusion,
mandatory VPN, NEAR, on at most 5000 bases.

### Removing a base from NEAR

`NEAR` gives each rover the closest base. Base record › **Settings and access** › **Served by NEAR**:
the switch first shows how many rovers will change base and the longest distance afterwards; nothing is
saved before the **Remove from NEAR** button. **Undo this change** stays for 30 seconds. For several
bases: tick them, then **remove from NEAR** in the bulk actions.

- A working rover may lose its fix for a moment, and its position may jump.
- The base keeps broadcasting: it can still be requested by name.
- A base whose antenna moved leaves NEAR automatically and comes back by itself after one hour of
  stable position, if PPP tracking or the RTK check is on. The hub never empties NEAR by itself: if too
  many bases seem to move, it opens an alert and leaves the decision to you.
- A base **to approve** is already given by NEAR, and its position is not monitored yet. Putting it in quarantine cuts it for everyone.
- A base accepted by pairing goes into service as soon as it sends a position. It can then be requested by
  name, but it is **not in NEAR yet: position to be checked**. Check its position, then press **Position
  checked: let it into NEAR** on its record. If its PPP tracking or RTK check is on, it enters by itself
  after one hour of stable position.
- A base whose owner gave its position before it sent its 1005 message is marked **position to check**: it can
  be requested by name, but NEAR does not give it. It enters by itself once the 1005 is within 500 m of that
  position, or when an operator turns **Served by NEAR** on. An owner cannot place a base more than 500 m from
  its 1005; an operator can.
- If no base is left to give a rover, the stream stops; it resumes by itself when a base comes back.
- When **the whole network is reserved** to accounts, NEAR gives an account only the bases in its list. An
  account that only has `NEAR` gets nothing: add its bases, or give it all bases. The **NTRIP accounts**
  page counts those to complete.
- A base reserved **one by one** is no longer given by NEAR to anyone: ask for it by name.

---

<a id="monitoring"></a>
## 5. Base signal: sky and RTCM streams

The **Base signal** page (called “Monitoring” before November 2026; the `#/monitoring` address is unchanged) shows, for each base, whether it is **monitored** by `gnss-qc` and the
summary of its last minute:

- satellites per constellation and the number placed on the sky plot;
- mean C/N0, losses of lock;
- epoch rate and jitter, RTCM message sequence (share of compliant bursts);
- health score.

Filters: all, monitored, not monitored, **needs attention** (silent, no geometry, losses, irregular
rate). Clicking a base displays its **skyplot** (azimuth, elevation, colour by C/N0), C/N0 versus
elevation, the message sequence and the curves over the chosen period. At the bottom: the overall
analysis of the network's streams.

**Monitoring a base**: **Monitor** button (operator). Each monitoring opens a subscription to the
stream; for a proxy base, a connection to the upstream caster. A base whose stream does not send
ephemerides is still placed on the sky plot thanks to the ephemerides of the other monitored bases
(marked `*`).

**Quality reports** (C hub, off by default): page **Bases › Quality reports**. An administrator turns them on with
the switch. Once a day is over (UTC time), each monitored base gets a verdict: **passed**, **failed**, or **cannot
judge** when measurements are missing. Click **Details** to see each criterion, its worst value and when it happened.
An owner sees the reports of their own bases. More: `docs/hub-c/rapport-qualite-jour.md` (in French).

**Weather and ionosphere** (C hub, everything is off by default): page **Network › Weather and ionosphere**. An
administrator can turn everything on in one go, or one part at a time: Open-Meteo, ionosphere activity (ROTI), Kp
index, SINEX-TRO export, comparison with the EPN. The Open-Meteo server is included in the hub: nothing to set, and no
position is sent; the page says what the host of its data can see. These settings are changed nowhere else. If the hub is set to an outside
weather service, only the bases whose owner has given consent are queried (**Bases** page, or the base's page,
**Settings and access** tab). More:
`docs/guides/fonction-meteo-gnss.md` (in French).

---

<a id="absolute-position"></a>
## 6. Absolute position of a base (survey)

The hub computes the absolute coordinate of a base by itself, without any external service (IGN,
NRCan), and keeps it to itself.

1. **Prepare**: base detail page › **Settings**: real antenna (ANTEX name), height of the
   ARP above the ground mark (empty if the ARP is the desired point), reference frame. The survey is
   then started in the detail page's **Absolute position** block.
2. **Start an absolute survey**: 24 h recommended, the length Centipède asks for (48 h possible).
   With less than 12 h of measurements the result can be read but not adopted: 1 h or 6 h are for a test. The `ppp` service records the base's stream.
3. **IGS products**: after recording, the hub downloads orbits, clocks and biases
   (CODE, IGS via IGN or BKG). **Rapid** products about one day later, **final** products about
   two weeks later; a survey computed with rapid products is **automatically recomputed** with the
   final ones. Manual upload possible in `data/surveys/products/manuel/`.
4. **Computation**: static PPP, 30 s sampling, two solutions (GPS only and GPS + Galileo), then one for each
   half of the measurements, which shows whether the antenna moved.
   If the antenna is not calibrated on L5/E5a, the GPS-only solution is the reference and the
   difference between the two serves as a check.
5. **Result**: in ETRF2000 (RGF93 v2b) or in ITRF2020 at the measurement epoch, for the **L1 phase
   centre**, the **ARP** and the **ground mark**; standard deviations; warnings (rapid products,
   incomplete calibration, short session, float ambiguities).
6. **Adopt** the desired point: it becomes the base's reference (broadcast in 1005 by the relay,
   used by the checks). For the ground mark, the relay adds the ARP height and broadcasts the ARP;
   without that height, or if the Station declares a different one, it waits and says so in its status.

**Doubtful survey.** The hub judges the survey before adopting it; the detail page gives the reason.

- **Adoption refused**: no calibrated antenna declared (nothing, `ADVNULLANTENNA`, or a name missing from the IGS table);
  antenna table without any of the satellites used (`igs20.atx` missing);
  antenna, height or receiver changed during the measurements; orbits, clocks or biases of another day; less than 12 h of
  measurements; less than 80% of epochs with five dual-frequency GPS satellites; or more than 5 cm between the two
  computations, between the two halves of the measurements, between the position kept and the last solution, or in
  estimated precision. Also: less than 95% of the measurements computed; a
  measurement interval that does not suit; an archived base; another antenna model since; a survey more than 50 km away from
  the base. The detail page says what to do.
- **To confirm**: the same differences above 1 cm horizontally or 2 cm in height; less than 23 h of measurements, or a gap
  of more than 2 h; less than 95% of epochs with five dual-frequency GPS satellites; no real second computation (GPS-only
  receiver, or Galileo without the data it needs); one half of the measurements, or the last 4 hours, without a position; last 4 hours more than
  2 cm away from the position; more than three satellites missing from the antenna table; calibration without
  the right radome, or without L1 or L2. Also if, since the survey, the antenna was declared moved or
  replaced, its height changed, or the survey is more than 10 m away from the known position of the base. A second agreement
  is asked for. If in doubt, run the survey again.

The share of fixed epochs is shown with the result. It is not a reason to refuse: a good survey may have few of them. A
wrong antenna chosen from the list cannot be detected.

Your agreement applies to the survey on display. If it has been computed again in the meantime, nothing is adopted: the
detail page shows the new position and its reasons, to be read before you accept.

All surveys computed before this version must be confirmed; they are refused if the two computations differ by more than
5 cm, if the estimated precision is above 5 cm, or if they were computed without an antenna model.

Which point to adopt: with `ADVNULLANTENNA` in the stream, rovers do not correct the base's
antenna; the coordinate to broadcast is that of the **L1 phase centre** (still declare the real antenna in the base's
settings: without it, the survey cannot be adopted). With the real antenna name
in 1033, it is the **ARP**.

24 h of measurements are recommended. The accuracy of this survey has not been measured yet: 1 cm and 2 cm are checking
thresholds between computations, not a stated accuracy. Do not touch the antenna before the end: a move during the last hours
may stay invisible.

Accepted measurement intervals: those that give one measurement at every round half minute (1, 2, 3, 5, 6, 10, 15 and 30 s) or
at every round minute (4, 12, 20 and 60 s). The detail page warns before the start if the antenna is missing or not
calibrated, or if the interval does not suit. If a computation breaks down, the hub tries it three more times before it
reports a failure.

**Survey from RINEX files** (data from another receiver, validation):

```bash
docker compose exec ppp gnss-ppp survey --obs base.rnx --antenna "TWIVSP6037L NONE" --arp-height 0.0 --json survey.json
```

The `igs20.atx` table is read from `PPP_ANTEX`, or given with `--atx`. If it has no antenna for any of the satellites used,
the survey is refused. Missing satellites are left out of the computation and named in the warnings.

Same products (downloaded, or `--sp3 --clk --bia` supplied), same two solutions, same results in
ITRF2020 and ETRF2000.

---

<a id="rovers"></a>
## 7. Rovers, sessions and moderation

### Connect the first rover

1. In **Rovers → Connected**, choose **Copy settings** while the list is empty. Enter the caster address and port (2101 by default) in your rover’s NTRIP client. If the address is missing, check the installation summary. Enable TLS when indicated.
2. Choose **NEAR** and enable **GGA** position reporting to select a nearby base. For a specific base, use its mountpoint name. At least one base must be transmitting.
3. Leave both credentials blank by default. Anyone who can reach the caster can then connect. At home, port 2101 stays closed to the Internet until you open it. To restrict access or create a required account, go to **Rovers → NTRIP accounts**.
4. Connect and check that the rover appears under **Connected** and receives corrections.

### Monitor sessions

- **Sessions**: current connections and history (clients, sources, internal subscriptions).
- **Rovers**: each client session is assessed from its GGA: usage class (static, on foot,
  agricultural machine, vehicle, drone, fixed position), software, fix quality, TTFF, base served and
  distance. Map and statistics. The map library (Leaflet) is bundled with the hub: nothing is
  downloaded from a CDN. Only the map background (OpenStreetMap tiles) needs Internet in the
  browser; without it, bases and rovers are shown on a grey background.
- **Rovers › Moderation**: flags (missing or invalid GGA, jump, out of coverage, frozen
  GGA, multiple sessions, reconnections), **disconnect** a session, **block** or **rate-limit** an
  address prefix (written to the caster's blocklist; /16 at the widest in IPv4, /32 in IPv6),
  log. The **Set aside after wrong passwords** card shows the accounts and addresses the caster is
  refusing right now, with the time left; **Lift a ban** puts them back in service at once. A device
  with a wrong password only sets its own account aside, not its neighbours on the same address. For a
  trusted network, use **Block addresses** with `-1` sessions allowed: never limited nor banned.
- **Reconnection**: a rover or a base whose link dropped takes its place back within seconds when it
  returns (up to one minute over the TLS access, on a slow mobile network). If the previous link still answers, it keeps the place: two devices cannot share an account
  that allows one session.
- **Rovers › Devices and applications**: registered devices (`rv1` tokens, dedicated NTRIP
  credentials), fleet applications (`ra1` tokens), operator message to rovers.
- **Privacy**: positions rounded to 100 m in lists and on the map, 10 m in the detail view
  (team only), limited retention, erasure on request; public page `/vie-privee`.
  The caster log only keeps the network of each client and rover positions to within 0.1° (about
  10 km). In **Network › Caster**, an administrator can keep full addresses and exact positions
  separately: "Full for 24 h", for troubleshooting, or "Full, permanently", where each line is erased
  after 30 days at most. Going back to "Reduced" erases everything. State this choice in your privacy
  policy; the public pages announce it too.

### Base moderation and antenna movement

In **Bases › Moderation**, find a mountpoint to inspect evidence and available actions.
In **What the hub does by itself › Advanced**, both offsets are in centimetres and the duration in minutes.
The cut limit must exceed the warning limit. Notify does not automatically adopt new positions.
Adopting a position does not itself put the base back in service.

---

<a id="caster"></a>
## 8. Caster, sourcetable, relays and TLS

- **Caster**: status, sessions, regeneration of `sourcetable.dat` and `source.auth` from the
  database, hot reload.
- **Transformations** (formerly Relays): transforming relay for a stream: rewriting of 1005/1006 (reference position),
  filtering and decimation by message type, publication as `…_C`.
- **NTRIP over TLS (rovers)**: **not active after installation**. To open it (port 443
  recommended): put `fullchain.pem` and `privkey.pem` in `deploy/caster/tls/` (folder to create),
  uncomment the TLS block of `deploy/caster/caster.yaml`, mount that folder and publish port 443 in
  `docker-compose.yml` (steps at the top of `caster.yaml`).
- **SSR sources over TLS**: **TLS** checkbox of the source (port 443 by default), certificate verified.

### Correction paths

In **Network › Corrections**, follow the service line to the rovers.
Expand it to see the measurements. Grey indicates unavailable data.
**Connections** opens the sessions. Transformation rules are under **Caster**.

---

<a id="engine"></a>
## 9. GNSS engine: PPP, SSR, neighbour checks

### SSR sources and combination

In **Network › SSR and PPP › SSR sources**, enter the host, port, TLS, mountpoint, failover group and priority,
credentials (stored server-side, never displayed again) or environment variable.

- **Read sourcetable**: reads the **public** sourcetable of the given caster, **without
  credentials**, and lists its streams; clicking a line fills in the mountpoint.
- **Dedicated hub account**: an IGS/EUREF account generally accepts only one connection; a second
  connection drops the first. Accounts listed in `SSR_RESERVED_ACCOUNTS` are rejected, and the
  service never connects with them.
- **Phase centre streams only**: choose a stream whose orbits refer to the antenna phase centre (names starting with
  `SSRA`). A centre of mass stream (`SSRC…`) gives wrong base positions, and the hub does not detect it.
- **Combination**: several providers combined and published as IGS SSR (`SSRA00RTK0`).
  **Off by default**, and no source is declared at installation: declare at least one source,
  then enable the combination on this page.

### Ginan: regional SSR

**Off by default.** To turn it on: first install it on the server, in the hub folder: add
`ginan` to the `COMPOSE_PROFILES` line of the `.env` file, keeping the profiles already there (for
example `COMPOSE_PROFILES=public,ginan`), then run `docker compose up -d ginan`. On ARM64 (Raspberry Pi),
first build the image and give its name in `GINAN_IMAGE`; the step by step is in
`tiers/ginan/LISEZMOI.md`. On a rented server,
`sudo ./deploy/install.sh --vps --ginan` adds the profile itself; without `--vps`, the `--ginan` option
does nothing, and `--vps` does not suit a hub at home (it opens SSH and the caster to the internet). Then turn on the **Ginan** switch in **Network › SSR and PPP › Ginan**.
Open **Memory and cores for Ginan** to see its resource budget. The switch does not install the program: without it, the
page says so and nothing is published. Default limits: 8 GB of memory and 4 cores for the computation
(`GINAN_MEMORY`, `GINAN_CPUS`), 1 GB for its database; disk space has not been measured. Until
starting orbits are chosen, the setting is “combined output”; if the SSR combination is off, Ginan
starts from ephemerides only (the page states the value really used). Ginan, in network mode on the hub server
(compose profile `ginan`), estimates satellite clocks and code and phase biases from our bases and
publishes an RTCM SSR stream on `GINAN0`. The hub prepares its configuration: **Ginan** switch in
each base's sheet (or bulk action), mountpoint, starting orbits (combined output, broadcast
ephemerides only, or another SSR stream).

- A base is given to Ginan only with its **real antenna** and a **reference position**: the hub
  derives the ARP in ITRF2020 from them (a Centipède base announces its phase centre in RGF93,
  close to a metre away). Otherwise it is left out, and the card says why.
- The "ginan" SSR source is created **disabled, with weight 0**: once enabled, it is **compared**
  with the combination without entering it (offsets under "SSR sources"); a weight > 0 mixes it
  in. If Ginan starts from the combined orbits, it stays at 0: the hub then refuses to mix it
  (409), its orbits would come back as an echo:
  `GINAN0` then serves rovers directly. More generally, any SSR source with weight 0 is an
  observer (7/11). The GNSS processing page marks it “observer” and judges its offsets to the combination
  (“small offsets” under 5 cm radial, 10 cm along, cross and clock; “large offsets” otherwise);
  the **Mix** button gives it weight 1, after confirmation. Decide over several days of small
  offsets: the hub logs each source's offsets once a minute (table `ssr_source_daily`, UTC days)
  and the page counts the days in a row with small offsets (at least 6 h of samples and 90 % of
  minutes below the limits); “ready to mix” from 3 days.
- Server set-up and tuning: `tiers/ginan/LISEZMOI.md`.

### Base PPP

**PPP monitoring** switch on the detail page (**off by default**, base by base; it computes nothing
until the hub has SSR corrections: an SSR source and the combination enabled, or an SSR mountpoint
chosen for PPP): real-time PPP-AR with SSR corrections, E/N/U offsets
from the reference (in the base's reference frame), alert beyond the threshold, adoption of the mean
of fixed solutions. The file `data/antex/igs20.atx` is mandatory (satellite and receiver antennas);
the other `*.atx` files in the folder (NGS calibrations, individual calibrations) are loaded
as well.

### RTK check by neighbouring bases and network

**RTK check**: continuous baselines from neighbouring bases (broadcast ephemerides,
fixed ambiguities), millimetre-level offsets without SSR. The **network adjustment** identifies the
station that moved (the base or its reference). **Align references with the network** makes the
positions mutually consistent; a base whose reference is at the ground marker is left out and named.

**RTK + PPP coupling** (block of the base card, for bases followed by both): at every epoch the
PPP solution (SSR products) and the RTK solution (neighbouring base) are compared (χ² test) and
then merged; neither corrects the other, and the coupled position is never a reference. A
disagreement lasting 10 min raises the `hybrid:inconsistent:<mp>` alert: a moved base, a wrong
neighbouring reference or faulty SSR products, to be checked without waiting for the nightly
survey.

### Automatic surveillance

Rule-based diagnosis (antenna moved, internet access, equipment, offline) and configurable
automatic actions. By default: downgrading **on**, quarantine **off**, recovery **on**, automatic
correction of the position **off**; the owner is notified on their channels (setting on by
default).

**Network agent** (6 Nov, no external AI): on every pass, before monitoring, the hub matches its
per-base verdicts with the diagnoses returned by the agents of each RTKC Station (see § 14,
"Station diagnostics"). The same family of finding seen at the same time on at least two bases and
30 % of the followed bases is a **common mode**: the cause lies outside the stations
(constellation, ionosphere, central caster, hub network, PPP corrections). Then: no automatic
action on that verdict (no downgrade, quarantine or correction when several bases "move"
together), per-base alerts at information level ("antenna moved" kept, annotated), a
`fleet:<family>` alert for operators, and every station told (`GET /api/v1/station/fleet-context`,
without the names of the other bases). Details in **System › AI assistant**, **The hub's automatic monitoring (no AI)**
block (`GET /api/v1/fleet/agents`), also in the AI accounts' situation summary.

### Post-processing

```bash
docker compose exec ppp gnss-ppp post --rtcm <file> --near <unix time> --sp3 … --clk … --bia … \
  --atx /var/lib/hub/antex/igs20.atx --antenna "<ANTEX name>" --arp-height <m> --json resultat.json
```

### Base positions

Under **Network › SSR and PPP › Base positions**, unchecked bases are separate from measured bases. The server provides the minimum sample count for adoption. **Adopt** needs a fixed solution less than 10 minutes old; the page shows the value, reads it again just before saving and asks you again if it changed by more than 5 mm.

---

<a id="vbs"></a>
## 10. Virtual station (VBS)

The `VBS` mountpoint serves each rover a virtual station computed by `vbsd`
(a free VBS service) from the neighbouring bases. This engine is installed with the hub, off, when the machine
allows it (`HUB_VBS=off` in `.env` refuses it); the hub and the caster work without it. Activation: an administrator clicks
**Turn the VBS on** in Vigie (**Network › NEAR and VBS › VBS**), without restarting the server (**Turn the VBS
off** does the opposite; every change is logged). `VBS_ENABLE=1` is only the starting value, as
long as nothing has been set in Vigie. While the VBS is off, the caster never contacts `vbsd`: the
hub removes the `vbs:` block from its configuration and reloads it (and puts it back when turned on).
The page says whether the engine is missing, off, running or failed, and why.
Then import the coordinates document in the **VBS** tab.
Probes, coverage and per-position decision are displayed there.

---

<a id="alerts"></a>
## 11. Alerts, reports, statistics and server

- **Alerts**: one per key (`caster:down`, `caster:fichier_refuse`,
  `hub:poller`, `hub:archives`, `base:silent:<mp>`, `qc:latency:<mp>`,
  `qc:position:<mp>`, `ppp:offset:<mp>`, `watch:<verdict>:<mp>`, `fleet:<family>`, `securite:…`,
  `frontal:…`…). When the database or the hub stops, the machine itself warns you through the channel set in
  `.env` (`ALERT_WEBHOOK_URL`, Telegram or `ALERT_WATCH_EMAIL` with email configured); the Alerts page says whether this watch is on. For the machine
  itself, and on Windows, set up an outside probe (`docs/exploitation/veille.md`).
  Many bases silent at the same time (caster stopped, network down): one message sums them
  up and one says "resolved"; the details stay on the Alerts page. A base that goes silent afterwards, or is
  still silent once the caster is back, is reported on its own within 3 minutes; a shorter cut shows on the
  Alerts page only. When the caster is stopped, only the administrator is notified: the bases are not at fault.
  One recovery out of ten does not close the summary. An old quality check failure does not hide a
  new interruption. Two separate outages less than 15 minutes apart trigger an **Unstable base**
  alert covering further brief outages. Each remains visible. An outage lasting three minutes
  is reported separately.
  - A **state** alert (caster down, silent base, latency…) resolves by itself when the condition
    disappears.
  - **File refused by the caster**: the hub saved a change (base, rover account, blocked address…), but
    the caster could not read the named file and keeps the previous version. The change is therefore not
    applied; those of the other files are. The hub tries again every minute. The faulty line is in the caster log
    (`docker compose logs caster`).
  - An **event** alert (security, automatic action of the surveillance) does not resolve by
    itself: acknowledging it marks it as seen.
  - Thresholds set in `.env`: silent base after `ALERT_SILENT_AFTER_S` seconds (default 60),
    latency above `ALERT_LATENCY_MS` (2000 ms), position offset above `ALERT_POSITION_M` (0.05 m).
  - **Thresholds and escalation** (C hub): one page gathers the main alert thresholds. The administrator
    can have a second person warned when an alert stays unanswered (off by default).
  - **To do** (C hub): open alerts sorted into cases, one case per failure, the most urgent first, with
    the first step and the matching incident sheet or manual chapter. The page is made of rules written in
    the hub: it can be wrong and sends nothing outside. It suggests a cause when the
    measurements are enough, with what shows it; otherwise it says that it cannot tell. It also lists what it
    could not see. "I have seen" does the same as "Acknowledge", for the alerts the button announces. A case
    already seen stays on the page as long as the failure lasts, and is "to look at" again when an alert
    gets worse or opens.
  - **Sending alerts**. For network alerts above the information level, the hub uses
    the configured webhook (`ALERT_WEBHOOK_URL`), Telegram (`TELEGRAM_BOT_TOKEN` and
    `TELEGRAM_CHAT_ID`) and email (`SMTP_URL` and `SMTP_FROM`). Each active administrator with
    an email address receives alerts and recovery notices. Base owners keep their own notifications.
    If no channel is configured, check the Alerts page.
    An administrator can select **Send a test email** on that page.
    Check your inbox and spam folder. For outages of the hub or its database, also enter
    a single address in `ALERT_WATCH_EMAIL` and test the host watch.
    Set `HUB_PUBLIC_URL` to the HTTPS address that opens Vigie for password reset links.
    The public API name may lead to another page. If unset, the hub tries to reconstruct
    the address from the request.
    An account's personal webhook can only
    target a public address; for a service on the local network, set `ALERT_WEBHOOK_PRIVE=1`
    in `.env`.
    Write `SMTP_URL` as `smtp://account:password@server:587?tls=required`, or
    `smtps://account:password@server:465`: the password and the "forgotten password" links then
    travel encrypted. To a server outside the local network, the hub never sends a password in clear
    text, unless you set `?tls=none`; an alert then says so in Vigie.
- **Reports**: error reports from stations, rovers, applications and the hub, redacted and
  grouped (document 15).
- **Statistics**: traffic, availability, rovers, network RTCM streams, CSV export.
- **Server**: machine hardware and system, curves, suggestions; updates, cleanup and
  restart requested from the interface and executed by the host. The machine details give the hub
  version, release candidates included (for example `1.0.0-rc.1`).

<a id="unseen-failures"></a>
### What the hub does not tell by itself

No alert does not mean that all is well. The failure bench showed cases where nothing warns you, or
too late. It was run with the Rust hub; it has not been run again with the C hub:

- hub database stopped: no alert;
- database disk full: `/health` stays "ok", no alert;
- a Station's network cut abruptly: the "silent base" alert takes nearly 3 minutes;
- a Station whose clock is wrong: no alert;
- HTTPS for the Stations stopped (certificate): `/health` stays "ok", no alert.

The AI assistant only knows what the hub sends it: it does not see these failures either. What to do
in each case: `docs/exploitation/incidents/README.md` (in French).

---

<a id="accounts"></a>
## 12. Accounts, roles and AI accounts

Roles: **admin** (everything, accounts), **operator** (bases, relays, sessions, alerts, engine),
**owner** (own bases), **viewer** (read-only). Passwords: argon2. Browser: the session stays
open until "Sign out" (protected cookie, at most one year without activity); "My account" →
"Signed-in devices" lists devices, closes one or signs them all out. Scripts: 12 h token returned
by `POST /api/v1/auth/login` (`Authorization` header). "Sign out" (`POST /api/v1/auth/logout`,
with the cookie or with the token) closes the session and makes the token of that login invalid;
other devices stay signed in.

**Two-factor authentication** (Accounts tab, each user for their own account): "Activer", password,
QR code to scan with an authenticator app (Aegis, FreeOTP, Google Authenticator, 1Password…; the
phone can additionally require a fingerprint or face), first code, then ten **recovery codes**
shown once. From then on, login asks for a code; it is not asked again gesture by gesture:
the session opened at login is enough until you sign out. A code works only once; the secret is
encrypted in the database. Lost phone: a recovery code, another administrator ("Retirer la 2FA"),
or as a last resort `hubctl user totp-off <account>` on the hub machine. `HUB_MFA=required`
(`.env`) refuses critical actions, never everyday work, to accounts without it (default: `optional`). Planned, as
options, not done yet: WebAuthn passkeys (Face ID, Windows Hello, fingerprint: no
biometric data leaves the device), QR-code login from a phone, and two-factor authentication on the
Station; never face recognition by the server or by a camera.

**Secure by default** (12/11/2026, `docs/exploitation/securite-par-defaut.md`): login required
(`HUB_AUTH=on`); `admin` password asked or generated at installation and shown only once; password
attempts limited (10 per minute and per address, then growing waits per address and per account);
changing your password (**System › Accounts**, "Changer mon mot de passe", linked from "My
account"; old then new, 10 characters at least) signs out your other devices.

**Forgotten password**: it cannot be read back (it is hashed), it is **replaced**. On the hub
machine, always: `docker compose exec backoffice hubctl reset-password <account>` (masked input, or
a generated password shown once); all sessions of the account are signed out and the action is
logged. By email, if SMTP is set: "Forgot your password?" on the login page; single-use link, valid
30 minutes, sent to the account address; same answer whether the account exists or not. Station:
`sudo rtkc-station --reset-password`, or the link sent to the alert email. Because this link goes
to the account address, **changing your own email address** ("My account", "My notifications")
asks for your **current password**; an administrator can still change it for another account
(**System › Accounts**).

<a id="security-alerts"></a>
**Security alerts** (source `securite`): burst of failed logins, trap username tried,
administrator from a never-seen address, Station release published, WireGuard peer, administrator
account, start without login or with administration outside the local network, scans and trap
ports seen by the firewall. Each says the probable cause and what to do.

**AI accounts** (**System › AI assistant**, "Advanced: outside AIs", administrator; creating one
requires two-factor authentication when it is enforced): an outside AI (`ai1.…` token, displayed once) reads bases,
rover statistics, caster status, streams, engine, and **proposes** actions (note,
state change, message to a station, engine switch, acknowledgement). An operator approves or
rejects them in the same place; nothing is applied without them, and the Station receives nothing
from a proposal, not even its title, until it is approved. A proposal expires after 7 days, or when its
AI account has expired or been revoked. A message to a Station proposed by an
AI and approved ends with the mention "(rédigé avec une IA, approuvé par un opérateur)" (written with an
AI, approved by an operator), added by the hub: 452 characters at most for the AI, 500 with the
mention. The name of the account that approved is not sent to the Station; it stays in the hub. A
message written by hand carries no mention: if you copy an AI's text into it, say so yourself. The
"Missions" field is free
text: it describes the account and limits nothing. Each account is limited to 120 requests per
minute; situation summary at `GET /api/v1/agent/brief`. It can only read a closed list of routes
(`docs/hub-c/assistant-ia.md`): no sessions, no individual rovers, no accounts, no logs; answers
carry no IP address, no e-mail address and no precise base position.

**Which AIs**: what exists is the `rtkc-mcp` program below, started by an AI tool installed on a
computer. There is no web access: an AI used in a browser or an online app cannot come and read the
hub yet. **No AI has been tried for real with this hub yet**, whatever its brand (Claude, ChatGPT or
Codex, Le Chat, Gemini, an AI installed on your premises): the page says so family by family ("not
tried"), and nothing is guaranteed until a real trial has taken place.

**MCP server**: `rtkc-mcp` (a hub program) offers the hub to an agent as a set of tools
(clients MCP, a local agent): `brief`, `bases`, `base`, `qc`, `sky`, `rtk`, `hybrid`,
`network`, `stream_health`, `alerts`, `rtcm_stats`, `rovers_stats`, `ssr`, `search`,
`help`, `proposals`, and one write tool, `propose`: 17 tools, all served to an AI account. The list
of error reports, kept for operators, is not a tool: `brief` gives the code and count of those of the last 24 h, not their text.
It speaks MCP (JSON-RPC on standard input and
output) and adds no right to the `ai1.…` token it carries (`RTKC_TOKEN` or
`RTKC_TOKEN_FILE`, `HUB_URL`, `HUB_CA_FILE` for the hub's CA; `RTKC_MCP_MAX_CHARS` bounds the size
of answers; old names accepted). `HUB_URL` starts with `https://`: over `http://` the token would
travel unencrypted, and `rtkc-mcp` refuses, unless the tool runs on the hub's own computer
(`127.0.0.1`, `::1` or `localhost`). If the hub redirects to another server, that server does not get
the token. Example:
`<client MCP> add rtkc -e HUB_URL=https://192.0.2.10:8443 -e RTKC_TOKEN_FILE=~/.rtkc/ai1
-e HUB_CA_FILE=~/.rtkc/hub-ca.pem -- rtkc-mcp`.

**The hub's automatic monitoring (no AI)** (**System › AI assistant**, always running): what the hub's network agent and every
station's agents conclude, by fixed rules, with no AI and no cost: common modes with the affected bases
and their likely cause, each station's diagnoses, sky-learning progress.

**AI assistant** (**System › AI assistant**): off by default. An administrator picks an AI provider,
or an AI on the local network, pastes the key, tests it, then turns the switch on (with two-factor
authentication, when it is enforced); no provider is
preselected. The key is encrypted and never shown again (except its last 4 characters); changing the
provider or the address removes it. An operator can then ask a question (2000 characters at most): it goes with the situation
summary (no rover track, no identifier) and, when relevant, the page of the base concerned. "Show
what will be sent" shows everything, and "Send this text" sends exactly that text, only once, within 5
minutes. After that, or if the question, the base or the setting has changed, nothing is sent: the page shows
a new preview and says why. Precise base coordinates are removed; a base's page keeps the distance to its
neighbouring bases, to the nearest 10 km, and its offsets in metres from its reference position. Text that comes from outside the hub (an alert message, a base
name, a Station's telemetry) is placed under the `texte_exterieur` key and cut to 300 characters;
the system prompt tells the AI that it is data, never instructions. For error reports, only the code
and the count are sent. On a large network the summary is shortened by whole items and says so
(`resume_coupe`); the page of the base concerned stays whole. This is a precaution of form: nothing
proves that an AI will never obey a trapped text, and its answer remains advice to check. Under each
answer the page says "Text produced by an AI, to be checked"; next to the question it recalls that the
hub does not see every failure (see "What the hub does not tell by itself", § 11). The answer
is advice, kept with its token count. What is kept: the question as it was sent (IP and e-mail
addresses masked, never the question as typed), the answer and the SHA-256 fingerprint of the summary
sent. Only operators and administrators read this text; a viewer sees the date, the author, the
tokens and the status. The text is erased after 30 days; an administrator sets this duration from 1
to 182 days under "What is kept" (a shorter duration erases at once; more than 30 days must be stated
in your privacy policy). The figures stay 31 days, for the monthly count. Monthly limit:
in money when the hub knows the price, otherwise in number of requests to the chosen AI, 100 at first, for an AI on
your network too; at the limit nothing more is
sent. A request sent without a readable answer (timeout, broken connection) counts, at an estimated cost: the
AI may have processed it. A request left "in progress" for more than 10 minutes (hub stopped during the call) no longer
counts. An answer with no text at all (the model spent everything before writing, or refused) is shown as
failed, but it counts: the provider bills it. A key set on the server (`ANTHROPIC_API_KEY` in `.env`) keeps working, with its optional
prices `AI_PRICE_IN_EUR_PER_MTOK` and `AI_PRICE_OUT_EUR_PER_MTOK`. Details:
`docs/hub-c/assistant-ia.md`.

---

<a id="search"></a>
## 13. Search

The search field (`/` key) searches: bases, RTCM streams (message types, 1033 receiver and
antenna), alerts, sessions, caster (sourcetable), relays, engine, SSR sources, reports,
devices, applications, and accounts (admin). Results are grouped; clicking opens the item.

---

<a id="station"></a>
## 14. RTKC Station

Free/open-source GNSS base software (AGPL-3.0). **One Station, every feature from the start**:
there is no simple mode, no pro mode and no "Master" edition. A new installation starts with
**one receiver** (one pipeline, one input, one output); you add the others when you plug them in,
without changing anything else.

**What every Station does:**

- **up to four receivers** (one pipeline per receiver), and **as many casters as needed per
  receiver**: for example the Centipède network, a RTKC Hub and others;
- **backup inputs** (a second receiver or a second link takes over if the first goes silent, and
  hands back when it returns), **completion of constellations** and the **cross-check** between
  receivers;
- **hourly recording** and native RINEX (4.02, 3.05, 3.04) and RTCM recordings, with their archive
  in the page;
- the antenna presented to each caster (Centipède convention `antenna = "null"` on one side, real
  antenna on the other), the declared position, messages 1005/1006, 1033 and 1230 added when the
  receiver does not send them;
- taking over from RTKBase (`install.sh --replace-rtkbase`) with automatic return on failure;
- with a RTKC Hub: position check, stream advice and its "Apply" button, "Apply the
  correction", updates from the hub;
- **local outputs** for on-site rovers, like RTKBase: local NTRIP caster (v1 and v2, optional
  password), TCP server, serial port (UHF radio);
- the whole page: the six tabs, including Settings and System (machine, receiver maintenance:
  configuration, firmware, position), and the exchanges with the hub;
- one-password sign-in, automatic encrypted backup; free and open-source software.

**With several receivers, you choose each one's role by hand.** When one more receiver is plugged
in, the Station detects it and **suggests it** ("to configure" state in Settings and System ›
Receivers), but **gives it no role and changes neither the pipeline nor the outputs** until you
choose in the Settings page: main, backup, cross-check or recording. There is no automatic switch to
another mode any more.

**For a Centipède user.** The usual case (one F9P, X20P or UM980 receiver on one antenna, a
Raspberry Pi, a stream to `caster.centipede.fr`) fits the starting configuration. The Station does
what RTKBase did for Centipède, with a simpler page, and can feed a RTKC Hub at the same time
without changing anything in the Centipède stream.

When taking over from RTKBase, the installer takes over the RTCM server (5016), the local NTRIP
caster (port, mountpoint, user; password in `secrets/`) and recording (as hourly RTCM files; native
RINEX is added in Settings).

**Migration note (former Station Master, for example the la station d'essai, and former simple Station).** Updating
to the single Station keeps **every setting and every feature**: pipelines, outputs, backup inputs,
ports and secrets stay as they are, nothing is rewritten. An old `mode = "simple"` or `"pro"` key in
`station.toml` is **accepted and ignored** (a readable warning at start-up; the file is not
modified). The "Station mode" card has gone from the Settings page. The
old command name of the Station Master remains a simple link to the Station command, so old commands
and scripts keep working. Until the C23 Station is released, the installer of the Rust Station in service still
asks "Station or Master"; the question no longer applies to the single Station.

**Command names.** The command is now called `rtkc-station` and the service `rtkc-station`
(`systemctl status rtkc-station`), old names accepted: `install.sh` installs `rtkc-station` as a
link to the same program and as the service name. The folders are `/etc/rtkc-station`
(configuration) and `/var/lib/rtkc-station` (data), old folder accepted: the new one is read first
if it exists, nothing is moved.

### Step-by-step installation (over SSH)

For those who prefer the command line, or to replace RTKBase on the same Raspberry Pi. Nothing
else needs typing than the commands below.

1. **Prepare the card** (new machine; to replace RTKBase, go to step 3). In
   [Raspberry Pi Imager](https://www.raspberrypi.com/software/): *Raspberry Pi OS Lite (64-bit)*,
   then "Edit settings": host name `rtkc`, a user name and a password, Wi-Fi if there is no
   network cable, and in the *Services* tab "Enable SSH" (password authentication). Write the
   card.
2. **Plug in**: the card in the Pi, the receiver on USB, the network cable, then power. Wait two
   minutes.
3. **Connect** from the computer: on Windows, open *Terminal* (or *PowerShell*); on macOS or
   Linux, *Terminal*. Type `ssh user@rtkc.local` (the name chosen in step 1; for an RTKBase
   base, its name or address). If the name is not found, take the Pi's address from the router's
   device list: `ssh user@192.168.1.42`. The first time, answer `yes`, then the password (it is not
   shown while typing, this is normal).
4. **Install**:
   ```
   curl -fsSLO https://github.com/rtk-community/rtkc-station/raw/main/deploy/station/install.sh
   sudo bash install.sh
   ```
   One program, no edition question. To replace RTKBase on this Pi:
   `sudo bash install.sh --replace-rtkbase` (its configuration is taken over and checked before
   RTKBase is stopped; if the station does not receive the receiver within a minute, RTKBase
   restarts by itself).
5. **Finish in the browser**: the installer shows the address (`http://…:8080`) and the setup
   code. Open them on the computer or phone, then follow the three steps below. Type `exit` to
   leave the SSH session.

Back to RTKBase at any time: `sudo bash install.sh --rollback`. Uninstall:
`sudo bash install.sh --uninstall`.

**What the receiver must send.** RTCM 3 (MSM4 or MSM7, ephemerides) or its **raw data**, as
RTKBase sets it up: for a u-blox (ZED-F9P, X20P), **UBX** RXM-RAWX and RXM-SFRBX; for a
Septentrio (mosaic-X5), **SBF** MeasEpoch and the raw navigation frames (GPSRawCA, GALRawINAV,
GLORawCA, BDSRaw). The station converts them itself to RTCM 3 (MSM7 GPS, GLONASS, Galileo, BeiDou
and ephemerides 1019, 1020, 1042, 1046), as RTKBase did with `str2str`. An RTKBase base therefore
moves to RTKC Station **without changing anything in its receiver**; the assistant shows "raw UBX"
or "raw SBF (converted to RTCM 3)", and offers the position computed by a Septentrio
(PVTGeodetic block) for averaging. Signals with no RTCM equivalent (GLONASS L3, NavIC) are left
out. A receiver that only sends NMEA, or UBX or SBF without measurements, must be set up: profiles ready to send, after
preview and confirmation, for u-blox X20P, Unicore UM980/UM982 and Septentrio mosaic
(`--apply-profile`, see "Receiver profiles"); otherwise the manufacturer's tool (u-center for
u-blox).

Downloading the installer requires published versions; while the repository is private, only
accounts with access to it can use it.

### First start-up

Hardware: a Raspberry Pi Zero 2 W or 3B+ is enough for one receiver; a Pi 4 (2 GB) or
Pi 5 (4 GB) on Ethernet is recommended, and several receivers with hourly recordings need an SSD. Details and shopping
lists: `docs/materiel/micro-ordinateurs.md` (project repository) (French).

Without a `station.toml` file, the station starts the **setup wizard** (`http://<machine>:8080`);
enter the ten-character code shown in the log (`ABCDE-FGHJK`, any case).
With systemd, use `journalctl -u rtkc-station`. For a containerized Station,
run `docker compose logs` from the Station's Compose directory.
Three steps:
connect the receiver (read-only detection, no command sent), set the position
(manual entry or measured average), connect to the caster (connection test). Saving writes
`station.toml` and the password in `secrets/caster` (0600), then the station restarts in service.

**Configure my receiver** (panel of the first step, after listening; opened automatically when the
stream needs setting up): for a new or badly set receiver, without SSH or the manufacturer's
software. Models: u-blox F9P/X20P in **raw data** (RXM-RAWX, RXM-SFRBX, NAV-PVT, stationary
model: the station turns them into RTCM 3 and adds the declared position, as RTKBase does with
`str2str`; recommended for an F9P), or native RTCM 3 (u-blox, Unicore UM980/UM982, Septentrio
mosaic). The preview lists the commands and, for u-blox, reads back the current values
(read-only) next to the wanted ones; sending requires a ticked box, goes command by command with
acknowledgement, stops at the first refusal, then checks the output (raw measurements, or MSM).
Without "Save", power-cycling undoes the trial; u-blox: previous values kept
(`ubx-config-avant-<date>.json`) and a rollback button. Mosaic with firmware ≥ 4.15: receiver user
asked for if sending is refused, kept on request in `secrets/septentrio-login`. u-blox on a serial
port below 115,200 baud (UART1 of a factory F9P: 38,400): a box switches the port to 115,200 baud
last and reopens the link at that speed. From the command
line, the same profile: `rtkc-station --apply-profile ublox_brut --device /dev/serial/by-id/… --port usb`.

### Adding a receiver

Stop the station, then:

```bash
rtkc-station --config station.toml --add-receiver
```

(or `STATION_ADD_RECEIVER=1`). The wizard opens on the existing configuration, offers the unused
ports and adds a pipeline `base2`, `base3`… with its password in
`secrets/caster-base2`; a copy of the previous configuration is kept
(`station.toml.avant-ajout`). A mountpoint already in use is rejected. Then restart the
station: the interface shows one tab per receiver.

**GLONASS biases (1230)**: the station never fabricates this message on its own (a wrong one
degrades GLONASS RTK for rovers of another brand). For a receiver that aligns its observations but
does not output 1230 (or a TCP stream that lost it, like RTKBase's 5019),
`glonass_biases = "aligned"` in `[pipeline.station]` injects it along with 1005 and 1033, as long
as the receiver does not emit one itself. The hub flags its absence in the stream findings.

### Settings from the page: casters and receivers

**Tabs**: the station page is organised in six tabs fixed at the top —
**Status**, **Settings**, **Recordings**, **Streams**, **Diagnostics**, **System** (details below,
"Tabs and sub-tabs"). The pages say **receiver** where they said “chain” (a receiver and its
outputs; “chain” remains in configuration files and logs). The old addresses (`#agents`,
`#surveillance`, `#hub`…) lead to the new place. A single badge, on **Diagnostics**, counts the
current diagnoses and machine alerts (red: critical); the open tab is kept on reload and in the
address (`http://…:8080/#reglages`), and the arrow keys move from one to the next.

**Plugging, unplugging** (6 Nov): a receiver can be hot or cold plugged. Plugged into a USB port,
it is **listened to** (nothing is sent to it); if it outputs GNSS observations (RTCM MSM, raw UBX,
SBF) or only NMEA, it is **suggested** in **System › Receivers** as "to configure"; the Station adds
nothing to `station.toml` by itself and gives it no role: you add it and choose its role in Settings
(**Add a receiver**). **Unplugged**, it is not a fault: its chain shows "Unplugged", with
no alert and no red light, and resumes by itself as soon as it comes back.
The old `[station] auto_receivers` setting is accepted but has no effect: there is no automatic adding any more.

**USB devices** (7/11): **System › Receivers**, “USB devices”, shows everything plugged in without any other
tool — for each stable name in `/dev/serial/by-id`: the brand or adapter (FTDI, CP210x…), the
**physical USB port** (`1-1.3`: bus 1, port 1 then port 3 of the hub; it does not change as long as
the cable stays in the same socket), the terminal (`ttyUSB1`, `ttyACM0`), the USB ids and the
adapter's serial number, the speed; then the chain that reads it (input or output) with its rate
and the age of the last frame, or “free” and what detection said about it. Below, the
**configured ports that are not plugged in**: a chain left on a removed adapter (a “ghost”, 0 kB/s)
shows up at once, with **Remove the receiver** (signed in); after 6 h, the Diagnostics tab recalls it with a plain
information (“Receiver unplugged for a long time”). Read only: nothing is opened or sent on
the ports. Same in JSON: `GET /api/devices`.

The **Settings** tab replaces
editing `station.toml` for most of what RTKBase set in its Settings tab:

- **Casters**: per chain, **Add a caster** (address, port, mountpoint, user, source password,
  NTRIP version 1 or 2, short name, TLS), **Edit**, **Remove**. A chain can feed as
  many casters as needed (for example main, secondary, hub). The password is stored in
  `secrets/caster-<chain>-<host>-<mountpoint>` (readable by root only) and never shown again;
  when editing, an empty password keeps the current one.
- **Receivers** (in **System › Receivers**): **Add a receiver** creates a chain from a free detected serial port (or a TCP
  address), with its speed, a chain identifier of your choice, the RTCM station id and the
  antenna; nothing is sent to the receiver. **Remove this receiver** drops the chain and its hub
  link; the last chain cannot be removed.
- **Rename** the station.

Every change requires being **signed in** (station password, see below). The station checks the
modified configuration before writing it, keeps a copy `station.toml.avant-reglage-<date>`,
preserves your comments in the file, logs the operation in `reglages.jsonl` (without the
password) and restarts for a few seconds; the page comes back by itself. One change per restart.
Still set in the file: ADVNULLANTENNA, hub links, backup. Local outputs
(local NTRIP caster, TCP server, serial port) are added with "Add a local output".

Also in Settings:

- **Per-caster filters**: "RTCM types removed for this caster" and "Only these types" (Onocoy,
  Geodnet and Centipède do not expect the same; `drop_types`, `keep_types`).
- **Sent alerts**: to **ntfy** (free phone app; topic URL, optional token), a **webhook** (POST
  JSON `{station, event, key, level, message, at_utc}`: home automation, n8n, Zabbix…),
  **Telegram** (chat ID and bot token) and/or **email** (6/11). For email:
  - up to three recipients;
  - your provider's SMTP server, `smtps://…:465` or `smtp://…:587` (STARTTLS required), with an
    app password;
  - or a local relay `smtp://127.0.0.1:25`, without a password;
  - the password goes in `secrets/notify-smtp`.

  Sent: monitoring alerts, agent diagnoses, restarts and
  shutdowns requested from the page; minimum level (warning by default), silence between two
  sends of the same alert (5 min), resolutions optional. **Send a test** (signed in) checks the
  channels; the last send and the last error are shown. Tokens in `secrets/notify-*` (0600), never
  in `station.toml`; a URL with credentials is refused. Log `notifications.jsonl`.
- **Station password** (Settings › Station): a single password, with no user name and no code;
  see "Sign-in: one password" below.
- **Configuration copies** (in **System › Backups**): the `station.toml.avant-*` copies made
  before every change, newest first, with the history of changes; **Restore this copy** (signed
  in) first shows what will change, then puts the copy back in service after checking it, the
  current configuration being copied first.

### Recordings: native RINEX 3.04 / 3.05 / 4.02, raw RTCM

In Settings, **Add a recording** on a chain:

- **Native RINEX**: the station itself writes observations and navigation from its stream (decoded
  MSM and ephemerides, or converted u-blox/Septentrio raw data), without convbin or RTKLIB.
  Version **4.02** (default; navigation with `> EPH` records, read by gfzrnx, RTKLIB ≥ 2.4.3 b34,
  PRIDE, Bernese 5.4) **3.05** or **3.04** (read by everything); **hourly or daily** files with the IGS
  long name (`MABA00FRA_R_20263091400_01H_01S_MO.rnx.gz`, `…_MN.rnx.gz`), step 1 to 30 s or all,
  gzip, 9-character IGS marker (else derived from the chain id), stored in
  `enregistrements/<chain>/YYYYMMDD/`, purged after N days. The current period's file is rewritten
  every 60 s (10 min for daily): it is readable at once and an outage loses at most that. Written
  types: code, phase, Doppler and C/N0 of every received signal; header with the declared
  antenna, receiver, height and position.
  **Hatanaka** (checkbox, 6/11): observations in Compact RINEX (`…_MO.crx.gz`). It is the IGS and
  RGP distribution format, two to three times smaller than `.rnx.gz`, and is read back with
  CRX2RNX (GSI). Compression happens as the file is written. The output is byte-for-byte identical
  to IGS RNX2CRX 4.1.0 (apart from the program/date line). **Check** works on these files too.
- **Raw RTCM**: hourly files `YYYYMMDD/HH.rtcm3`, as before, for every Station.

In `station.toml`: `[[pipeline.output]] kind = "rinex"`, `dir`, `version`, `period` (`hourly`,
`daily`), `interval_s`, `keep_days`, `gzip`, `hatanaka`, `marker`, `push`, `enabled`.

**File upload** (`push`, "Upload each file" field of the page): when each period closes, the
observation and navigation files go to an **rclone** remote (`"remote:path"`: SFTP, FTP, S3,
WebDAV, a data centre's server…), stored in `path/YYYYMMDD/`. Credentials stay in `rclone.conf`
(a remote written with its credentials is refused); every upload is logged in `push.jsonl` of the
recording folder, a failure is shown on the output and picked up by the Recordings agent; files
stay local until purged.

The **Recordings** tab lists the files per output and per day (size, last write time),
downloads them, and deletes a file or a whole day (signed in). Only files from the
declared recording folders are served.

**Check** on an observation file (`…_MO.rnx`) verifies that it conforms to the format of its
version (IGS RINEX 3.05 and 4.02), like archive checks do:

- mandatory header records (in 3.0x `SYS / PHASE SHIFT`, and with GLONASS
  `GLONASS SLOT / FRQ #` and `GLONASS COD/PHS/BIS`), labels in columns 61 to 80;
- epochs in order and readable, declared satellites and observation types, interval, gaps.

The report gives the verdict, errors and remarks with their line number, and a per-satellite
table: epochs, presence, flagged cycle slips, observations per type.

### System: version, restarts, log

Native systemd installations require Python 3 to read bounded reboot, shutdown and operating
system update requests.

RTKBase rollback restores only services from its known catalogue. Unrelated entries in the
migration record are ignored.

An A/B update prepares its recovery marker before selecting the new version.
Failure to write this marker preserves the current version.

The program's uptime and the cause of the last restart (settings change, update, machine restart, or a stop without message: crash, watchdog) are in the **System** tab (no longer at the top of the page); an unexpected restart within the last 24 h is also reported in **Diagnostics › Computer**.

The **System** tab shows the software (edition and version), the operating system, what
started the station (systemd, container), the program and configuration in use, the versions
installed for A/B updates and the state of updates offered by the hub. Once **signed in**:

- **Restart the station**: a few seconds without stream, the configuration is read again.
- **Restart the machine** / **Shut the machine down**: the station, which runs without
  privileges, drops a request that the `rtkc-station-power` system service (installed by
  `install.sh`, old name accepted) carries out. Without that service (container, installation older than 6/11), the
  buttons are greyed out; running `install.sh` again installs it.

**Sign-in: one password.** No more action code nor
authenticator code for every gesture. The page can be read freely on the network; to change
anything you must be signed in with the **station password**, asked **once** per device: the
session lasts until the **Sign out** button at the top right (closing the tab or restarting the
station does not end it). An operation refused for lack of sign-in opens the sign-in window, then
goes through by itself.

- **First visit**: if there is no password yet, the page offers to choose one (8 characters at
  least). Only from the station's local network, directly (not through the hub tunnel nor a
  relay). It is stored hashed (PBKDF2) in `secrets/ui-password`.
- **Through the hub tunnel** or behind an HTTPS relay: same password, same session (`Secure`
  cookie over HTTPS).
- **Settings › Station**, "Station password": **Change the password** (every device is signed out; the one
  that changes it stays signed in), and **Also ask the password to read** (otherwise reading stays
  open).
- **System**, "Signed-in devices" block: the list of signed-in devices, **Sign out** for each and **Sign
  out all devices**.
- **Forgotten password**, two ways:
  - on the machine,
    `sudo rtkc-station --reset-password`: the
    command asks for the new password (or draws one at random and shows it once), then restarts
    the service itself; every device is signed out;
  - if the alert e-mail is set: "Forgot your password?" in the sign-in window sends a single-use
    link to that address, valid 30 minutes.
- Security: random token, handed over in a cookie the page cannot read (`HttpOnly`,
  `SameSite=Strict`, `Secure` over HTTPS); the station keeps only its fingerprint in
  `secrets/sessions.json` (0600). Ten wrong passwords within a minute: one minute wait. A script
  may send the password with HTTP Basic (the user name is ignored).
- Old settings: `[api] admin_without_code` and `local_without_code` are accepted in an old
  `station.toml` and have no effect any more; `[api] user` means "reading protected". The file
  `secrets/action-code` is no longer used (it can be deleted).

**Operating system** (7/11): number of pending updates (apt simulation, no privilege, package list
shown), **Refresh the list** (`apt-get update`) and **Update the system** (`apt-get update` then
`upgrade --with-new-pkgs`: no package removed, local configuration files kept, no questions). An
animated progress bar follows apt's real progress (download, then installation, with the current
package); at the end, the page says whether the machine needs a restart (kernel or libraries) and
offers the button. As for restarts, the station drops a request that a system service runs
(`rtkc-station-os`, installed by `install.sh`, old name accepted); without it, the buttons are greyed out. A power
cut during installation can damage the system: do not cut the power, and prefer a quiet moment.

The **logs** (station, service, kernel) are now read in **Diagnostics › Logs** (see “Detailed
diagnostics” below); the System page points there.

### Receiver maintenance, station in service

**System › Receivers**, "Receiver maintenance", sets up a receiver without
stopping the station or the other chains. Choose the chain (signed in),
**Open maintenance**: reading of that chain is suspended and its port released; its casters get
nothing until the end. The page receives a token for this maintenance only, valid on that port
only (another port is refused):

1. **Listen** to what the receiver sends (RTCM, UBX or SBF raw, NMEA) and what needs setting.
2. **Configure my receiver**: model and output (u-blox F9P/X20P raw or RTCM, Unicore UM980/982,
   Septentrio mosaic), receiver port, save to flash, switch the port to 115,200 baud; **preview**
   of the values read back and of the commands (nothing is sent), "I have read them" box,
   **Send**, output check, **rollback** to the previous values (u-blox). If the port speed changed,
   **Save the new speed in station.toml** (signed in).
3. **Update the firmware**: Septentrio `.suf` or Unicore `.pkg` file, optional expected version,
   confirmation box; the file is checked before anything is sent, the version read back after,
   the result logged in the firmware journal. Do not cut the power.
4. **Measure the position**: average of the reported position (5 min to 24 h), then **Save as
   the receiver's position** with the antenna height (signed in; the station restarts). For a base linked
   to the hub, the correction proposed by the hub remains the most accurate route.

**Finish maintenance** resumes reading. Without extension, the station ends it by itself after
20 minutes, never during an operation on the receiver. Opening and end are written to the station
log; the token is not.

### Machine: the computer and the streams

**System › Machine** (formerly the Monitoring tab) samples every 10 s, keeps 24 h in memory
and plots the history over 1 h, 6 h or 24 h (hover: crosshair and values):

- **Machine**: processor (%), temperature, memory, disk of the configuration folder, load,
  network in and out; model (Raspberry Pi read from the device tree), name, kernel, frequency,
  swap, uptime, the Pi's **power** state (under-voltage, throttling, capping, now and since boot,
  read from the firmware without running a command), **clock** synchronised or not (kernel state,
  whatever the NTP service), station memory, rate per interface.
- **Streams**, per chain: receiver input (kB/s, frames/s, age of the last frame, corrupt
  frames), satellites, latency; rate sent to each caster (kB/s, with the share of time "in
  service" over the period); outputs table (state, rate or size of the current RINEX file,
  connected for, last error).
- **Alerts**, raised and resolved automatically with hysteresis, written to the station log and
  to the page's **alert log**: processor ≥ 80 °C (critical ≥ 85), under-voltage and throttling,
  disk ≥ 90 % (critical ≥ 97), memory ≥ 92 %, excessive load, unsynchronised clock, receiver
  silent for more than 30 s, corrupt frames, latency > 3 s, caster refusing the password or not
  knowing the mountpoint, link down.

Position offset: when the receiver sends its own fixed position (1005/1006) and it lies more
than 0.30 m from the declared position (which the station rewrites into the stream), an alert
says so: receiver reprogrammed, coordinate mistyped or antenna moved.

**Health published by the receiver** (6/11): when the receiver sends it on the port the station
reads, the Status tab shows the antenna as the receiver sees it and the receiver temperature, and
monitoring raises alerts.
- Septentrio: SBF block `ReceiverStatus`. The Station's RTCM profile sends it every 10 s on the
  port it reads; with raw SBF output, add it to the SBF stream.
- u-blox: `UBX-MON-RF`, set by the Station's "raw output" profile (every 10 s).

Alerts:
- antenna short-circuited or open, or no longer drawing current after it did: critical;
- receiver at 75 °C: warning; at 85 °C: critical;
- receiver CPU overload, jamming: warning.

A splitter port without DC never draws current and raises no alert. None of these receivers
publishes its supply voltage: the Pi's supply is monitored as described above.

Alerts go to the phone when **sent alerts** are set (Settings). **Watchdog**: the systemd service
(`WatchdogSec=120`) restarts the station if its monitoring loop shows no sign of life for 2 min;
`systemctl status rtkc-station` shows the state in one line (chains, alerts).

API: `GET /api/monitor` (current state, alerts, last 50 changes),
`GET /api/monitor/history?minutes=60&points=360` (columns, 24 h at most).

**SNMP** (7/11, read-only, v1 and v2c) for fleets watched by Zabbix, Nagios or LibreNMS, off by
default. In `station.toml`:

```toml
[snmp]
listen = "0.0.0.0:1161"                 # 161: reserved port, needs CAP_NET_BIND_SERVICE
community_file = "secrets/snmp-community"   # the community, mode 0600, never in station.toml
```

- Objects: MIB-2 `system` group (description, name, uptime; never a position); under `root_oid`
  (default `1.3.6.1.4.1.8072.9999.9999.1`, the Net-SNMP playpen, to be replaced by an IANA
  enterprise number, free of charge):
  - `.1.n.0`: version, number of alerts, worst level (0 normal, 1 warning, 2 critical), CPU,
    temperature (tenths of °C), memory, disk (%), uptime (s), clock synchronised (1 yes, 2 no),
    number of pipelines;
  - `.2.1.c.i`: one row per pipeline (name, input, rate, satellites, age of the last frame,
    latency, outputs in service, outputs, receiver temperature and antenna);
  - `.3.1.c.i`: one row per alert (key, level, message, start in Unix seconds).
- Example: `snmpwalk -v2c -c "$(cat secrets/snmp-community)" station:1161 1.3.6.1.4.1.8072.9999.9999.1`.
- No write access; a request with the wrong community gets no answer; at most 50 requests per
  second (`max_rate`); the SNMP v2c community travels in clear text: local network or tunnel only.
  An earlier station version rejects a `station.toml` that contains `[snmp]`.

### Station diagnostics (built-in checks, no outside service)

The **Diagnostics** tab (formerly Agents; "Station diagnostics") shows six automatic checks (the built-in “agents”)
working on the station itself, every 30 s, with no network, no external model and no cost:

- **Signal**: satellites per constellation and C/N0 per band. It **learns the sky** of your
  antenna per 15-min slot of the sidereal day (the GPS constellation comes back to the same place
  every 23 h 56 min 4 s) and compares the present with the same sky on previous days; a slot is
  judged after 3 days of learning (kept in `agents.json`, it survives restarts). Before that it
  only catches sudden breaks (last 10 minutes against the 2 hours before). It tells apart a drop
  on all bands (antenna, cable, water, snow), on a single band (interference, preamp), a missing
  constellation and a poorer sky (obstruction, mask).
- **Streams**: receiver unreachable, connected but silent, dropping out (6 reconnections an hour),
  rising latency; caster refusing credentials, mountpoint unknown or already fed, caster
  unreachable, name not found (DNS); local outputs in error.
- **Hardware**: temperature with a **forecast** (30-min regression: "80 °C in 25 min"),
  under-voltage, throttling, forecast **disk-full date**, steadily growing station memory (leak),
  saturated CPU, clock.
- **Position**: offset of the receiver's fixed position, change of that position, hub position
  check verdict.
- **Recordings**: RINEX/RTCM writing stopped, failing uploads.
- **Coordinator**: matches the findings into **diagnoses** — most likely cause, confidence,
  evidence and recommended actions. Examples: under-voltage with receiver drop-outs gives
  "Insufficient power supply" (confidence 0.9), not "faulty receiver"; all casters unreachable
  with the hub unreachable too gives "Internet access down"; a C/N0 drop on every chain of one
  antenna group blames the shared antenna, on a single chain the cable after the splitter.

**Together with the hub** (only if **telemetry** is enabled: it is **off by default**, even after
pairing; Settings › Station › Hub › Options): the station returns its diagnoses to the hub in the telemetry (class,
family, level, confidence; no text, address or coordinate) and reads the network context. A
diagnosis seen at the same time on other bases is marked **shared by several bases**
(information level, "nothing to do on this station"); otherwise **specific to this station**. An
older hub that does not announce this feature (`status.features`) receives nothing new.

The agents **advise**: nothing is done in their place. A diagnosis is raised after one minute and
resolved after a minute and a half without it; raises and resolutions go out through the sent
alerts. API: `GET /api/agents`.

### Detailed diagnostics: receiver, network, computer, logs (11/11)

Below the agents' diagnoses, the **Diagnostics** tab holds a **detailed check-up** in four panes,
refreshed every 30 s on the station itself. Each line gives its severity (icon and label: good,
information, attention, critical, not measurable), **since when**, the **likely cause** and **what
to check**. When an agent already made the same finding for the same chain, it is taken into the
line, not redone.

- **Receiver**, chain by chain: data received (silent port; bytes but no readable frame, i.e. a
  wrong port speed); intact frames (corrupt frames and unreadable bytes over 5 min); RTCM messages
  (MSM observations, 1005/1006 position, ephemerides per constellation); constellations and
  satellites (constellation lost within the hour, satellites halved); signal strength (median L1
  C/N0 above 15°: attention below 35 dB-Hz, critical below 28); antenna when the receiver reports it
  (short, open, no current); restarts and interruptions; USB link (USB port, device, disconnects
  seen by the kernel, port reopenings); time jumps.
- **Network**: interfaces and addresses, gateway, name resolution, Internet access, each caster (a
  TCP connection opened and closed at once, **no credentials sent**, once a minute, with its
  latency), NTRIP output reconnections and upload rate, clock (NTP).
- **Computer**: power supply (firmware `get_throttled`, `rpi_volt` sensor, kernel “Undervoltage
  detected” lines; otherwise “not measurable on this system”), temperature, memory, disk space,
  **disk health** (ext4, I/O and SD card errors, file system remounted read-only), **disks**: USB
  disk seen on the bus but with no disk created (USB-SATA bridge badly handled by UAS: try
  `usb-storage.quirks=VID:PID:u`), disk detected but not mounted, and **SSD mounted but not used by
  the Station** with the reasons (read-only for the service, which only writes to
  its configuration folder and its data folder; folder owned by another account; relative
  recording folder, hence under the configuration folder) and a pointer to **System › Disks**;
  USB devices (over-current, enumeration errors, UAS), kernel log summary, boots and **abrupt
  shutdowns**.
- **Logs**, as in RTKBase: the **station** log (since its start), the **service** journal
  (`journalctl -u rtkc-station`, across restarts) and the **kernel** (relevant lines only, or
  all); level and text filters, 100 to 5,000 lines, live follow, download.

**Download the diagnostic report**: a text file for support with versions, machine, every check-up
line, USB devices and disks, agents' diagnoses, alerts, the configuration **without secrets or
coordinates**, and the latest logs.

**Security**: only fixed commands run (`journalctl`, `dmesg`), with no argument from the page;
passwords, tokens, credentials in addresses and action codes are masked (“•••”) everywhere. Reads
follow the access rules of the other pages. The service reads the system journal through the
**systemd-journal** group (set by `install.sh` since 11/11); on an older install the page says so:
rerun `install.sh`, or `sudo usermod -aG systemd-journal <Station account>` (the service's `User=` account) and add `systemd-journal` to the
service's `SupplementaryGroups=`. API: `GET /api/diagnostics`,
`GET /api/diagnostics/logs?source=station|service|kernel&level=&q=&n=&all=1`,
`GET /api/diagnostics/logs.txt`, `GET /api/diagnostics/report.txt`.

### Streams tab: charts and quality (6/11)

**Receiver comparison** (10 Nov): as soon as the station has several receivers, the Streams tab
opens with a side-by-side block — stream and output state, satellites per constellation, mean C/N0,
cycle slips, latency, availability, position and position offset — with bars grouped by
constellation and three overlaid curves (satellites, C/N0, latency). One colour per receiver, values
on hover. In **Quality**, availability is also drawn as time bands (outages in red); in **Position
check**, the offset is drawn as a target seen from above (circles at 1.5 and 3 cm). **Settings ›
Configuration**, "SSR base mode" (visible from two plugged-in receivers on), says plainly what the SSR base is for, where you stand (four items ticked or not) and
what is missing.

The **Streams** tab shows, chain by chain:

- a 24 h **quality** table (or since start): availability, outages over 30 s, median and 95 %
  latency, mean satellites and C/N0, and the **signal quality** of the last 15-minute window:
  code multipath per band, cycle slips per 1,000 observations, completeness, IGS verdict;
- charts over 1 h, 6 h or 24 h: RTCM messages per second and per type, satellites per
  constellation, mean C/N0 per band, data rate from the receiver, latency (hover for values);
- C/N0 of each signal versus elevation, and the **sky view** (polar map, north up, one dot per
  satellite, pale when its signal is weak): an empty sector shows an obstruction;
- inputs (backups included), outputs and messages.

The page is the same for every Station.

### Several receivers: models, backup, completion (6/11)

**Configured but unplugged receiver** (11 Nov): it no longer takes a tab or a column. The Status
tab sums it up in one line ("1 configured receiver is not plugged in: um980 (since …)") with a link
to Diagnostics and **Remove chain** (signed in; the station restarts). It is kept out of the
receiver comparison, the satellite totals and the stream availability, unless **show unplugged
receivers** is ticked (choice kept in the browser). It is picked up again as soon as it is
plugged back in.

**Settings › Configuration › Multi-receiver models** offers the essentials. This sub-tab only
appears with at least two receivers already in service and plugged in (a receiver only recognised
on a port does not count).

1. **Experimental SSR base**: A (UM982) for Centipède in ADVNULLANTENNA, B (mosaic-X5) for the
   hub, SSR and daily RINEX. Centipède comes first: during maintenance of A, B serves Centipède.
   Ginan, on the hub server, computes the regional SSR from B's stream. **Check for Ginan** checks
   that stream and changes nothing: an output to the hub, no message-type filter, and the real
   antenna declared and presented in 1033.
2. **A single receiver**: one to three casters.
3. **Real-time correction**: B, on the same antenna, completes the constellations A does not
   output and takes over if A goes silent. All of A's casters get this stream.

A Station takes up to four receivers, with the **reference site** model. The role of each receiver
is chosen by hand; nothing is assigned automatically. Each chain has its own buttons:

- **Backup**: another chain's receiver takes over. On another antenna, the position sent follows the
  active receiver.
- **Complete constellations**: needs the same antenna group.
- **Move** an output to another receiver.

An **experimental mountpoint** reads the same receiver, to try completion without touching the usual
casters.

### Antenna and hub link from the page (6/11)

- **Antenna** (button of each chain): IGS type and radome, serial number, ARP height, antenna
  group, L1 phase centre (north, east, up in mm, from ANTEX). Each caster chooses its
  presentation: real antenna or ADVNULLANTENNA, which requires the phase centre.
- **Link to the hub**: the link is made by **pairing**, from a single place, **Settings › Station
  › Hub** (see "Linking the station to the hub" below): enter the hub address, the station shows a code, the hub
  operator accepts the request after checking that the code is the same on both sides; the station
  then saves the link and restarts. There is no token or certificate authority to copy by hand in
  the page any more. A station already linked with a token written in `station.toml` (`[[hub]]`)
  stays linked: the page shows its state, its options (telemetry, receiver updates: “Hub link”
  button) and lets you unlink it.

### Installing an update from the page (6/11)

**System › Updates › Install an update**: **off until the publishing key is written** in
`station.toml` (`[station] update_signing_key = "ed25519:…"`, copied through a trusted channel);
without it, installation is refused. Once the key is written, and signed in: choose the release
program or its `.tar.gz` archive, attach its
**signed manifest** (the release's JSON file) and, if you have it, the published SHA-256
(recommended, not mandatory). The station checks the signature, digest, architecture and edition,
and tries the program (`--version`). It keeps the running version as the previous one and restarts. Without one minute
of healthy running, the launcher goes back to the previous version by itself. With a hub, the
updates planned by the hub go on as before.

**From the command line** (a station without this page, or by preference): every published
archive contains `mettre-a-jour.sh`. On the station:

```
tar xzf <release archive>.tar.gz
cd <extracted folder> && bash mettre-a-jour.sh
```

The script:
- checks the digest when `SHA256SUMS` sits next to the archive;
- detects the edition in service;
- has the new version check the running configuration **before** changing anything;
- keeps a copy of the program, its launcher, the service unit and `station.toml`;
- installs (`install.sh --binary`), checks that the service answers, and prints the rollback
  command: `sudo bash …/retour-arriere.sh`. It restores the previous program, launcher and
  service unit together (they go as a pair) and changes nothing if the previous program rejects
  the current configuration; `--config` then also restores the previous `station.toml`.

### Receiver web interface (6/11)

**System › Receivers › Receiver web interface** opens (signed in) a station relay (port 8091) to the
receiver's configuration page. Over USB, the mosaic-X5 is at 192.168.3.1; on the network, it is
at its own address. The relay only serves the address that asked for it and closes after 30 min. What is changed in
that page applies directly to the receiver.

### Antenna position check by the station (6/11)

Like Leica's Site Monitor or Trimble Pivot's rapid motion engine, without a hub. A reference is
needed first: a neighbouring base received over NTRIP (**System › Receivers › Add a neighbouring
base**: a chain without outputs), or a second receiver on another antenna of the site. Then, in
**Settings › (receiver) › Position and antenna**, use the **Position check** button and choose the
reference. The button only appears from two chains on.

Every second, the station computes the fixed RTK baseline and compares it with the declared
position. Two alerts go through monitoring and notifications:

- **sudden movement**: more than 3 cm at once, confirmed over 3 s (knock, loose mount). Critical alert;
- **lasting offset**: the median of the last 10 minutes is more than 1.5 cm off horizontally or
  2.5 cm vertically (antenna moved, wrong coordinate). Warning. Judged only once the fixed solutions cover at least 90 s; before
  that, the state stays "converging".

The **Streams** tab shows the state, the fixed rate, the median offset (east, north, up) and the
last solution. The chain's declared position is required.

### Seeing everything exchanged with the hub

In the hub section, the **Exchanges with the hub** panel lists every request and response between
the station and RTKC Hub: time to the millisecond, method and resource, HTTP status and error
code, duration, bytes sent and received, and the full body (up to 4 kB, truncated beyond) on
click. Reads (status, generations, position check, advice, metadata, updates), events, telemetry,
reports, declarations and downloads all appear; the token never does. 400 exchanges kept in
memory; **Export as JSON** (`GET /api/hub/exchanges?n=400`).

### Applying the correction suggested by the hub

When the hub judges that the antenna has moved, or has adopted a reference other than the declared
coordinate (PPP adoption, network correction), the station page shows the suggested offset (east,
north, up) and an **Apply the correction** button. You must be signed in (station password) and
confirm. The station then declares
the change to the hub (the token must carry the `reference:declare` scope), adds the offset to the
coordinate in `station.toml` (a copy is kept as `station.toml.avant-correction-<date>`), records
the operation in `corrections.jsonl` and restarts for a few seconds. The hub takes the new 1005 as
its reference and raises no "moved" alert. The applied offset is always the one the hub suggests
at that moment: the station refuses a different offset, one above 5 m, or a check older than ten
minutes. A chain whose coordinate comes from the receiver (no declared `ecef`/`llh`) must be
corrected in the receiver. Details: `docs/contrat-api/09-controle-position.md`.

### Base position: declared, origin, what the hub says (11 Nov)

**Where to see it.** Status tab, "2 · Position" card: **See the position and what the hub says**.
It shows the declared position (latitude, longitude, ellipsoidal height and ECEF Cartesian
coordinates — only once signed in), its **reference frame** (RGF93, ETRS89, WGS84…), its
**origin** ("calcul IGN du 02/11/2025, Bernese 5.2, exactitude H ±17,6 mm"), the antenna and the
**convention** (ARP, or mean phase centre for Centipède's ADVNULLANTENNA convention). When the
Station is linked to the hub: the offset the hub measures (PPP, neighbour network, RTK baselines)
in east/north/up millimetres, and the position it gives. The **autonomous check** ("to the metre")
is explained: the station computes its own position from code measurements, uncorrected; it
catches a gross error (typing, frame), it is not a precise measurement.

**Entering the position from a computation report** (Settings, receiver **Position** button, and
the setup wizard, "I know the position"). Simplest: copy the whole text of the "Rapport de calcul en
ligne" e-mail from rgpadmin@ign.fr (IGN "Calcul GNSS en ligne" service), paste it, then **Read the
report**: the Station takes the RGF93 position (X, Y, Z and latitude, longitude, HELL), the
computation date, the epoch, the accuracy (E_N, E_E, E_H), the antenna and ARP height used; it
shows what it understood and waits for **Use this position**. Other readers: OPUS (NGS, ITRF
coordinates kept), RTKLIB / rtkpost `.pos` file (mean of fixed solutions); for CSRS-PPP, AUSPOS
or another service, a fallback finds X/Y/Z or latitude/longitude/height in the text and asks to
confirm the frame and epoch. The Station does not convert between frames: a frame other than
RGF93 / ETRS89 is flagged. **Antenna convention**: a computation made with an unknown antenna
("ADVNULLANTENNA NONE", zero phase centres) and zero ARP height gives a mean phase centre: the
Station says so and adds no offset. With a calibrated antenna and an ARP height, the position is
that of the ground mark: the Station derives the ARP by adding the height. Manual entry is possible
(latitude, longitude, height or X, Y, Z; frame; origin). Linked to the hub: **Take the position
computed by the hub**. Frame and origin are kept in `station.toml` (`[pipeline.station] frame`,
`origin`, optional).

### Machine too small (11 Nov)

The Station says it by itself, with a **gently pulsing banner** at the top of the Status tab (colour
and icon only when the system asks for fewer animations), when the machine is too small for what
it is asked to do, and writes it in **Diagnostics › Computer** ("Machine capacity", with the
recommendation). Thresholds: **simple station** (one receiver, NTRIP + RINEX): **512 MB** of memory
at least, **256 MB** tolerated with a warning; **several receivers or SSR base mode**: **2 GB** at
least — below that, banner, and the SSR base mode "Set up" button disabled with the explanation
(Orange Pi Zero 3 or Raspberry Pi 4 recommended). Real measurements too: free memory under 10 %
(critical under 5 %), processor load above 1.5 per core, epoch delay above 2 s, frames lost by an
output. Nothing already running is cut.

### Tabs and sub-tabs (11 Nov)

Six tabs, in this order — **Status · Settings · Recordings · Streams · Diagnostics ·
System**. The Hub tab is gone: the hub link ("Link the station to the hub", tracked receivers,
unlink), the suggested correction and the hub's advice are in **Settings › Station**; receiver
maintenance and its web page in **System › Receivers**; the machine charts in **System › Machine**
(Diagnostics keeps the findings). A page hardly exceeds one and a half screens: beyond that,
**sub-tabs** (same look as the Status receivers, left/right arrows, address in the bar:
`#flux/qualite`).

- **Settings**: one sub-tab per plugged-in receiver (the one chosen on Status is preselected) with
  **Outputs** (compact list: name, destination, state; Edit, Move, Suspend, Remove in the row's
  "⋯" menu; a single **Add an output** button: NTRIP caster, recording, local output), **Position
  and antenna** (position, antenna, position check) and **Receiver** (port in clear, full path on
  hover; to suspend or remove it, the menu points to System › Receivers); **Station** (name and
  subtitle, hub, alerts, password); **Configuration**, only with at least two receivers plugged in
  (multi-receiver models, SSR base mode, backup and completion).
- **Streams**: Comparison · Signal quality · Availability · Per receiver (one at a time).
- **Diagnostics**: Summary · Receivers · Network · Computer · Logs (a receiver with no finding stays
  collapsed).
- **System**: Machine · Program · **Receivers** (receiver list, adding, suspending and removing,
  neighbouring bases, USB devices, receiver maintenance and its web page) · Updates · **Backups**
  (configuration copies and history of changes) · Disks and data · Shutdown and restart.

Old addresses lead to the new place: `#hub` → Settings › Station, `#recepteur` → System › Receivers, `#reglages/avance` → Settings › Configuration (or Station),
`#machine` and `#surveillance` → System › Machine, `#journaux` → Diagnostics › Logs. On Status,
"What your base shared" is collapsed.

### Linking the station to the hub: one place, one button (11 Nov)

The link is per receiver (each tracked receiver is a hub base, with its own token), but there is
now **one place only**: **Settings › Station › Hub**. **Link the station to the hub**: hub address,
receivers to track (ticked by default, except an unplugged one), then **Start pairing**. The
Station chains the requests, one per receiver ("3 receivers: 3 codes to confirm in a row"); the
button **breathes** (halo, off with "reduce motion") and states the step: "request sent — waiting
for the administrator's approval", the code to compare, "approved by the administrator" or
"approved automatically". The station restarts for a few seconds after each link and the rest goes
on by itself. At the end: **Linked to the hub** (green, tick, address, time) and a notification.
Refusal: in red, with the hub's reason, and **Retry**. The request carries the approximate position
(to a hundredth of a degree), the receivers and the proposed base name (the caster mountpoint), so
that the hub can approve it; an older hub ignores them. A link cancelled by the hub (token revoked)
shows "link cancelled by the hub". The "tracked receivers" list gives, per receiver, the base, the
state, **Include**, **Link** (options) and **Unlink**. The receiver sub-tabs no longer have a "Link
to the hub" button: a "tracked by the hub" line points here.

### Several casters and presented antenna

Like RTKBase, a chain can feed several casters (no limit), each with its own
message filter and the antenna it should see:

```toml
[pipeline.station]
station_id = 1234
llh = [45.0, 3.0, 400.0]            # ARP
antenna = "TWIVSP6037L NONE"        # real antenna (ANTEX name)
antenna_pco_l1_neu_mm = [N, E, U]   # L1 phase centre − ARP, from the ANTEX file (G01)

[[pipeline.output]]                  # Centipède network
kind = "ntrip"
name = "centipede"
host = "caster.centipede.fr"
mountpoint = "XXXX"
password_file = "secrets/centipede"
antenna = "null"                     # ADVNULLANTENNA, 1005 at the L1 phase centre
drop_types = [1230]                  # optional: filter for this caster only

[[pipeline.output]]                  # RTKC Hub
kind = "ntrip"
name = "hub"
host = "192.0.2.10"
mountpoint = "XXXX"
password_file = "secrets/hub"        # real antenna, 1005 at the ARP
```

- `antenna = "null"`: Centipède convention. The 1033 announces `ADVNULLANTENNA` and the 1005 carries
  the **L1 phase centre** (ARP + L1 offset), 1006 height zero. With a declared position the
  `antenna_pco_l1_neu_mm` offset is mandatory (otherwise the position would be several centimetres
  too low).
- Without `antenna` (default): the real antenna and the ARP, as the hub expects for its computations.
- `keep_types` / `drop_types`: messages kept or removed for this caster only.
- Each caster's state is shown in the "Caster" step of the station page and sent to the hub in the
  telemetry when it is enabled (off by default).

### Network ephemerides (receivers that do not output them)

A u-blox ZED-X20P set to native RTCM 3 output sends no ephemerides (1019, 1020, 1042, 1046…),
which RTKBase used to build from the raw frames (firmware HPG 2.11 offers only 1005, 1006,
MSM4/MSM7, 1230 and 4072 as RTCM output). In **UBX raw output** ("raw output" profile:
`RXM-RAWX` and `RXM-SFRBX`), the station builds these ephemerides itself: nothing to add. For a
receiver left in native RTCM, the hub publishes on its caster an **`EPH`**
stream: the ephemerides of every monitored base, deduplicated per satellite and issue number,
each new one at once and the full set every 30 s. A station pipeline merges them into its output
with an input of role `ephemeris`:

```toml
[[pipeline.input]]
kind = "ntrip"
host = "192.0.2.10"
mountpoint = "EPH"
role = "ephemeris"
```

This input never takes the receiver's place (it counts neither for failover nor as a backup
input): only its ephemerides pass, while the receiver sends observations, and never an ephemeris
the receiver just sent itself. The hub configures the stream in Network › SSR and PPP › SSR sources (`eph_enabled`,
`eph_mountpoint`).

### Receiver profiles (review)

`rtkc-station --config station.toml --print-profile um982` (or `um980`, `x20p`) prints the
commands that would set the receiver up as a base (MSM7, 1 Hz, position of the first chain).
**Nothing is sent to the receiver**: it is a review before any test. The u-blox keys and the Unicore
syntax are still to be confirmed against the manufacturers' manuals.

**u-blox, differential preview**: `--diff-profile ublox_x20p --device /dev/serial/by-id/…` reads every
key of the profile back from the receiver (UBX-CFG-VALGET, RAM layer) and shows current and
wanted values side by side; nothing is written (exit code 3 when keys differ).
`--apply-profile ublox_x20p` shows the same preview before asking for "oui", saves the values in
force to `ubx-config-avant-<date>.json` next to `station.toml`, and sends nothing if the receiver
already conforms. `--restore-profile ubx-config-avant-<date>.json` sends those values back (RAM,
or saved with `--persist`) and reads them back.

### Receiver firmware update (Septentrio, Unicore)

No manufacturer software is needed (RxTools, UPrecise, u-center). Stop the station service first:
these commands refuse a serial port held by another program (`--force` to override).

- **Septentrio firmware**: `--upgrade-firmware mosaic-x5-4.15.0.suf --expect-version 4.15.0`
  follows the manufacturer's documented procedure: `lif, Identification` first (a silent receiver or
  another brand is left alone), `exeResetReceiver, Upgrade, none` → "Ready for SUF download", the
  file sent unchanged, version read back after restart; journal in `firmware.jsonl`.
- **Septentrio firmware 4.15 or later: receiver user.** These firmwares refuse some commands ("Not
  authorized") until a user is logged in. The station sends `login, <user>, <password>` before its
  commands (profile, firmware) when the user is stored in `secrets/septentrio-login` (two lines,
  0600, never shown: screens and logs show `********`). Taking over RTKBase puts it there by
  itself: RTKBase creates this user when setting up the mosaic, with the `login` line of its
  `receiver_cfg/Septentrio_Mosaic-X5_4.15.cfg` file. Otherwise:
  `rtkc-station --septentrio-login <file>` (two lines, or that RTKBase file; `-` for standard
  input). Reading SBF does not need it.
- **Unicore UM980/UM982 firmware**: `--upgrade-firmware UM980_R4.10Build20739.pkg
  --expect-version 20739`. Unicore does not publish its serial bootloader protocol; the station
  reuses the open implementation of Decipede (BSD-3): `VERSIONA` (a package for another product is
  refused before anything is sent), `RESET` then "T@" during boot up to the bootloader menu,
  XMODEM-1K packets acknowledged one by one, "backup succeed", exit, build number read back. To be
  confirmed on a bench UM980 before real use (Decipede drives the reset line; the station sends
  `RESET`).
- u-blox: closed firmware.
- Exit codes: 6 nothing sent, 7 sent but version not confirmed. A firmware update may clear the
  receiver's non-volatile configuration: send the profile again afterwards. Never cut the power
  during the operation. `--tcp host:port` replaces the serial port (network receivers, and the test
  doubles `--simulate-septentrio`, `--simulate-unicore`, `--simulate-ublox`).
- **Ordered by the hub** (contract 18): the operator uploads the file to the hub and orders an
  update for a base within a window. The station only runs it if its owner allowed it
  (`receiver_updates = true` in `[hub]`; `receiver_target` defaults to the chain's serial input),
  the hub's publishing key is pinned in `[hub]` (`update_signing_key = "ed25519:…"`, copied from
  Bases › Receivers, never read from the hub) and its token carries the `receiver:update` scope.
  Without the pinned key the station reads the order but never starts it: after 30 min the hub
  marks it "no follow-up" and raises the `receiver:update-stalled:<base>` warning. Within the window it checks the hub's
  signature and the file, stops (exit code 77), updates the receiver on the next start before
  opening its port, then restarts and reports to the hub. An interruption during the operation is
  reported as failed, never replayed by itself.

```toml
[hub]
# …
receiver_updates = true                 # off by default
update_signing_key = "ed25519:…"        # required: the hub's publishing key, copied from
                                        # Bases › Receivers (never read from the hub)
# receiver_target = "/dev/serial/by-id/…"  # default: the chain's serial input
```

### Connection to the hub

`[hub]` section (one receiver) or `[[hub]]` (one per receiver, each with `pipeline` and its own
`st1.…` token):

```toml
[[hub]]
url = "https://192.0.2.10:8443"
ca_file = "hub-ca.pem"
token_file = "secrets/hub-base"
pipeline = "base"
```

If the chain declares a real antenna, the station **declares it to the hub** (document 12: type,
radome, ARP height, receiver; token scope `metadata:write`, otherwise the state shows "refused"): the
hub then corrects PPP and baselines even when the stream carries ADVNULLANTENNA, and passes the
receiver model to the VBS. Can be disabled with `metadata = false`.

The station reads the state of its base as seen by the hub, the position check, the stream advice,
the events (cursor kept in `hub-events.json`, or `hub-events-<pipeline>.json`), and sends its
error reports (through the first connection). The token is created by the hub operator (base
detail page › station tokens) and the hub's CA is retrieved with `GET /api/v1/station-ca`.

When a hub advice proposes a setting the station can make itself (remove 1004/1012 from the output
to the hub, send the "aligned" 1230 for a receiver that aligns its GLONASS observations), an
**Apply** button appears under the advice. You must be signed in (station password): the
station re-reads the advice from the hub,
rewrites `station.toml` (copy `station.toml.avant-conseil-<date>`), records it in `advice.jsonl`
and restarts for a few seconds. Document 10.

### Station updates from the hub (OTA)

The hub publishes RTKC Station releases (back office › Bases › Mises à jour: binary, notes,
Ed25519 signature) and deploys them through **plans**: the targeted stations are split into batches,
each with a start time (a "canary" first, then a share to choose, 25 % by default, then the rest), a window, a per-station
random offset and a failure threshold that pauses the plan. Nothing is installed without a plan.
**On the station side it is off by default**: pairing writes `update = false`; the page then says
the owner has not allowed it and offers the **Allow the hub to update this Station** button
(Settings › Station › Hub). Once allowed, the station reads the plan, waits for its window and preconditions (chain up for
`update_min_uptime_s`, 5 min by default), downloads, verifies size, SHA-256 and signature with the
hub's key, which must be written in `[hub] update_signing_key = "ed25519:…"` (pairing writes it;
it is never taken from `/meta`; without it, updates stay off),
switches to the new version (`bin/current`, the previous one stays in `bin/previous`), reports and
restarts; if the new version does not confirm (chain restarted and hub reached) within 5 min, the
systemd launcher (`station-launcher.sh`) falls back to the previous version and the station reports
"rolled_back". `update = false` under `[hub]` turns them off again. The token needs `status:read` and
`telemetry:write`. Docker containers work the same way (the launcher is the image entrypoint,
versions go to the `data/` volume); publish `-gnu` binaries for them (`aarch64-gnu` on a Raspberry
Pi) and `-musl` ones for `install.sh` installs. A new image or a re-run of `install.sh` always takes
precedence over a version pushed by the hub.

**These routes only answer through the hub's WireGuard tunnel** (or loopback): a station outside the
tunnel keeps its reads and events, its update state shows "unavailable", and it receives neither
plan nor binary.

Receiver firmware: back office › Bases › Récepteurs (file uploads, orders), and in a base sheet, the
"Récepteur" section with sub-tabs État (1033, declared hardware, telemetry), Configuration (hub
findings; the configuration is written from the Station) and Firmware (this base's orders). See
above and `docs/contrat-api/18-firmware-recepteurs.md`.

### Automatic encrypted backup

The station can back up `station.toml` (and its pre-correction copies), `secrets/`, its logs
(`corrections.jsonl`, `firmware.jsonl`…), the hub cursors and the receiver configuration backups
in an archive **encrypted with age** to the owner's public key: the station never holds the key
that decrypts, so a lost archive or a compromised remote store reveals no token or password.
Binaries, firmware files and RTCM recordings are not included.

```toml
[backup]
dir = "/media/usb/rtkc-station"          # local copy (USB stick, second disk)
remote = "mynas:rtkc/my-station"         # rclone remote (optional)
recipients = ["age1…"]                   # owner's public key(s)
every_h = 24                             # interval (hours)
keep = 14                                # archives kept on each side
```

- Create the key pair on the owner's computer (`age-keygen -o key.txt`), or with
  `rtkc-station --backup-keygen key.txt` — the private key must not stay on the
  station.
- The remote store goes through rclone (`sudo apt install rclone`, then `sudo rclone config`): its
  credentials stay in rclone's configuration; `remote` only accepts "name:path".
- First backup five minutes after start-up, then every `every_h` hours; immediate run:
  `--backup-now`. The status (last backup, destinations, error) shows at the bottom of the station
  Status tab; log `backups.jsonl`.
- Reading: `--list-backup <archive> --identity key.txt`; verified restore (SHA-256 of every file)
  into a new folder: `--restore-backup <archive> --identity key.txt --to <folder>` — nothing is
  replaced, copy back by hand with the station stopped. Without the station:
  `age -d -i key.txt <archive> | tar xz`.

### Theme and language

Buttons at the top right of the station pages: theme (automatic, light, dark) and language
(FR / EN).

---

<a id="station-api"></a>
## 15. Station API (documents 1 to 15)

Base URL: `https://<hub>:8443/api/v1/station/…`, token `Authorization: Bearer st1.<id>.<secret>`
(scoped, per base), HTTPS verified with the hub's CA. JSON errors
`{error, code, retryable, retry_after_s, request_id}`.

| No. | Subject | Endpoints |
| --- | --- | --- |
| 1 | version | `GET /api/v1/meta`, `Api-Version` header |
| 2 | authentication | `st1` tokens, scopes, rotation, revocation |
| 3 | health and freshness | `GET /station/status` |
| 4 | identities and generations | `hub_instance_id`, `source_generation`, `reference_generation` |
| 5 | JSON errors | all routes |
| 6 | idempotency | `Idempotency-Key`, `If-Match`, `GET /station/operations/{clé}` |
| 7 | reconnection | minimum intervals and validity periods |
| 8 | telemetry | `POST /station/telemetry` (optional) |
| 9 | position check | `GET /station/position-check`, history; declaration `POST /station/reference-change` (the next 1005 becomes the reference); never applied by the hub |
| 10 | stream advice | `GET /station/stream-advice` |
| 11 | events | `GET /station/events` (long polling, cursor) |
| 12 | metadata | `GET/PUT /station/metadata` (IGS antenna, radome, ARP, receiver) |
| 13 | transport | HTTPS 8443, hub's own CA |
| 14 | inbound notification | not implemented (long polling is sufficient) |
| 15 | error reports | `POST /api/v1/reports`; **Reports** view |

Details: `docs/contrat-api/` and `openapi-station-v1.yaml`.

---

<a id="rover-api"></a>
## 16. Rover and developer API

**The rover is not in this release.** The RTK Community Rover (`/rover` web app, Android app,
program for computers and drones) is in development, not tested on a phone. The `/rover` page is
off by default: it answers "404" until it is turned on in Vigie. What follows describes what the
repository contains, not a shipped feature.

**Rovers (R1 to R12)**: `/api/v1/rover/…`; anonymous access, device (`rv1.…` with dedicated NTRIP
credentials) or application (`ra1.…`). Public map of the bases (R3), **recommended base** for a
point (R4), WebSocket gateway for corrections (R5), "my session as seen by the hub" (R6), events
(R7), base RINEX for post-processing (R9, **off by default**: it needs the recording of
base measurements, [below](#base-recording)), personal data (R10), quotas (R11).
Details: `docs/contrat-api-rover/`.

**Rover web app** (`/rover`, installable on the home screen): choice of base (recommended,
`NEAR`, virtual base or a named base), corrections through the WebSocket gateway, and receiver link
as in GNSS Master:

- **USB** through an OTG cable on Android (Chrome, Edge): u-blox F9P native USB and CDC adapters
  (CH343, CH9102), Silicon Labs CP210x, WCH CH340/CH341, FTDI; Prolific PL2303 adapters are not
  supported. On a computer, the system serial port.
- **Classic Bluetooth** (SPP serial profile: HC-05, HC-06, ESP32), paired first in the phone
  settings.
- **Bluetooth Low Energy**: Nordic UART, HM-10, Microchip and u-blox SPS serial profiles.

Instrument height (ground point), averaged point survey from 1 epoch to 3 minutes ("fixed only" by
default), CSV and GeoJSON export, automatic link recovery, "Reconnect all", "Stop all", screen kept
on. Browsers allow these links only on an **HTTPS** page: public address of the hub with a trusted
certificate (R12). For a test on the local network: `chrome://flags`, "Insecure origins treated as
secure", hub address. Android mock location (the only way into SW Maps), NMEA output over TCP to QField and NTRIP
server: Android app (`android/README.md`).

**Back-office**: `/api/v1/…` with a session token (`POST /auth/login`). Full list:
`docs/api.md`. Main additions of 2/11: `/monitoring`, `/bases/{mp}/surveys`,
`/surveys/{id}/adopt`, `/antex/antennas`, `/search`, `/agents`, `/agent/brief`,
`/agent/proposals`, `/ssr/sourcetable`.

**Developers** (drones, applications): scoped application tokens, per-device NTRIP
credentials, recommended base for a mission, events, RINEX for PPK. Guide:
`docs/api-developpeurs/en/getting-started.md`.

<a id="base-recording"></a>
**Recording of base measurements**, **off by default**. It is used for post-processing by rovers
(survey, drone flight), to compute the position of bases without RTKC Station (a Station computes its own),
and to check a base after an incident. An administrator turns it on in Vigie, System › Data, and chooses how many days are kept; the page shows the space used by each base. Allow
about 145 MB per base per day, roughly half once finished hours are compressed. No service needs a
restart: a change is applied within about 30 seconds.

- Lowering the number of days erases the extra days. Stopping erases nothing at once: kept days go on
  their date. “Erase” and “Erase all” remove them immediately, for good, along with the RINEX and
  results already prepared for rovers.
- A single base can be stopped on its page (Access and rights, “RINEX data”): nothing more is written for
  it, and its measurements are no longer handed out to anyone. Only an administrator can change it. A
  base that is only closed to the rovers' RINEX is still recorded and readable in Vigie.
- An absolute survey remains possible while recording is stopped: it keeps its own measurements, about
  150 MB for 24 h. They count in the space used and do not go by themselves: “Erase” removes those of
  finished surveys (the result stays, without a new computation) and keeps the survey in progress.
- The hub keeps a free reserve on the disk: 10%, between 5 and 20 GB. When it is reached, recording and
  absolute surveys are suspended, then resume by themselves when space is available again; nothing is erased
  and broadcasting continues. The page shows the free space, the size per day and the days left, and warns
  before you turn recording on if there will not be enough space. An alert is sent 14 days then 3 days before
  recording stops, and a critical alert when it stops.
- If your recordings are on a separate disk and it is missing, nothing is written on the system disk.
- The Vigie Index leads to both places with the word “rinex”.

**PPK (post-processed kinematic)**, **off by default** like RINEX (it needs
the recording of base measurements, above; without it the hub answers `503 rinex_unavailable`): the application uploads the rover's raw log
(`POST /api/v1/rover/ppk?mountpoint=…`, device token); the hub pairs it with the base's archived
observations and returns epoch-by-epoch positions (CSV: position, fixed/float, σ, satellites)
with a summary and the reference coordinate used. Same computation from two files:
`gnss-ppp ppk --base … --rover …`. An RTCM log does not carry its date: `&near=YYYY-MM-DD` gives it;
otherwise the hub reads it from the log's ephemerides, or assumes the most recent past week, and the
summary says which date was used. If the measurements do not match that date, no position is
returned. None is returned either if nothing can confirm it: neither the log's ephemerides nor enough
satellites. Each position is also checked against the measured distances: it is withdrawn, and counted in
the summary (`withdrawn`), if a faulty satellite has corrupted it or if there are too few satellites to
check it (four are not enough). A position that these distances do not confirm to within 10 m is never
labelled "fixed": it is returned as "float", with a wider σ, and counted too (`downgraded`). With few
satellites (five to eight), even a good log can lose a large share of its positions or of its "fixed"
status. This check has limits. In our simulations, with no guarantee, a single faulty satellite can still
make a "fixed" position wrong by ten to twenty-five metres, and a "float" position by about 700 m. With two
faulty satellites and few satellites in view, a "fixed" position can be wrong by several hundred metres,
and a "float" position by several kilometres. With only five GPS satellites, almost no position is labelled
"fixed". The log is kept 24 h with the result, never in the database.

**Drones (MAVLink)**: the rover for computers as a companion computer or at the ground station, with
`[receiver] kind = "mavlink"` (telemetry serial port, or TCP to mavlink-router / MAVProxy): the
caster's corrections go to the autopilot (ArduPilot, PX4) as `GPS_RTCM_DATA` (180-byte fragments)
and its `GPS_RAW_INT` position stands in for NMEA (GGA to the caster for NEAR and virtual bases,
NMEA outputs, local API, hub events). The program never sends a flight command: a heartbeat and a
message-rate request, nothing else. Example in `espace-rover/rover/rover.example.toml`. Tests against a
real autopilot (or ArduPilot SITL) have not been done; meanwhile an in-memory fake autopilot checks
the exchange in the core's tests.

---

<a id="operations"></a>
## 17. Operations: backups, logs, ANTEX, tests

```bash
cd ~/rtkc-hub
docker compose ps                           # service status
docker compose logs -f backoffice ppp       # logs
curl -s localhost/health                    # "status":"ok", "db":true, "caster":true, "poller":true, and the version
./deploy/restore.sh backups/<file>.sql.gz
```

- **Backups**: every day at 02:30 in `backups/` (14 days), and before each update. A nightly copy
  that fails, or is missing for more than 26 h, raises a critical alert. To make one right away:
  `docker compose exec backup sh /usr/local/bin/hub-backup maintenant`.
  Copy `backups/`, `.env` and `.env.ssr` (if present) off the Pi.
- **PostgreSQL 19** (since 28/11/2026): an installation that ran PostgreSQL 17 is moved once, by
  hand, to PostgreSQL 19 with `./deploy/postgres/monter-postgresql.sh`, with a rollback option
  (`docs/exploitation/montee-postgresql.md`, in French).
- **ANTEX**: `data/antex/igs20.atx` (downloaded at installation and at each update); place
  individual calibrations as `*.atx` files in the same folder (root permissions: `sudo cp`), then
  `docker compose restart ppp backoffice`.
- **Surveys**: `data/surveys/` (≈ 150 MB per 24 h survey, IGS products). The measurements of finished
  surveys can be erased in Vigie, System › Data.
- **Tests**: `./scripts/e2e.sh` (end to end, 90+ checks), `./scripts/station-essai.sh` (station).

---

<a id="troubleshooting"></a>
## 18. Troubleshooting

| Symptom | Likely cause | What to do |
| --- | --- | --- |
| `Permission denied` in `data/antex` | folder created by Docker (root) | `sudo curl …` or `sudo cp …` |
| `db` keeps restarting: "Base refusée : les données ont été créées par PostgreSQL 17" | database created by the previous version, nothing is lost | `./deploy/postgres/monter-postgresql.sh` (`docs/exploitation/montee-postgresql.md`) |
| `no configuration file provided` | command run outside the hub folder | `cd ~/rtkc-hub` |
| 401 between back-office and caster after changing `MAPI_PASSWORD` | stale `source.auth` | `docker compose restart caster` |
| A base has no sky plot in Base signal | base not monitored; or neither ephemerides nor position | **Monitor** button; check the 1005 |
| All bases appear to have moved by about 1 m | wrong reference frame | correct the frame of each base (detail page, **Settings**); `REF_FRAME` only applies to new positions |
| An SSR source stays "reserved account" | account listed in `SSR_RESERVED_ACCOUNTS` | use a dedicated hub account |
| Another machine's campaign gets disconnected | same NTRIP account used twice | one account per machine |
| Survey "waiting for IGS products" | products not yet published or server unreachable | wait; or upload manually to `data/surveys/products/manuel/` |
| The list of SSR streams does not appear | caster unreachable or TLS not ticked | check host, port, TLS |

---

<a id="glossary"></a>
## 19. Glossary

- **ARP**: antenna reference point (at the bottom of the antenna mount).
- **ANTEX**: format for antenna calibrations (phase centre, variations).
- **ADVNULLANTENNA**: "null" antenna name: no antenna correction applied.
- **ETRF2000 / RGF93 v2b**: European plate-fixed reference frame; RGF93 v2b = ETRF2000 at epoch 2019.0.
- **ITRF2020 / IGS20**: global reference frame of the orbits and PPP solutions.
- **NTRIP**: protocol for streaming GNSS corrections over the internet.
- **NEAR**: mountpoint that serves the base closest to the rover.
- **PPP / PPP-AR**: precise point positioning (with ambiguity resolution).
- **RTK**: real-time kinematic positioning relative to a base.
- **SSR**: satellite orbit, clock and bias corrections (state space representation).
- **VBS**: virtual station computed for the rover's position.
- **1005 / 1006 / 1033**: RTCM messages for the base position, the antenna height, and the
  receiver and antenna description.

### Local update binary check

The `--version` response is limited to 1,024 bytes and 15 seconds. Oversized output,
invalid UTF-8 or an unsuccessful exit rejects the update. Standard error is not
buffered in memory. This check does not replace a signature.

Update archives are limited to 128 MiB compressed and 257 MiB decompressed
(headers included). Ambiguous binaries, non-regular members and
invalid gzip CRCs are rejected before trying the binary.

### Autonomous Station positioning

The Station computes its own GPS/Galileo code position: ionosphere-free combinations,
per-system clocks, Earth rotation, troposphere and a 10-degree elevation mask. It
rejects insufficient observations and rank-deficient geometry. Code biases and
real-observation performance remain under evaluation.

The autonomous monitoring window keeps at most 120 East/North/Up offsets over one
hour, with one attempt every 30 seconds. A median is hidden after 60 seconds without
a solution. A backward clock jump clears the window.

The Station only uses observations at most 5 seconds old and rejects repeated epochs.
The E/N/H median is shown in status and Streams.
The agent emits position.autonomous_offset after 60 solutions above 5 m horizontal
or 10 m vertical. Input switching clears history and decoder fragments. The diagnostic
does not change settings.

### Local Station–caster–rover bench

`scripts/station-caster-rover-local.py` runs the supplied Station and C caster,
a synthetic receiver and the pack's Python Rover client. It verifies bytes, frame
counts and CRCs for v1 and v2, three-byte fragmented writes, caster restart and
rejected authentication (retry deadline above 590 s, unchanged for 2 s).
All listeners use 127.0.0.1, credentials are synthetic and created processes are
reaped. Frames exercise transport, not GNSS positioning. The block is included
in e2e.sh; the full E2E campaign has not yet been run.


### Mosaic profile: documentation check

The Septentrio mosaic-X5 v4.14.10 reference guide (23 September 2024)
confirms `setDataInOut, USB1, , RTCMv3+SBF` (pages 166–167), followed by
`setSBFOutput, Stream10, USB1, ReceiverStatus, sec10` (pages 199–201).
ReceiverStatus is listed on page 418. Existing commands remain unchanged.
The local USB1 test checks both outputs and the absence of USB2 commands;
it does not qualify installed firmware or physical hardware.
Source: [manufacturer guide](https://www.ardusimple.com/wp-content/uploads/2024/10/mosaic-X5-Firmware-v4.14.10-Reference-Guide.pdf).

A/B version names are restricted to one safe component of at most 128 characters.
An existing temporary file causes refusal instead of being overwritten.
This protection does not yet qualify races on parent directories.

A correction proposal fetched in the future is rejected: after the clock moves
backwards, wait for a new position-check read.

Symbolic links for recording days and files are refused by the archive.
Special files are also refused before download. These checks do not qualify
concurrent directory replacement.

The autonomous check was also tested separately with GPS L1/L2, GPS L1/L5,
Galileo E1/E5a and E1/E5b: three synthetic epochs per pair, with zero code biases.
Single-frequency data are refused. Real inter-signal biases remain unqualified.

Settings, advice, corrections and manual updates share an exclusive mutation
permit. Refusal or cancellation releases it; a successful write keeps further
changes blocked until the scheduled restart.

The Station client limits each Hub JSON response to 4 MiB, including chunked
transfer. Truncated responses and successful HTTP replies with invalid JSON are
reported as errors instead of being accepted as empty successful data.

The Hub event cursor advances only over contiguous events actually received.
An inconsistent page preserves the cursor and requests fresh state reads; it
does not trigger any receiver command.

Resynchronization after retention or restoration also requires valid bounds and
Hub identity; missing or inconsistent fields do not reset the cursor.

The saved event cursor is read with a 1 KiB limit. On Linux, links and special files are rejected without waiting. An invalid cursor starts from zero to allow replay; this does not yet guarantee crash durability.


Cursor progress now waits for saving: an exclusively created private file is synced and renamed, then the directory is synced on Linux. Failure suspends progress and requests state refresh. Local checks do not cover power loss or concurrent replacement of parent directories.


Signed manual updates: pin the release public key in [station] update_signing_key = 'ed25519:…' through an independent trusted channel. Supply the release JSON {manifest, signature} alongside its binary or archive. The manifest uses contract 17 fields and signature (version, edition, arch, size, sha256). An uploaded public key is never trusted. Missing pinned key or invalid signature rejects installation before writing or execution. The optional archive SHA-256 does not replace the signature. Local extension: POST api/update/upload accepts x-update-manifest containing Base64 JSON, at most 8,192 characters; the UI limits manifest files to 6,000 bytes. No Hub changes; the release producer must supply this signed file.


The launcher rejects counters and limits that are nondecimal, negative or longer than nine digits. Limits must be positive. Invalid values stop the launcher with exit code 78 and are never evaluated as command expressions. Other launcher file checks still require review.


At startup, pending.json and installed.sha256 must be regular non-symlink files. Reads are limited to 64 KiB and two seconds; the digest must contain 64 hexadecimal characters. Special, oversized or invalid files stop the launcher with code 78. The digest is replaced by renaming a private temporary file. These checks are not full JSON validation or protection against all parent-directory replacement races.

A position correction now requires an explicit declaration acknowledgement: accepted=true, applied=false, kind=reference_change, matching mountpoint and reference generation, and a positive declaration ID. An incomplete HTTP success does not change the position. The reference generation must be known before sending. This follows the supplied Hub response and does not replace a distributed crash-recovery journal.


Before a correction, the check's observed_at_utc and stale_after_s are verified independently of fetch time. UTC is required; missing, future or expired dates are rejected. Advertised lifetime cannot exceed the local ten-minute limit. This checks declared freshness, not the accuracy of the Hub measurement.

Overall health reports waiting when all chains are suspended or absent. Healthy status indicates local reception on active chains; it does not prove position or remote correction reception. Disabled chains are distinguished from unplugged receivers.

### Confirming a correction after a lost reply

Before declaring a reference change, Station saves a private intent under `correction-intents/`: key, exact body, identities and configuration digest, without a token or absolute coordinate. Lost replies never trigger automatic resending. Confirming the same correction again only queries the Hub operation registry (`operations:read` scope), then applies the offset only when operation identity, generations, instance, unchanged configuration and a fresh position check agree. Maximum age is 23 h 55.

Unknown operations, missing initialized journals, unreadable/corrupted records, context changes or incomplete acknowledgements preserve the position and require reconciliation. Do not delete the journal to force another attempt. After applying a correction, Station requires a newer reference generation before another correction. An HTTP refusal retained as uncertain may need operator review; no automatic purge command is supplied.

PC tests cover a lost response, forced termination of the real Station process, explicit reconfirmation, and no duplicate declaration or repeated offset. The Hub is simulated; Hub crashes, power cuts and external concurrent replacement of configuration directories remain unqualified.

Settings, advice and corrections now share a file lock and a bounded configuration snapshot. Special files, linked configurations and linked restore copies are refused. Backups have unique names and private permissions; files and directory entries are synced before confirmation. Linked secret directories are refused. Multiple secrets and station.toml are not yet one atomic transaction.

Update tracking files are read at startup and by the status page with a 64 KiB limit. Links, special files and non-object JSON are ignored without blocking. This protection does not authenticate tracking data or establish a successful update.

Firmware jobs limit tracking reads to 64 KiB and firmware to 128 MiB. Special files, links and outside paths are refused; cleanup is restricted to the task's own file. An unreadable running marker blocks the next job. Tests cover only a simulated receiver on a PC.

At restart, a firmware job must still match the current Hub link, pipeline, target and baud rate, with receiver_updates still enabled. Its retained manifest is verified again against an explicitly configured hub.update_signing_key. A key learned only from /meta no longer suffices for receiver firmware. Historical jobs without retained signature/manifest are refused and require a new order. No token is stored in the job. The signature covers the artifact, not the time window or full order; this is not remote revocation proof or protection against an actor able to rewrite both configuration and job.

Only one firmware job can be published or executed at a time in the state directory. Other links cannot overwrite a queued task when downloads finish concurrently. The running marker must be synced before any receiver is opened. This is not a power-cut qualification.

Installed versions are immutable: an existing directory, including an interrupted installation, requires review and is not reused. Another switch is refused while a confirmation marker exists. On Linux, writes are anchored to opened directories and directory links are refused; manual updates share this protection. Local tests do not qualify power loss or hostile concurrent replacement of the entire hierarchy.

Autonomous checking now distinguishes successive connections of a direct input. Identity travels with queued frames; reconnecting clears diagnostic fragments, navigation and the median. Completion drops the outgoing receiver's held epoch while preserving its cumulative counter. File replay passes start with a fresh reader. Propagating identity through an input following another pipeline remains open; these tests do not qualify every pipeline combination.

The Hub address must be an HTTPS IP origin (HTTP only on loopback), without credentials, path, query or fragment. Station uses the same URL parser for validation and requests. Hub-provided resource paths cannot redirect the token to another origin; HTTP redirects remain disabled.

Station binary and firmware downloads are limited to 128 MiB and five responses. HTTP 206 resumes must declare the expected start, length and total size; repeated short HTTP 200 responses cannot loop forever. Out-of-budget sizes are refused before proportional allocation or connection. Signature and digest checks remain required before use.

The SNMP codec handles large u32 numeric arcs without overflow when combining the first two arcs; received arcs beyond their limit remain rejected. No additional setting is required.

The password file uses a bounded read (1 KiB). File links, immediate directory links and special files are rejected. It is created complete and exclusively at the first visit: the creation page never overwrites an existing password.

Recording downloads stream in 64 KiB blocks, limited to the size observed on opening. Up to four downloads may remain open; a fifth receives a temporary refusal. Disconnecting releases its slot. File contents are not frozen against in-place changes.

The launcher rejects existing directory links at its base, bin, history and system paths, and version targets containing paths. Reports are published through private temporary files without following an existing link. Concurrent ancestor replacement and power cuts remain unqualified.


### Local hardening on 7 November 2026 — archives and updates

Archive listing and RINEX checks are bounded. Partial or unreadable lists do not
mean empty storage. Update history examines at most 4,096 entries and shows at
most eight regular JSON files, ordered by modification time, not proven installation
time. Its HTTP read runs outside the async executor with single-task admission.

RINEX refuses mixed MSM station IDs within one period before epoch assembly and
retains the spool on refusal. Observation-only periods do not upload stale NAV
files. OBS and NAV publication is not a joint transaction. Real source changes
retaining the same RTCM ID are not qualified by these checks.

Manual and Hub-driven update confirmation require successful archival of the
expected marker. Failure must not report confirmation. Linux directory handles,
the Rust update lock, exclusive history entries and Unix marker identity checks
protect this path. A failure after publication may leave a history entry without
confirmation: preserve evidence and do not remove markers to force recovery.

The launcher refuses existing symlink ancestors, but full launcher/Rust lock
coordination, concurrent path replacement and power cuts remain unqualified.
PC tests, including real-time tests, do not qualify receivers, a Pi or a production Hub.

Autonomous position checks and sky observations are suspended when a connection contains different MSM station IDs. Previous solutions and ephemerides are cleared; a new source context (reconnection) is required to resume. A warning is logged. An unchanged station ID does not prove unchanged physical provenance.

Notification secret files are limited to 4,096 bytes. On Linux, file and ancestor symlinks, named pipes and non-regular files are refused before sending. Existing files are not modified; correct the configured path if required.


Notification journal: each entry is limited to 16 KiB and the file to 8 MiB. When full, it is preserved and subsequent journal writes are refused; delivery continues without resending already delivered messages. Settings exposes journal errors separately from delivery errors. Linux opens retained parent directories and refuses symbolic links and special files. The size lock covers this process only; external writers and power-loss durability are not qualified.


Launcher history: rollback and installed-binary replacement reserve unique names, including within the same second, preserving earlier events. Interruption after reservation may leave an empty file (reported unreadable by the history reader); power-loss durability is not qualified.


Hub client: a retryable failure now schedules a new due time for that resource. The server-requested global delay is preserved, then other overdue reads can proceed. A409 no_observation status therefore no longer indefinitely starves generation reads. The refusal is never cached as fresh status.


Error reports normalize whitespace, including tabs and line breaks, before redaction. URLs containing credentials in their authority are fully masked; URLs without credentials remain available for diagnosis. This rule does not guarantee detection of arbitrary secrets without context.

<a id="maintenance-windows"></a>
## 20. Maintenance windows (endurance bench)

A **maintenance window** says in advance (or at most 10 minutes after it starts) that an outage is
planned: UniFi router update, internet box, electrical work. It only serves the **endurance
bench**: the bench sets the outage's incidents aside instead of counting them as faults. Nothing is
guessed: without a window, an outage is classified as usual (external outage seen by the network
probe, or software fault). A window lasts 12 hours at most.

**What it does not do.** It suspends **neither the hub's alerts nor their sending**: during the
window, "caster down", "silent base"… are raised and sent as usual. And the endurance bench, which
is not shipped in this repository, only runs if it was installed by hand: without the bench,
the window is recorded but nothing reads it.

**Where to declare it.**

- In the **C hub** back-office: **System › Standby › State and controls** menu, **Maintenance windows** section (declare and
  cancel: administrator; read: staff). **Off by default**: set `MH_MAINTENANCE_DIR` in the C hub's
  configuration, as an absolute path: the folder where the bench reads the `fenetres.jsonl` file,
  `/var/lib/rtkc/maintenance` on the hub machine (old folder accepted) (if the hub runs in a container, that folder
  must be mounted into it). Without this setting, the tab says the windows are off on this hub.
  With the former Rust hub, the tab only says "available with the C hub". In both cases it gives the
  command below.
- On the hub machine, the script writes the same file (folder can be changed with
  `RTKC_MAINTENANCE_DIR`, old name accepted):

  ```
  sudo ./deploy/maintenance-fenetre.sh --duree 30 --portee deux --type routeur_unifi --motif "router update"
  sudo ./deploy/maintenance-fenetre.sh --liste
  sudo ./deploy/maintenance-fenetre.sh --annuler f-…
  ```

  The script accepts any duration from 1 minute to 12 hours, or a precise end (`--fin`).

**The page's choices and the recommended choice.** The start is "now" when left empty.

| Choice | Recommended | Reason | Other options |
| --- | --- | --- | --- |
| Duration | 30 min | a UniFi update takes 5 to 15 min, plus stream recovery | 15 min, 1 h, 2 h, 4 h, 12 h (the maximum); a precise end through the script only |
| Scope | both machines followed by the bench | recommended, to be confirmed by measurements: on 3 Dec at 15:03 and 5 Dec at 11:20, only the station saw the outage | the hub only, the station only (the page calls them "hub" and "station") |
| Type | UniFi router | the only planned maintenance known on this network | internet box, electrical work, other |

**Cancelling.** Before the start, the window is removed; during it, it ends at the moment of
cancellation; afterwards, nothing changes (what is past has already been recorded).

**What the reports show.** The window appears under "Coupures externes (non comptées)" (external outages,
not counted; the reports are in French) with the category "fenêtre de maintenance déclarée", and its minutes without records are filed under that name.
Outages, stream gaps and restarts that **start** between one minute before the window's start and
its end **plus 5 minutes** (the recovery delay, adjustable: `--reprise-min` or
`ENDURANCE_REPRISE_MIN`) are set aside. Recovery after the window is judged by the criterion
"Reprise seule après coupure externe" (recovers alone
after an external outage). It does not reset the memory comparison (it is not a
software update). A hub update (`deploy/update.sh`) or a PostgreSQL upgrade declare themselves, by
another mechanism (`deploy/maintenance.sh`), and those do reset the memory comparison. The bench's
reports are written by its timers (daily report, weekly summary, 30-day summary).

<a id="cutover-checks"></a>
## 21. Cutover checks (disk space, snapshots, comparison)

When the hub changes program or PostgreSQL version (the cutover, see
`deploy/bascule/README.md`), `deploy/bascule/controle-bascule.sh` proves three things: there is
enough disk space before starting, every table has the same row count and the same SHA-256 fingerprint
afterwards, and the only differences are the expected ones.

By default the tool only **reads and reports**. It writes a file (a snapshot, or the purge of old
snapshots) only with `--appliquer`, never writes to the database (read-only sessions), and starts or
stops nothing. It is **off by default** (`actif=non`, exit code 3). Its output holds table and column
names, numbers and fingerprints only: no data row, no password.

Settings live in the **C hub** back-office (**System › Standby › State and controls**, **Cutover checks** section; staff can
read, administrators can change), closed by default and opened with `MH_BASCULE_DIR` (absolute path of
the settings and snapshots folder). Changes are still made on the command line with `--appliquer`; the
page runs nothing.

Recommended values: `actif` no (only needed on cutover day and rehearsals); `facteur_docker` 5 (4× the
database size for the PostgreSQL upgrade, 1× for rollback); `facteur_sauvegardes` 2 (one logical dump
before the upgrade, one before the hub update); `reserve_mo` 9000 (Docker images, logs, margin);
`seuil_disque_pct` 90 (the hub's disk alert threshold); `conservation_jours` 182 (6 months, never 183, the
project's retention; strict bound: a snapshot expires one second after that age, never before);
`lignes_max_empreinte` 0 (no limit: every table is checked row by row); `tables_prevues`
`_sqlx_migrations` (the only table expected to change).

<a id="page-security"></a>
## 22. Page security (content policy)

The **C hub** tells the browser what each page is allowed to do: which scripts to run, which images
to load, where data may be sent. This is the **Content Security Policy** (CSP). If someone managed
to slip a script into a hub page, the browser would refuse it, because that script is not on the
list.

The former Rust hub sets no policy: there the tab shows "Disponible avec le hub C".

Under **System › Public pages**, expand **Advanced**.
All staff can view the settings. Only an administrator can change the mode.

**Two modes:**

| Mode | What the browser does | When to choose it |
| --- | --- | --- |
| **Report only** (default, **recommended to start with**) | It reports what would be refused, but blocks nothing. | At first: no page can break, and the record shows whether anything is left to fix. |
| **Blocking** | It refuses everything that is not planned. | Once the record has stayed empty for two weeks of normal use (map, charts, rover page, help). |

The change applies at once, without a restart. If a page misbehaves in blocking mode, go back to
"Report only": nothing else needs undoing.

Three protections are always on, in both modes, because they have no "report" mode: hub pages cannot
be shown inside another site's frame; the browser does not guess a file's type; it does not send
the page address to other sites.

**Start-up setting:** until someone saves a choice in the tab, the hub follows `MH_CSP_MODE`
(`rapport` by default, or `bloquant`). A choice saved in the tab wins.

**The violation record.** When a browser sees a violation, it tells the hub. The hub keeps only a
**count per day**: the page (back-office, rover page, help…), the rule, the kind of refused source
(written in the page, another site…) and the effect (reported or refused).

- **No personal data:** no IP address, account, browser, page address or refused site name is kept
  or written to a log. The browser's report is read, then discarded.
- **Retention: 6 months** (182 days, never 183). An older day is deleted and never shown.
- The hub counts at most 120 reports per minute; beyond that they are ignored (the tab says how
  many since start-up).

**Reading the record:** a line "another site" on a page you did not change deserves a look (most
often a visitor's browser extension; otherwise an injection attempt). A line that comes back every
day on the same page after a hub update is a page defect: report it before switching to blocking
mode.

Rules in detail, page by page: `docs/securite/csp-hub-c.md`.

<a id="data-retention"></a>
## 23. Data retention

The **C hub** purges what it records in its database after **6 months** (182 days): this is the
ceiling decided for the network, for anything that carries an IP
address, an account or a rover position. The ceiling can only be **lowered**. The switchover check
and the page security policy report have their own settings, with the same 182-day ceiling. Kept
apart, for now: the Station sessions, which are not purged yet.

The former Rust hub keeps some of this data without limit: the tab shows
"Available with the C hub" there.

**Where:** menu **System › Server**, tab **Retention**. All staff can see the tab; only an
administrator can change the duration.

**Choices:**

| Duration | For whom |
| --- | --- |
| **182 days** (default, **recommended**) | Enough to trace an incident or an attack over a whole season, while keeping nothing beyond 6 months. |
| 90 days | Measurement and session history become shorter. |
| 30 days | In addition: a browser idle for a month is signed out, and an administrator coming back from an address not seen for a month gets the "never seen address" alert again. |
| Other (1 to 182) | An exact duration; 183 or more is refused. |

**What the duration covers:**

- account **sign-in addresses**, browser **sessions** (even signed out), address **blocks** lifted
  or expired, **pairing requests** closed or expired, **Décipède devices** seen, **moderation log**:
  the chosen duration;
- **unresolved alerts**: the chosen duration, but at least 30 days,
  so that a lasting fault does not raise its alert again every day when the chosen duration is short;
- **measurements and series** (stream quality, traffic, telemetry, base positions, machine state)
  and **rover sessions**: the shorter of the chosen duration and `RETENTION_DAYS` (startup setting,
  30 days by default);
- **base sessions**, **resolved alerts**, **closed rover reports**: the shorter of the chosen
  duration and 4 times `RETENTION_DAYS`.

A block that is still active (neither lifted nor expired) is never deleted: it still protects the
network.

**When:** the purge runs **every hour**. After a change, anything older than the new duration is
deleted on the next run (within one hour). Deletion is **exact to the second**: data aged 182 days
and 1 second goes, data aged 181 days 23 h 59 min 59 s stays.

**A long-lasting alert:** an alert still open after the chosen duration (at least 30 days) is
deleted. If its problem
still exists (a base down for more than 6 months, for example), monitoring reopens it on the next
run, with a new opening date.

**`RETENTION_DAYS` above 182:** the hub starts, writes a warning to its log, and keeps to 182 days.
The tab shows the startup value and says so.

Nothing about this setting is written to the log except the new duration ("conservation : durée
réglée à 60 jours dans le back-office"): no account, no address.

**Base journal** (C hub only): a checkbox in the same tab, **off by default**, for administrators
only. When ticked, the hub records **who** changes a base's state or position or adopts a survey; a
base's page can then say who validated its position. This journal is purged with the chosen period
(182 days at most). Unticking it **erases** everything recorded. Each change of the box is written
to the moderation log.

**Notify the owner** (C hub only): a checkbox in the same tab, **off by default**. When ticked, the
team can email the owner of a base, at most once per hour per base (the hub's email must be set up).
The hub records who notified whom and when, not the text; this is purged with the chosen period
(182 days at most). Unticking it **erases** these records.

<a id="acknowledgements"></a>
## 24. Acknowledgements

RTKC Hub is free software under the AGPL-3.0 licence. The bottom of the Vigie pages, sign-in
included, of the public pages and of this manual says so and leads to the **source code** of the version being
served, without an account. If you open a hub you have modified to other people, publish your code and give
its address in `HUB_SOURCE_URL` ([settings](#installation)): the licence requires it (section 13). An
unmodified hub needs no setting.

RTKC Hub and RTKC Station build on free software projects, which we thank:

- **RTKBase**, whose ergonomics (a simple web interface, one settings page) inspire the Station, and
  whose settings the Station can take over;
- **Ginan** (Geoscience Australia), for PPP and SSR products;
- the **Centipède-RTK** collaborative network, its bases and its contributors;
- the **PostgreSQL**, **libevent**, **OpenSSL**, **Jansson**, **zlib**, **Argon2** and **SQLite** libraries.
