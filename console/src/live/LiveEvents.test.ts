import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { ApiError } from '../api/errors';
import type { StreamSignal } from './eventStream';
import { LINGER_MS, LiveEvents, REFUSED_MS, SILENT_MS } from './LiveEvents';

interface Opened {
  say: (signal: StreamSignal) => void;
  end: (cause?: unknown) => void;
  signal: AbortSignal;
}

function made() {
  const streams: Opened[] = [];
  const live = new LiveEvents((say, signal) => new Promise<void>((resolve, reject) => {
    streams.push({ say, signal, end: (cause) => (cause === undefined ? resolve() : reject(cause)) });
  }), { set: (work, ms) => setTimeout(work, ms), clear: (timer) => clearTimeout(timer as ReturnType<typeof setTimeout>) });
  const heard: string[] = [];
  const listener = { event: (topic: string) => heard.push(topic), open: (open: boolean) => heard.push(open ? 'open' : 'closed') };
  return { live, streams, heard, listener };
}

const settled = () => vi.advanceTimersByTimeAsync(0);

describe('LiveEvents', () => {
  beforeEach(() => { vi.useFakeTimers(); });
  afterEach(() => { vi.useRealTimers(); });

  it('holds one stream for every listener, and none before the first', () => {
    const { live, streams, listener } = made();
    expect(streams).toHaveLength(0);
    live.listen(listener);
    live.listen({ ...listener });
    expect(streams).toHaveLength(1);
  });

  it('tells its listeners when the stream opens and what it carries', () => {
    const { live, streams, heard, listener } = made();
    live.listen(listener);
    expect(live.open).toBe(false);
    streams[0].say({ kind: 'open' });
    streams[0].say({ kind: 'event', topic: 'trunks/changed', data: 'acme' });
    expect(live.open).toBe(true);
    expect(heard).toEqual(['open', 'trunks/changed']);
  });

  it('outlasts a change of screen, and closes once nobody has listened for a while', async () => {
    const { live, streams, listener } = made();
    const leave = live.listen(listener);
    streams[0].say({ kind: 'open' });
    leave();
    await vi.advanceTimersByTimeAsync(LINGER_MS - 1);
    const leaveAgain = live.listen(listener);
    await vi.advanceTimersByTimeAsync(LINGER_MS);
    expect(streams).toHaveLength(1);
    expect(streams[0].signal.aborted).toBe(false);
    leaveAgain();
    await vi.advanceTimersByTimeAsync(LINGER_MS);
    expect(streams[0].signal.aborted).toBe(true);
    expect(live.open).toBe(false);
  });

  it('asks again after the time the node gave when a stream ends', async () => {
    const { live, streams, heard, listener } = made();
    live.listen(listener);
    streams[0].say({ kind: 'open' });
    streams[0].say({ kind: 'retry', ms: 3000 });
    streams[0].end();
    await settled();
    expect(heard).toEqual(['open', 'closed']);
    await vi.advanceTimersByTimeAsync(2999);
    expect(streams).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(1);
    expect(streams).toHaveLength(2);
  });

  it('waits longer when the node refused the stream, as it does past its limit', async () => {
    const { live, streams, listener } = made();
    live.listen(listener);
    streams[0].end(new ApiError('this node is already serving its limit of event streams', 503, 'too_many_streams'));
    await vi.advanceTimersByTimeAsync(REFUSED_MS - 1);
    expect(streams).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(1);
    expect(streams).toHaveLength(2);
  });

  it('gives up a stream that has gone silent, keep-alives included', async () => {
    const { live, streams, heard, listener } = made();
    live.listen(listener);
    streams[0].say({ kind: 'open' });
    await vi.advanceTimersByTimeAsync(SILENT_MS - 1);
    streams[0].say({ kind: 'alive' });
    await vi.advanceTimersByTimeAsync(SILENT_MS - 1);
    expect(streams[0].signal.aborted).toBe(false);
    await vi.advanceTimersByTimeAsync(1);
    expect(streams[0].signal.aborted).toBe(true);
    expect(heard).toEqual(['open', 'closed']);
    await vi.advanceTimersByTimeAsync(5000);
    expect(streams).toHaveLength(2);
  });

  it('hears nothing more from a stream it has given up', async () => {
    const { live, streams, heard, listener } = made();
    live.listen(listener);
    live.close();
    expect(streams[0].signal.aborted).toBe(true);
    streams[0].say({ kind: 'open' });
    streams[0].end();
    await vi.advanceTimersByTimeAsync(REFUSED_MS);
    expect(heard).toEqual([]);
    expect(streams).toHaveLength(1);
  });
});
