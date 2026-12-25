import { describe, expect, it } from 'vitest';
import { EventStreamParser, type StreamSignal } from './eventStream';

function read(...pieces: string[]): StreamSignal[] {
  const parser = new EventStreamParser();
  return pieces.flatMap((piece) => parser.push(piece));
}

/** The parsing rules of the HTML standard, 9.2.6, as far as the node's stream uses them. */
describe('EventStreamParser', () => {
  it('reads an event by its name and data', () => {
    expect(read('event: calls/a@b/state\ndata: Connected\n\n')).toEqual([{ kind: 'event', topic: 'calls/a@b/state', data: 'Connected' }]);
  });

  it('joins the data lines of one event', () => {
    expect(read('event: t\ndata: {\ndata: }\n\n')).toEqual([{ kind: 'event', topic: 't', data: '{\n}' }]);
  });

  it('reads an event with empty data, and none without a data line', () => {
    expect(read('event: t\ndata: \n\nevent: u\n\n')).toEqual([{ kind: 'event', topic: 't', data: '' }]);
  });

  it('does not depend on where the stream was cut', () => {
    const text = 'retry: 5000\n\nevent: a\r\ndata: 1\r\n\r\n: alive\n\nevent: b\rdata: 2\r\r';
    const whole = read(text);
    expect(whole.map(({ kind }) => kind)).toEqual(['retry', 'event', 'event']);
    expect(read(...text)).toEqual(whole);
  });

  it('takes the retry time only from digits', () => {
    expect(read('retry: 5000\n\nretry: soon\n\n')).toEqual([{ kind: 'retry', ms: 5000 }]);
  });

  it('ignores a comment, and strips only one space from a value', () => {
    expect(read(': still here\n\nevent:t\ndata:  x\n\n')).toEqual([{ kind: 'event', topic: 't', data: ' x' }]);
  });

  it('drops an event the stream ended in the middle of', () => {
    expect(read('event: t\ndata: 1\n')).toEqual([]);
  });
});
