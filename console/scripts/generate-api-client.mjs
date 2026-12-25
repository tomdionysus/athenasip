// Writes src/api/generated.ts from the server's OpenAPI document: `npm run generate:api`.
import { readFileSync, writeFileSync } from 'node:fs';
import { generate } from './api-client.ts';

const document = new URL('../../docs/api/openapi.yaml', import.meta.url);
const client = new URL('../src/api/generated.ts', import.meta.url);
writeFileSync(client, generate(readFileSync(document, 'utf8')));
