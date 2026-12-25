import { useCallback, useState } from 'react';
import type { AdminApi } from '../api/AdminApi';
import { isConflict } from '../api/errors';
import type { Trunk } from '../api/types';
import { TRUNK_EXPIRES_MAX, TRUNK_EXPIRES_MIN } from '../api/types';
import { AttributesField } from '../components/AttributesField';
import { ConfirmModal, FormModal } from '../components/Modal';
import { Empty, ErrorMessage, Loading } from '../components/Status';
import { useRefreshableAsync } from '../hooks/useRefreshableAsync';
import { useSubmit } from '../hooks/useSubmit';
import { topics } from '../live/topics';
import { useLive } from '../live/useLive';
import { parseAttributes } from '../components/attributes';
import { createTrunk, describeRegistration, trunkChanges, trunkForm, trunkProblem, type TrunkForm } from '../trunks/trunk';

/** Adds a trunk, or changes the one given. */
function TrunkDialogue({ api, trunk, onClose, onSaved }: {
  api: AdminApi;
  trunk?: Trunk;
  onClose: () => void;
  onSaved: () => void;
}) {
  // What the form started from: a refresh of the list meanwhile must not turn somebody else's change into ours.
  const [original] = useState(trunk);
  const [form, setForm] = useState<TrunkForm>(() => trunkForm(trunk));
  const { busy, error, failure, clearError, run } = useSubmit();
  const taken = isConflict(failure);
  const change = (changes: Partial<TrunkForm>) => setForm((current) => ({ ...current, ...changes }));
  const problem = trunkProblem(form);
  const started = Boolean(form.name.trim() && form.uri.trim());

  const text = (label: string, field: 'uri' | 'proxy' | 'username' | 'contactUser' | 'tlsCa') => (
    <label className="field">
      <span>{label}</span>
      <input
        type="text"
        value={form[field]}
        disabled={busy}
        autoComplete="off"
        spellCheck={false}
        onChange={(event) => {
          const entered = event.target.value;
          setForm((current) => { const next = { ...current }; next[field] = entered; return next; });
        }}
      />
    </label>
  );

  const submit = () => {
    const save = async () => {
      if (!original) return api.createTrunk(createTrunk(form));
      const changes = trunkChanges(original, form);
      return Object.keys(changes).length === 0 ? original : api.updateTrunk(original.name, changes);
    };
    void run(save).then((saved) => {
      if (!saved) return;
      onSaved();
      onClose();
    });
  };

  return (
    <FormModal
      open
      title={original ? `Edit ${original.name}` : 'Add a trunk'}
      submitLabel={original ? 'Save trunk' : 'Add trunk'}
      busy={busy}
      submitDisabled={problem !== undefined}
      error={taken ? undefined : error}
      onSubmit={submit}
      onCancel={() => { clearError(); onClose(); }}
    >
      {!original && (
        <>
          <label className="field">
            <span>Name</span>
            <input
              type="text"
              value={form.name}
              disabled={busy}
              autoComplete="off"
              spellCheck={false}
              aria-invalid={taken || undefined}
              onChange={(event) => { change({ name: event.target.value }); if (taken) clearError(); }}
            />
            {taken && <span className="field-error" role="alert">{error}</span>}
          </label>
          <p className="field-hint">What a routing script calls it. It cannot be changed later, and ignores case.</p>
        </>
      )}
      {text('SIP URI', 'uri')}
      <p className="field-hint">The carrier or PBX, such as sip:sip.carrier.example;transport=tls.</p>
      {text('Outbound proxy', 'proxy')}
      <p className="field-hint">A sip: or sips: URI, where its requests are sent if not where the URI above says. Usually empty.</p>

      <fieldset className="policy-fieldset">
        <legend>Credentials</legend>
        {text('Username', 'username')}
        <label className="field">
          <span>{original?.password_set ? 'New password' : 'Password'}</span>
          <input
            type="password"
            value={form.password}
            disabled={busy || form.removePassword}
            autoComplete="new-password"
            onChange={(event) => change({ password: event.target.value })}
          />
        </label>
        {original?.password_set && (
          <>
            <p className="field-hint">One is held, and is never shown. Leave this empty to keep it.</p>
            <label className="checkbox-field">
              <input type="checkbox" checked={form.removePassword} disabled={busy} onChange={(event) => change({ removePassword: event.target.checked })} />
              <span>Remove the password</span>
            </label>
          </>
        )}
      </fieldset>

      <fieldset className="policy-fieldset">
        <legend>Registration</legend>
        <label className="checkbox-field">
          <input type="checkbox" checked={form.register} disabled={busy} onChange={(event) => change({ register: event.target.checked })} />
          <span>Register to it</span>
        </label>
        <p className="field-hint">For a service that sends calls to where it is registered from. One that sends them to a fixed address needs none.</p>
        <label className="field">
          <span>Registration seconds</span>
          <input
            type="number"
            min={TRUNK_EXPIRES_MIN}
            max={TRUNK_EXPIRES_MAX}
            value={form.expires}
            disabled={busy}
            onChange={(event) => change({ expires: event.target.value })}
          />
        </label>
        {text('Contact user', 'contactUser')}
        <p className="field-hint">The user its calls are sent to. The username where empty.</p>
      </fieldset>

      <label className="field">
        <span>Inbound addresses</span>
        <textarea rows={3} value={form.inbound} disabled={busy} spellCheck={false} onChange={(event) => change({ inbound: event.target.value })} />
      </label>
      <p className="field-hint">
        One address or CIDR range to a line. A request from any of them is taken as this trunk&apos;s, with no
        password asked for, so list only what the service gives as its own.
      </p>

      <fieldset className="policy-fieldset">
        <legend>TLS</legend>
        {text('CA file', 'tlsCa')}
        <p className="field-hint">A path on each node. The system&apos;s certificate authorities where empty.</p>
        <label className="checkbox-field">
          <input type="checkbox" checked={form.allowRsa} disabled={busy} onChange={(event) => change({ allowRsa: event.target.checked })} />
          <span>Accept an RSA certificate</span>
        </label>
        <p className="field-hint">Refused unless ticked. Only for a service that has no other kind.</p>
      </fieldset>

      <AttributesField value={form.attributes} busy={busy} onChange={(attributes) => change({ attributes })} />
      {started && problem && !('problem' in parseAttributes(form.attributes)) && <p className="field-hint field-problem">{problem}</p>}
    </FormModal>
  );
}

function TrunkRow({ api, trunk, nowSeconds, onChanged }: { api: AdminApi; trunk: Trunk; nowSeconds: number; onChanged: () => void }) {
  const [dialogue, setDialogue] = useState<'edit' | 'delete'>();
  const { busy, error, clearError, run } = useSubmit();
  const close = () => { clearError(); setDialogue(undefined); };
  const { label, tone } = describeRegistration(trunk, nowSeconds);
  const { registration } = trunk;

  return (
    <li className="record-row">
      <div className="record-main" role="group" aria-label={trunk.name}>
        <span className="record-name">
          {tone && <span className={`state-dot state-${tone}`} aria-hidden="true" />}
          {trunk.name}
        </span>
        <span className="record-detail">{trunk.uri}{trunk.proxy && ` through ${trunk.proxy}`}</span>
        <span className="record-detail">
          {trunk.username ? `Signs as ${trunk.username}${trunk.password_set ? '' : ', with no password'}` : 'No credentials'}
          {trunk.inbound_addresses.length > 0 && `; calls from ${trunk.inbound_addresses.join(', ')}`}
        </span>
        {registration && (
          <span className="record-detail">
            {registration.detail && `${registration.detail}. `}
            {`By ${registration.node}, ${new Date(registration.at).toLocaleString()}`}
            {registration.state === 'registered' && `, until ${new Date(registration.expires_at * 1000).toLocaleTimeString()}`}
          </span>
        )}
      </div>
      <span className={`record-tag${tone ? ` state-tag-${tone}` : ''}`}>{label}</span>
      {trunk.tls_allow_rsa && <span className="record-tag state-tag-warn">RSA accepted</span>}
      <div className="record-actions">
        <button className="secondary-button" type="button" aria-label={`Edit ${trunk.name}`} onClick={() => setDialogue('edit')}>Edit</button>
        <button className="secondary-button danger-button" type="button" aria-label={`Delete ${trunk.name}`} onClick={() => setDialogue('delete')}>
          Delete
        </button>
      </div>

      {dialogue === 'edit' && <TrunkDialogue api={api} trunk={trunk} onClose={close} onSaved={onChanged} />}
      <ConfirmModal
        open={dialogue === 'delete'}
        title={`Delete ${trunk.name}?`}
        confirmLabel="Delete trunk"
        destructive
        busy={busy}
        onCancel={close}
        onConfirm={() => {
          void run(() => api.deleteTrunk(trunk.name)).then((done) => {
            if (!done) return;
            onChanged();
            close();
          });
        }}
      >
        <p>
          Calls can no longer leave by <strong>{trunk.name}</strong> or arrive from it, and a routing script that
          names it will not find it. Its password goes with it. This cannot be undone.
        </p>
        {error && <p className="error-message" role="alert">{error}</p>}
      </ConfirmModal>
    </li>
  );
}

/** The services this cluster's calls leave by and arrive from. */
export function TrunksScreen({ api }: { api: AdminApi }) {
  const result = useRefreshableAsync((signal) => api.listTrunks(signal), [api]);
  const refresh = result.refresh;
  useLive(topics.trunks, refresh);
  const onChanged = useCallback(() => refresh(), [refresh]);
  const [adding, setAdding] = useState(false);
  const now = Date.now() / 1000;

  return (
    <>
      <h1>Trunks</h1>

      <section className="panel">
        <div className="panel-heading">
          <div>
            <h2>Connections to other services</h2>
            <p>
              A trunk is a carrier, or another PBX, that calls leave by and arrive from. Adding one does not send
              calls to it: the routing policy decides which calls use it. Every node of the cluster has the same trunks.
            </p>
          </div>
          <button className="secondary-button" type="button" onClick={result.refresh} disabled={result.refreshing}>
            {result.refreshing ? 'Refreshing...' : 'Refresh'}
          </button>
        </div>

        {result.error && <ErrorMessage error={result.error} />}
        {!result.value ? (result.loading && <Loading />) : (
          <>
            <div className="panel-actions">
              <button className="primary-button" type="button" onClick={() => setAdding(true)}>Add a trunk</button>
            </div>
            {adding && <TrunkDialogue api={api} onClose={() => setAdding(false)} onSaved={onChanged} />}
            {result.value.length === 0 ? (
              <Empty>No trunks yet. Without one, calls reach only this cluster&apos;s own subscribers and what its routing policy names itself.</Empty>
            ) : (
              <ul className="record-list">
                {result.value.map((trunk) => (
                  <TrunkRow key={trunk.name} api={api} trunk={trunk} nowSeconds={now} onChanged={onChanged} />
                ))}
              </ul>
            )}
          </>
        )}
      </section>
    </>
  );
}
