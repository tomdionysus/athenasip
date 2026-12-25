import { afterEach, describe, expect, it, vi } from 'vitest';
import type { Socket } from 'jssip/lib/Socket';
import { jssipStack } from './jssip';
import { Softphone, type SoftphoneConfig } from './Softphone';

/**
 * JsSIP's socket contract, keeping what it is given to send. The test opens it
 * after `connect()` returns, as a browser does: JsSIP registers on nothing sooner.
 */
class FakeSocket {
  via_transport = 'WSS';
  sip_uri = 'sip:node:8089;transport=ws';
  sent: string[] = [];
  private open = false;
  constructor(readonly url: string) {}
  onconnect = () => {};
  ondisconnect = () => {};
  ondata: (data: string) => void = () => {};
  connect() {}
  opened() { this.open = true; this.onconnect(); }
  disconnect() { this.open = false; }
  isConnected() { return this.open; }
  isConnecting() { return false; }
  send(message: string) { this.sent.push(message); return true; }
}

/** A phone registering over the real JsSIP, and the socket of each of its flows. */
function registering(config: Partial<SoftphoneConfig> = {}): { phone: Softphone; sockets: FakeSocket[] } {
  const sockets: FakeSocket[] = [];
  const phone = new Softphone({
    ...jssipStack,
    createSocket: (url) => {
      const socket = new FakeSocket(url);
      sockets.push(socket);
      return socket as unknown as Socket;
    },
  });
  phone.register({ socket: 'wss://node:8089', uri: 'sip:1001@example.com', password: 'secret', ...config });
  expect(phone.state.notice).toBeUndefined();
  for (const socket of sockets) socket.opened();
  return { phone, sockets };
}

const TWO_FLOWS = { alternatives: ['wss://other:8089'], flows: 2 };

/** The one header field of that name, without the name. */
function header(message: string, name: string): string {
  return new RegExp(`^${name}: (.*?)\r?$`, 'm').exec(message)?.[1] ?? '';
}

/** A registrar's 200 to `register`, listing every binding of the address (RFC 3261 10.3). */
function granted(register: string, bindings: string[]): string {
  return [
    'SIP/2.0 200 OK',
    ...['Via', 'From', 'Call-ID', 'CSeq'].map((name) => `${name}: ${header(register, name)}`),
    `To: ${header(register, 'To')};tag=registrar`,
    ...bindings.map((binding) => `Contact: ${binding}`),
    'Content-Length: 0',
    '',
    '',
  ].join('\r\n');
}

describe('the REGISTER the real JsSIP sends', () => {
  afterEach(() => { vi.useRealTimers(); });

  it('names no lifetime, so the registrar grants the realm its own (RFC 3261 10.2.1.1)', () => {
    const { phone, sockets } = registering();
    const [register] = sockets[0].sent;
    phone.dispose();
    expect(register).toMatch(/^REGISTER sip:example\.com SIP\/2\.0\r\n/);
    expect(register).toMatch(/^Contact: .*;reg-id=[1-9]\d*;/m);
    // An Expires of 0 would remove the binding, not ask for the default.
    expect(register).not.toMatch(/^Expires:/m);
    expect(register).not.toMatch(/;expires=/);
  });

  it('gives each flow its own reg-id, once, and all of them one instance (RFC 5626 4.2)', () => {
    const { phone, sockets } = registering(TWO_FLOWS);
    const contacts = sockets.map((socket) => header(socket.sent[0], 'Contact'));
    phone.dispose();
    const numbers = contacts.map((contact) => contact.match(/;reg-id=[1-9]\d*/g) ?? []);
    expect(numbers.map((found) => found.length)).toEqual([1, 1]);
    expect(numbers[0][0]).not.toBe(numbers[1][0]);

    const instances = contacts.map((contact) => /\+sip\.instance="<urn:uuid:([0-9a-f-]{36})>"/i.exec(contact)?.[1]);
    expect(instances[0]).toBeDefined();
    expect(instances[1]).toBe(instances[0]);
  });

  it('renews each flow by its own lifetime, not by that of another flow in the answer', () => {
    vi.useFakeTimers();
    const { phone, sockets: [first, second] } = registering(TWO_FLOWS);
    const [one, other] = [first, second].map((socket) => header(socket.sent[0], 'Contact'));
    second.ondata(granted(second.sent[0], [`${one};expires=12`, `${other};expires=3600`]));
    expect(phone.state.registration).toBe('registered');

    vi.advanceTimersByTime(60_000);
    expect(second.sent).toHaveLength(1);
    vi.advanceTimersByTime(3_540_000);
    expect(second.sent.length).toBeGreaterThan(1);
    phone.dispose();
  });
});
