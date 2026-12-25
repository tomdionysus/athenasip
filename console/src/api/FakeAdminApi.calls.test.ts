import { describe, expect, it } from 'vitest';
import { FakeAdminApi } from './FakeAdminApi';

/** The answers of the server's `DELETE /calls/{call}`, from its OpenAPI document. */
describe('hanging up on the in-memory node', () => {
  it('ends an answered call, once', async () => {
    const api = new FakeAdminApi();
    await api.hangUpCall('a84b4c76e66710@192.168.1.24');
    expect((await api.listCalls()).map(({ id }) => id)).toEqual(['3848276298220188511@203.0.113.40']);
    await expect(api.hangUpCall('a84b4c76e66710@192.168.1.24')).rejects.toMatchObject({ status: 404, code: 'not_found' });
  });

  it('refuses a call that is still ringing, which only its caller can cancel', async () => {
    const api = new FakeAdminApi();
    await expect(api.hangUpCall('3848276298220188511@203.0.113.40')).rejects.toMatchObject({ status: 409, code: 'not_answered' });
    expect(await api.listCalls()).toHaveLength(2);
  });

  it('takes Manage cluster: seeing calls is not enough', async () => {
    let token: string | undefined;
    const api = new FakeAdminApi({ secured: true, token: () => token });
    token = (await api.login('ops', 'ops')).token;
    const [call] = await api.listCalls();
    await expect(api.hangUpCall(call.id)).rejects.toMatchObject({ status: 403, code: 'forbidden' });
  });
});
