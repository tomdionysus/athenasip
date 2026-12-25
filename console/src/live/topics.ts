/** An address as the node writes it in a topic: letters, digits and `: @ . - _ ~` as they are, the rest percent-encoded. */
function inTopic(address: string): string {
  return encodeURIComponent(address)
    .replace(/%3A/g, ':')
    .replace(/%40/g, '@')
    .replace(/[!'()*]/g, (character) => `%${character.charCodeAt(0).toString(16).toUpperCase()}`);
}

/** Which events each reading follows, by the topic table in the server's `docs/events.md`. */
export const topics = {
  /** A node's status only: its channels and transactions are far too many to read after. */
  nodes: (topic: string) => /^nodes\/[^/]+\/status$/.test(topic),
  /** A removed binding is told of only by `presence`. */
  registrations: (topic: string) => /^subscribers\/[^/]+\/status$/.test(topic) || /^presence\/[^/]+\/changed$/.test(topic),
  /** One subscriber's, by its URI. */
  presence: (subscriber: string) => {
    const changed = `presence/${inTopic(subscriber)}/changed`;
    return (topic: string) => topic === changed;
  },
  calls: (topic: string) => topic.startsWith('calls/'),
  endedCalls: (topic: string) => topic.startsWith('calls/') && topic.endsWith('/unregister'),
  trunks: (topic: string) => topic.startsWith('trunks/'),
};
