import preact from '@preact/preset-vite';
import { defineConfig } from 'vite';
import { viteSingleFile } from 'vite-plugin-singlefile';

export default defineConfig({
  plugins: [preact(), viteSingleFile()],
  build: {
    target: 'es2020',
    // The same bundle must fit the device with both CI and local Node gzip.
    minify: 'terser',
    terserOptions: { compress: { passes: 2 } },
    cssMinify: true,
    assetsInlineLimit: 100_000_000,
    reportCompressedSize: true,
  },
});
