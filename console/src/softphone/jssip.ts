/** The real JsSIP behind `SipStack`. Only this module imports the library. */
import JsSIP from 'jssip';
import type { Socket, WeightedSocket } from 'jssip/lib/Socket';
import type { SipStack } from './Softphone';

/**
 * JsSIP keeps one flow and fixes its reg-id at 1, out of reach (3.15.1), so the
 * number is put into each REGISTER as it is sent.
 *
 * No flow is sent as 1. JsSIP takes the binding with its instance and reg-id 1
 * in the answer for its own, and would renew every flow by the first one's
 * lifetime. Finding none, it goes by the Contact's user, which each agent has
 * to itself.
 */
function number(socket: Socket, regId: number): void {
  const send = socket.send.bind(socket);
  socket.send = (message) => send(typeof message === 'string' && message.startsWith('REGISTER ')
    ? message.replace(/^(Contact: .*;reg-id=)\d+/m, `$1${regId + 1}`)
    : message);
}

export const jssipStack: SipStack = {
  createUserAgent: (configuration, regId) => {
    for (const { socket } of configuration.sockets as WeightedSocket[]) number(socket, regId);
    return new JsSIP.UA(configuration);
  },
  createSocket: (url) => new JsSIP.WebSocketInterface(url),
  createInstance: () => JsSIP.Utils.newUUID(),
};
