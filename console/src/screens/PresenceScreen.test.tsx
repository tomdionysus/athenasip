// @vitest-environment jsdom
import { act, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { FakeAdminApi } from '../api/FakeAdminApi';
import { ApiError } from '../api/errors';
import { LiveProvider } from '../live/LiveProvider';
import { NO_STREAM_MS } from '../live/useLive';
import { PresenceScreen } from './PresenceScreen';

describe('PresenceScreen', () => {
  afterEach(() => { vi.useRealTimers(); });

  it('says who watches whom, for what, on which node and for how long', async () => {
    render(<PresenceScreen api={new FakeAdminApi()} />);
    const presence = await screen.findByRole('group', { name: 'sip:ada@sip.athenasip.org watches the presence of sip:adaweb@sip.athenasip.org' });
    expect(presence.parentElement!.textContent).toContain('Presence');
    expect(presence.parentElement!.textContent).toContain('sip-0001');
    expect(presence.parentElement!.textContent).toMatch(/\d+m left/);
    const calls = screen.getByRole('group', { name: 'sip:reception@example.org watches the calls of sip:ada@sip.athenasip.org' });
    expect(calls.parentElement!.textContent).toContain('Calls');
  });

  it('says so when nobody is watching', async () => {
    const api = new FakeAdminApi();
    vi.spyOn(api, 'listPresenceSubscriptions').mockResolvedValue([]);
    render(<PresenceScreen api={api} />);
    expect(await screen.findByText(/^Nobody is watching anybody\./)).toBeTruthy();
  });

  it('shows what the node refused', async () => {
    const api = new FakeAdminApi();
    vi.spyOn(api, 'listPresenceSubscriptions').mockRejectedValue(new ApiError('the store is away', 500, 'datastore_error'));
    render(<PresenceScreen api={api} />);
    expect((await screen.findByRole('alert')).textContent).toContain('the store is away');
  });

  it('polls with the event stream open, since no event tells of a subscription', async () => {
    vi.useFakeTimers();
    const api = new FakeAdminApi();
    const list = vi.spyOn(api, 'listPresenceSubscriptions');
    render(<LiveProvider api={api} enabled><PresenceScreen api={api} /></LiveProvider>);
    await act(async () => { await vi.advanceTimersByTimeAsync(1000); });
    expect(list).toHaveBeenCalledTimes(1);
    await act(async () => { await vi.advanceTimersByTimeAsync(NO_STREAM_MS); });
    expect(list).toHaveBeenCalledTimes(2);
  });
});
