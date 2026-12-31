<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Which Station works with which hub

*[Version française](compatibilite.md), the reference.*

**In short.** Update the hub first, then the Stations. According to the
[pairing contract](contrat-api/20-appairage.md) (in French), a Station that is already linked stays
linked; updating a hub that has a linked Station has not been tested yet.

The table only marks as tested what really was. "Not tested" does not mean "does not work": nobody has
checked it.

## Tested pairs

| Station | Hub | Test | Result |
| --- | --- | --- | --- |
| 1.0.0-rc.2, published | 1.0.0-rc.1 in preparation, code of 27/12/2026 (`70296c7f`) | Tested on 27/12/2026 with [`verif_station_chaine.py`](../c/rtkc-hub/tools/verif_station_chaine.py), run by hand and adapted to the texts of rc.2 | The Station links to the hub. Its corrections reach the rover unchanged. It keeps streaming when the hub stops, then finds it again on its own. Installing an update offered by the hub could not be tested. |
| 1.0.0-rc.3 in preparation, not published yet | 1.0.0-rc.1 in preparation, code of 27/12/2026 (`70296c7f`) | Tested by hand on 27/12/2026, following the [pairing contract](contrat-api/20-appairage.md) (in French) | The Station links to the hub and its corrections reach a client of the caster. Nothing else was tested. |
| 1.0.0-rc.1, published | 1.0.0-rc.1 in preparation | Not tested | — |
| 1.0.0-rc.2 or later | hub installed from `main` before 27/12/2026 | Not tested | — |

These tests ran on an x86 PC, with a simulated receiver, without Docker. **No pair has been tested**
with a real receiver, on a Raspberry Pi or over several days.

## In which order to update

1. **The hub.** `sudo ./deploy/update.sh` backs up the database, then installs the version
   ([details](exploitation.md#mises-à-jour), in French). Vigie says beforehand whether the rovers
   will be disconnected.
2. **A check.** In Vigie, make sure your bases are streaming again.
3. **One Station only.** Make sure it is streaming and that the hub sees it.
4. **The other Stations**, whenever you like. They do not have to be done on the same day.

Why the hub first: it keeps serving older Stations, whereas a recent Station may ask for a function
that an older hub does not have.

## When one of them is older

Neither the Station nor the hub refuses the other because of its version number. Corrections travel
over NTRIP, with the name and password of the base: this path does not depend on the versions.

When it links to the hub, the Station may answer that this server is not an RTKC Hub "(or its version
is too old)". Check the address and the port first, then update the hub.

**The Station is older than the hub.**

- It keeps what it could already do. As long as the API stays at version 1, the hub adds functions
  without removing any. A version 2 would be served alongside version 1 for at least 6 months
  ([contract, document 1](contrat-api/01-version.md), in French).
- It does not have the new functions.
- Station 1.0.0-rc.2 still shows a code when it links to the hub. For a new base, you do not have to
  type it into the hub. Its request expires after 10 minutes without an answer. With a more recent
  Station, it waits 7 days and extends itself.

**The hub is older than the Station.** This case has not been tested. What the contract provides for:

- the Station may ask you to compare a code when it links to the hub;
- the functions this hub does not know are missing, without stopping the corrections;
- updating the hub is enough, without linking the Station again.

## Going back

- **Hub.** An older hub refuses a database that has already moved to a more recent version. You must
  restore a backup made before the update ([restore](exploitation/restauration.md), in French).
- **Station.** Follow the documentation in
  [its repository](https://github.com/rtk-community/rtkc-station). Going back has not been tested with
  a linked hub.

## Reporting a pair that works, or does not

Open an issue with both versions: System › Updates in Vigie for the hub, System › Updates in the
Station page. Never put a password, key or token in it.
