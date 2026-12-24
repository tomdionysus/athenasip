import { defineConfig } from 'vite';

/** The stand-in node (`src/standin/`) as one file for Node to run. Never part of what a node serves. */
export default defineConfig({
  publicDir: false,
  build: {
    ssr: 'src/standin/main.ts',
    outDir: 'dist',
    target: 'node22',
    rollupOptions: { output: { entryFileNames: 'stand-in.js' } },
  },
});
