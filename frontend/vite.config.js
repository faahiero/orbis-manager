import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';

export default defineConfig({
  plugins: [react()],
  build: {
    outDir: 'dist',
    emptyOutDir: true,
    assetsInlineLimit: 0,
    rollupOptions: {
      output: {
        // Keep main entry as app.js for embed_assets.py compatibility
        entryFileNames: 'assets/app.js',
        // Use hash for dynamic import chunks to enable code splitting
        chunkFileNames: 'assets/[name]-[hash].js',
        // Use hash for assets (images, fonts, etc.) to avoid name collisions
        // Keep CSS as app.css for embed_assets.py compatibility
        assetFileNames: (assetInfo) => {
          if (assetInfo.name && assetInfo.name.endsWith('.css')) {
            return 'assets/app.css';
          }
          return 'assets/[name]-[hash].[ext]';
        },
        manualChunks: {
          // Vendor chunk for React core
          vendor: ['react', 'react-dom'],
          // Separate chunk for qrcode library
          qrcode: ['qrcode'],
        },
      },
    },
  },
});