/** What an event stream tells whoever watches it. */
export type StreamSignal =
  /** The node accepted the stream. */
  | { kind: 'open' }
  /** Something arrived, if only a keep-alive. */
  | { kind: 'alive' }
  /** How long to wait before asking again once the stream has ended. */
  | { kind: 'retry'; ms: number }
  | { kind: 'event'; topic: string; data: string };

/** Reads `text/event-stream` (HTML standard, 9.2.6) from pieces cut anywhere. */
export class EventStreamParser {
  private rest = '';
  private endedOnCr = false;
  private topic = '';
  private data: string[] = [];

  push(piece: string): StreamSignal[] {
    const signals: StreamSignal[] = [];
    if (piece === '') return signals;
    // A CR ends its line at once, so an LF that opens the next piece is the rest of a CRLF.
    const text = this.rest + (this.endedOnCr && piece.startsWith('\n') ? piece.slice(1) : piece);
    this.endedOnCr = piece.endsWith('\r');
    const lines = text.split(/\r\n|\n|\r/);
    this.rest = lines.pop()!;
    for (const line of lines) {
      const signal = this.line(line);
      if (signal) signals.push(signal);
    }
    return signals;
  }

  private line(line: string): StreamSignal | undefined {
    if (line === '') {
      const event = this.data.length > 0 ? { kind: 'event' as const, topic: this.topic || 'message', data: this.data.join('\n') } : undefined;
      this.topic = '';
      this.data = [];
      return event;
    }
    const colon = line.indexOf(':');
    const field = colon < 0 ? line : line.slice(0, colon);
    const value = colon < 0 ? '' : line.slice(colon + 1).replace(/^ /, '');
    if (field === 'event') this.topic = value;
    if (field === 'data') this.data.push(value);
    if (field === 'retry' && /^\d+$/.test(value)) return { kind: 'retry', ms: Number(value) };
    return undefined;
  }
}
