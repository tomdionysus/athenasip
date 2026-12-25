import { useContext, useEffect, useRef, useState } from 'react';
import { LiveContext } from './LiveProvider';

/** From an event to the reading after it: the node publishes some a moment before its records follow. */
export const SETTLE_MS = 250;
/** The least time between two readings that events ask for. */
export const GAP_MS = 2000;
/** Between readings while the stream is open, in case an event was lost. */
export const SAFETY_MS = 60_000;
/** Between readings without a stream, for a screen that says nothing else. */
export const NO_STREAM_MS = 30_000;

export interface LiveOptions {
  /** Between readings while there is no stream; 0 for none. */
  pollMs?: number;
  /** Read every `pollMs`, stream or not, and not on events. */
  steady?: boolean;
  /** Read nothing for now. */
  hold?: boolean;
}

/**
 * Calls `read` shortly after an event whose topic `follows`, and when the
 * event stream opens; while there is no stream, every `pollMs` instead. The
 * first reading is the caller's own.
 */
export function useLive(follows: (topic: string) => boolean, read: () => void, options: LiveOptions = {}): void {
  const { pollMs = NO_STREAM_MS, steady = false, hold = false } = options;
  const live = useContext(LiveContext);
  const [open, setOpen] = useState(live?.open ?? false);
  const latest = useRef({ follows, read, quiet: steady || hold });
  useEffect(() => { latest.current = { follows, read, quiet: steady || hold }; });

  useEffect(() => {
    if (!live) { setOpen(false); return undefined; }
    let timer: number | undefined;
    let last = -Infinity;
    const ask = () => {
      if (timer !== undefined || latest.current.quiet) return;
      timer = window.setTimeout(() => {
        timer = undefined;
        if (latest.current.quiet) return;
        last = Date.now();
        latest.current.read();
      }, Math.max(SETTLE_MS, last + GAP_MS - Date.now()));
    };
    setOpen(live.open);
    const leave = live.listen({
      event: (topic) => { if (latest.current.follows(topic)) ask(); },
      open: (now) => { setOpen(now); if (now) ask(); },
    });
    return () => { leave(); window.clearTimeout(timer); };
  }, [live]);

  const every = hold ? 0 : open && !steady ? SAFETY_MS : pollMs;
  useEffect(() => {
    if (every === 0) return undefined;
    const timer = window.setInterval(() => latest.current.read(), every);
    return () => window.clearInterval(timer);
  }, [every]);
}
