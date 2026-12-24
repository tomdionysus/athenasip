import { readFileSync, readdirSync } from 'node:fs';
import { describe, expect, it } from 'vitest';
import { ROOT_SIZE, atOurRootSize } from './remSizes';

/** The plugin's screens are the size they have on our own page, whose `html` is not the console's. */
describe('the plugin at our root size', () => {
  const sheets = readdirSync('src/styles').map((name) => readFileSync(`src/styles/${name}`, 'utf8'));

  it('scales every rem and nothing else', () => {
    expect(atOurRootSize('a{padding:1rem 3vw -.8rem;width:calc(100% - 2.5rem);height:26px;margin:0}'))
      .toBe('a{padding:0.875rem 3vw -0.7rem;width:calc(100% - 2.1875rem);height:26px;margin:0}');
    expect(atOurRootSize('.gap-2rem{color:#1rem}')).toBe('.gap-2rem{color:#1rem}');
  });

  it('uses the size our own page gives html', () => {
    const size = /^html \{ font-size: ([\d.]+)%; \}$/m.exec(sheets.join('\n'));
    expect(Number(size?.[1]) / 100).toBe(ROOT_SIZE);
  });

  it('gives text without a size of its own ours, not the console\'s', () => {
    const host = /^body, :host \{([^}]*)\}/m.exec(sheets.join('\n'));
    expect(host?.[1]).toMatch(/font-size: 1rem;/);
  });

  // In a media query a rem is the browser's own size on both pages, so scaling it would be wrong.
  it('finds no rem in a media query', () => {
    expect(sheets.join('\n').match(/@media[^{]*rem/g)).toBeNull();
  });
});
