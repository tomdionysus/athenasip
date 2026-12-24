// @vitest-environment jsdom
import { act, fireEvent, waitFor, within } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { PluginHost } from 'tir-admin-ui/contract';
import { ROLES } from '../api/types';
import { mountAdmin } from './mount';

/**
 * The plugin against a stand-in console and a stand-in node that takes the
 * console's token. What is required comes from the contract
 * (`tir-admin-ui/contract`) and the console's `docs/plugins.md`.
 */
const NODE = 'https://sip.example.org:8443';
const BASE = '/cluster-1/athenasip';

interface Sent { url: string; authorization?: string }

function standInNode(valid: () => string, answers: Record<string, unknown> = {}, challenge = 'Bearer') {
  const sent: Sent[] = [];
  const known: Record<string, unknown> = { '/session': { username: 'ada', roles: ROLES }, '/realms': [], ...answers };
  const fetch = (async (input: string, init?: RequestInit) => {
    const authorization = (init?.headers as Record<string, string> | undefined)?.Authorization;
    sent.push({ url: input, authorization });
    if (authorization !== `Bearer ${valid()}`) {
      return new Response(JSON.stringify({ error: { code: 'unauthorized', message: 'no' } }), {
        status: 401,
        headers: { 'WWW-Authenticate': challenge },
      });
    }
    const body = known[input.replace(`${NODE}/api/v1`, '')];
    return body === undefined
      ? new Response(JSON.stringify({ error: { code: 'not_found', message: 'none' } }), { status: 404 })
      : new Response(JSON.stringify(body), { status: 200 });
  }) as typeof globalThis.fetch;
  return { fetch, sent };
}

function standInHost(token: () => string) {
  const host = {
    basePath: BASE,
    apiBase: NODE,
    cluster: { id: 'cluster-1', title: 'Cluster one' },
    account: { name: 'Ada' },
    accessToken: vi.fn(async () => token()),
    reauthenticate: vi.fn(),
    log: { info: vi.fn(), error: vi.fn() },
  };
  return host satisfies PluginHost;
}

describe('the Tir Admin plugin', () => {
  let element: HTMLElement;
  let root: ShadowRoot;
  let unmount: (() => void) | undefined;

  beforeEach(() => {
    element = document.body.appendChild(document.createElement('div'));
    root = element.attachShadow({ mode: 'open' });
  });

  afterEach(() => {
    act(() => unmount?.());
    unmount = undefined;
    element.remove();
    window.history.replaceState(null, '', '/');
  });

  const inside = () => within(root as unknown as HTMLElement);
  const mount = (path: string, host: PluginHost, fetch: typeof globalThis.fetch) => {
    window.history.replaceState(null, '', `${BASE}${path}`);
    act(() => { unmount = mountAdmin(root, host, { fetch, adoptStyles: () => undefined }); });
  };

  it('draws the screen at the address under basePath, inside the root alone', async () => {
    const { fetch } = standInNode(() => 't1');
    const before = document.body.childElementCount;
    mount('/sip/realms', standInHost(() => 't1'), fetch);
    expect(await inside().findByRole('button', { name: 'Add a realm' })).toBeTruthy();
    expect(document.body.childElementCount).toBe(before);
  });

  it('keeps every link under basePath', async () => {
    const { fetch } = standInNode(() => 't1');
    mount('/sip/realms', standInHost(() => 't1'), fetch);
    await inside().findByRole('button', { name: 'Add a realm' });
    const links = [...root.querySelectorAll('a[href]')].map((link) => link.getAttribute('href')!);
    expect(links.length).toBeGreaterThan(3);
    for (const href of links) expect(href === BASE || href.startsWith(`${BASE}/`), href).toBe(true);
    fireEvent.click(inside().getByRole('link', { name: 'Calls' }));
    expect(window.location.pathname).toBe(`${BASE}/calls`);
  });

  it('does not draw who is signed on, a way to sign out, or a sign-in form', async () => {
    const { fetch } = standInNode(() => 't1');
    mount('/sip/realms', standInHost(() => 't1'), fetch);
    await inside().findByRole('button', { name: 'Add a realm' });
    expect(inside().queryByRole('button', { name: 'Log out' })).toBeNull();
    expect(inside().queryByText(/ada/i)).toBeNull();
    expect(inside().queryByText(/Session ends/)).toBeNull();
    expect(root.querySelector('input[type=password]')).toBeNull();
  });

  it('has no screen for a password the node does not hold', async () => {
    const { fetch } = standInNode(() => 't1');
    mount('/me', standInHost(() => 't1'), fetch);
    await inside().findByRole('link', { name: 'Calls' });
    expect(root.querySelector('input[type=password]')).toBeNull();
  });

  it("asks the console for the token at each request, and sends it to the service's origin only", async () => {
    let current = 't1';
    const { fetch, sent } = standInNode(() => current);
    const host = standInHost(() => current);
    mount('/sip/realms', host, fetch);
    await inside().findByRole('button', { name: 'Add a realm' });
    current = 't2';
    const earlier = sent.length;
    fireEvent.click(inside().getByRole('link', { name: 'Calls' }));
    await waitFor(() => expect(sent.length).toBeGreaterThan(earlier));
    expect(sent.slice(earlier).every(({ authorization }) => authorization === 'Bearer t2')).toBe(true);
    expect(sent.every(({ url }) => url.startsWith(`${NODE}/api/v1/`))).toBe(true);
    expect(host.accessToken).toHaveBeenCalledTimes(sent.length);
    expect(host.reauthenticate).not.toHaveBeenCalled();
  });

  it('leaves to sign on again on a 401, without a form of its own', async () => {
    const { fetch } = standInNode(() => 'another');
    const host = standInHost(() => 't1');
    mount('/sip/realms', host, fetch);
    await waitFor(() => expect(host.reauthenticate).toHaveBeenCalledWith(undefined, undefined));
    expect(root.querySelector('input')).toBeNull();
  });

  it("passes on the assurance and age a step-up challenge asks for, as they stand (RFC 9470)", async () => {
    const { fetch } = standInNode(
      () => 'another',
      {},
      'Bearer error="insufficient_user_authentication", acr_values="urn:example:gold urn:example:silver", max_age="300"',
    );
    const host = standInHost(() => 't1');
    mount('/sip/realms', host, fetch);
    await waitFor(() => expect(host.reauthenticate).toHaveBeenCalledWith('urn:example:gold urn:example:silver', 300));
  });

  it('says why when the node cannot be asked who this is, and tries again', async () => {
    const node = standInNode(() => 't1');
    let down = true;
    const fetch = (async (input: string, init?: RequestInit) => {
      if (down) throw new TypeError('no route to the node');
      return node.fetch(input, init);
    }) as typeof globalThis.fetch;
    mount('/sip/realms', standInHost(() => 't1'), fetch);
    expect((await inside().findByRole('alert')).textContent).toContain('no route to the node');
    down = false;
    fireEvent.click(inside().getByRole('button', { name: 'Try again' }));
    expect(await inside().findByRole('button', { name: 'Add a realm' })).toBeTruthy();
  });

  it('opens a dialogue inside the root and keeps the focus in it', async () => {
    const { fetch } = standInNode(() => 't1');
    mount('/sip/realms', standInHost(() => 't1'), fetch);
    fireEvent.click(await inside().findByRole('button', { name: 'Add a realm' }));
    const dialogue = await inside().findByRole('dialog');
    expect(document.body.querySelector('[role=dialog]')).toBeNull();
    const focusable = [...dialogue.querySelectorAll<HTMLElement>(
      'input:not(:disabled), select:not(:disabled), textarea:not(:disabled), button:not(:disabled), [href]',
    )];
    const last = focusable[focusable.length - 1];
    act(() => last.focus());
    fireEvent.keyDown(last, { key: 'Tab', composed: true });
    expect(root.activeElement).toBe(focusable[0]);
    fireEvent.keyDown(focusable[0], { key: 'Tab', shiftKey: true, composed: true });
    expect(root.activeElement).toBe(last);
  });

  it('leaves nothing behind when it is unmounted', async () => {
    const { fetch, sent } = standInNode(() => 't1');
    mount('/sip/realms', standInHost(() => 't1'), fetch);
    await inside().findByRole('button', { name: 'Add a realm' });
    act(() => unmount!());
    unmount = undefined;
    expect(root.childNodes.length).toBe(0);
    const earlier = sent.length;
    act(() => { window.history.pushState(null, '', `${BASE}/calls`); window.dispatchEvent(new PopStateEvent('popstate')); });
    expect(sent.length).toBe(earlier);
  });
});
