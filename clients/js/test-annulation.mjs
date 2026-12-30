// Essais du cycle de vie des requêtes, sans socket ni serveur.
import assert from "node:assert/strict";
import { getEventListeners } from "node:events";
import { test } from "node:test";
import { RoverClient, RtkcError } from "./rtkc-rover.mjs";

const url = "https://hub.example.org";
const auditeurs = (signal) => getEventListeners(signal, "abort").length;
const reseau = (e) => e instanceof RtkcError && e.status === 0 && e.code === "network" && e.retryable;

await test("une requête terminée libère son écouteur d’annulation", async () => {
  const { signal } = new AbortController();
  const hub = new RoverClient(url, { fetch: async () => new Response('{"events":[]}') });
  for (let i = 0; i < 12; i++) {
    assert.deepEqual(await hub.events({ signal }), { events: [] });
    assert.equal(auditeurs(signal), 0);
  }
});

await test("un signal déjà annulé empêche l’appel HTTP", async () => {
  let appels = 0;
  const hub = new RoverClient(url, { fetch: async () => { appels++; return new Response(); } });
  const ctl = new AbortController();
  ctl.abort();
  await assert.rejects(hub.events({ signal: ctl.signal }), { name: "AbortError" });
  assert.equal(appels, 0);
  assert.equal(auditeurs(ctl.signal), 0);
});

await test("la fin de l’attente de reconnexion libère son écouteur", async () => {
  const ctl = new AbortController();
  await new RoverClient(url)._sleep(1, ctl.signal);
  assert.equal(auditeurs(ctl.signal), 0);
});

await test("l’annulation interrompt aussi l’attente de reconnexion", async () => {
  const ctl = new AbortController();
  const attente = new RoverClient(url)._sleep(1000, ctl.signal);
  ctl.abort();
  await assert.rejects(attente, { name: "AbortError" });
  assert.equal(auditeurs(ctl.signal), 0);
});

for (const [mode, statut] of [["JSON", 200], ["binaire", 200], ["erreur HTTP", 503]]) {
  await test(`le délai s’applique à la lecture du corps ${mode}`, { timeout: 1000 }, async () => {
    let interrompue = false;
    const hub = new RoverClient(url, { timeoutMs: 20, fetch: async (_, { signal }) => {
      const lire = () => {
        return new Promise((_, rejeter) => {
          const garde = setTimeout(() => rejeter(new Error("corps non interrompu")), 100);
          signal.addEventListener("abort", () => {
            interrompue = true;
            clearTimeout(garde);
            rejeter(signal.reason);
          }, { once: true });
        });
      };
      return { ok: statut === 200, status: statut, headers: new Headers(), text: lire, json: lire, arrayBuffer: lire };
    } });
    const operation = mode === "binaire" ? hub.rinexDownload("job", "fichier") : hub.meta();
    await assert.rejects(operation, statut === 200 ? reseau : { status: statut, retryable: true });
    assert.equal(interrompue, true);
  });
}

await test("l’annulation demandée interrompt la lecture du corps", { timeout: 1000 }, async () => {
  const ctl = new AbortController();
  const hub = new RoverClient(url, { fetch: async (_, { signal }) => ({
    ok: true,
    text: async () => {
      ctl.abort();
      signal.throwIfAborted();
      return '{"events":[]}';
    },
  }) });
  await assert.rejects(hub.events({ signal: ctl.signal }), { name: "AbortError" });
  assert.equal(auditeurs(ctl.signal), 0);
});

await test("une erreur HTTP avec corps non JSON conserve son statut et Retry-After", async () => {
  const hub = new RoverClient(url, { fetch: async () => new Response("indisponible", {
    status: 503, headers: { "Retry-After": "7" },
  }) });
  await assert.rejects(hub.meta(), (e) => e instanceof RtkcError && e.status === 503 && e.retryable && e.retryAfterS === 7);
});

await test("un corps de succès JSON invalide reste une erreur de syntaxe", async () => {
  const hub = new RoverClient(url, { fetch: async () => new Response("{") });
  await assert.rejects(hub.meta(), SyntaxError);
});

for (const status of [429, 409]) {
  await test(`un corps interrompu conserve le statut ${status} et la consigne de reprise`, async () => {
    const attentes = [];
    const hub = new RoverClient(url, {
      fetch: async () => new Response(new ReadableStream({
        start(c) { c.error(new Error("lecture interrompue")); },
      }), { status, headers: { "Retry-After": "60" } }),
      sleep: async ms => { attentes.push(ms); throw new Error("fin de l’essai"); },
    });
    const suite = hub.eventsIter().next();
    if (status === 429) {
      assert.equal((await suite).done, true);
      assert.deepEqual(attentes, [60000]);
    } else {
      await assert.rejects(suite, { status: 409, retryable: false });
      assert.deepEqual(attentes, []);
    }
  });
}
