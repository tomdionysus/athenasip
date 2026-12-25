import { readFileSync } from 'node:fs';
import { describe, expect, it } from 'vitest';
import { generate } from '../../scripts/api-client';
import { operations } from './generated';

/** A document of one schema, `Thing`, and no paths. */
function schema(yaml: string): string {
  const indented = yaml.split('\n').map((line) => `      ${line}`).join('\n');
  return generate(`paths: {}\ncomponents:\n  schemas:\n    Thing:\n${indented}\n`);
}

/** A document of one operation. */
function operation(path: string, yaml: string): string {
  const indented = yaml.split('\n').map((line) => `      ${line}`).join('\n');
  return generate(`paths:\n  ${path}:\n    get:\n${indented}\n`);
}

describe('the generated client', () => {
  it('is what the document gives (npm run generate:api)', () => {
    const read = (path: string) => readFileSync(new URL(path, import.meta.url), 'utf8');
    expect(read('./generated.ts') === generate(read('../../../docs/api/openapi.yaml'))).toBe(true);
  });

  it('gives a request its method, its path and its body', () => {
    expect(operations.updateRealm('example.com', { nonce_expiry: 60 })).toEqual({
      method: 'PUT', path: '/realms/example.com', body: { nonce_expiry: 60 },
    });
    expect(operations.listRealms()).toEqual({ method: 'GET', path: '/realms' });
  });

  it('keeps a parameter to one segment', () => {
    expect(operations.getCall('a/b@c?d').path).toBe('/calls/a%2Fb%40c%3Fd');
    expect(operations.getSubscriber('r/1', 'u').path).toBe('/realms/r%2F1/subscribers/u');
  });

  it('sends only the query it was given', () => {
    expect(operations.listCallRecords().path).toBe('/call-records');
    expect(operations.listCallRecords({ limit: 50 }).path).toBe('/call-records?limit=50');
    expect(operations.listRegistrations({ realm: 'a&b' }).path).toBe('/registrations?realm=a%26b');
  });
});

describe('a schema', () => {
  it('marks what is not required as optional', () => {
    expect(schema('type: object\nrequired: [a]\nproperties:\n  a: {type: string}\n  b: {type: integer}'))
      .toContain('export type Thing = {\n  a: string;\n  b?: number;\n};');
  });

  it('says what may be null, once', () => {
    expect(schema('type: string\nnullable: true')).toContain('export type Thing = string | null;');
    expect(schema('type: string\nnullable: true\nenum: [a, null]')).toContain("export type Thing = 'a' | null;");
  });

  it('describes a list, a map and an open object', () => {
    expect(schema('type: array\nitems: {type: string, enum: [a, b]}')).toContain("export type Thing = Array<'a' | 'b'>;");
    expect(schema('type: object\nadditionalProperties: {type: integer}')).toContain('export type Thing = Record<string, number>;');
    expect(schema('type: object\nadditionalProperties: true')).toContain('export type Thing = Record<string, unknown>;');
  });

  it('keeps a description from ending its own comment', () => {
    expect(schema('type: string\ndescription: "a */ b"')).toContain('/** a *\\/ b */\n');
  });

  it('refuses what it does not know', () => {
    expect(() => schema('allOf: []')).toThrow('Thing: allOf is not supported');
    expect(() => schema('type: object\nrequired: [b]\nproperties:\n  a: {type: string}')).toThrow('b is required and not described');
  });
});

describe('an operation', () => {
  it('is typed by its success, void where there is none to read', () => {
    expect(operation('/a', 'operationId: a\nresponses:\n  "204": {description: Done}')).toContain('a: (): ApiRequest<void> =>');
  });

  it('is left out where it is served outside the API', () => {
    const document = 'paths:\n  /metrics:\n    servers: [{url: /}]\n    get: {operationId: getMetrics, responses: {}}\n';
    expect(generate(document)).not.toContain('getMetrics');
  });

  it('is refused without a name, a success or a description of its path', () => {
    expect(() => operation('/a', 'responses: {}')).toThrow('GET /a has no operationId');
    expect(() => operation('/a', 'operationId: a\nresponses:\n  "404": {description: No}')).toThrow('a: no success is described');
    expect(() => operation('/{b}', 'operationId: a\nresponses:\n  "204": {description: Done}')).toThrow('a: {b} is not described');
  });
});
