/**
 * Hub de RTK Community : client JavaScript pour les rovers (navigateur et Node 18+, fetch natif).
 *
 * Contrat : docs/contrat-api-rover/openapi-rover-v1.yaml (et documents R01 à R12).
 * Aucune dépendance. Un seul fichier à copier.
 *
 * Exemple :
 *
 *   import { RoverClient, ggaSentence, RtcmFramer, msgType } from "./rtkc-rover.mjs";
 *
 *   const hub = new RoverClient("https://hub.example.org", { token: "rv1.<id12>.<secret32>" });
 *   const conseil = await hub.advice(45.12, 3.45);
 *   console.log(conseil.recommended?.mountpoint);
 *
 *   for await (const ev of hub.eventsIter()) console.log(ev.seq, ev.type, ev.message);
 *
 *   // Navigateur : corrections RTCM par la passerelle WebSocket
 *   const ws = await hub.wsNtrip("NEAR", {
 *     onFrame: (trame) => console.log(msgType(trame), trame.length),
 *     onClose: (c) => console.log("fermé", c.code, c.error),
 *   });
 *   ws.sendGga(ggaSentence(45.12, 3.45, 420)); // puis toutes les 10 s
 *
 * Bon usage (R11) : une GGA à l'ouverture puis toutes les 10 s (1 par seconde au plus) ;
 * reconnexion avec recul ; 60 requêtes par minute et par adresse.
 * Vie privée (R10) : ne journalisez jamais une position (GGA, lat, lon) ni un jeton.
 */

export const VERSION = "1.0";
export const SOUS_PROTOCOLE_WS = "ntrip.v2.rtkc";

/** Erreur du hub (JSON commun) ou du transport (status 0, code "network"). */
export class RtkcError extends Error {
  constructor(message, { status = 0, code = "error", retryable = false, retryAfterS = null, requestId = null, extra = {} } = {}) {
    super(message);
    this.name = "RtkcError";
    this.status = status;
    this.code = code;
    this.retryable = retryable;
    this.retryAfterS = retryAfterS;
    this.requestId = requestId;
    this.extra = extra; // p. ex. oldest_available_seq, last_seq, hub_instance_id
  }
}

/** Délai de recul R11 : min(cap, base × 2^n) × gigue [0,5 ; 1,0], au moins `base` (secondes). */
export function backoffDelay(n, base = 2, cap = 300, rng = Math.random) {
  return Math.max(base, Math.min(cap, base * 2 ** n) * (0.5 + 0.5 * rng()));
}

const HOTES_LOCAUX = ["localhost", "127.0.0.1", "[::1]", "::1"];

function dormir(ms, signal) {
  return new Promise((resolve, reject) => {
    if (signal?.aborted) return reject(signal.reason);
    const annuler = () => {
      clearTimeout(t);
      reject(signal.reason);
    };
    const t = setTimeout(() => {
      signal?.removeEventListener("abort", annuler);
      resolve();
    }, ms);
    signal?.addEventListener("abort", annuler, { once: true });
  });
}

export class RoverClient {
  /**
   * @param {string} baseUrl adresse du hub ; `/api/v1` est ajouté s'il manque
   * @param {{token?: string, timeoutMs?: number, allowHttp?: boolean, fetch?: Function, sleep?: Function}} [opts]
   *   `sleep(ms, signal)` est injectable pour les essais.
   */
  constructor(baseUrl, { token = null, timeoutMs = 15000, allowHttp = false, fetch: f = null, sleep = dormir } = {}) {
    const u = new URL(baseUrl);
    if (u.protocol === "http:" && !allowHttp && !HOTES_LOCAUX.includes(u.hostname)) {
      throw new Error("HTTP en clair refusé hors boucle locale (R12) : utilisez https");
    }
    let base = baseUrl.replace(/\/+$/, "");
    if (!`${u.pathname}/`.includes("/api/")) base += "/api/v1";
    this.baseUrl = base;
    this.token = token;
    this.timeoutMs = timeoutMs;
    this._fetch = f || ((...a) => globalThis.fetch(...a));
    this._sleep = sleep;
  }

  async _req(method, chemin, { params, body, headers = {}, raw = false, timeoutMs, signal } = {}) {
    let url = this.baseUrl + chemin;
    if (params) {
      const q = new URLSearchParams();
      for (const [k, v] of Object.entries(params)) if (v !== undefined && v !== null) q.set(k, String(v));
      if ([...q].length) url += "?" + q.toString();
    }
    const h = { Accept: "application/json", ...headers };
    if (this.token) h.Authorization = `Bearer ${this.token}`; // jamais dans l'URL
    const init = { method, headers: h };
    if (body !== undefined) { init.body = JSON.stringify(body); h["Content-Type"] = "application/json"; }
    signal?.throwIfAborted();
    const ctl = new AbortController();
    const minuterie = setTimeout(() => ctl.abort(), timeoutMs || this.timeoutMs);
    const annuler = () => ctl.abort(signal.reason);
    signal?.addEventListener("abort", annuler, { once: true });
    init.signal = ctl.signal;
    let rep, corps;
    try {
      rep = await this._fetch(url, init);
      corps = raw && rep.ok ? await rep.arrayBuffer() : await rep.text();
      ctl.signal.throwIfAborted();
    } catch (e) {
      signal?.throwIfAborted();
      // Même sans corps lisible, le statut HTTP et Retry-After restent valables.
      if (rep && !rep.ok) throw this._erreur(rep, "");
      throw new RtkcError(`réseau : ${e?.message || e}`, { code: "network", retryable: true });
    } finally {
      clearTimeout(minuterie);
      signal?.removeEventListener("abort", annuler);
    }
    if (!rep.ok) throw this._erreur(rep, corps);
    if (raw) return new Uint8Array(corps);
    return corps ? JSON.parse(corps) : {};
  }

  _erreur(rep, texte) {
    let c = {};
    try { c = JSON.parse(texte); } catch { /* corps non JSON */ }
    if (c === null || typeof c !== "object") c = {};
    let ra = c.retry_after_s ?? null;
    if (ra === null) {
      const v = parseInt(rep.headers.get("Retry-After"), 10);
      ra = Number.isNaN(v) ? null : v;
    }
    const { error, code, retryable, retry_after_s, request_id, ...extra } = c; // eslint-disable-line no-unused-vars
    return new RtkcError(error || `HTTP ${rep.status}`, {
      status: rep.status,
      code: code || `http_${rep.status}`,
      retryable: retryable ?? [429, 500, 502, 503, 504].includes(rep.status),
      retryAfterS: ra,
      requestId: request_id || rep.headers.get("X-Request-Id"),
      extra,
    });
  }

  // -- découverte et public ------------------------------------------------------------------
  /** GET /meta */
  meta() { return this._req("GET", "/meta"); }
  /** GET /rover/bases ; `bbox` : [lonMin, latMin, lonMax, latMax] ou chaîne ; `after` : `next` de la page précédente. */
  bases({ bbox, after } = {}) {
    return this._req("GET", "/rover/bases", { params: { bbox: Array.isArray(bbox) ? bbox.join(",") : bbox, after } });
  }
  /** Itérateur asynchrone sur toutes les bases (suit `next`). */
  async *basesAll({ bbox } = {}) {
    let after;
    for (;;) {
      const p = await this.bases({ bbox, after });
      yield* p.bases || [];
      after = p.next;
      if (!after) return;
    }
  }
  /** GET /rover/bases/{mp} */
  base(mountpoint) { return this._req("GET", `/rover/bases/${encodeURIComponent(mountpoint)}`); }
  /** GET /rover/advice : base conseillée pour un point (position non conservée par le hub). */
  advice(lat, lon) { return this._req("GET", "/rover/advice", { params: { lat, lon } }); }
  /** POST /rover/advice avec {lat, lon} (position hors de l'URL). */
  advicePost(lat, lon) { return this._req("POST", "/rover/advice", { body: { lat, lon } }); }
  /** POST /rover/advice avec une zone : polygone GeoJSON ou liste de sommets [[lon, lat], …]. */
  adviceZone(zone) {
    if (Array.isArray(zone)) {
      const ring = zone.map((p) => [...p]);
      const a = ring[0], b = ring[ring.length - 1];
      if (ring.length && (a[0] !== b[0] || a[1] !== b[1])) ring.push([...a]);
      zone = { type: "Polygon", coordinates: [ring] };
    }
    return this._req("POST", "/rover/advice", { body: { zone } });
  }
  /** POST /rover/ws-ticket : ticket à usage unique (30 s). Voir aussi wsNtrip(). */
  wsTicket() { return this._req("POST", "/rover/ws-ticket"); }

  // -- appareil ------------------------------------------------------------------------------
  /** GET /rover/session (jeton d'appareil, 10 s au plus). */
  session() { return this._req("GET", "/rover/session"); }
  /** GET /rover/events : une lecture longue (`waitS` 60 au plus). */
  events({ after = 0, waitS = 30, signal } = {}) {
    const w = Math.max(0, Math.min(60, Math.trunc(waitS)));
    return this._req("GET", "/rover/events", { params: { after: Math.trunc(after), wait_s: w }, timeoutMs: Math.max(this.timeoutMs, (w + 10) * 1000), signal });
  }
  /**
   * Itérateur asynchrone d'événements en lecture longue continue (R7, R11).
   * 429 : attend `retryAfterS` ; erreur retryable sans délai : recul 2 s doublé jusqu'à 300 s avec
   * gigue ; 410 events_expired : reprend à oldest_available_seq - 1 (appelle `onResync`) ;
   * 409 cursor_ahead et erreurs non retryables : remontées. `signal` (AbortSignal) arrête proprement.
   */
  async *eventsIter({ after = 0, waitS = 30, signal, onResync } = {}) {
    let curseur = Math.trunc(after);
    let echecs = 0;
    while (!signal?.aborted) {
      let page;
      try {
        page = await this.events({ after: curseur, waitS, signal });
      } catch (e) {
        if (signal?.aborted) return;
        if (!(e instanceof RtkcError)) throw e;
        if (e.code === "events_expired") {
          onResync?.("events_expired", e);
          curseur = Math.max(0, Number(e.extra.oldest_available_seq ?? 1) - 1);
          continue;
        }
        if (!e.retryable) throw e;
        const s = e.retryAfterS !== null ? Math.max(1, e.retryAfterS) : backoffDelay(echecs);
        echecs += 1;
        try { await this._sleep(s * 1000, signal); } catch { return; }
        continue;
      }
      echecs = 0;
      for (const ev of page.events || []) { curseur = Math.max(curseur, ev.seq); yield ev; }
    }
  }

  // -- appareils (application ou compte) -------------------------------------------------------
  /** GET /rover/devices */
  devices() { return this._req("GET", "/rover/devices"); }
  /** POST /rover/devices : `token` et `ntrip.password` ne sont rendus qu'une fois ; ne pas les journaliser. */
  deviceCreate(name = "") { return this._req("POST", "/rover/devices", { body: name ? { name } : {} }); }
  /** DELETE /rover/devices/{id} */
  deviceRevoke(id) { return this._req("DELETE", `/rover/devices/${encodeURIComponent(id)}`); }
  /** POST /rover/devices/{id}/erase : efface l'appareil et ses données (R10, immédiat). */
  deviceErase(id) { return this._req("POST", `/rover/devices/${encodeURIComponent(id)}/erase`); }

  // -- RINEX (PPK) -----------------------------------------------------------------------------
  /** POST /rover/rinex ; `Idempotency-Key` (UUID) obligatoire : généré si absent. Dates ISO UTC ou Date. */
  rinexCreate({ mountpoint, from, to, intervalS, systems, format, idempotencyKey }) {
    const iso = (d) => (d instanceof Date ? d.toISOString() : d);
    const body = { mountpoint, from_utc: iso(from), to_utc: iso(to) };
    if (intervalS !== undefined) body.interval_s = intervalS;
    if (systems !== undefined) body.systems = systems;
    if (format !== undefined) body.format = format;
    return this._req("POST", "/rover/rinex", { body, headers: { "Idempotency-Key": idempotencyKey || globalThis.crypto.randomUUID() } });
  }
  /** GET /rover/rinex/{job} */
  rinexStatus(job) { return this._req("GET", `/rover/rinex/${encodeURIComponent(job)}`); }
  /** GET /rover/rinex/{job}/files */
  rinexFiles(job) { return this._req("GET", `/rover/rinex/${encodeURIComponent(job)}/files`); }
  /** GET /rover/rinex/{job}/files/{name} (obs.rnx ou nav.rnx) : rend un Uint8Array. */
  rinexDownload(job, name) {
    return this._req("GET", `/rover/rinex/${encodeURIComponent(job)}/files/${encodeURIComponent(name)}`, { raw: true });
  }

  // -- WebSocket -------------------------------------------------------------------------------
  /**
   * Ouvre la passerelle WebSocket vers le caster : POST /rover/ws-ticket puis
   * GET /rover/ntrip/{mount}?ticket=… (sous-protocole ntrip.v2.rtkc).
   * Hub vers rover : messages binaires, une trame RTCM 3 par message. Rover vers hub : messages
   * texte, phrases GGA seulement (NEAR et VBS en attendent une dans les 10 s).
   * @param {string} mount point de montage
   * @param {{onFrame?: (f: Uint8Array)=>void, onClose?: (c: {code:number, error:string|null, reason:string})=>void,
   *          onError?: (e: Event)=>void, onOpen?: ()=>void, WebSocket?: Function}} [opts]
   * @returns {Promise<{socket: WebSocket, sendGga: (s: string)=>void, close: ()=>void}>}
   */
  async wsNtrip(mount, { onFrame, onClose, onError, onOpen, WebSocket: WS = globalThis.WebSocket } = {}) {
    if (!WS) throw new Error("WebSocket indisponible (Node 22+ ou paquet « ws » passé dans opts.WebSocket)");
    const t = await this.wsTicket();
    const u = new URL(`${this.baseUrl}/rover/ntrip/${encodeURIComponent(mount)}`);
    u.protocol = u.protocol === "https:" ? "wss:" : "ws:";
    u.searchParams.set("ticket", t.ticket);
    const socket = new WS(u.toString(), t.subprotocol || SOUS_PROTOCOLE_WS);
    socket.binaryType = "arraybuffer";
    const framer = new RtcmFramer();
    socket.onopen = () => onOpen?.();
    socket.onerror = (e) => onError?.(e);
    socket.onmessage = (m) => {
      if (typeof m.data === "string") return;
      for (const f of framer.push(new Uint8Array(m.data))) onFrame?.(f);
    };
    socket.onclose = (e) => {
      let info = {};
      try { info = JSON.parse(e.reason); } catch { /* raison non JSON */ }
      onClose?.({ code: e.code, error: info.error ?? null, reason: e.reason });
    };
    return {
      socket,
      /** Envoie une phrase GGA (1 par seconde au plus, 10 s conseillé). */
      sendGga: (s) => socket.send(String(s).trim()),
      close: () => socket.close(1000),
    };
  }
}

// ---------------------------------------------------------------------------------------------
// NMEA et RTCM 3
// ---------------------------------------------------------------------------------------------

// Calculer une seule fois les huit décalages de chaque octet de poids fort.
const CRC24Q = Uint32Array.from({ length: 256 }, (_, i) => {
  let crc = i << 16;
  for (let bit = 0; bit < 8; bit++) {
    crc <<= 1;
    if (crc & 0x1000000) crc ^= 0x1864cfb;
  }
  return crc;
});

/** CRC-24Q (polynôme 0x1864CFB) sur un Uint8Array. */
export function crc24q(data) {
  let crc = 0;
  for (const b of data) crc = ((crc << 8) & 0xffffff) ^ CRC24Q[(crc >>> 16) ^ b];
  return crc;
}

/** Numéro de message RTCM 3 (12 bits) d'une trame entière, ou null sans type lisible. */
export function msgType(frame) {
  if (frame.length < 8 || frame[0] !== 0xd3) return null;
  const n = ((frame[1] & 3) << 8) | frame[2];
  if (n < 2 || frame.length < 3 + n + 3) return null;
  return (frame[3] << 4) | (frame[4] >> 4);
}

/** Extrait les trames RTCM 3 valides d'un flux d'octets (CRC24Q vérifié, resynchronisation sur 0xD3). */
export class RtcmFramer {
  #fragment;
  #restants = 0;
  rejetees = 0;

  /** @param {Uint8Array} data @returns {Uint8Array[]} trames complètes et valides */
  push(data) {
    if (data.length === 0) return [];
    let b = data;
    const longueur = this.#restants + data.length;
    if (this.#restants) {
      // Une trame incomplète peut être reçue en plusieurs petits fragments.
      b = this.#fragment;
      if (longueur > b.length) {
        b = new Uint8Array(longueur);
        b.set(this.#fragment.subarray(0, this.#restants));
      }
      b.set(data, this.#restants);
    }

    const out = [];
    let pos = 0;
    for (;;) {
      while (pos < longueur && b[pos] !== 0xd3) pos++;
      if (longueur - pos < 3) break;
      const total = 3 + (((b[pos + 1] & 3) << 8) | b[pos + 2]) + 3;
      const fin = pos + total;
      if (fin > longueur) break;
      const recu = (b[fin - 3] << 16) | (b[fin - 2] << 8) | b[fin - 1];
      if (crc24q(b.subarray(pos, fin - 3)) === recu) {
        out.push(new Uint8Array(b.subarray(pos, fin)));
        pos = fin;
      } else {
        this.rejetees++;
        pos++;
      }
    }
    this.#restants = longueur - pos;
    if (this.#restants) {
      this.#fragment ??= new Uint8Array(3 + 1023 + 3);
      if (b !== this.#fragment) this.#fragment.set(b.subarray(pos, longueur));
      else if (pos > 0) b.copyWithin(0, pos, longueur);
    }
    return out;
  }
}

/**
 * Phrase NMEA GGA (sans CR LF) avec somme de contrôle. `h` : altitude en m ; `fix` : qualité
 * (1 autonome, 2 DGNSS, 4 RTK fixe, 5 RTK flottant). Attention (R10) : c'est une position.
 */
export function ggaSentence(lat, lon, h, fix = 1, sats = 12, date = new Date()) {
  const p = (n, w) => String(n).padStart(w, "0");
  const dm = (v, largeur) => {
    const c = Math.round(Math.abs(v) * 60 * 100000);
    const deg = Math.floor(c / (60 * 100000));
    const min = (c % (60 * 100000)) / 100000;
    return p(deg, largeur) + p(min.toFixed(5), 8);
  };
  const hms = `${p(date.getUTCHours(), 2)}${p(date.getUTCMinutes(), 2)}${p(date.getUTCSeconds(), 2)}.00`;
  const corps = `GPGGA,${hms},${dm(lat, 2)},${lat >= 0 ? "N" : "S"},${dm(lon, 3)},${lon >= 0 ? "E" : "W"},${fix},${p(sats, 2)},1.0,${Number(h).toFixed(1)},M,0.0,M,,`;
  let cs = 0;
  for (let i = 0; i < corps.length; i++) cs ^= corps.charCodeAt(i);
  return `$${corps}*${cs.toString(16).toUpperCase().padStart(2, "0")}`;
}
