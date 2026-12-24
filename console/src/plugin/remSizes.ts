/** The font size our own page gives `html` (`styles/base.css`), as a part of the browser's. */
export const ROOT_SIZE = 0.875;

/**
 * A `rem` is measured from the page's `html`, which in Tir Admin is the
 * console's, at the browser's own size. This rewrites every `rem` of a
 * stylesheet to what it measures on our page.
 */
export function atOurRootSize(css: string): string {
  return css.replace(/(?<![\w#.-])(-?(?:\d+\.?\d*|\.\d+))rem\b/g, (_, size: string) => `${Number((Number(size) * ROOT_SIZE).toFixed(5))}rem`);
}
