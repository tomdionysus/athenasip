import type { Plugin } from 'tir-admin-ui/contract';
import styles from '../styles.css?inline';
import { mountAdmin } from './mount';

/** AthenaSIP's screens as a Tir Admin plugin; see `docs/console-plugin.md`. */
const plugin: Plugin = {
  contract: 1,
  mount: (root, host) => mountAdmin(root, host, {
    fetch: (input, init) => window.fetch(input, init),
    adoptStyles: (target) => {
      const sheet = new CSSStyleSheet();
      sheet.replaceSync(styles);
      target.adoptedStyleSheets = [sheet];
    },
  }),
};

export default plugin;
