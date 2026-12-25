// @vitest-environment jsdom
import { act, render } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { FakeAdminApi } from '../api/FakeAdminApi';
import { LiveProvider } from './LiveProvider';
import { GAP_MS, SAFETY_MS, SETTLE_MS, useLive, type LiveOptions } from './useLive';
import { topics } from './topics';

function Screen({ read, options }: { read: () => void; options?: LiveOptions }) {
  useLive(topics.trunks, read, options);
  return null;
}

const pass = (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });

async function shown(options?: LiveOptions, enabled = true) {
  const api = new FakeAdminApi();
  const watchEvents = vi.spyOn(api, 'watchEvents');
  const read = vi.fn();
  const view = render(<LiveProvider api={api} enabled={enabled}><Screen read={read} options={options} /></LiveProvider>);
  await pass(SETTLE_MS);
  return { api, read, watchEvents, view };
}

describe('useLive', () => {
  beforeEach(() => { vi.useFakeTimers(); });
  afterEach(() => { vi.useRealTimers(); });

  it('reads once when the stream opens, since what came before it was missed', async () => {
    const { read } = await shown({ pollMs: 1000 });
    expect(read).toHaveBeenCalledTimes(1);
  });

  it('reads shortly after an event it follows, and not after another', async () => {
    const { api, read } = await shown();
    await pass(GAP_MS);
    api.emit('calls/x/state', 'Connected');
    await pass(SETTLE_MS);
    expect(read).toHaveBeenCalledTimes(1);
    api.emit('trunks/changed', 'acme');
    expect(read).toHaveBeenCalledTimes(1);
    await pass(SETTLE_MS);
    expect(read).toHaveBeenCalledTimes(2);
  });

  it('makes one reading of many events, and reads the last of them', async () => {
    const { api, read } = await shown();
    await pass(GAP_MS);
    for (let sent = 0; sent < 20; sent += 1) api.emit('trunks/changed', 'acme');
    await pass(SETTLE_MS);
    expect(read).toHaveBeenCalledTimes(2);
    api.emit('trunks/changed', 'acme');
    await pass(SETTLE_MS);
    expect(read).toHaveBeenCalledTimes(2);
    await pass(GAP_MS);
    expect(read).toHaveBeenCalledTimes(3);
  });

  it('does not poll while the stream is open, but for one reading now and then', async () => {
    const { read } = await shown({ pollMs: 1000 });
    await pass(SAFETY_MS - SETTLE_MS - 1);
    expect(read).toHaveBeenCalledTimes(1);
    await pass(SETTLE_MS + 1);
    expect(read).toHaveBeenCalledTimes(2);
  });

  it('polls while there is no stream, and stops once there is one again', async () => {
    const { api, read } = await shown({ pollMs: 1000 });
    read.mockClear();
    api.dropStreams();
    await pass(0);
    await pass(3000);
    expect(read).toHaveBeenCalledTimes(3);
    await pass(2000 + SETTLE_MS + GAP_MS);
    read.mockClear();
    await pass(5000);
    expect(read).not.toHaveBeenCalled();
  });

  it('opens no stream for somebody who may not, and polls', async () => {
    const { read, watchEvents } = await shown({ pollMs: 1000 }, false);
    await pass(2000);
    expect(watchEvents).not.toHaveBeenCalled();
    expect(read).toHaveBeenCalledTimes(2);
  });

  it('reads nothing while it is held', async () => {
    const { api, read } = await shown({ pollMs: 1000, hold: true });
    api.emit('trunks/changed', 'acme');
    await pass(SAFETY_MS * 2);
    expect(read).not.toHaveBeenCalled();
  });

  it('closes the stream when the console goes', async () => {
    const { watchEvents, view } = await shown();
    view.unmount();
    expect(watchEvents.mock.calls[0][1]?.aborted).toBe(true);
  });
});

describe('the topics a screen follows', () => {
  it('leaves out a node\'s channels and transactions', () => {
    expect(topics.nodes('nodes/sip-1/status')).toBe(true);
    expect(topics.nodes('nodes/sip-1/channels/udp/192.0.2.1:5060')).toBe(false);
    expect(topics.nodes('nodes/sip-1/transactions/z9hG4bK')).toBe(false);
  });

  it('takes a registration from its status and from presence, which alone tells of a removal', () => {
    expect(topics.registrations('subscribers/sip:a@x/status')).toBe(true);
    expect(topics.registrations('presence/sip:a@x/changed')).toBe(true);
    expect(topics.registrations('calls/x/state')).toBe(false);
  });

  it('names one subscriber\'s presence as the node encodes it in a topic', () => {
    const phone = topics.presence('sip:+442079460000@example.com');
    expect(phone('presence/sip:%2B442079460000@example.com/changed')).toBe(true);
    expect(phone('presence/sip:442079460000@example.com/changed')).toBe(false);
    // The node leaves only letters, digits and : @ . - _ ~ as they are.
    expect(topics.presence('sip:o\'neil!(1)*~a/b@x')('presence/sip:o%27neil%21%281%29%2A~a%2Fb@x/changed')).toBe(true);
  });

  it('knows an ended call from one that changed', () => {
    expect(topics.calls('calls/a@b/state')).toBe(true);
    expect(topics.endedCalls('calls/a@b/state')).toBe(false);
    expect(topics.endedCalls('calls/a@b/unregister')).toBe(true);
  });
});
