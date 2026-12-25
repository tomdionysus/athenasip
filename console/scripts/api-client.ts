import { parse } from 'yaml';

/**
 * TypeScript from the server's OpenAPI document: a type for each schema, and
 * for each `operationId` a function giving the request, typed by its answer.
 * It covers what that document uses and refuses the rest by name, since a
 * keyword skipped in silence would be a type that is quietly wrong.
 */
export function generate(document: string): string {
  const api = parse(document) as Document;
  const out: string[] = [HEADER];
  for (const [name, schema] of Object.entries(api.components?.schemas ?? {})) {
    out.push(declaration(name, schema));
  }
  const operations: string[] = [];
  const seen = new Set<string>();
  for (const [path, item] of Object.entries(api.paths)) {
    // Served somewhere other than `/api/v1`, as `/metrics` is: not this client's.
    if (item.servers) continue;
    for (const key of Object.keys(item)) {
      if (key !== 'parameters' && !METHODS.has(key)) throw new Error(`${path}: ${key} is not supported`);
    }
    for (const method of METHODS) {
      const operation = item[method] as Operation | undefined;
      if (!operation) continue;
      const where = `${method.toUpperCase()} ${path}`;
      if (!operation.operationId) throw new Error(`${where} has no operationId`);
      if (seen.has(operation.operationId)) throw new Error(`${operation.operationId} is named twice`);
      seen.add(operation.operationId);
      operations.push(call(api, path, method, operation, (item.parameters ?? []) as Array<Parameter | Reference>));
    }
  }
  out.push(`export const operations = {\n${operations.join('\n')}\n};\n`);
  return out.join('\n');
}

interface Reference { $ref: string }

interface Schema {
  $ref?: string;
  type?: string;
  description?: string;
  nullable?: boolean;
  enum?: unknown[];
  required?: string[];
  properties?: Record<string, Schema>;
  additionalProperties?: boolean | Schema;
  items?: Schema;
}

interface Parameter { name: string; in: string; required?: boolean; schema: Schema }

type Content = Record<string, { schema?: Schema }>;

interface Operation {
  operationId?: string;
  summary?: string;
  parameters?: Array<Parameter | Reference>;
  requestBody?: { required?: boolean; content: Content };
  responses: Record<string, { content?: Content }>;
}

interface Document {
  paths: Record<string, Record<string, unknown>>;
  components?: { schemas?: Record<string, Schema>; parameters?: Record<string, Parameter> };
}

const METHODS = new Set(['get', 'put', 'post', 'delete']);
const SCHEMA_REF = '#/components/schemas/';
const PARAMETER_REF = '#/components/parameters/';

/** Said in the type, or, as a bound or an example is, nothing a type can say. */
const KEYWORDS = new Set([
  '$ref', 'type', 'description', 'nullable', 'enum', 'required', 'properties', 'additionalProperties', 'items',
  'format', 'example', 'default', 'pattern', 'minimum', 'maximum', 'minLength', 'maxLength',
]);

const HEADER = `// Generated from docs/api/openapi.yaml by \`npm run generate:api\`. Change the document, not this file.

/** One request, and the type of what answers it. \`answer\` is never set: it carries the type. */
export interface ApiRequest<Answer> {
  readonly method: 'GET' | 'PUT' | 'POST' | 'DELETE';
  /** Below \`/api/v1\`, its parameters encoded. */
  readonly path: string;
  readonly body?: unknown;
  readonly answer?: Answer;
}

/** A path parameter as one segment, whatever \`@\` or \`/\` it holds. */
function segment(value: string | number): string {
  return encodeURIComponent(value);
}

/** The query string, without what was not given. */
function search(query: Record<string, string | number | boolean | undefined>): string {
  const given = Object.entries(query).filter(([, value]) => value !== undefined);
  return given.length ? \`?\${given.map(([name, value]) => \`\${name}=\${encodeURIComponent(value!)}\`).join('&')}\` : '';
}
`;

function declaration(name: string, schema: Schema): string {
  return `${comment(schema.description, '')}export type ${name} = ${type(schema, '', name)};\n`;
}

function comment(text: string | undefined, indent: string): string {
  if (!text?.trim()) return '';
  const lines = text.trim().replaceAll('*/', '*\\/').split('\n').map((line) => line.trimEnd());
  if (lines.length === 1) return `${indent}/** ${lines[0]} */\n`;
  return `${indent}/**\n${lines.map((line) => `${indent} *${line ? ` ${line}` : ''}\n`).join('')}${indent} */\n`;
}

function type(schema: Schema, indent: string, where: string): string {
  for (const key of Object.keys(schema)) {
    if (!KEYWORDS.has(key)) throw new Error(`${where}: ${key} is not supported`);
  }
  const plain = unnullable(schema, indent, where);
  return schema.nullable && !schema.enum?.includes(null) ? `${plain} | null` : plain;
}

function unnullable(schema: Schema, indent: string, where: string): string {
  if (schema.$ref) return name(schema.$ref, SCHEMA_REF, where);
  if (schema.enum) return schema.enum.map((value) => literal(value)).join(' | ');
  switch (schema.type) {
    case 'string': return 'string';
    case 'boolean': return 'boolean';
    case 'integer':
    case 'number': return 'number';
    case 'array': {
      if (!schema.items) throw new Error(`${where}: an array without items`);
      return `Array<${type(schema.items, indent, `${where}[]`)}>`;
    }
    case 'object': return object(schema, indent, where);
    default: throw new Error(`${where}: type ${schema.type} is not supported`);
  }
}

function object(schema: Schema, indent: string, where: string): string {
  const properties = Object.entries(schema.properties ?? {});
  const more = schema.additionalProperties;
  const open = typeof more === 'object' ? `Record<string, ${type(more, indent, `${where}.*`)}>` : 'Record<string, unknown>';
  if (!properties.length) return open;
  for (const required of schema.required ?? []) {
    if (!schema.properties?.[required]) throw new Error(`${where}: ${required} is required and not described`);
  }
  const inner = `${indent}  `;
  const fields = properties.map(([key, value]) => {
    const optional = schema.required?.includes(key) ? '' : '?';
    return `${comment(value.description, inner)}${inner}${property(key)}${optional}: ${type(value, inner, `${where}.${key}`)};\n`;
  });
  return `{\n${fields.join('')}${indent}}${more ? ` & ${open}` : ''}`;
}

function call(api: Document, path: string, method: string, operation: Operation, shared: Array<Parameter | Reference>): string {
  const where = operation.operationId!;
  const parameters = [...shared, ...(operation.parameters ?? [])].map((given) => resolve(api, given, where));
  const args: string[] = [];
  const target = path.replace(/\{([^}]+)\}/g, (_, key: string) => {
    const parameter = parameters.find((candidate) => candidate.in === 'path' && candidate.name === key);
    if (!parameter) throw new Error(`${where}: {${key}} is not described`);
    args.push(`${argument(key, where)}: ${type(parameter.schema, '', `${where} ${key}`)}`);
    return `\${segment(${key})}`;
  });

  const body = operation.requestBody && json(operation.requestBody.content, where);
  if (body) args.push(`body${operation.requestBody!.required ? '' : '?'}: ${type(body, '  ', `${where} body`)}`);

  const query = parameters.filter((parameter) => parameter.in === 'query');
  const other = parameters.find((parameter) => parameter.in !== 'query' && parameter.in !== 'path');
  if (other) throw new Error(`${where}: a parameter in ${other.in} is not supported`);
  if (query.length) {
    const fields = query.map((parameter) => `${property(parameter.name)}${parameter.required ? '' : '?'}: ${type(parameter.schema, '', `${where} ${parameter.name}`)}`);
    args.push(`query: { ${fields.join('; ')} }${query.some((parameter) => parameter.required) ? '' : ' = {}'}`);
  }

  const fields = [`method: '${method.toUpperCase()}'`, `path: \`${target}${query.length ? '${search(query)}' : ''}\``, ...(body ? ['body'] : [])];
  return `${comment(operation.summary, '  ')}  ${where}: (${args.join(', ')}): ApiRequest<${answer(operation, where)}> => ({ ${fields.join(', ')} }),`;
}

/** What a success carries: one type, or void where nothing comes back. */
function answer(operation: Operation, where: string): string {
  const types = Object.entries(operation.responses)
    .filter(([status]) => status.startsWith('2'))
    .map(([status, response]) => {
      if (!response.content) return 'void';
      const [media, content] = Object.entries(response.content)[0];
      if (media !== 'application/json') return 'string';
      if (!content.schema) throw new Error(`${where}: ${status} has no schema`);
      return type(content.schema, '  ', `${where} ${status}`);
    });
  if (!types.length) throw new Error(`${where}: no success is described`);
  return [...new Set(types)].join(' | ');
}

function json(content: Content, where: string): Schema {
  const schema = content['application/json']?.schema;
  if (!schema) throw new Error(`${where}: a body that is not JSON is not supported`);
  return schema;
}

function resolve(api: Document, given: Parameter | Reference, where: string): Parameter {
  if (!('$ref' in given)) return given;
  const found = api.components?.parameters?.[name(given.$ref, PARAMETER_REF, where)];
  if (!found) throw new Error(`${where}: ${given.$ref} is not in the document`);
  return found;
}

function name(ref: string, prefix: string, where: string): string {
  if (!ref.startsWith(prefix)) throw new Error(`${where}: ${ref} is not supported`);
  return ref.slice(prefix.length);
}

function argument(key: string, where: string): string {
  if (!IDENTIFIER.test(key) || key === 'body' || key === 'query') throw new Error(`${where}: {${key}} cannot name an argument`);
  return key;
}

const IDENTIFIER = /^[A-Za-z_$][\w$]*$/;

function property(key: string): string {
  return IDENTIFIER.test(key) ? key : literal(key);
}

function literal(value: unknown): string {
  if (typeof value !== 'string') return JSON.stringify(value);
  return `'${value.replaceAll('\\', '\\\\').replaceAll("'", "\\'")}'`;
}
