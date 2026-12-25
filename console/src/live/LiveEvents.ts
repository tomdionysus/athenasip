import { ApiError, retryAfter } from '../api/errors';
import type { StreamSignal } from './eventStream';

/** How long the stream outlives its last listener, so a change of screen keeps it. */
export const LINGER_MS = 5000;
/** The node sends something every 15 s. Three of those missed, and the connection is taken for dead. */
export const SILENT_MS = 45_000;
/** Between tries once a node has refused a stream. */
export const REFUSED_MS = 60_000;
/** Between tries once a stream has dropped, until the node gives a time of its own. */
const RETRY_MS = 5000;

/** Opens one stream and tells what it says until it ends, as `AdminApi.watchEvents` does. */
export type Watch = (say: (signal: StreamSignal) => void, signal: AbortSignal) => Promise<void>;

export interface Timers {
  set: (work: () => void, ms: number) => unknown;
  clear: (timer: unknown) => void;
}

export interface LiveListener {
  event: (topic: string) => void;
  /** The stream opened, or was lost. */
  open: (open: boolean) => void;
}

/**
 * The console's one event stream, shared by its screens, since a node serves
 * only so many. Open while somebody listens, and asked for again when lost.
 */
export class LiveEvents {
  private readonly watch: Watch;
  private readonly timers: Timers;
  private readonly listeners = new Set<LiveListener>();
  private stream?: AbortController;
  private isOpen = false;
  private retryMs = RETRY_MS;
  private retry: unknown;
  private silence: unknown;
  private linger: unknown;

  constructor(watch: Watch, timers: Timers) {
    this.watch = watch;
    this.timers = timers;
  }

  get open(): boolean { return this.isOpen; }

  /** Hears every event until the function returned is called. */
  listen(listener: LiveListener): () => void {
    this.listeners.add(listener);
    this.timers.clear(this.linger);
    if (!this.stream && this.retry === undefined) this.connect();
    return () => {
      if (!this.listeners.delete(listener) || this.listeners.size > 0) return;
      this.timers.clear(this.linger);
      this.linger = this.timers.set(() => this.close(), LINGER_MS);
    };
  }

  /** Ends the stream now. The next listener opens another. */
  close(): void {
    this.timers.clear(this.linger);
    this.timers.clear(this.retry);
    this.retry = undefined;
    this.drop();
  }

  private connect(): void {
    const stream = new AbortController();
    this.stream = stream;
    this.awaitSignal();
    const ended = (cause?: unknown) => {
      if (this.stream !== stream) return;
      this.lost(cause instanceof ApiError ? Math.max(REFUSED_MS, (retryAfter(cause) ?? 0) * 1000) : this.retryMs);
    };
    this.watch((signal) => { if (this.stream === stream) this.hear(signal); }, stream.signal).then(() => ended(), ended);
  }

  private hear(signal: StreamSignal): void {
    this.awaitSignal();
    if (signal.kind === 'open') this.tell(true);
    if (signal.kind === 'retry') this.retryMs = signal.ms;
    if (signal.kind === 'event') for (const listener of [...this.listeners]) listener.event(signal.topic);
  }

  private awaitSignal(): void {
    this.timers.clear(this.silence);
    this.silence = this.timers.set(() => this.lost(this.retryMs), SILENT_MS);
  }

  private lost(againInMs: number): void {
    this.drop();
    this.retry = this.timers.set(() => { this.retry = undefined; this.connect(); }, againInMs);
  }

  private drop(): void {
    const stream = this.stream;
    this.stream = undefined;
    this.timers.clear(this.silence);
    stream?.abort();
    this.tell(false);
  }

  private tell(open: boolean): void {
    if (this.isOpen === open) return;
    this.isOpen = open;
    for (const listener of [...this.listeners]) listener.open(open);
  }
}
