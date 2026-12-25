/** Which events each reading follows, by the topic table in the server's `docs/events.md`. */
export const topics = {
  /** A node's status only: its channels and transactions are far too many to read after. */
  nodes: (topic: string) => /^nodes\/[^/]+\/status$/.test(topic),
  /** A removed binding is told of only by `presence`. */
  registrations: (topic: string) => /^subscribers\/[^/]+\/status$/.test(topic) || /^presence\/[^/]+\/changed$/.test(topic),
  calls: (topic: string) => topic.startsWith('calls/'),
  endedCalls: (topic: string) => topic.startsWith('calls/') && topic.endsWith('/unregister'),
  trunks: (topic: string) => topic.startsWith('trunks/'),
};
