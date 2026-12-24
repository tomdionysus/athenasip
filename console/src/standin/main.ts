import { FakeAdminApi } from '../api/FakeAdminApi';
import { isLoopback } from './loopback';
import { standInNode } from './node';
import { filesUnder, serve } from './server';

// The stand-in node's composition root: `npm run stand-in [port]`, after `npm run build`.
const port = Number(process.argv[2] ?? 4190);
const node = await serve(port, standInNode({ api: new FakeAdminApi(), allows: isLoopback, file: filesUnder('build') }));
console.log(`A stand-in AthenaSIP node: ${node.origin}`);
console.log(`The plugin's manifest:     ${node.origin}/.well-known/tir-admin.json`);
process.once('SIGINT', () => void node.stop());
process.once('SIGTERM', () => void node.stop());
