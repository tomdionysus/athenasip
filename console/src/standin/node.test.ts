import { afterEach, describe, expect, it } from 'vitest';
import { FakeAdminApi } from '../api/FakeAdminApi';
import { HttpAdminApi } from '../api/HttpAdminApi';
import { ROLES } from '../api/types';
import { isLoopback } from './loopback';
import { standInNode } from './node';
import { filesUnder, serve, type Listening } from './server';

const CONSOLE = 'http://127.0.0.1:4180';
const NODE = 'http://127.0.0.1:4190';

function made() {
  const handle = standInNode({
    api: new FakeAdminApi(),
    allows: isLoopback,
    file: async (path) => (path === '/.well-known/tir-admin.json' ? { body: new TextEncoder().encode('{"contract":1}'), type: 'application/json' } : undefined),
  });
  const send = (path: string, init?: RequestInit) => handle(new Request(`${NODE}${path}`, init));
  const api = new HttpAdminApi({
    baseUrl: NODE,
    token: () => 'any token',
    fetch: ((url: string, init: RequestInit) => handle(new Request(url, init))) as typeof globalThis.fetch,
  });
  return { api, send };
}

describe('the stand-in node', () => {
  it('answers everything the console asks', async () => {
    const { api } = made();
    expect((await api.health()).status).toBe('ok');
    expect((await api.session()).roles).toEqual([...ROLES]);
    expect((await api.nodes()).length).toBeGreaterThan(0);

    expect((await api.createRealm({ name: 'a/b' })).name).toBe('a/b');
    expect((await api.updateRealm('a/b', { nonce_expiry: 60 })).nonce_expiry).toBe(60);
    await api.createSubscriber('a/b', { user: 'x@y', password: 'p' });
    await api.updateSubscriber('a/b', 'x@y', { behaviour: { media_profile: 'webrtc' } });
    expect(await api.listSubscribers('a/b')).toMatchObject([{ user: 'x@y', behaviour: { media_profile: 'webrtc' } }]);
    await api.deleteSubscriber('a/b', 'x@y');
    expect(await api.listSubscribers('a/b')).toEqual([]);
    await api.deleteRealm('a/b');
    expect((await api.listRealms()).map(({ name }) => name)).not.toContain('a/b');

    expect(await api.listRegistrations('example.org')).toEqual([]);
    expect((await api.listRegistrations()).length).toBeGreaterThan(0);
    const [call] = await api.listCalls();
    expect((await api.getCall(call.id)).id).toBe(call.id);
    await api.hangUpCall(call.id);
    expect((await api.listCalls()).map(({ id }) => id)).not.toContain(call.id);
    expect(await api.listCallRecords(1)).toHaveLength(1);
    expect((await api.listCallRecords()).length).toBeGreaterThan(1);
    expect((await api.mediaEngine()).engine).toBe('builtin');
    expect((await api.listMediaReoffers()).length).toBeGreaterThan(0);
    expect((await api.listQualifiedClients()).length).toBeGreaterThan(0);
    expect((await api.getPresence('sip.athenasip.org', 'ada')).subscriber).toBe('sip:ada@sip.athenasip.org');
    await expect(api.getPresence('sip.athenasip.org', 'nobody')).rejects.toMatchObject({ status: 404, code: 'not_found' });
    expect((await api.listPresenceSubscriptions()).length).toBeGreaterThan(0);

    await api.createTrunk({ name: 'new', uri: 'sip:new.example' });
    expect((await api.updateTrunk('new', { proxy: 'sip:192.0.2.1' })).proxy).toBe('sip:192.0.2.1');
    await api.deleteTrunk('new');
    expect((await api.listTrunks()).map(({ name }) => name)).not.toContain('new');

    await api.createUser({ username: 'new', display_name: 'New', password: 'p', roles: [] });
    expect((await api.updateUser('new', { display_name: 'Newer' })).display_name).toBe('Newer');
    await api.changePassword('new', { password: 'q' });
    await api.revokeSessions('new');
    await api.deleteUser('new');
    expect((await api.listUsers()).map(({ username }) => username)).not.toContain('new');
    expect((await api.login('admin', 'admin')).token).toBeTruthy();
    await api.logout();
  });

  it('gives a subscriber its settings once the request is signed', async () => {
    const { api } = made();
    expect((await api.subscriberConfig({ realm: 'example.org', user: 'reception', password: 'p' })).realm?.name).toBe('example.org');
    await expect(api.subscriberConfig({ realm: 'example.org', user: 'nobody', password: 'p' })).rejects.toMatchObject({ status: 401 });
  });

  it("passes on the in-memory node's refusals, and refuses what is not JSON", async () => {
    const { api, send } = made();
    await expect(api.createRealm({ name: 'example.org' })).rejects.toMatchObject({ status: 409, code: 'conflict' });
    await expect(api.getCall('none')).rejects.toMatchObject({ status: 404, code: 'not_found' });
    const bad = await send('/api/v1/realms', { method: 'POST', body: '{', headers: { Authorization: 'Bearer t' } });
    expect(bad.status).toBe(400);
    expect((await send('/api/v1/nothing')).status).toBe(404);
    expect((await send('/api/v1/realms', { method: 'DELETE' })).status).toBe(405);
  });

  it('answers a request without a token with a 401 that a page elsewhere can read', async () => {
    const { send } = made();
    const response = await send('/api/v1/realms', { headers: { Origin: CONSOLE } });
    expect(response.status).toBe(401);
    expect(response.headers.get('WWW-Authenticate')).toBe('Bearer');
    expect(response.headers.get('Access-Control-Allow-Origin')).toBe(CONSOLE);
    expect(response.headers.get('Access-Control-Expose-Headers')).toContain('WWW-Authenticate');
  });

  it('answers a preflight without a credential', async () => {
    const { send } = made();
    const response = await send('/api/v1/realms/a', { method: 'OPTIONS', headers: { Origin: CONSOLE, 'Access-Control-Request-Method': 'PUT' } });
    expect(response.status).toBe(204);
    expect(response.headers.get('Access-Control-Allow-Origin')).toBe(CONSOLE);
    expect(response.headers.get('Access-Control-Allow-Methods')).toContain('PUT');
    expect(response.headers.get('Access-Control-Allow-Headers')).toContain('Authorization');
  });

  it('gives the manifest to a console on this machine, and lets no other origin read it', async () => {
    const { send } = made();
    const response = await send('/.well-known/tir-admin.json', { headers: { Origin: CONSOLE } });
    expect(await response.json()).toEqual({ contract: 1 });
    expect(response.headers.get('Access-Control-Allow-Origin')).toBe(CONSOLE);
    for (const origin of ['https://example.org', 'http://127.0.0.1.example.org', 'http://localhost.example.org:4180']) {
      const other = await send('/.well-known/tir-admin.json', { headers: { Origin: origin } });
      expect(other.headers.get('Access-Control-Allow-Origin'), origin).toBeNull();
    }
  });
});

describe('the stand-in node over HTTP', () => {
  let node: Listening | undefined;
  afterEach(async () => { await node?.stop(); node = undefined; });

  it('serves the API and the files of one directory', async () => {
    node = await serve(0, standInNode({ api: new FakeAdminApi(), allows: isLoopback, file: filesUnder('src/standin') }));
    const api = new HttpAdminApi({ baseUrl: node.origin, token: () => 't' });
    await api.createRealm({ name: 'over.http' });
    expect((await api.listRealms()).map(({ name }) => name)).toContain('over.http');
    await api.deleteRealm('over.http');

    // The event stream arrives as it is said, not when it ends.
    const watching = new AbortController();
    const heard: string[] = [];
    await expect(api.watchEvents((signal) => {
      if (signal.kind === 'open') void api.createTrunk({ name: 'new', uri: 'sip:new.example' });
      if (signal.kind === 'event') { heard.push(signal.topic); watching.abort(); }
    }, watching.signal)).rejects.toMatchObject({ name: 'AbortError' });
    expect(heard).toEqual(['trunks/changed']);

    expect((await fetch(`${node.origin}/loopback.ts`)).status).toBe(200);
    expect((await fetch(`${node.origin}/none.js`)).status).toBe(404);
    expect(await filesUnder('src/standin')('/../main.tsx')).toBeUndefined();
    expect(await filesUnder('src/standin')('/%2e%2e/main.tsx')).toBeUndefined();
  });
});
