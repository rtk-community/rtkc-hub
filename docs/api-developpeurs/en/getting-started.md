# Developer libraries

The French documents under `docs/contrat-api-rover/` are the reference. This page only
says how to call the hub from Python or JavaScript. Nothing here is published to PyPI or npm.

The libraries talk to routes the hub already serves. They do not add a new hub API.
If a route from `docs/api-developpeurs/PLAN.md` is missing, it is described in the pull
request and not implemented inside `crates/hub`.

## Python

From `clients/python`:

```sh
pip install .
python -m unittest -v
```

```python
from rtkc_rover import RoverClient, gga_sentence

hub = RoverClient("https://hub.example.org")
advice = hub.advice(45.12, 3.45)
print(gga_sentence(45.12, 3.45, 420.0))
```

Plain HTTP is refused except for localhost. Tokens go in `Authorization`, never in the URL.
Positions and tokens are not logged by the library.

## JavaScript

`clients/js/rtkc-rover.mjs` is one file, no dependencies. `package.json` is `private`.
`rtkc-rover.d.ts` describes the same functions for TypeScript. Node 18+ or a browser.

```js
import { RoverClient } from "./rtkc-rover.mjs";

const hub = new RoverClient("https://hub.example.org");
const advice = await hub.advice(45.12, 3.45);
```

WebSocket corrections use `wsNtrip`. That gateway exists in the hub contract.

## Examples

`examples/python/` has four short programs: corrected position, a drone asking for a
base along a path, a RINEX request for a finished flight, and base-health events.
Each one exits before any connection when `HUB_URL` is unset.

## Not in this change

UniFFI, Kotlin, Swift and the C header (`crates/rover-ffi`) are not generated here:
this machine has no Rust toolchain, so `Cargo.lock` cannot be updated. They stay for
a following pull request.
