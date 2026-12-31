export async function prepareTxtForUpload(file: File): Promise<{ blob: Blob; convertedFrom: string | null }> {
  if (/\.txt$/i.test(file.name)) {
    const b = new Uint8Array(await file.arrayBuffer());
    if (!((b[0] === 255 && b[1] === 254) || (b[0] === 254 && b[1] === 255) || (b[0] === 239 && b[1] === 187 && b[2] === 191))) {
      try {
        new TextDecoder('utf-8', { fatal: true }).decode(b);
      } catch {
        try {
          return { blob: new Blob([new TextEncoder().encode(new TextDecoder('gb18030').decode(b))]), convertedFrom: 'GBK' };
        } catch {}
      }
    }
  }
  return { blob: file, convertedFrom: null };
}
