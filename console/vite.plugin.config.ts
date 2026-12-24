import { readFileSync } from 'node:fs';
import { defineConfig, type Plugin } from 'vite';
import react from '@vitejs/plugin-react';

/**
 * The Tir Admin plugin, built after the console into the same directory: one
 * module with nothing external, named by its content, and the manifest that
 * names it. The server serves both as files.
 */
export default defineConfig({
  plugins: [react(), manifest()],
  publicDir: false,
  // A library build leaves this in the code, and a browser has no `process`.
  define: { 'process.env.NODE_ENV': '"production"' },
  build: {
    outDir: 'build',
    emptyOutDir: false,
    lib: { entry: 'src/plugin/plugin.ts', formats: ['es'] },
    rollupOptions: {
      output: { entryFileNames: 'assets/plugin-[hash].js', codeSplitting: false },
    },
  },
});

function manifest(): Plugin {
  return {
    name: 'tir-admin-manifest',
    generateBundle(_options, bundle) {
      const entry = Object.values(bundle).find((output) => output.type === 'chunk' && output.isEntry);
      if (!entry) this.error('the build has no plugin module');
      const { version } = JSON.parse(readFileSync('package.json', 'utf8')) as { version: string };
      this.emitFile({
        type: 'asset',
        fileName: '.well-known/tir-admin.json',
        source: `${JSON.stringify({ contract: 1, version, entry: `/${entry.fileName}` })}\n`,
      });
    },
  };
}
