// @vitest-environment jsdom
import { act, fireEvent, render, screen, within } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { ApiError } from '../api/errors';
import { FakeAdminApi } from '../api/FakeAdminApi';
import type { Call } from '../api/types';
import { LiveProvider } from '../live/LiveProvider';
import { GAP_MS, SETTLE_MS } from '../live/useLive';
import { CallsScreen, POLL_MS, callDuration, callParties, flow, oneWay } from './CallsScreen';

function call(overrides: Partial<Call> = {}): Call {
  return {
    id: 'c1@host',
    state: 'Connected',
    created_at: '2026-10-01T10:00:00.000Z',
    answered_at: '2026-10-01T10:00:05.000Z',
    participants: [
      { identity: 'sip:a@x', originator: true, profile: 'plain-rtp' },
      { identity: 'sip:b@x', originator: false, profile: 'webrtc' },
    ],
    media: { engine: 'builtin', idle_seconds: 0, legs: [{ participant: null, packets_in: 100, packets_out: 100 }] },
    ...overrides,
  };
}

function legs(...given: Array<{ packets_in?: number; packets_out?: number }>): Call {
  return call({ media: { engine: 'builtin', idle_seconds: 0, legs: given.map((leg) => ({ participant: null, ...leg })) } });
}

describe('callParties', () => {
  it('puts the originator first, whatever order the node lists them in', () => {
    const reversed = call({ participants: [...call().participants].reverse() });
    expect(callParties(reversed)).toEqual({ from: 'sip:a@x', to: 'sip:b@x' });
  });
});

describe('callDuration', () => {
  it('counts from the answer, and from the start for a call still ringing', () => {
    const now = Date.parse('2026-10-01T10:01:10.000Z');
    expect(callDuration(call(), now)).toBe('1:05');
    expect(callDuration(call({ answered_at: null, state: 'Ringing' }), now)).toBe('1:10 unanswered');
  });
});

describe('flow', () => {
  it('tells a direction the engine does not count from one standing still', () => {
    expect(flow(10, undefined, true)).toBe('unreported');
    expect(flow(10, 10, true)).toBe('still');
    expect(flow(10, 20, true)).toBe('moving');
    expect(flow(undefined, 20, false)).toBe('unknown');
  });
});

describe('oneWay', () => {
  it('flags one direction still while another moves', () => {
    expect(oneWay(legs({ packets_in: 200, packets_out: 100 }), legs({ packets_in: 100, packets_out: 100 }))).toBe(true);
  });

  it('does not flag a quiet call, a first reading, or a direction the engine does not count', () => {
    expect(oneWay(legs({ packets_in: 100, packets_out: 100 }), legs({ packets_in: 100, packets_out: 100 }))).toBe(false);
    expect(oneWay(legs({ packets_in: 200, packets_out: 100 }), undefined)).toBe(false);
    // rtpengine: only what each end sent.
    expect(oneWay(legs({ packets_in: 200 }, { packets_in: 200 }), legs({ packets_in: 100 }, { packets_in: 100 }))).toBe(false);
  });

  it('flags one end that stopped sending when the engine counts only what each end sent', () => {
    // rtpengine: the only comparison there is, one end's in against another's.
    expect(oneWay(legs({ packets_in: 200 }, { packets_in: 100 }), legs({ packets_in: 100 }, { packets_in: 100 }))).toBe(true);
  });

  it('does not flag a call that is not connected', () => {
    const ringing = (c: Call) => ({ ...c, state: 'Ringing' as const });
    expect(oneWay(ringing(legs({ packets_in: 200, packets_out: 100 })), ringing(legs({ packets_in: 100, packets_out: 100 })))).toBe(false);
  });
});

describe('CallsScreen', () => {
  afterEach(() => { vi.useRealTimers(); });

  it('lists the live calls, relayed or not', async () => {
    // Only the poll is held, so a slow first render cannot take a second reading.
    vi.useFakeTimers({ toFake: ['setInterval'] });
    render(<CallsScreen api={new FakeAdminApi()} />);
    const relayed = await screen.findByRole('group', { name: 'a84b4c76e66710@192.168.1.24' });
    expect(relayed.textContent).toContain('sip:ada@sip.athenasip.org to sip:adaweb@sip.athenasip.org');
    expect(screen.getByText('Relayed: builtin')).toBeTruthy();
    expect(screen.getByText('Not relayed')).toBeTruthy();
    expect(screen.getAllByText('first reading').length).toBeGreaterThan(0);
  });

  it('reads again on its own, and calls out the leg that hears nothing', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    render(<CallsScreen api={new FakeAdminApi()} />);
    await screen.findByText('Relayed: builtin');
    await act(async () => { await vi.advanceTimersByTimeAsync(POLL_MS); });
    expect(await screen.findByText('One-way audio')).toBeTruthy();
    const leg = screen.getByRole('group', { name: 'Leg 2' });
    expect(within(leg).getByText('nothing new')).toBeTruthy();
  });

  it('drops a call that has ended at the next reading', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    const api = new FakeAdminApi();
    render(<CallsScreen api={api} />);
    await screen.findByText('Not relayed');
    api.endCallElsewhere('3848276298220188511@203.0.113.40');
    await act(async () => { await vi.advanceTimersByTimeAsync(POLL_MS); });
    expect(screen.queryByText('Not relayed')).toBeNull();
  });

  it('names the trunk a live call came in or went out by, and none for a call that used none', async () => {
    vi.useFakeTimers({ toFake: ['setInterval'] });
    const api = new FakeAdminApi();
    const [a, b] = call().participants;
    vi.spyOn(api, 'listCalls').mockResolvedValue([
      call({ id: 'out@x', participants: [{ ...a, trunk: null }, { ...b, trunk: 'acme' }] }),
      call({ id: 'in@x', participants: [{ ...a, trunk: 'backup' }, { ...b, trunk: null }] }),
      call({ id: 'neither@x', participants: [{ ...a, trunk: null }, { ...b, trunk: null }] }),
      // A node older than trunks does not say.
      call({ id: 'old@x' }),
    ]);
    render(<CallsScreen api={api} />);
    expect((await screen.findByRole('group', { name: 'out@x' })).textContent).toContain('Out by trunk acme');
    expect(screen.getByRole('group', { name: 'in@x' }).textContent).toContain('In by trunk backup');
    expect(screen.getByRole('group', { name: 'neither@x' }).textContent).not.toContain('trunk');
    expect(screen.getByRole('group', { name: 'old@x' }).textContent).not.toContain('trunk');
  });

  it('lists the calls that have ended, with how long they lasted and the trunk they used', async () => {
    vi.useFakeTimers({ toFake: ['setInterval'] });
    const api = new FakeAdminApi();
    const record = {
      created_at: '2026-10-01T10:00:00.000Z', ended_at: '2026-10-01T10:03:10.000Z',
      caller: 'sip:a@x', callee: 'sip:+15550100@carrier.example', nodes: ['node-a', 'node-b'], media_engine: null,
    };
    vi.spyOn(api, 'listCallRecords').mockResolvedValue([
      { ...record, id: 'talked@x', answered_at: '2026-10-01T10:00:05.000Z', duration: 185, caller_trunk: null, callee_trunk: 'acme' },
      { ...record, id: 'missed@x', answered_at: null, duration: 0 },
      // Answered and hung up within the second.
      { ...record, id: 'brief@x', answered_at: '2026-10-01T10:03:10.000Z', duration: 0, caller_trunk: 'backup', callee_trunk: null },
    ]);
    render(<CallsScreen api={api} />);
    const talked = (await screen.findByRole('group', { name: 'Ended call talked@x' })).closest('li')!;
    expect(talked.textContent).toContain('sip:a@x to sip:+15550100@carrier.example');
    expect(talked.textContent).toContain('3:05');
    expect(talked.textContent).toContain('Out by trunk acme');
    expect(talked.textContent).toContain('node-a, node-b');
    const missed = screen.getByRole('group', { name: 'Ended call missed@x' }).closest('li')!;
    expect(missed.textContent).toContain('Not answered');
    expect(missed.textContent).not.toContain('trunk');
    const brief = screen.getByRole('group', { name: 'Ended call brief@x' }).closest('li')!;
    expect(brief.textContent).toContain('0:00');
    expect(brief.textContent).toContain('In by trunk backup');
  });

  it('reads the ended calls again when a live one ends, and not at every poll', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    const api = new FakeAdminApi();
    const listCallRecords = vi.spyOn(api, 'listCallRecords');
    render(<CallsScreen api={api} />);
    await screen.findByText('Not relayed');
    await act(async () => { await vi.advanceTimersByTimeAsync(POLL_MS * 2); });
    expect(listCallRecords).toHaveBeenCalledTimes(1);
    api.endCallElsewhere('3848276298220188511@203.0.113.40');
    await act(async () => { await vi.advanceTimersByTimeAsync(POLL_MS * 2); });
    expect(listCallRecords).toHaveBeenCalledTimes(2);
  });

  describe('hanging up', () => {
    const NAME = 'Hang up sip:a@x to sip:b@x';

    /** Holds the poll and shows one connected call, so only the test moves things on. */
    async function open(api: FakeAdminApi) {
      vi.useFakeTimers({ toFake: ['setInterval'] });
      vi.spyOn(api, 'listCalls').mockResolvedValue([call()]);
      render(<CallsScreen api={api} mayHangUp />);
      fireEvent.click(await screen.findByRole('button', { name: NAME }));
    }

    it('is offered on answered calls only, and only to somebody who may', async () => {
      vi.useFakeTimers({ toFake: ['setInterval'] });
      const api = new FakeAdminApi();
      vi.spyOn(api, 'listCalls').mockResolvedValue([call(), call({ id: 'ringing@x', state: 'Ringing', answered_at: null })]);
      const { unmount } = render(<CallsScreen api={api} mayHangUp />);
      await screen.findByRole('group', { name: 'ringing@x' });
      expect(screen.getAllByRole('button', { name: /^Hang up/ })).toHaveLength(1);
      unmount();
      render(<CallsScreen api={api} mayHangUp={false} />);
      await screen.findByRole('group', { name: 'ringing@x' });
      expect(screen.queryByRole('button', { name: /^Hang up/ })).toBeNull();
    });

    it('asks first, then marks the call as ending until it leaves the list', async () => {
      const api = new FakeAdminApi();
      const hangUp = vi.spyOn(api, 'hangUpCall').mockResolvedValue(undefined);
      await open(api);
      expect(hangUp).not.toHaveBeenCalled();
      fireEvent.click(screen.getByRole('button', { name: 'Hang up' }));
      expect(await screen.findByText('Ending')).toBeTruthy();
      expect(hangUp).toHaveBeenCalledExactlyOnceWith('c1@host');
      expect(screen.queryByRole('button', { name: /^Hang up/ })).toBeNull();
    });

    it('takes a call that had already ended as done', async () => {
      const api = new FakeAdminApi();
      vi.spyOn(api, 'hangUpCall').mockRejectedValue(new ApiError('no live call with that Call-ID', 404, 'not_found'));
      await open(api);
      fireEvent.click(screen.getByRole('button', { name: 'Hang up' }));
      expect(await screen.findByText('Ending')).toBeTruthy();
      expect(screen.queryByRole('alert')).toBeNull();
    });

    it('shows what the node refused', async () => {
      const api = new FakeAdminApi();
      vi.spyOn(api, 'hangUpCall').mockRejectedValue(new ApiError('the node is shutting down', 503, 'unavailable'));
      await open(api);
      fireEvent.click(screen.getByRole('button', { name: 'Hang up' }));
      expect((await screen.findByRole('alert')).textContent).toContain('the node is shutting down');
      expect(screen.queryByText('Ending')).toBeNull();
    });
  });

  describe('with an event stream', () => {
    const RELAYED = 'a84b4c76e66710@192.168.1.24';
    const RINGING = '3848276298220188511@203.0.113.40';
    const pass = (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });
    const live = async (api: FakeAdminApi) => {
      vi.useFakeTimers();
      render(<LiveProvider api={api} enabled><CallsScreen api={api} /></LiveProvider>);
      await pass(SETTLE_MS);
      await pass(GAP_MS);
    };

    it('reads the calls when the node says something of one, and does not poll', async () => {
      const api = new FakeAdminApi();
      api.endCallElsewhere(RELAYED);
      const listCalls = vi.spyOn(api, 'listCalls');
      await live(api);
      listCalls.mockClear();
      await pass(POLL_MS * 5);
      expect(listCalls).not.toHaveBeenCalled();
      api.endCallElsewhere(RINGING);
      await pass(SETTLE_MS);
      expect(listCalls).toHaveBeenCalledTimes(1);
      expect(screen.getByText('No calls in progress.')).toBeTruthy();
    });

    it('keeps its two readings a fixed time apart while a relayed call is live', async () => {
      // Two readings close together would show a flowing direction as still.
      const api = new FakeAdminApi();
      const listCalls = vi.spyOn(api, 'listCalls');
      await live(api);
      listCalls.mockClear();
      api.emit(`calls/${RELAYED}/state`, 'Connected');
      await pass(POLL_MS * 3);
      expect(listCalls).toHaveBeenCalledTimes(3);
      expect(screen.getByText('One-way audio')).toBeTruthy();
    });

    it('keeps the time a call has lasted moving between readings', async () => {
      const api = new FakeAdminApi();
      api.endCallElsewhere(RELAYED);
      await live(api);
      const lasted = () => screen.getByText(/ unanswered$/).textContent;
      const before = lasted();
      await pass(3000);
      expect(lasted()).not.toBe(before);
    });

    it('reads the ended calls when a call ends on any node', async () => {
      const api = new FakeAdminApi();
      const listCallRecords = vi.spyOn(api, 'listCallRecords');
      await live(api);
      listCallRecords.mockClear();
      api.emit('calls/elsewhere@x/state', 'Connected');
      await pass(GAP_MS + SETTLE_MS);
      expect(listCallRecords).not.toHaveBeenCalled();
      api.emit('calls/elsewhere@x/unregister', 'elsewhere@x');
      await pass(SETTLE_MS);
      expect(listCallRecords).toHaveBeenCalledTimes(1);
    });
  });

  it('stops polling for as long as a 429 asks, then reads again', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    const api = new FakeAdminApi();
    const listCalls = vi.spyOn(api, 'listCalls').mockRejectedValueOnce(new ApiError('too many requests', 429, undefined, 10));
    render(<CallsScreen api={api} />);
    expect(await screen.findByText('The node is limiting requests. Try again in 10 seconds.')).toBeTruthy();
    await act(async () => { await vi.advanceTimersByTimeAsync(POLL_MS * 4); });
    expect(listCalls).toHaveBeenCalledTimes(1);
    await act(async () => { await vi.advanceTimersByTimeAsync(10_000 - POLL_MS * 4); });
    expect(listCalls).toHaveBeenCalledTimes(2);
    expect(await screen.findByText('Not relayed')).toBeTruthy();
  });
});
