import type { Attributes } from '../api/types';

/** Attributes as edited: indented JSON, and nothing at all where there are none. */
export function attributesText(attributes: Attributes): string {
  return Object.keys(attributes).length === 0 ? '' : JSON.stringify(attributes, null, 2);
}

/** The attributes to send: what was typed where it differs from what is held, and otherwise nothing, which leaves them alone. */
export function attributesChange(text: string, held: Attributes = {}): { attributes?: Attributes } {
  const parsed = parseAttributes(text);
  if (!('value' in parsed) || JSON.stringify(parsed.value) === JSON.stringify(held)) return {};
  return { attributes: parsed.value };
}

/** What was typed, as the node takes it, or why it would be refused. */
export function parseAttributes(text: string): { value: Attributes } | { problem: string } {
  if (!text.trim()) return { value: {} };
  try {
    const value: unknown = JSON.parse(text);
    if (value !== null && typeof value === 'object' && !Array.isArray(value)) return { value: value as Attributes };
  } catch {
    // Not JSON at all: the same answer.
  }
  return { problem: 'Attributes must be one JSON object, such as {"prefixes": ["+44"]}.' };
}
