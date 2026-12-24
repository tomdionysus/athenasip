import { createContext, useContext } from 'react';

/** What the screens need to know of the page they are drawn in. */
export interface Surroundings {
  /** Where dialogues are drawn: above everything else the client draws. */
  overlays: Element | DocumentFragment;
  /** A URL on the node, whose host is where its SIP listeners are guessed to be. */
  nodeUrl: string;
  /** The cluster's id, where one page draws several; absent on the node's own page. */
  cluster?: string;
}

export const SurroundingsContext = createContext<Surroundings | undefined>(undefined);

/** The surroundings a root gave, or the whole page, served by the node itself. */
export function useSurroundings(): Surroundings {
  return useContext(SurroundingsContext) ?? { overlays: document.body, nodeUrl: window.location.href };
}

/** The SIP WebSocket guessed when nothing says: the node's host, port 8088, secure where the page is. */
export function guessedSocket(nodeUrl: string): string {
  return `${window.location.protocol === 'https:' ? 'wss' : 'ws'}://${new URL(nodeUrl).hostname}:8088`;
}
