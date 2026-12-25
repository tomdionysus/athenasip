import { describe, expect, it } from 'vitest';
import type { UAConfiguration } from 'jssip/lib/UA';
import { jssipStack } from './jssip';
import { Softphone } from './Softphone';

/**
 * JsSIP's socket contract, keeping what it is given to send. The test opens it
 * after `connect()` returns, as a browser does: JsSIP registers on nothing sooner.
 */
class FakeSocket {
  via_transport = 'WSS';
  url = 'wss://node:8089';
  sip_uri = 'sip:node:8089;transport=ws';
  sent: string[] = [];
  private open = false;
  onconnect = () => {};
  ondisconnect = () => {};
  ondata = () => {};
  connect() {}
  opened() { this.open = true; this.onconnect(); }
  disconnect() { this.open = false; }
  isConnected() { return this.open; }
  isConnecting() { return false; }
  send(message: string) { this.sent.push(message); return true; }
}

describe('the REGISTER the real JsSIP sends', () => {
  it('names no lifetime, so the registrar grants the realm its own (RFC 3261 10.2.1.1)', () => {
    const socket = new FakeSocket();
    const phone = new Softphone({
      createUserAgent: jssipStack.createUserAgent,
      createSocket: () => socket as unknown as UAConfiguration['sockets'],
    });
    phone.register({ socket: socket.url, uri: 'sip:1001@example.com', password: 'secret' });
    socket.opened();

    const [register] = socket.sent;
    expect(register).toMatch(/^REGISTER sip:example\.com SIP\/2\.0\r\n/);
    expect(register).toMatch(/^Contact: .*;reg-id=1;/m);
    // An Expires of 0 would remove the binding, not ask for the default.
    expect(register).not.toMatch(/^Expires:/m);
    expect(register).not.toMatch(/;expires=/);
    phone.dispose();
  });
});
