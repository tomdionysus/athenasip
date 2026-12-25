// @vitest-environment jsdom
import { render, screen } from '@testing-library/react';
import { MemoryRouter } from 'react-router-dom';
import { describe, expect, it } from 'vitest';
import { FakeAdminApi } from '../api/FakeAdminApi';
import type { AdminApi } from '../api/AdminApi';
import type { ClusterNode } from '../api/types';
import { signedInAs } from '../test/signedIn';
import { OverviewScreen, healthState, nodeState, oddPolicies, selfNode } from './OverviewScreen';

describe('healthState', () => {
  it('says a degraded node is not serving, and why', () => {
    expect(healthState({ status: 'degraded', node: 'n', version: 'v', datastore: 'd' }).tone).toBe('down');
    expect(healthState({ status: 'ok', node: 'n', version: 'v', datastore: 'd' }).label).toBe('Serving');
  });
});

describe('selfNode', () => {
  it('picks the node that answered out of the list', () => {
    expect(selfNode([{ id: 'a', self: false, transports: [] }, { id: 'b', self: true, transports: [] }])?.id).toBe('b');
  });
});

describe('nodeState', () => {
  it('does not trust a stale report, whatever it says', () => {
    expect(nodeState({ id: 'a', self: false, status: 'ok', stale: true, transports: [] })).toEqual({ label: 'No recent report', tone: 'warn' });
    expect(nodeState({ id: 'a', self: true, status: 'ok', transports: [] }).tone).toBe('ok');
    expect(nodeState({ id: 'a', self: false, status: 'down', transports: [] }).tone).toBe('down');
  });
});

const lua = (id: string, fingerprint: string, more: Partial<ClusterNode> = {}): ClusterNode =>
  ({ id, self: false, status: 'ok', transports: [], policy: { driver: 'lua 1.0.0', fingerprint }, ...more });

describe('oddPolicies', () => {
  it('is empty while every node runs the same scripts', () => {
    expect(oddPolicies([lua('a', 'one', { self: true }), lua('b', 'one')])).toEqual([]);
    expect(oddPolicies([lua('a', 'one')])).toEqual([]);
    expect(oddPolicies([])).toEqual([]);
  });

  it('names the node that differs from most of the others', () => {
    expect(oddPolicies([lua('a', 'one'), lua('b', 'two'), lua('c', 'one')])).toEqual(['b']);
  });

  it('names every node when no policy has a majority, since none can be called the right one', () => {
    expect(oddPolicies([lua('a', 'one'), lua('b', 'two')])).toEqual(['a', 'b']);
  });

  it('tells the built-in policy, which has no fingerprint, from scripts', () => {
    const builtin: ClusterNode = { id: 'b', self: false, status: 'ok', transports: [], policy: { driver: 'builtin 1.0.0' } };
    expect(oddPolicies([lua('a', 'one'), builtin, lua('c', 'one')])).toEqual(['b']);
  });

  it('compares scripts, not the version of the driver that runs them', () => {
    expect(oddPolicies([lua('a', 'one'), lua('b', 'one', { policy: { driver: 'lua 1.1.0', fingerprint: 'one' } })])).toEqual([]);
  });

  it('leaves out a node that is not serving, one whose reports stopped and one that reported no policy', () => {
    expect(oddPolicies([
      lua('a', 'one'), lua('b', 'two', { stale: true }), lua('c', 'two', { status: 'stopped' }), lua('d', 'two', { status: 'down' }),
      { id: 'e', self: false, status: 'ok', transports: [] },
    ])).toEqual([]);
  });
});

/** The fake, with these nodes for its cluster. */
function clusterOf(nodes: ClusterNode[]): AdminApi {
  const api = new FakeAdminApi();
  api.nodes = () => Promise.resolve(nodes);
  return api;
}

describe('OverviewScreen', () => {
  it('flags the node whose policy differs, and says what to do', async () => {
    const other = 'b'.repeat(64);
    render(<MemoryRouter><OverviewScreen api={clusterOf([lua('a', 'a'.repeat(64), { self: true }), lua('b', other), lua('c', 'a'.repeat(64))])} /></MemoryRouter>);
    const odd = await screen.findByRole('group', { name: 'Node b' });
    expect(odd.parentElement!.textContent).toContain('Different policy');
    expect(odd.textContent).toContain(`lua 1.0.0, scripts ${other.slice(0, 12)}`);
    expect(screen.getByRole('group', { name: 'Node a' }).parentElement!.textContent).not.toContain('Different policy');
    expect(screen.getByText(/do not all run the same routing policy/)).toBeTruthy();
  });

  it('says nothing of policy trouble while the nodes agree', async () => {
    render(<MemoryRouter><OverviewScreen api={clusterOf([lua('a', 'one', { self: true }), lua('b', 'one')])} /></MemoryRouter>);
    await screen.findByRole('group', { name: 'Node b' });
    expect(screen.queryByText('Different policy')).toBeNull();
    expect(screen.queryByText(/same routing policy/)).toBeNull();
  });

  it('shows the node, its counts and its transports once it answers', async () => {
    render(<MemoryRouter><OverviewScreen api={new FakeAdminApi()} /></MemoryRouter>);
    expect((await screen.findAllByText('sip-0001')).length).toBeGreaterThan(0);
    expect(await screen.findByRole('group', { name: 'UDP' })).toBeTruthy();
    expect((await screen.findByRole('group', { name: 'TLS' })).textContent).toContain('sips:203.0.113.5:5061');
  });

  it('shows a subscriber manager what it can see, and says quietly what it cannot', async () => {
    const { api } = await signedInAs('helpdesk');
    render(<MemoryRouter><OverviewScreen api={api} /></MemoryRouter>);
    expect(await screen.findByText('sip-0001')).toBeTruthy();
    expect(await screen.findByText('Not available to this login')).toBeTruthy();
    expect(await screen.findAllByText(/roles do not include the node/)).toHaveLength(2);
    expect(await screen.findByText('2')).toBeTruthy();
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('lists the cluster, marking this node and one whose reports stopped', async () => {
    render(<MemoryRouter><OverviewScreen api={new FakeAdminApi()} /></MemoryRouter>);
    const self = await screen.findByRole('group', { name: 'Node sip-0001' });
    expect(self.parentElement!.textContent).toContain('This node');
    const quiet = screen.getByRole('group', { name: 'Node sip-0002' });
    expect(quiet.parentElement!.textContent).toContain('No recent report');
  });

  it('shows the failure rather than an empty panel when the node is unreachable', async () => {
    const unreachable = new Proxy({}, { get: () => () => Promise.reject(new TypeError('Failed to fetch')) }) as AdminApi;
    render(<MemoryRouter><OverviewScreen api={unreachable} /></MemoryRouter>);
    expect((await screen.findAllByRole('alert'))[0]).toHaveProperty('textContent', 'Failed to fetch');
  });
});
