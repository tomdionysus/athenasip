import { readFile } from 'node:fs/promises';
import { createServer, type IncomingMessage } from 'node:http';
import type { AddressInfo } from 'node:net';
import { extname, resolve, sep } from 'node:path';
import type { ServedFile } from './node';

const TYPES: Record<string, string> = {
  '.css': 'text/css; charset=utf-8',
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.json': 'application/json',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.txt': 'text/plain; charset=utf-8',
  '.woff2': 'font/woff2',
};

/** Reads the files under `directory`, and nothing outside it. */
export function filesUnder(directory: string): (path: string) => Promise<ServedFile | undefined> {
  const root = resolve(directory);
  return async (path) => {
    try {
      const target = resolve(root, `.${decodeURIComponent(path)}`);
      if (!target.startsWith(root + sep)) return undefined;
      return { body: new Uint8Array(await readFile(target)), type: TYPES[extname(target)] ?? 'application/octet-stream' };
    } catch {
      return undefined;
    }
  };
}

export interface Listening {
  origin: string;
  stop: () => Promise<void>;
}

/** Answers HTTP on the loopback address with `handle`. Port 0 takes any free one. */
export async function serve(port: number, handle: (request: Request) => Promise<Response>): Promise<Listening> {
  const server = createServer((incoming, outgoing) => {
    void toRequest(incoming)
      .then(handle)
      .catch((cause: unknown) => {
        console.error(cause);
        return new Response(null, { status: 500 });
      })
      .then(async (response) => {
        // Piece by piece, since an event stream has no end to wait for.
        outgoing.writeHead(response.status, Object.fromEntries(response.headers)).flushHeaders();
        const reader = response.body?.getReader();
        outgoing.once('close', () => { void reader?.cancel(); });
        for (let piece = await reader?.read(); piece && !piece.done; piece = await reader!.read()) outgoing.write(piece.value);
        outgoing.end();
      })
      .catch((cause: unknown) => { console.error(cause); outgoing.destroy(); });
  });
  await new Promise<void>((done, failed) => { server.once('error', failed).listen(port, '127.0.0.1', done); });
  return {
    origin: `http://127.0.0.1:${(server.address() as AddressInfo).port}`,
    stop: () => new Promise((done) => {
      server.close(() => done());
      server.closeAllConnections();
    }),
  };
}

async function toRequest(incoming: IncomingMessage): Promise<Request> {
  const chunks: Buffer[] = [];
  for await (const chunk of incoming) chunks.push(chunk as Buffer);
  const headers = new Headers();
  for (const [name, value] of Object.entries(incoming.headers)) {
    if (value !== undefined) headers.set(name, String(value));
  }
  return new Request(`http://127.0.0.1${incoming.url ?? '/'}`, {
    method: incoming.method,
    headers,
    body: chunks.length > 0 ? new Uint8Array(Buffer.concat(chunks)) : undefined,
  });
}
