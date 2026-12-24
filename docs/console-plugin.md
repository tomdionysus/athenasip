# The Tir Admin plugin

AthenaSIP's admin screens can be drawn inside Tir Admin, the stack's console, as well as on the
node's own page. Both are the same screens (`console/src/app/AdminScreens.tsx`) with two entries:
`console/src/main.tsx` for the page and `console/src/plugin/plugin.ts` for the plugin. The contract
is Tir Admin's, `tir-admin-ui/contract`, taken at a tag.

In the plugin:

- The console signs people on. Each request asks it for the token, and a 401 sends the person back to
  sign on, passing on what the challenge asks for (RFC 9470). The plugin has no sign-in form, no sign-out,
  no screen for one's own password, and does not say who is signed on.
- The sections and every link are under the path the console gives, and every request goes to the
  node's origin.
- Dialogues are drawn inside the plugin's shadow root, with the focus kept in them.
- Sizes are those of the node's own page. That page sets `html` to 87.5% and the console does not, so the
  plugin scales every `rem` in its styles by that (`console/src/plugin/remSizes.ts`). A `rem` in an inline
  style is not scaled: put it in the stylesheets.
- Where a SIP WebSocket must be guessed, it is the node's host, not the console's.

`npm run build` in `console/` builds the page, then the plugin into the same directory:
`assets/plugin-<hash>.js`, one module with nothing external, and `.well-known/tir-admin.json`, which
names it. The node serves both as files, from `http.files.path`.

The console is on another origin, so each node must allow it:

```yaml
http:
  allowed_origins: ["https://console.example.com"]
```

None is allowed by default. Every answer to an allowed origin then carries the CORS headers, errors
and the event stream included, and a preflight needs no credential. Where
`sip.websocket_allowed_origins` is set, the softphone needs the console's origin there too.

## Trying it without a node

```
cd console
npm ci
npm run build
npm run stand-in        # or: npm run stand-in -- 4200
```

This serves the built plugin and an API with invented records at `http://127.0.0.1:4191`, to consoles on
the same machine, on any port. It takes any bearer token and lets it do everything; a request with none is
a 401. Changes last until it stops. It carries no calls, so the Phone section can be opened but not
registered, and it is not a node: it knows only the routes the console calls.
