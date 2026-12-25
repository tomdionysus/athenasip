import type { AdminApi } from '../api/AdminApi';
import { ApiError } from '../api/errors';
import type {
  ChangePassword, CreateAdminUser, CreateRealm, CreateSubscriber, CreateTrunk, UpdateAdminUser, UpdateRealm, UpdateSubscriber, UpdateTrunk,
} from '../api/types';

export interface ServedFile {
  body: Uint8Array<ArrayBuffer>;
  type: string;
}

export interface StandInOptions {
  /** What answers the API: the in-memory node, holding invented records. */
  api: AdminApi;
  /** Whether pages from this origin may call the node, as `http.allowed_origins` decides on a real one. */
  allows: (origin: string) => boolean;
  /** A file of the console's build by its path, `/index.html` say. */
  file: (path: string) => Promise<ServedFile | undefined>;
}

/** What a route is given: its path's variable segments, decoded, and the request's query and body. */
interface Asked {
  names: string[];
  query: URLSearchParams;
  /** The body as JSON. The in-memory node checks what is in it. */
  body: <T>() => Promise<T>;
  authorization: string;
}

interface Route {
  method: string;
  /** Under `/api/v1`; `*` stands for one segment. */
  path: string;
  /** Answered without a bearer token. */
  open?: boolean;
  answer: (api: AdminApi, asked: Asked) => Promise<unknown>;
}

/** The in-memory node's events as the server's `src/api/events_api.cpp` writes them, keep-alives included. */
function eventStream(api: AdminApi): Promise<Response> {
  const watching = new AbortController();
  const encoder = new TextEncoder();
  return new Promise((answered, refused) => {
    const body = new ReadableStream<Uint8Array<ArrayBuffer>>({
      start(controller) {
        const write = (text: string) => controller.enqueue(encoder.encode(text));
        api.watchEvents((signal) => {
          if (signal.kind === 'open') {
            write('retry: 5000\n\n');
            answered(new Response(body, { headers: { 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-cache' } }));
          }
          if (signal.kind === 'alive') write(': keep-alive\n\n');
          if (signal.kind === 'event') {
            write(`event: ${signal.topic}\n${signal.data.split('\n').map((line) => `data: ${line}\n`).join('')}\n`);
          }
        }, watching.signal).then(() => controller.close(), refused);
      },
      cancel() { watching.abort(); },
    });
  });
}

/** The routes `HttpAdminApi` calls, which are part of the server's `docs/api/openapi.yaml`. */
const ROUTES: readonly Route[] = [
  { method: 'GET', path: '/health', open: true, answer: (api) => api.health() },
  {
    method: 'POST', path: '/auth/login', open: true,
    answer: async (api, { body }) => {
      const { username, password } = await body<{ username: string; password: string }>();
      return api.login(username, password);
    },
  },
  { method: 'POST', path: '/auth/logout', answer: (api) => api.logout() },
  { method: 'GET', path: '/session', answer: (api) => api.session() },
  { method: 'GET', path: '/nodes', answer: (api) => api.nodes() },
  { method: 'GET', path: '/events', answer: eventStream },
  { method: 'GET', path: '/subscriber/*/config', open: true, answer: (api, { names: [realm], authorization }) => subscriberConfig(api, realm, authorization) },

  { method: 'GET', path: '/realms', answer: (api) => api.listRealms() },
  { method: 'POST', path: '/realms', answer: async (api, { body }) => api.createRealm(await body<CreateRealm>()) },
  { method: 'PUT', path: '/realms/*', answer: async (api, { names: [realm], body }) => api.updateRealm(realm, await body<UpdateRealm>()) },
  { method: 'DELETE', path: '/realms/*', answer: (api, { names: [realm] }) => api.deleteRealm(realm) },
  { method: 'GET', path: '/realms/*/subscribers', answer: (api, { names: [realm] }) => api.listSubscribers(realm) },
  {
    method: 'POST', path: '/realms/*/subscribers',
    answer: async (api, { names: [realm], body }) => api.createSubscriber(realm, await body<CreateSubscriber>()),
  },
  {
    method: 'PUT', path: '/realms/*/subscribers/*',
    answer: async (api, { names: [realm, user], body }) => api.updateSubscriber(realm, user, await body<UpdateSubscriber>()),
  },
  { method: 'DELETE', path: '/realms/*/subscribers/*', answer: (api, { names: [realm, user] }) => api.deleteSubscriber(realm, user) },
  { method: 'GET', path: '/realms/*/subscribers/*/presence', answer: (api, { names: [realm, user] }) => api.getPresence(realm, user) },
  { method: 'GET', path: '/presence/subscriptions', answer: (api) => api.listPresenceSubscriptions() },

  { method: 'GET', path: '/registrations',answer: (api, { query }) => api.listRegistrations(query.get('realm') ?? undefined) },
  { method: 'GET', path: '/calls', answer: (api) => api.listCalls() },
  { method: 'GET', path: '/calls/*', answer: (api, { names: [id] }) => api.getCall(id) },
  { method: 'DELETE', path: '/calls/*', answer: (api, { names: [id] }) => api.hangUpCall(id) },
  {
    method: 'GET', path: '/call-records',
    answer: (api, { query }) => api.listCallRecords(query.has('limit') ? Number(query.get('limit')) : undefined),
  },
  { method: 'GET', path: '/media', answer: (api) => api.mediaEngine() },
  { method: 'GET', path: '/media/reoffers', answer: (api) => api.listMediaReoffers() },
  { method: 'GET', path: '/qualify', answer: (api) => api.listQualifiedClients() },

  { method: 'GET', path: '/trunks', answer: (api) => api.listTrunks() },
  { method: 'POST', path: '/trunks', answer: async (api, { body }) => api.createTrunk(await body<CreateTrunk>()) },
  { method: 'PUT', path: '/trunks/*', answer: async (api, { names: [trunk], body }) => api.updateTrunk(trunk, await body<UpdateTrunk>()) },
  { method: 'DELETE', path: '/trunks/*', answer: (api, { names: [trunk] }) => api.deleteTrunk(trunk) },

  { method: 'GET', path: '/users', answer: (api) => api.listUsers() },
  { method: 'POST', path: '/users', answer: async (api, { body }) => api.createUser(await body<CreateAdminUser>()) },
  { method: 'PUT', path: '/users/*', answer: async (api, { names: [user], body }) => api.updateUser(user, await body<UpdateAdminUser>()) },
  { method: 'DELETE', path: '/users/*', answer: (api, { names: [user] }) => api.deleteUser(user) },
  {
    method: 'POST', path: '/users/*/password',
    answer: async (api, { names: [user], body }) => api.changePassword(user, await body<ChangePassword>()),
  },
  { method: 'DELETE', path: '/users/*/sessions', answer: (api, { names: [user] }) => api.revokeSessions(user) },
];

/**
 * A node to try the console and the Tir Admin plugin against: the API over the
 * in-memory node, and the build's files, answered as a node answers them, CORS
 * included. Any bearer token is taken, and may do everything; none is a 401.
 * Its records are invented, so it is for the local machine only.
 */
export function standInNode({ api, allows, file }: StandInOptions): (request: Request) => Promise<Response> {
  return async (request) => {
    const origin = request.headers.get('Origin') ?? '';
    const allowed = origin !== '' && allows(origin);
    const preflight = allowed && request.method === 'OPTIONS' && request.headers.has('Access-Control-Request-Method');
    const response = preflight ? new Response(null, { status: 204 }) : await answer(request, api, file);

    // As the server's `src/api/cors_middleware.h` does.
    response.headers.set('Vary', 'Origin');
    if (!allowed) return response;
    response.headers.set('Access-Control-Allow-Origin', origin);
    if (preflight) {
      response.headers.set('Access-Control-Allow-Methods', 'GET, HEAD, POST, PUT, DELETE');
      response.headers.set('Access-Control-Allow-Headers', 'Authorization, Content-Type, If-Match');
      response.headers.set('Access-Control-Max-Age', '600');
    } else {
      response.headers.set('Access-Control-Expose-Headers', 'ETag, WWW-Authenticate, Retry-After');
    }
    return response;
  };
}

async function answer(request: Request, api: AdminApi, file: StandInOptions['file']): Promise<Response> {
  const { pathname, searchParams } = new URL(request.url);
  if (!pathname.startsWith('/api/')) return serveFile(request, pathname, file);

  const asked = pathname.replace(/^\/api\/v1/, '');
  const known = ROUTES.filter((route) => pattern(route.path).test(asked));
  const route = known.find(({ method }) => method === request.method);
  if (!route) return known.length > 0 ? refuse(405, 'method_not_allowed', 'not on this path') : refuse(404, 'not_found', 'no such route');

  const authorization = request.headers.get('Authorization') ?? '';
  if (!route.open && !/^Bearer \S/.test(authorization)) {
    return refuse(401, 'unauthorized', 'a valid session is required', { 'WWW-Authenticate': 'Bearer' });
  }
  try {
    const result = await route.answer(api, {
      names: pattern(route.path).exec(asked)!.slice(1).map(decodeURIComponent),
      query: searchParams,
      body: async () => parse(await request.text()),
      authorization,
    });
    if (result instanceof Response) return result;
    if (result === undefined) return new Response(null, { status: 204 });
    const made = route.method === 'POST' && !route.open;
    return Response.json(result, { status: made ? 201 : 200 });
  } catch (cause) {
    if (cause instanceof Unsigned) {
      return refuse(401, 'unauthorized', cause.message, {
        'WWW-Authenticate': `Digest realm="${cause.realm}", nonce="stand-in", algorithm=SHA-256, qop="auth"`,
      });
    }
    if (cause instanceof ApiError) return refuse(cause.status, cause.code ?? 'invalid_request', cause.message);
    throw cause;
  }
}

/** A subscriber's request that carries no Digest credentials yet. */
class Unsigned extends Error {
  constructor(readonly realm: string) {
    super('sign with the SIP credentials');
  }
}

/** The in-memory node keeps no passwords, so a known subscriber's signature is not checked. */
function subscriberConfig(api: AdminApi, realm: string, authorization: string) {
  const user = /^Digest .*\busername="([^"]*)"/.exec(authorization)?.[1];
  if (user === undefined) throw new Unsigned(realm);
  return api.subscriberConfig({ realm, user, password: 'not checked' });
}

function pattern(path: string): RegExp {
  return new RegExp(`^${path.replaceAll('*', '([^/]+)')}$`);
}

function parse<T>(text: string): T {
  let value: unknown;
  try {
    value = JSON.parse(text);
  } catch {
    // Not JSON: refused below.
  }
  if (typeof value !== 'object' || value === null) throw new ApiError('the body is not a JSON object', 400, 'invalid_json');
  return value as T;
}

function refuse(status: number, code: string, message: string, headers: Record<string, string> = {}): Response {
  return Response.json({ error: { code, message } }, { status, headers });
}

async function serveFile(request: Request, path: string, file: StandInOptions['file']): Promise<Response> {
  if (request.method !== 'GET' && request.method !== 'HEAD') return refuse(405, 'method_not_allowed', 'not on this path');
  const found = await file(path === '/' ? '/index.html' : path);
  if (!found) return refuse(404, 'not_found', 'no such file');
  return new Response(request.method === 'HEAD' ? null : found.body, { headers: { 'Content-Type': found.type } });
}
