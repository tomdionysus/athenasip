import { useEffect, useState } from 'react';
import type { AdminApi } from '../api/AdminApi';
import { ApiError, retryAfter } from '../api/errors';
import type { Call, CallLeg, CallRecord, CallState } from '../api/types';
import { ConfirmModal } from '../components/Modal';
import { useRefreshableAsync } from '../hooks/useRefreshableAsync';
import { useSubmit } from '../hooks/useSubmit';
import { topics } from '../live/topics';
import { useLive } from '../live/useLive';
import { Empty, ErrorMessage, Loading } from '../components/Status';

/** How often the list is read again. The counters are cumulative, so this is also the window a rate is taken over. */
export const POLL_MS = 2000;

const STATE_TONE: Record<CallState, 'ok' | 'warn' | 'down'> = {
  Initial: 'warn',
  Trying: 'warn',
  Ringing: 'warn',
  Connected: 'ok',
  Closing: 'down',
  Closed: 'down',
};

/** Who called whom: the originator first, everybody else after. */
export function callParties(call: Call): { from: string; to: string } {
  const from = call.participants.find((participant) => participant.originator);
  const others = call.participants.filter((participant) => participant !== from);
  return {
    from: from?.identity ?? 'unknown caller',
    to: others.map((participant) => participant.identity).join(', ') || 'unknown callee',
  };
}

function clock(seconds: number): string {
  return `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, '0')}`;
}

/** How long a call has been talking, or ringing when it has not been answered. */
export function callDuration(call: Call, now: number): string {
  const since = call.answered_at ?? call.created_at;
  if (!since) return '-';
  const lasted = clock(Math.max(0, Math.floor((now - Date.parse(since)) / 1000)));
  return call.answered_at ? lasted : `${lasted} unanswered`;
}

/** The trunks a call came in by and left by, each once. Several when it was forked to more than one. */
function callTrunks(call: Call): { inward: string[]; outward: string[] } {
  const named = (originator: boolean) => [...new Set(call.participants
    .filter((participant) => participant.originator === originator)
    .flatMap((participant) => participant.trunk ?? []))];
  return { inward: named(true), outward: named(false) };
}

function Trunks({ inward, outward }: { inward: string[]; outward: string[] }) {
  return (
    <>
      {inward.length > 0 && <span className="record-detail">In by trunk {inward.join(', ')}</span>}
      {outward.length > 0 && <span className="record-detail">Out by trunk {outward.join(', ')}</span>}
    </>
  );
}

export type Flow = 'moving' | 'still' | 'unreported' | 'unknown';

/**
 * What one direction of a leg did since the last poll.
 *
 * `unreported` is the engine not counting that direction, which rtpengine
 * usually does not for what it sends, and is not the same as silence.
 * `unknown` is a first sample, with nothing to compare against yet.
 */
export function flow(previous: number | undefined, current: number | undefined, sampled: boolean): Flow {
  if (current === undefined) return 'unreported';
  if (!sampled || previous === undefined) return 'unknown';
  return current > previous ? 'moving' : 'still';
}

/**
 * Whether a connected call looks like one-way audio: one direction still
 * while another moved. Every direction still is a quiet call, not a fault.
 */
export function oneWay(call: Call, previous: Call | undefined): boolean {
  if (call.state !== 'Connected' || !call.media || !previous?.media) return false;
  const flows = call.media.legs.flatMap((leg, index) => {
    const before = previous.media!.legs[index];
    return [flow(before?.packets_in, leg.packets_in, Boolean(before)), flow(before?.packets_out, leg.packets_out, Boolean(before))];
  });
  return flows.includes('still') && flows.includes('moving');
}

function count(value: number | undefined): string {
  return value === undefined ? 'not reported' : value.toLocaleString('en');
}

const FLOW_TEXT: Record<Flow, { label: string; tone?: 'ok' | 'down' }> = {
  moving: { label: 'flowing', tone: 'ok' },
  still: { label: 'nothing new', tone: 'down' },
  unreported: { label: 'not counted' },
  unknown: { label: 'first reading' },
};

function Direction({ name, packets, bytes, before }: { name: string; packets?: number; bytes?: number; before?: number | 'none' }) {
  const state = flow(before === 'none' ? undefined : before, packets, before !== undefined);
  const text = FLOW_TEXT[state];
  return (
    <span className="record-detail">
      {name}: {count(packets)}{packets !== undefined && ' packets'}
      {bytes !== undefined && `, ${bytes.toLocaleString('en')} bytes`}{' '}
      <span className={`record-tag${text.tone ? ` state-tag-${text.tone}` : ''}`}>{text.label}</span>
    </span>
  );
}

function Leg({ leg, before, index }: { leg: CallLeg; before?: CallLeg; index: number }) {
  // `undefined` is no earlier poll at all; 'none' an earlier poll without this direction.
  const prior = (value: number | undefined) => (before ? value ?? 'none' : undefined);
  return (
    <div className="record-main" role="group" aria-label={`Leg ${index + 1}`}>
      <span className="record-name">Leg {index + 1}</span>
      <Direction name="From this end" packets={leg.packets_in} bytes={leg.bytes_in} before={prior(before?.packets_in)} />
      <Direction name="To this end" packets={leg.packets_out} bytes={leg.bytes_out} before={prior(before?.packets_out)} />
    </div>
  );
}

/** Ends one call, once confirmed. `onEnding` is also called when the node says the call had already ended. */
function HangUp({ api, call, onEnding }: { api: AdminApi; call: Call; onEnding: () => void }) {
  const [asking, setAsking] = useState(false);
  const { busy, error, clearError, run } = useSubmit();
  const { from, to } = callParties(call);
  const hangUp = async () => {
    try {
      await api.hangUpCall(call.id);
    } catch (cause) {
      if (!(cause instanceof ApiError && cause.status === 404)) throw cause;
    }
  };
  return (
    <div className="record-actions">
      <button className="secondary-button danger-button" type="button" aria-label={`Hang up ${from} to ${to}`} onClick={() => setAsking(true)}>
        Hang up
      </button>
      <ConfirmModal
        open={asking}
        title="Hang up this call?"
        confirmLabel="Hang up"
        destructive
        busy={busy}
        onCancel={() => { clearError(); setAsking(false); }}
        onConfirm={() => { void run(hangUp).then((done) => { if (done) onEnding(); }); }}
      >
        <p>The call from <strong>{from}</strong> to <strong>{to}</strong> ends at once for everybody on it.</p>
        {error && <p className="error-message" role="alert">{error}</p>}
      </ConfirmModal>
    </div>
  );
}

function CallRow({ api, call, previous, now, mayHangUp }: { api: AdminApi; call: Call; previous?: Call; now: number; mayHangUp: boolean }) {
  const [ending, setEnding] = useState(false);
  const { from, to } = callParties(call);
  const tone = STATE_TONE[call.state] ?? 'warn';
  const faulty = oneWay(call, previous);
  return (
    <li className="record-row call-row">
      <div className="record-main" role="group" aria-label={call.id}>
        <span className="record-name">
          <span className={`state-dot state-${tone}`} aria-hidden="true" />
          {from} to {to}
        </span>
        <Trunks {...callTrunks(call)} />
        <span className="record-detail">Call-ID <code>{call.id}</code></span>
        {call.media && call.media.idle_seconds !== null && call.media.idle_seconds >= 5 && (
          <span className="record-detail">No media in either direction for {call.media.idle_seconds}s.</span>
        )}
      </div>
      <span className={`record-tag state-tag-${tone}`}>{call.state}</span>
      <span className="record-tag">{callDuration(call, now)}</span>
      <span className="record-tag">{call.media ? `Relayed: ${call.media.engine}` : 'Not relayed'}</span>
      {faulty && <span className="record-tag state-tag-down">One-way audio</span>}
      {ending && <span className="record-tag state-tag-warn">Ending</span>}
      {/* Only its caller can end a call that has not been answered. */}
      {mayHangUp && !ending && call.answered_at && <HangUp api={api} call={call} onEnding={() => setEnding(true)} />}
      {call.media && call.media.legs.length > 0 && (
        <div className="call-legs">
          {call.media.legs.map((leg, index) => (
            <Leg key={index} leg={leg} before={previous?.media?.legs[index]} index={index} />
          ))}
        </div>
      )}
    </li>
  );
}

function EndedCallRow({ record }: { record: CallRecord }) {
  return (
    <li className="record-row">
      <div className="record-main" role="group" aria-label={`Ended call ${record.id}`}>
        <span className="record-name">{record.caller || 'unknown caller'} to {record.callee || 'unknown callee'}</span>
        {record.ended_at && <span className="record-detail">Ended {new Date(record.ended_at).toLocaleString()}</span>}
        <Trunks
          inward={record.caller_trunk ? [record.caller_trunk] : []}
          outward={record.callee_trunk ? [record.callee_trunk] : []}
        />
        {record.nodes.length > 0 && <span className="record-detail">Carried by {record.nodes.join(', ')}</span>}
        <span className="record-detail">Call-ID <code>{record.id}</code></span>
      </div>
      {/* A duration of 0 is also a call answered and hung up within the second. */}
      <span className="record-tag">{record.answered_at ? clock(record.duration) : 'Not answered'}</span>
    </li>
  );
}

/** The newest calls that have ended, from the whole cluster, read again whenever `ended` changes. */
function EndedCalls({ api, ended }: { api: AdminApi; ended: number }) {
  const result = useRefreshableAsync((signal) => api.listCallRecords(undefined, signal), [api]);
  const { refresh } = result;
  // This node's own ended calls are also seen to go from the live list, which is all there is without a stream.
  useLive(topics.endedCalls, refresh, { pollMs: 0 });
  const [seen, setSeen] = useState(ended);
  useEffect(() => {
    if (ended === seen) return;
    setSeen(ended);
    refresh();
  }, [ended, seen, refresh]);

  return (
    <section className="panel">
      <div className="panel-heading">
        <div>
          <h2>Ended calls</h2>
          <p>The last hundred calls to end, on any node, newest first. A call that never rang is not kept.</p>
        </div>
        <button className="secondary-button" type="button" aria-label="Refresh ended calls" onClick={refresh} disabled={result.refreshing}>
          {result.refreshing ? 'Refreshing...' : 'Refresh'}
        </button>
      </div>

      {result.error && <ErrorMessage error={result.error} />}
      {!result.value ? (result.loading && <Loading />) : result.value.length === 0 ? (
        <Empty>No ended calls on record.</Empty>
      ) : (
        <ul className="record-list">
          {result.value.map((record) => <EndedCallRow key={record.id} record={record} />)}
        </ul>
      )}
    </section>
  );
}

/** The time now, drawn again every second while `running`, so a call's length moves between readings. */
function useNow(running: boolean): number {
  const [, tick] = useState(0);
  useEffect(() => {
    if (!running) return undefined;
    const timer = window.setInterval(() => tick((count) => count + 1), 1000);
    return () => window.clearInterval(timer);
  }, [running]);
  return Date.now();
}

/**
 * The calls this node is carrying, read when the event stream says one changed,
 * and every `POLL_MS` while there is no stream or a relayed call is live.
 *
 * The node's counters are cumulative, so flow is the difference between two
 * readings. Legs are not matched to participants: the API does not say which
 * is whose. `mayHangUp` is whether the user may end them.
 */
export function CallsScreen({ api, mayHangUp = false }: { api: AdminApi; mayHangUp?: boolean }) {
  const result = useRefreshableAsync((signal) => api.listCalls(signal), [api]);
  const { refresh } = result;
  const [samples, setSamples] = useState<{ current?: Call[]; previous?: Call[]; ended: number }>({ ended: 0 });
  if (result.value !== samples.current) {
    const live = new Set(result.value?.map((call) => call.id));
    const gone = result.value ? (samples.current ?? []).filter((call) => !live.has(call.id)).length : 0;
    setSamples({ current: result.value, previous: samples.current, ended: samples.ended + gone });
  }

  // Events carry no counters, and flow needs two readings a fixed time apart: a relayed call is polled whatever else.
  const relayed = result.value?.some((call) => call.media) ?? false;
  // A 429 holds the readings for as long as the node asked, then reads once and resumes.
  const holdFor = retryAfter(result.error);
  useLive(topics.calls, refresh, { pollMs: POLL_MS, steady: relayed, hold: holdFor !== undefined });
  useEffect(() => {
    if (holdFor === undefined) return undefined;
    const timer = window.setTimeout(refresh, holdFor * 1000);
    return () => window.clearTimeout(timer);
  }, [refresh, holdFor]);

  const now = useNow((result.value?.length ?? 0) > 0);
  const previous = new Map((samples.previous ?? []).map((call) => [call.id, call]));

  return (
    <>
      <h1>Calls</h1>

      <section className="panel">
        <div className="panel-heading">
          <div>
            <h2>Live calls</h2>
            <p>
              The calls this node is carrying now, updated as they change. A call that has
              ended drops off. For a relayed call, each leg is one end of the media as the engine
              sees it: what arrived from that end and what the engine sent to it. One-way audio
              is one of those standing still while the rest of the call moves.
            </p>
          </div>
          <button className="secondary-button" type="button" onClick={refresh} disabled={result.refreshing}>
            {result.refreshing ? 'Refreshing...' : 'Refresh'}
          </button>
        </div>

        {result.error && <ErrorMessage error={result.error} />}

        {result.loading ? <Loading /> : !result.value ? null : result.value.length === 0 ? (
          <Empty>No calls in progress.</Empty>
        ) : (
          <ul className="record-list">
            {result.value.map((call) => (
              <CallRow key={call.id} api={api} call={call} previous={previous.get(call.id)} now={now} mayHangUp={mayHangUp} />
            ))}
          </ul>
        )}
      </section>

      <EndedCalls api={api} ended={samples.ended} />
    </>
  );
}
