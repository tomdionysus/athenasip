import { describe, expect, it } from 'vitest';
import { HttpAdminApi } from './HttpAdminApi';
import { stepUp } from './challenge';

describe('the step-up a Bearer challenge asks for', () => {
  it('reads acr_values and max_age (RFC 9470 3)', () => {
    expect(stepUp('Bearer error="insufficient_user_authentication", acr_values="a b", max_age="5"')).toEqual({ acr: 'a b', maxAge: 5 });
  });

  it('takes max_age as a token as well as a quoted string, zero included', () => {
    expect(stepUp('Bearer max_age=0')).toEqual({ maxAge: 0 });
  });

  it('is found beside another scheme, whose parameters are not its own', () => {
    expect(stepUp('Digest realm="r", nonce="n", acr_values="no", bearer acr_values="yes"')).toEqual({ acr: 'yes' });
  });

  it('is empty for a plain challenge, an age that is not a number, or none', () => {
    expect(stepUp('Bearer')).toEqual({});
    expect(stepUp('Bearer max_age="soon"')).toEqual({});
    expect(stepUp('')).toEqual({});
  });

  it('comes with the failure', async () => {
    const fetch = (async () => new Response('', { status: 401, headers: { 'WWW-Authenticate': 'Bearer acr_values="gold"' } })) as typeof globalThis.fetch;
    await expect(new HttpAdminApi({ fetch }).listRealms()).rejects.toMatchObject({ status: 401, stepUp: { acr: 'gold' } });
  });

  it('waits for a token that is not to hand, and sends nothing if there is none to be had', async () => {
    const sent: unknown[] = [];
    const fetch = (async (_: string, init: RequestInit) => { sent.push(init.headers); return new Response('[]', { status: 200 }); }) as unknown as typeof globalThis.fetch;
    await new HttpAdminApi({ fetch, token: async () => 'later' }).listRealms();
    expect(sent).toEqual([expect.objectContaining({ Authorization: 'Bearer later' })]);
    await expect(new HttpAdminApi({ fetch, token: async () => { throw new Error('the sign-on has ended'); } }).listRealms()).rejects.toThrow('the sign-on has ended');
    expect(sent).toHaveLength(1);
  });
});
