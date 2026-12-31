/** Types du client JavaScript. Le comportement est dans rtkc-rover.mjs. */

export const VERSION: string;
export const SOUS_PROTOCOLE_WS: string;

export class RtkcError extends Error {
  status: number;
  code: string;
  retryable: boolean;
  retryAfterS: number | null;
  requestId: string | null;
  extra: Record<string, unknown>;
  constructor(
    message: string,
    champs?: {
      status?: number;
      code?: string;
      retryable?: boolean;
      retryAfterS?: number | null;
      requestId?: string | null;
      extra?: Record<string, unknown>;
    },
  );
}

export function backoffDelay(n: number, base?: number, cap?: number, rng?: () => number): number;

export interface OptionsClient {
  token?: string | null;
  timeoutMs?: number;
  allowHttp?: boolean;
}

export class RoverClient {
  constructor(baseUrl: string, options?: OptionsClient);
  meta(): Promise<unknown>;
  bases(args?: { bbox?: string; after?: string }): Promise<unknown>;
  basesAll(args?: { bbox?: string }): AsyncIterable<unknown>;
  base(mountpoint: string): Promise<unknown>;
  advice(lat: number, lon: number): Promise<Record<string, unknown>>;
  advicePost(lat: number, lon: number): Promise<Record<string, unknown>>;
  adviceZone(zone: Array<[number, number]>): Promise<Record<string, unknown>>;
  wsTicket(): Promise<unknown>;
  session(): Promise<unknown>;
  events(args?: { after?: number; waitS?: number; signal?: AbortSignal }): Promise<unknown>;
  eventsIter(args?: {
    after?: number;
    waitS?: number;
    signal?: AbortSignal;
    onResync?: (info: unknown) => void;
  }): AsyncIterable<Record<string, unknown>>;
  devices(): Promise<unknown>;
  deviceCreate(name?: string): Promise<unknown>;
  deviceRevoke(id: string): Promise<unknown>;
  deviceErase(id: string): Promise<unknown>;
  rinexCreate(args: {
    mountpoint: string;
    from: string;
    to: string;
    /** 1 à 60 s ; absent : 1 s jusqu'à 4 h, 30 s au-delà. 14 400 époques au plus par demande. */
    intervalS?: number;
    systems?: string;
    format?: string;
    idempotencyKey?: string;
  }): Promise<Record<string, unknown>>;
  rinexStatus(job: string): Promise<unknown>;
  rinexFiles(job: string): Promise<unknown>;
  rinexDownload(job: string, name: string): Promise<Uint8Array>;
  wsNtrip(
    mount: string,
    callbacks?: {
      onFrame?: (trame: Uint8Array) => void;
      onClose?: (info: { code: number; error?: string }) => void;
      onError?: (err: unknown) => void;
      onOpen?: () => void;
    },
  ): Promise<{ sendGga: (phrase: string) => void; close: () => void }>;
}

export function crc24q(data: Uint8Array): number;
export function msgType(frame: Uint8Array): number | null;
export class RtcmFramer {
  rejetees: number;
  push(data: Uint8Array): Uint8Array[];
}
export function ggaSentence(lat: number, lon: number, h: number, fix?: number, sats?: number, date?: Date): string;
