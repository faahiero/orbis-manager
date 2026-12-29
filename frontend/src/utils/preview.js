export const IMAGE_PREVIEW_RE = /\.(png|jpg|jpeg|gif|webp)$/;
export const VIDEO_PREVIEW_RE = /\.(mp4|webm)$/;
export const TEXT_PREVIEW_RE = /\.(txt|log|ini|json|md|c|h|js|css|html|xml|cfg|conf|yaml|yml|sh|csv)$/;
export const TEXT_PREVIEW_MAX_BYTES = 512 * 1024;

export function canPreviewFile(name, sizeBytes = 0) {
  const lower = String(name || '').toLowerCase();
  if (IMAGE_PREVIEW_RE.test(lower) || VIDEO_PREVIEW_RE.test(lower)) return true;
  if (TEXT_PREVIEW_RE.test(lower)) return Number(sizeBytes || 0) <= TEXT_PREVIEW_MAX_BYTES;
  return false;
}
