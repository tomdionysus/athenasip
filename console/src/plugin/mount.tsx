import { createRoot } from 'react-dom/client';
import { BrowserRouter } from 'react-router-dom';
import type { PluginHost } from 'tir-admin-ui/contract';
import { HttpAdminApi } from '../api/HttpAdminApi';
import { SurroundingsContext } from '../app/surroundings';
import { Session } from '../auth/Session';
import { EmbeddedApp } from './EmbeddedApp';

/** What the plugin takes from the browser. */
export interface PluginBrowser {
  fetch: typeof globalThis.fetch;
  adoptStyles: (root: ShadowRoot) => void;
}

/**
 * The plugin's composition root: draws the screens in `root` for the console
 * and answers how to take them away again. The console signs people on, so the
 * session here holds who the node says they are and never a token.
 */
export function mountAdmin(root: ShadowRoot, host: PluginHost, browser: PluginBrowser): () => void {
  const session = new Session();
  let refreshing = false;
  const api: HttpAdminApi = new HttpAdminApi({
    baseUrl: host.apiBase,
    fetch: browser.fetch,
    token: () => host.accessToken(),
    onUnauthorized: ({ stepUp }) => host.reauthenticate(stepUp.acr, stepUp.maxAge),
    // A role may have been taken away: re-read them, one request at a time.
    onForbidden: () => {
      if (refreshing) return;
      refreshing = true;
      void api.session()
        .then((info) => session.update(info))
        .catch(() => undefined)
        .finally(() => { refreshing = false; });
    },
  });

  browser.adoptStyles(root);
  const screens = root.appendChild(root.ownerDocument.createElement('div'));
  screens.className = 'embedded-root';
  const react = createRoot(screens, { onUncaughtError: (cause) => host.log.error('AthenaSIP: a screen failed', cause) });
  react.render(
    <SurroundingsContext value={{ overlays: root, nodeUrl: host.apiBase, cluster: host.cluster.id }}>
      <BrowserRouter basename={host.basePath}>
        <EmbeddedApp api={api} session={session} />
      </BrowserRouter>
    </SurroundingsContext>,
  );

  return () => {
    react.unmount();
    screens.remove();
    session.signOut();
  };
}
