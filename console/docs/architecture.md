# AthenaSIP Admin - Architecture

## Layout

```
src/
  main.tsx      Mounts the app and chooses the AdminApi: HTTP, or the in-memory fake.
  App.tsx       The shell: top bar, section bar, routes, and the phone it holds.
  app/          routes.ts (every path, named once) and navigation.ts.
  api/          AdminApi, its HTTP implementation, the fake, types and errors.
  auth/         The session, roles, and the sign-in screens.
  screens/      One file per screen. Each takes its AdminApi as a prop.
  realms/       A realm's behaviour settings, as form fields and as words.
  phone/        The Phone section: host, screen, dial pad, ringing, devices, settings.
  softphone/    The JsSIP controller, the harness page and its contract.
  components/   SectionNav, Modal, Status, VolumeMeter.
  hooks/        useRefreshableAsync, useSubmit, usePagination.
  live/         The event stream: its parser, the one connection, and useLive.
  styles/       tokens.css (palette), base.css (shell), admin.css (surfaces).
e2e/            Playwright specs, run against a real node.
```

## The API

`AdminApi` (`src/api/AdminApi.ts`) is everything the console can ask of a node. Its contract
is the server's `docs/api/openapi.yaml`.

- `src/api/generated.ts` is written from that document by `npm run generate:api`
  (`scripts/api-client.ts`): a type for each schema and, for each `operationId`, a function
  that gives the request, typed by its answer. It sends nothing. Run it after any change to
  the document; `generated.test.ts` fails while the file is stale. A keyword the generator
  does not know is an error, never skipped.
- `src/api/types.ts` gives those types the names the console uses, and holds what the document
  does not say: the limits a form checks, and the fields an older node leaves out. Screens
  import from here, not from `generated.ts`.
- `HttpAdminApi` is the only code that sends a request or reads a status code.
  `contract.test.ts` checks every request it makes against the document.
- `FakeAdminApi` holds the same records in memory and enforces the node's rules. Development
  and every screen test run against it, so a test never passes against a fixture the app
  does not use.

Components never call `fetch`. A realm is addressed by name and a subscriber by user, never
by id: the server's ids are 64-bit and would arrive rounded.

## Authentication

The console is a client of the API as curl is. `POST /auth/login` returns a bearer token,
which `Session` (`src/auth/Session.ts`) holds in memory and drops at the node's expiry.

- A 401 on any request ends the session.
- A 403 re-reads `GET /session`, so a role removed mid-session leaves the navigation at once.
- A 429 or 503 never signs anyone out.

Navigation items and routes name the roles that admit them (`src/app/navigation.ts`,
`App.tsx`). A user with no roles sees a No permissions page, and can still use the phone.

## Screens

A list is read-only: nothing in a row is an input. Every change opens a `FormModal` or
`ConfirmModal` (`src/components/Modal.tsx`), which own focus, Escape and the busy state, and
runs through `useSubmit`.

`useRefreshableAsync` keeps the last value on screen during a refresh and shows a spinner
only on first load. Every request is aborted on unmount, and an abort is never an error.

## Following the node

A screen of live state calls `useLive(topics.<its own>, refresh)` (`src/live/`), and is read again
shortly after an event on `GET /events` that concerns it. An event is a signal to read again, never
the state: its payload is not an API object, and one that is missed is gone.

- `LiveProvider`, in `AdminScreens`, holds the console's one stream, for a user with
  `view-cluster-status`. A node serves 32, so screens share it. It opens when a screen follows it,
  closes 5 s after the last one leaves, and is asked for again when it drops or falls silent.
- Many events make one reading, at most one every 2 s. The screen is also read when the stream
  opens, and once a minute in case an event was lost.
- With no stream the screen polls: Calls every 2 s, the others every 30 s.
- Presence polls every 30 s, stream or not: no event says that a subscription began or ended. A
  subscriber's own presence, opened from its row, follows that subscriber's topic alone.
- Calls polls every 2 s, stream or not, while a relayed call is live. Events carry no media
  counters, and the one-way audio warning compares two readings a fixed time apart.

## The phone and the softphone

`Softphone` (`src/softphone/Softphone.ts`) wraps JsSIP with no React in it and publishes a
snapshot after every change. It has two faces:

- **The Phone section** (`src/phone/`). `PhoneHost` is loaded on first use and stays mounted
  until sign-out, so a call outlives a change of screen.
- **The harness** (`SoftphoneScreen`), in the console under Diagnostics and alone on
  `softphone.html`, which the end-to-end runs drive.

JsSIP is injected through `SipStack`, so tests use a user agent that opens no socket. See
[softphone.md](softphone.md).

## Styling

Hand-written CSS, dark only. The accent colour marks position: the active item, the focused
control, the primary action. Green, amber and red are reserved for state, and nothing else
may use them.
