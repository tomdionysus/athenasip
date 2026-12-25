import type { AdminApi } from '../api/AdminApi';
import { ApiError } from '../api/errors';
import type { Presence, PresenceDialog, Subscriber } from '../api/types';
import { Modal } from '../components/Modal';
import { ErrorMessage, Loading } from '../components/Status';
import { useRefreshableAsync } from '../hooks/useRefreshableAsync';
import { topics } from '../live/topics';
import { useLive } from '../live/useLive';
import { describeExpiry } from './RegistrationsScreen';

function describeState({ basic, source }: Presence): string {
  const state = basic === 'open' ? 'Open' : 'Closed';
  if (source === 'published') return `${state}, by what its clients published`;
  return `${state}, because it is ${basic === 'open' ? '' : 'not '}registered`;
}

const CALL_STATE: Record<PresenceDialog['state'], string> = {
  trying: 'Dialling,',
  early: 'Ringing,',
  confirmed: 'In a call',
  terminated: 'Ended, a call',
};

function describeCall({ state, direction, remote }: PresenceDialog): string {
  return `${CALL_STATE[state]} ${direction === 'initiator' ? 'to' : 'from'} ${remote}`;
}

function Shown({ presence }: { presence: Presence }) {
  const now = Date.now() / 1000;
  return (
    <>
      <dl className="readout">
        <dt>Presence</dt>
        <dd>{describeState(presence)}</dd>
        <dt>Calls</dt>
        <dd>
          {presence.dialogs.length === 0 ? 'No calls.' : presence.dialogs.map((dialog) => (
            <div key={dialog.id}>{describeCall(dialog)}</div>
          ))}
        </dd>
        <dt>Published</dt>
        <dd>
          {presence.publications.length === 0 ? 'Its clients have published nothing.' : presence.publications.map((publication) => (
            <details className="document" key={publication.etag}>
              <summary><code>{publication.content_type}</code>, {describeExpiry(publication.expires_at, now).label}</summary>
              <pre className="sdp">{publication.document}</pre>
            </details>
          ))}
        </dd>
      </dl>
      <details className="document">
        <summary>What a watcher of its presence is sent</summary>
        <pre className="sdp">{presence.document}</pre>
      </details>
    </>
  );
}

/** A subscriber as its watchers are told of it. Mounted while it is open, so nothing is read before. */
export function SubscriberPresence({ api, subscriber, onClose }: { api: AdminApi; subscriber: Subscriber; onClose: () => void }) {
  const { realm, user, uri } = subscriber;
  const result = useRefreshableAsync((signal) => api.getPresence(realm, user, signal), [api, realm, user]);
  const off = result.error instanceof ApiError && result.error.code === 'presence_off';
  useLive(topics.presence(uri), result.refresh, { hold: off });

  return (
    <Modal
      open
      title={`Presence for ${user}`}
      onClose={onClose}
      actions={<button className="secondary-button" type="button" onClick={onClose}>Close</button>}
    >
      {off ? (
        <p>
          This node does not serve presence. Either <code>presence.enable</code> is off in its
          configuration, or its datastore cannot hold presence.
        </p>
      ) : result.error && <ErrorMessage error={result.error} />}
      {result.loading ? <Loading /> : !off && result.value && <Shown presence={result.value} />}
    </Modal>
  );
}
