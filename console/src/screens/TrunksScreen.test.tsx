// @vitest-environment jsdom
import { fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { FakeAdminApi } from '../api/FakeAdminApi';
import { TrunksScreen } from './TrunksScreen';

function dialogue(): HTMLElement {
  return screen.getByRole('dialog');
}

function type(label: string, value: string) {
  fireEvent.change(within(dialogue()).getByLabelText(label), { target: { value } });
}

function press(name: string) {
  fireEvent.click(within(dialogue()).getByRole('button', { name }));
}

describe('TrunksScreen', () => {
  it('lists each trunk with where it goes and whether it is registered', async () => {
    render(<TrunksScreen api={new FakeAdminApi()} />);
    const acme = await screen.findByRole('group', { name: 'acme' });
    expect(acme.textContent).toContain('sip:sip.acme.example');
    expect(screen.getByText('Registered')).toBeTruthy();
    // Why it failed is what an administrator needs next.
    expect(screen.getByText('Registration failed')).toBeTruthy();
    expect((await screen.findByRole('group', { name: 'backup' })).textContent).toContain('no answer');
  });

  it('adds a trunk', async () => {
    const api = new FakeAdminApi();
    render(<TrunksScreen api={api} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Add a trunk' }));
    expect(within(dialogue()).getByRole('button', { name: 'Add trunk' })).toHaveProperty('disabled', true);
    type('Name', 'pbx');
    type('SIP URI', 'sip:pbx.example');
    type('Attributes', '{"prefixes": ["+1"]}');
    press('Add trunk');
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    const pbx = (await api.listTrunks()).find((trunk) => trunk.name === 'pbx');
    expect(pbx).toMatchObject({ uri: 'sip:pbx.example', password_set: false, attributes: { prefixes: ['+1'] } });
    expect(await screen.findByRole('group', { name: 'pbx' })).toBeTruthy();
  });

  it('says a name is taken, whatever its case', async () => {
    render(<TrunksScreen api={new FakeAdminApi()} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Add a trunk' }));
    type('Name', 'ACME');
    type('SIP URI', 'sip:x.example');
    press('Add trunk');
    expect((await within(dialogue()).findByRole('alert')).textContent).toContain('already exists');
  });

  it('sends only what was changed, and never shows the password', async () => {
    const api = new FakeAdminApi();
    const update = vi.spyOn(api, 'updateTrunk');
    render(<TrunksScreen api={api} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Edit acme' }));
    expect(within(dialogue()).getByLabelText('New password')).toHaveProperty('value', '');
    type('Outbound proxy', 'sip:203.0.113.9');
    press('Save trunk');
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(update).toHaveBeenCalledWith('acme', { proxy: 'sip:203.0.113.9' });
  });

  it('removes a password only when told to', async () => {
    const api = new FakeAdminApi();
    render(<TrunksScreen api={api} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Edit acme' }));
    fireEvent.click(within(dialogue()).getByLabelText('Remove the password'));
    press('Save trunk');
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect((await api.listTrunks()).find((trunk) => trunk.name === 'acme')?.password_set).toBe(false);
  });

  it('will not save attributes that are not JSON, and says why', async () => {
    render(<TrunksScreen api={new FakeAdminApi()} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Edit acme' }));
    type('Attributes', '{oops');
    expect(within(dialogue()).getByText(/JSON object/)).toBeTruthy();
    expect(within(dialogue()).getByRole('button', { name: 'Save trunk' })).toHaveProperty('disabled', true);
  });

  it('shows what the node refused', async () => {
    render(<TrunksScreen api={new FakeAdminApi()} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Edit acme' }));
    type('Inbound addresses', 'carrier.example');
    press('Save trunk');
    expect((await within(dialogue()).findByRole('alert')).textContent).toContain('carrier.example is not an address');
  });

  it('deletes a trunk once confirmed', async () => {
    const api = new FakeAdminApi();
    render(<TrunksScreen api={api} />);
    fireEvent.click(await screen.findByRole('button', { name: 'Delete backup' }));
    press('Delete trunk');
    await waitFor(() => expect(screen.queryByRole('group', { name: 'backup' })).toBeNull());
    expect((await api.listTrunks()).map((trunk) => trunk.name)).not.toContain('backup');
  });
});
