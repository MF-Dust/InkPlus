import type { RssSubscriptions } from '../generated/schema';
import { utf8ByteLength } from './format';

export function rssLines(feeds: string): string {
  const parts = feeds.split('|');
  const lines = [];
  for (let i = 1; i < parts.length; i += 2) lines.push(parts[i - 1] + '|' + parts[i]);
  return lines.join('\n');
}

export function rssPayload(draft: RssSubscriptions): RssSubscriptions | null {
  const relay = draft.relay.trim();
  const key = draft.key ?? '';
  const lines = draft.feeds.split('\n').map((s) => s.trim()).filter(Boolean);
  if (!relay && !key && !lines.length) return { relay, key, feeds: '' };
  if (!/^http:\/\/[a-zA-Z0-9.-]+(\/[!-~]*)?$/.test(relay) || /[?#@|:\\]/.test(relay.slice(7)) ||
      relay.length > 127 || !/^[a-zA-Z0-9_-]{0,64}$/.test(key) || !lines.length || lines.length > 8) return null;
  const pairs = [];
  for (const line of lines) {
    const [name, url, extra] = line.split('|').map((s) => s.trim());
    if (extra !== undefined || !name || utf8ByteLength(name) > 30 || /[\x00-\x1f\x7f]/.test(name) ||
        !url || url.length > 192 || !/^https?:\/\/[^/]/.test(url) || /[^!-~]|[#@\\]/.test(url)) return null;
    pairs.push(name, url);
  }
  return { relay, key, feeds: pairs.join('|') };
}
