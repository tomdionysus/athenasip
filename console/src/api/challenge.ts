/** One challenge of a `WWW-Authenticate` value: its scheme and parameter names in lower case. */
export interface Challenge {
  scheme: string;
  params: Record<string, string>;
}

/**
 * Every challenge in a `WWW-Authenticate` value (RFC 9110 11.6.1). `fetch`
 * joins several headers into one with commas, so a value can hold more than one.
 */
export function readChallenges(header: string): Challenge[] {
  const challenges: Challenge[] = [];
  let at = 0;
  const token = /[A-Za-z0-9!#$%&'*+.^_`|~-]+/y;
  while (at < header.length) {
    while (at < header.length && /[\s,]/.test(header[at])) at += 1;
    token.lastIndex = at;
    const name = token.exec(header)?.[0];
    if (!name) { at += 1; continue; }
    at += name.length;
    while (header[at] === ' ' || header[at] === '\t') at += 1;
    if (header[at] !== '=') {
      challenges.push({ scheme: name.toLowerCase(), params: {} });
      continue;
    }
    at += 1;
    while (header[at] === ' ' || header[at] === '\t') at += 1;
    let value = '';
    if (header[at] === '"') {
      at += 1;
      while (at < header.length && header[at] !== '"') {
        if (header[at] === '\\') at += 1;
        value += header[at] ?? '';
        at += 1;
      }
      at += 1;
    } else {
      token.lastIndex = at;
      value = token.exec(header)?.[0] ?? '';
      at += value.length;
    }
    const current = challenges.at(-1);
    if (current) current.params[name.toLowerCase()] = value;
  }
  return challenges;
}

/** What a sign-on must be to satisfy a refused request (RFC 9470 3); empty when any will do. */
export interface StepUp {
  /** `acr_values` as sent. */
  acr?: string;
  /** Seconds. */
  maxAge?: number;
}

export function stepUp(header: string): StepUp {
  const params = readChallenges(header).find(({ scheme }) => scheme === 'bearer')?.params ?? {};
  return {
    ...(params.acr_values ? { acr: params.acr_values } : {}),
    ...(/^\d+$/.test(params.max_age ?? '') ? { maxAge: Number(params.max_age) } : {}),
  };
}
