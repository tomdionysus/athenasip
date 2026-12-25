import { describe, expect, it } from 'vitest';
import { FakeAdminApi } from './FakeAdminApi';

/** The rules of the server's `src/api/trunks_api.cpp`, which the in-memory node has to share for a screen test to mean anything. */
describe('trunks on the in-memory node', () => {
  const refusal = (message: RegExp) => ({ status: 400, code: 'invalid_request', message: expect.stringMatching(message) });

  it('needs a name and a SIP URI, and a name once', async () => {
    const api = new FakeAdminApi();
    await expect(api.createTrunk({ name: 'two words', uri: 'sip:x.example' })).rejects.toMatchObject(refusal(/name is required/));
    await expect(api.createTrunk({ name: 'x', uri: '' })).rejects.toMatchObject(refusal(/uri is required/));
    await expect(api.createTrunk({ name: 'x', uri: 'https://x.example' })).rejects.toMatchObject(refusal(/sip: or sips:/));
    await expect(api.createTrunk({ name: 'ACME', uri: 'sip:x.example' })).rejects.toMatchObject({ status: 409, code: 'conflict' });
  });

  it('changes only what is given, merges register, and replaces attributes whole', async () => {
    const api = new FakeAdminApi();
    const changed = await api.updateTrunk('Acme', { register: { expires: 600 }, attributes: { a: 1 } });
    expect(changed).toMatchObject({
      name: 'acme', password_set: true, register: { enabled: true, expires: 600, contact_user: '' }, inbound_addresses: ['203.0.113.0/24'],
    });
    expect(changed.attributes).toEqual({ a: 1 });
  });

  it('never returns a password, and an empty one clears it', async () => {
    const api = new FakeAdminApi();
    const set = await api.updateTrunk('office-pbx', { password: 'secret' });
    expect(set.password_set).toBe(true);
    expect(JSON.stringify(set)).not.toContain('secret');
    expect((await api.updateTrunk('office-pbx', { password: '' })).password_set).toBe(false);
  });

  it('changes nothing when any part is refused', async () => {
    const api = new FakeAdminApi();
    await expect(api.updateTrunk('acme', { proxy: 'sip:192.0.2.1', register: { expires: 59 } })).rejects.toMatchObject(refusal(/60 to 86400/));
    await expect(api.updateTrunk('acme', { proxy: 'sip:192.0.2.1', inbound_addresses: ['10.0.0.0/33'] })).rejects.toMatchObject(refusal(/not an address/));
    await expect(api.updateTrunk('acme', { username: '' })).rejects.toMatchObject(refusal(/needs a username or a contact_user/));
    expect((await api.listTrunks()).find(({ name }) => name === 'acme')).toMatchObject({ proxy: '', username: '442079460000' });
  });

  it('reports no registration for a trunk that does not register', async () => {
    const api = new FakeAdminApi();
    expect((await api.updateTrunk('acme', { register: { enabled: false } })).registration).toBeNull();
  });

  it('answers 404 for a trunk it does not have, and 403 without the role', async () => {
    const api = new FakeAdminApi();
    await expect(api.deleteTrunk('none')).rejects.toMatchObject({ status: 404, code: 'not_found' });
    let token: string | undefined;
    const secured = new FakeAdminApi({ secured: true, token: () => token });
    token = (await secured.login('ops', 'ops')).token;
    await expect(secured.listTrunks()).rejects.toMatchObject({ status: 403, code: 'forbidden' });
  });
});
