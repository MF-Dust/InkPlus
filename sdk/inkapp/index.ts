/** INKAPP host SDK. Transport and authorization remain the host's responsibility. */
export * from './host.generated';
import { foreground22, type FsWritePart, type Limits } from './host.generated';

/** Split binary data without interpreting UTF-8. Submit one part per successful reply.
 * Empty files use fsWrite instead. A transfer is durable only after the final reply.
 */
export function writeParts(path: string, data: Uint8Array, replace: boolean,
                           limits: Pick<Limits, 'pathBytes' | 'requestBytes' | 'dataBytes'>): FsWritePart[] {
  const name = path.slice(6);
  const utf8 = new TextEncoder();
  const bytes = utf8.encode(path);
  if (!path.startsWith('data:/') || !name || /^ |[. ]$|[/:\\\x00-\x1f\x7f]/.test(name) ||
      new TextDecoder().decode(bytes) !== path || bytes.length - 6 > foreground22.nameBytes)
    throw new TypeError('Expected a single data:/ file');
  const chunk = Math.min(foreground22.partBytes, limits.requestBytes - bytes.length);
  if (!Number.isSafeInteger(chunk) || chunk <= 0 || !(bytes.length <= limits.pathBytes) ||
      !data.length || !(data.length <= Math.min(foreground22.dataBytes, limits.dataBytes)))
    throw new RangeError('File or request outside foreground limits');
  const parts: FsWritePart[] = [];
  for (let offset = 0; offset < data.length; offset += chunk) {
    const end = Math.min(data.length, offset + chunk);
    parts.push({ path, data: new Uint8Array(data.subarray(offset, end)), offset, final: end === data.length, replace });
  }
  return parts;
}
