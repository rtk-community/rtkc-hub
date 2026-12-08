#!/usr/bin/env python3
"""Essai d'interopérabilité : le client de station de RTKBase (hub_client.py, fourni par un agent,
non inclus dans ce dépôt) lit le hub par la boucle locale, ressource par ressource.

    STATION_TOKEN=st1.… python3 scripts/station-interop.py DOSSIER_DU_CLIENT http://127.0.0.1:18080 MP
    STATION_TOKEN=st1.… STATION_CAFILE=ca.pem python3 scripts/station-interop.py DOSSIER https://127.0.0.1:8443 MP

Le client n'autorise HTTP que sur la boucle locale (HTTPS vérifié ailleurs, VPN compris). Chaque
lecture respecte ses cadences (2 s entre requêtes). Sortie : une ligne par ressource ; tout refus
du client fait échouer l'essai (code de sortie 1).
"""
import importlib.util
import json
import os
import sys
import time

# Aucun écart toléré : tout refus du client fait échouer l'essai (revue du 1/11). Seul cas
# rejoué : `hub_position_generation` quand l'état et le contrôle de position ont été lus de part et
# d'autre d'un changement de génération ; on relit alors un état frais puis le contrôle, avec un
# client neuf (le client respecte ses cadences), et un second refus est un échec.


def main():
    client_dir, base, mp = sys.argv[1], sys.argv[2], sys.argv[3]
    token = os.environ["STATION_TOKEN"]
    spec = importlib.util.spec_from_file_location("hub_client", os.path.join(client_dir, "hub_client.py"))
    hc = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hc)
    cafile = os.environ.get("STATION_CAFILE") or None
    tr = hc.PinnedTransport(base, timeout=8, cafile=cafile) if cafile else hc.PinnedTransport(base, timeout=8)
    c = hc.HubClient(mp, token, tr)
    failures = 0

    def step(name, fn):
        nonlocal failures
        time.sleep(2.1)
        try:
            fn()
            snap = c.snapshot()
            res = snap["resources"].get(name, {})
            print(f"ok      {name:17s} périmé={res.get('stale')} âge={res.get('age_s', 0):.1f} s")
        except hc.HubError as e:
            if name == "position_check" and e.code == "hub_position_generation":
                print(f"relu    {name:17s} {e.code} : état et contrôle lus autour d'un changement de génération")
                if position_again():
                    return
            failures += 1
            print(f"ÉCHEC   {name:17s} {e.code}")

    def position_again():
        time.sleep(11)
        c2 = hc.HubClient(mp, token, tr)
        try:
            c2.discover()
            time.sleep(2.1)
            c2.poll("status")
            time.sleep(2.1)
            c2.poll("position_check")
        except hc.HubError as e:
            print(f"ÉCHEC   position_check    {e.code} après un état frais")
            return False
        st = c2.snapshot()["resources"]
        print(f"ok      position_check    après un état frais (générations concordantes), "
              f"périmé={st['position_check']['stale']}")
        return True

    try:
        d = c.discover()
        print(f"ok      {'meta':17s} {d}")
    except hc.HubError as e:
        print(f"ÉCHEC   meta              {e.code}")
        sys.exit(1)
    for r in ["status", "generations", "position_check", "position_history", "advice", "metadata", "events"]:
        step(r, lambda r=r: c.poll(r))
    snap = c.snapshot()
    print("instantané du client : " + json.dumps({k: snap[k] for k in
          ("ready", "blocked", "error", "generation", "event_cursor", "remote_actions_enabled",
           "position_accuracy_qualified")}, ensure_ascii=False))
    s = json.dumps(snap)
    assert token not in s and token.split(".")[-1] not in s, "secret présent dans l'instantané"
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
