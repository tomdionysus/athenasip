import type { Attributes } from '../api/types';

/** Attributes as edited: indented JSON, and nothing at all where there are none. */
export function attributesText(attributes: Attributes): string {
  return Object.keys(attributes).length === 0 ? '' : JSON.stringify(attributes, null, 2);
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
