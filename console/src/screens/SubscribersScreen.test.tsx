// @vitest-environment jsdom
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { MemoryRouter } from 'react-router-dom';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { FakeAdminApi } from '../api/FakeAdminApi';
import { ApiError } from '../api/errors';
import { realmSubscribers, routes } from '../app/routes';
import { LiveProvider } from '../live/LiveProvider';
import { GAP_MS, SETTLE_MS } from '../live/useLive';
import { SubscribersScreen } from './SubscribersScreen';

function show(at: string, api = new FakeAdminApi()) {
  render(<MemoryRouter initialEntries={[at]}><SubscribersScreen api={api} /></MemoryRouter>);
  return api;
}

function dialogue(): HTMLElement {
  return screen.getByRole('dialog');
}

describe('SubscribersScreen', () => {
  it('asks for a realm rather than guessing one', async () => {
    show(routes.subscribers);
    expect(await screen.findByText('Choose a realm to see its subscribers.')).toBeTruthy();
  });

  it('lists a realm’s subscribers by user, with the address each one registers as', async () => {
    show(realmSubscribers('sip.athenasip.org'));
    const row = await screen.findByRole('group', { name: 'adaweb' });
    expect(row.textContent).toContain('sip:adaweb@sip.athenasip.org');
    expect(screen.queryByRole('group', { name: 'reception' })).toBeNull();
  });

  it('adds a subscriber', async () => {
    show(realmSubscribers('example.org'));
    fireEvent.click(await screen.findByRole('button', { name: 'Add a subscriber' }));
    fireEvent.change(within(dialogue()).getByLabelText('User'), { target: { value: 'sales' } });
    fireEvent.change(within(dialogue()).getByLabelText('Password'), { target: { value: 'hunter2' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Add subscriber' }));
    expect(await screen.findByRole('group', { name: 'sales' })).toBeTruthy();
  });

  it('shows a taken user against the user field', async () => {
    show(realmSubscribers('example.org'));
    fireEvent.click(await screen.findByRole('button', { name: 'Add a subscriber' }));
    fireEvent.change(within(dialogue()).getByLabelText('User'), { target: { value: 'reception' } });
    fireEvent.change(within(dialogue()).getByLabelText('Password'), { target: { value: 'x' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Add subscriber' }));
    expect(await within(dialogue()).findByRole('alert')).toHaveProperty('textContent', 'reception@example.org already exists.');
  });

  it('sets a password and deletes a subscriber', async () => {
    show(realmSubscribers('sip.athenasip.org'));
    fireEvent.click(await screen.findByRole('button', { name: 'Set password for ada' }));
    fireEvent.change(within(dialogue()).getByLabelText('New password'), { target: { value: 'new' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Change password' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());

    fireEvent.click(screen.getByRole('button', { name: 'Delete ada' }));
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Delete subscriber' }));
    await waitFor(() => expect(screen.queryByRole('group', { name: 'ada' })).toBeNull());
  });

  it('shows a subscriber’s own media profile, and none for one that takes its realm’s', async () => {
    show(realmSubscribers('sip.athenasip.org'));
    const adaweb = await screen.findByRole('group', { name: 'adaweb' });
    expect(adaweb.parentElement!.querySelector('.record-tag')?.textContent).toBe('WebRTC');
    expect(screen.getByRole('group', { name: 'ada' }).parentElement!.querySelector('.record-tag')).toBeNull();
  });

  it('sets a subscriber’s media profile, naming the realm’s as the default, and puts it back', async () => {
    const api = show(realmSubscribers('example.org'));
    fireEvent.click(await screen.findByRole('button', { name: 'Media for reception' }));
    const select = within(dialogue()).getByLabelText('Media profile');
    // example.org inherits the server's profile, which is mirror.
    expect(within(select).getByRole('option', { name: 'Realm default (mirror the caller)' })).toBeTruthy();
    fireEvent.change(select, { target: { value: 'webrtc' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Save media profile' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect((await api.listSubscribers('example.org'))[0].behaviour.media_profile).toBe('webrtc');

    fireEvent.click(await screen.findByRole('button', { name: 'Media for reception' }));
    expect(within(dialogue()).getByLabelText('Media profile')).toHaveProperty('value', 'webrtc');
    fireEvent.change(within(dialogue()).getByLabelText('Media profile'), { target: { value: '' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Save media profile' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect((await api.listSubscribers('example.org'))[0].behaviour.media_profile).toBeNull();
  });

  it('sets how a subscriber’s phone sends key presses, shows it, and puts it back', async () => {
    const api = show(realmSubscribers('example.org'));
    const tags = () => [...screen.getByRole('group', { name: 'reception' }).parentElement!.querySelectorAll('.record-tag')].map((tag) => tag.textContent);
    const choose = async (value: string) => {
      fireEvent.click(await screen.findByRole('button', { name: 'Media for reception' }));
      const select = within(dialogue()).getByLabelText('Key presses (DTMF)');
      expect(within(select).getByRole('option', { name: 'Realm default (automatic)' })).toBeTruthy();
      fireEvent.change(select, { target: { value } });
      fireEvent.click(within(dialogue()).getByRole('button', { name: 'Save media profile' }));
      await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    };
    await choose('info');
    expect((await api.listSubscribers('example.org'))[0].behaviour).toEqual({ media_profile: null, dtmf: 'info' });
    await waitFor(() => expect(tags()).toEqual(['Keys by SIP INFO']));
    await choose('');
    expect((await api.listSubscribers('example.org'))[0].behaviour.dtmf).toBeNull();
    await waitFor(() => expect(tags()).toEqual([]));
  });

  it('adds a subscriber whose phone sends its key presses as tones', async () => {
    const api = show(realmSubscribers('example.org'));
    // The new subscriber's form learns what the node takes from the realm.
    fireEvent.click(await screen.findByRole('button', { name: 'Add a subscriber' }));
    fireEvent.change(within(dialogue()).getByLabelText('User'), { target: { value: 'sales' } });
    fireEvent.change(within(dialogue()).getByLabelText('Password'), { target: { value: 'hunter2' } });
    fireEvent.change(await within(dialogue()).findByLabelText('Key presses (DTMF)'), { target: { value: 'inband' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Add subscriber' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect((await api.listSubscribers('example.org')).find(({ user }) => user === 'sales')?.behaviour.dtmf).toBe('inband');
  });

  it('neither offers nor sends key presses where the node does not report them', async () => {
    const api = new FakeAdminApi();
    const subscribers = api.listSubscribers.bind(api);
    vi.spyOn(api, 'listSubscribers').mockImplementation(async (realm, signal) => (
      (await subscribers(realm, signal)).map((subscriber) => ({ ...subscriber, behaviour: { media_profile: subscriber.behaviour.media_profile } }))));
    const realms = api.listRealms.bind(api);
    vi.spyOn(api, 'listRealms').mockImplementation(async (signal) => (
      (await realms(signal)).map((realm) => ({ ...realm, behaviour_effective: { ...realm.behaviour_effective, dtmf: undefined } }))));
    const update = vi.spyOn(api, 'updateSubscriber');
    show(realmSubscribers('example.org'), api);
    fireEvent.click(await screen.findByRole('button', { name: 'Media for reception' }));
    expect(within(dialogue()).queryByLabelText('Key presses (DTMF)')).toBeNull();
    fireEvent.change(within(dialogue()).getByLabelText('Media profile'), { target: { value: 'rtp' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Save media profile' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(JSON.parse(JSON.stringify(update.mock.calls[0][2]))).toEqual({ behaviour: { media_profile: 'rtp' } });
  });

  it('adds a subscriber with attributes, and edits them whole and alone', async () => {
    const api = new FakeAdminApi();
    const update = vi.spyOn(api, 'updateSubscriber');
    show(realmSubscribers('example.org'), api);
    const held = async () => (await api.listSubscribers('example.org')).find(({ user }) => user === 'sales')?.attributes;
    fireEvent.click(await screen.findByRole('button', { name: 'Add a subscriber' }));
    fireEvent.change(within(dialogue()).getByLabelText('User'), { target: { value: 'sales' } });
    fireEvent.change(within(dialogue()).getByLabelText('Password'), { target: { value: 'hunter2' } });
    fireEvent.change(within(dialogue()).getByLabelText('Attributes'), { target: { value: '{"caller_id": "+441632960000"}' } });
    fireEvent.click(within(dialogue()).getByRole('button', { name: 'Add subscriber' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(await held()).toEqual({ caller_id: '+441632960000' });

    fireEvent.click(await screen.findByRole('button', { name: 'Attributes for sales' }));
    const field = within(dialogue()).getByLabelText('Attributes') as HTMLTextAreaElement;
    expect(JSON.parse(field.value)).toEqual({ caller_id: '+441632960000' });
    const save = within(dialogue()).getByRole('button', { name: 'Save attributes' });
    // Nothing to save until something is changed, nor while it is not an object.
    expect(save).toHaveProperty('disabled', true);
    fireEvent.change(field, { target: { value: '{' } });
    expect(save).toHaveProperty('disabled', true);
    fireEvent.change(field, { target: { value: '{"caller_id": "+441632960001"}' } });
    fireEvent.click(save);
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(update.mock.calls.map(([, , changes]) => changes)).toEqual([{ attributes: { caller_id: '+441632960001' } }]);
    expect(await held()).toEqual({ caller_id: '+441632960001' });
  });

  it('offers no attributes on a subscriber whose node does not report them', async () => {
    const api = new FakeAdminApi();
    const list = api.listSubscribers.bind(api);
    vi.spyOn(api, 'listSubscribers').mockImplementation(async (realm, signal) => (
      (await list(realm, signal)).map((subscriber) => ({ ...subscriber, attributes: undefined }))));
    show(realmSubscribers('example.org'), api);
    expect(await screen.findByRole('button', { name: 'Media for reception' })).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Attributes for reception' })).toBeNull();
  });

  describe('presence', () => {
    afterEach(() => { vi.useRealTimers(); });

    const open = async (user: string, realm = 'sip.athenasip.org', api = new FakeAdminApi()) => {
      show(realmSubscribers(realm), api);
      fireEvent.click(await screen.findByRole('button', { name: `Presence for ${user}` }));
    };

    it('shows what a subscriber published, and its calls', async () => {
      await open('ada');
      expect(await within(dialogue()).findByText('Open, by what its clients published')).toBeTruthy();
      expect(within(dialogue()).getByText('In a call to sip:adaweb@sip.athenasip.org')).toBeTruthy();
      expect(within(dialogue()).getByText('Ringing, from sip:reception@example.org')).toBeTruthy();
      expect(within(dialogue()).getByText('application/pidf+xml')).toBeTruthy();
      expect(within(dialogue()).getAllByText(/<basic>open<\/basic>/).length).toBeGreaterThan(0);
      fireEvent.click(within(dialogue()).getByRole('button', { name: 'Close' }));
      expect(screen.queryByRole('dialog')).toBeNull();
    });

    it('says a subscriber that publishes nothing is known by its registrations', async () => {
      const api = new FakeAdminApi();
      vi.spyOn(api, 'getPresence').mockResolvedValue({
        subscriber: 'sip:reception@example.org', basic: 'closed', source: 'registrations', document: '<presence/>', publications: [], dialogs: [],
      });
      await open('reception', 'example.org', api);
      expect(await within(dialogue()).findByText('Closed, because it is not registered')).toBeTruthy();
      expect(within(dialogue()).getByText('No calls.')).toBeTruthy();
      expect(within(dialogue()).getByText('Its clients have published nothing.')).toBeTruthy();
    });

    it('says a node does not serve presence, which is a setting and not a failure', async () => {
      const api = new FakeAdminApi();
      vi.spyOn(api, 'getPresence').mockRejectedValue(new ApiError('this node does not serve presence', 404, 'presence_off'));
      await open('ada', undefined, api);
      expect(await within(dialogue()).findByText(/^This node does not serve presence\./)).toBeTruthy();
      expect(within(dialogue()).queryByRole('alert')).toBeNull();
    });

    it('shows any other failure', async () => {
      const api = new FakeAdminApi();
      vi.spyOn(api, 'getPresence').mockRejectedValue(new ApiError('no such subscriber', 404, 'not_found'));
      await open('ada', undefined, api);
      expect((await within(dialogue()).findByRole('alert')).textContent).toContain('no such subscriber');
    });

    it('is read again when the node says that subscriber changed, and no other', async () => {
      const api = new FakeAdminApi();
      const read = vi.spyOn(api, 'getPresence');
      const pass = (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });
      vi.useFakeTimers();
      render(
        <MemoryRouter initialEntries={[realmSubscribers('sip.athenasip.org')]}>
          <LiveProvider api={api} enabled><SubscribersScreen api={api} /></LiveProvider>
        </MemoryRouter>,
      );
      await pass(SETTLE_MS);
      expect(read).not.toHaveBeenCalled();
      fireEvent.click(screen.getByRole('button', { name: 'Presence for ada' }));
      await pass(GAP_MS + SETTLE_MS);
      read.mockClear();
      api.emit('presence/sip:adaweb@sip.athenasip.org/changed', '');
      await pass(GAP_MS + SETTLE_MS);
      expect(read).not.toHaveBeenCalled();
      api.emit('presence/sip:ada@sip.athenasip.org/changed', '');
      await pass(GAP_MS + SETTLE_MS);
      expect(read).toHaveBeenCalledTimes(1);
      expect(read.mock.calls[0].slice(0, 2)).toEqual(['sip.athenasip.org', 'ada']);
    });
  });

  it('says a realm that does not exist does not exist', async () => {
    show(realmSubscribers('nowhere.example.org'));
    expect(await screen.findByText('no such realm: nowhere.example.org')).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Add a subscriber' })).toBeNull();
  });
});
