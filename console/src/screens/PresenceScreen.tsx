import type { AdminApi } from '../api/AdminApi';
import type { PresenceSubscription } from '../api/types';
import { Empty, ErrorMessage, Loading } from '../components/Status';
import { useRefreshableAsync } from '../hooks/useRefreshableAsync';
import { useLive } from '../live/useLive';
import { describeExpiry } from './RegistrationsScreen';

/** What each package tells a watcher, in the words of who set it up. */
const WATCHED: Record<PresenceSubscription['package'], { tag: string; what: string }> = {
  presence: { tag: 'Presence', what: 'presence' },
  dialog: { tag: 'Calls', what: 'calls' },
};

export function PresenceScreen({ api }: { api: AdminApi }) {
  const result = useRefreshableAsync((signal) => api.listPresenceSubscriptions(signal), [api]);
  // No event says that a subscription began or ended, so this reads on a timer.
  useLive(() => false, result.refresh, { steady: true });
  const now = Date.now() / 1000;

  return (
    <>
      <h1>Presence</h1>

      <section className="panel">
        <div className="panel-heading">
          <div>
            <h2>Who is watching whom</h2>
            <p>
              A phone with a busy lamp key for a colleague watches that colleague&apos;s calls, and one
              that shows a colleague in a buddy list watches their presence. The node each is held by
              is the one that tells the phone of a change. Phones make these themselves, so there is
              nothing to edit here.
            </p>
          </div>
          <button className="secondary-button" type="button" onClick={result.refresh} disabled={result.refreshing}>
            {result.refreshing ? 'Refreshing...' : 'Refresh'}
          </button>
        </div>

        {result.error && <ErrorMessage error={result.error} />}

        {result.loading ? <Loading /> : !result.value ? null : result.value.length === 0 ? (
          <Empty>Nobody is watching anybody. A phone with a busy lamp key or a buddy list will appear here.</Empty>
        ) : (
          <ul className="record-list">
            {result.value.map((subscription) => {
              const expiry = describeExpiry(subscription.expires_at, now);
              const { tag, what } = WATCHED[subscription.package];
              return (
                <li className="record-row" key={subscription.id}>
                  <div
                    className="record-main"
                    role="group"
                    aria-label={`${subscription.watcher} watches the ${what} of ${subscription.presentity}`}
                  >
                    <span className="record-name">{subscription.watcher}</span>
                    <span className="record-detail">Watches <code>{subscription.presentity}</code></span>
                  </div>
                  <span className="record-tag">{tag}</span>
                  {subscription.node_id && <span className="record-tag">{subscription.node_id}</span>}
                  <span className={`record-tag state-tag-${expiry.tone}`}>{expiry.label}</span>
                </li>
              );
            })}
          </ul>
        )}
      </section>
    </>
  );
}
