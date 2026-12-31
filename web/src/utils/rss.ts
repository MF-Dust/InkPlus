import type { RssSubscriptions } from '../generated/schema';
import { utf8ByteLength } from './format';

export const RSS_MAX_FEEDS = 8;
export interface RssFeedItem { name: string; url: string }

export const rssLines = (f: string) => {
  const p = f.split('|'), o = [];
  for (let i = 1; i < p.length; i += 2) o.push(`${p[i - 1]}|${p[i]}`);
  return o.join('\n');
};

const nonEmptyLines = (text: string) =>
  text.split('\n').reduce<Array<[number, string]>>((a, s, i) => {
    const t = s.trim();
    if (t) a.push([i + 1, t]);
    return a;
  }, []);

export const parseRssFeedList = (text: string): RssFeedItem[] =>
  nonEmptyLines(text).map(([, line]) => {
    const i = line.indexOf('|');
    return i < 0 ? { name: '', url: line } : { name: line.slice(0, i).trim(), url: line.slice(i + 1).trim() };
  });

export const serializeRssFeedList = (items: RssFeedItem[]) =>
  items.map((x) => `${x.name}|${x.url}`).join('\n');

export const isValidFeedName = (n: string) => !!n && utf8ByteLength(n) <= 30 && !/[\x00-\x1f\x7f|]/.test(n);
export const isValidFeedUrl = (u: string) => !!u && u.length <= 192 && /^https?:\/\/[^/]/.test(u) && !/[^!-~]|[#@\\|]/.test(u);

export function inferFeedName(url: string): string {
  const host = (url.trim().replace(/^https?:\/\//i, '').split(/[/?#:]/)[0] || 'RSS').replace(/^www\./i, '');
  let s = '';
  for (const ch of host) {
    if (utf8ByteLength(s + ch) > 30) break;
    s += ch;
  }
  return s || 'RSS';
}

export function validateRssDraft(draft: RssSubscriptions): { payload: RssSubscriptions | null; errorLine: number; count: number } {
  const relay = draft.relay.trim(), key = draft.key ?? '', rows = nonEmptyLines(draft.feeds);
  if (!relay && !key && !rows.length) return { payload: { relay, key, feeds: '' }, errorLine: 0, count: 0 };
  if (!/^http:\/\/[a-zA-Z0-9.-]+(\/[!-~]*)?$/.test(relay) || /[?#@|:\\]/.test(relay.slice(7)) ||
      relay.length > 127 || !/^[a-zA-Z0-9_-]{0,64}$/.test(key) || !rows.length || rows.length > RSS_MAX_FEEDS) {
    return { payload: null, errorLine: 0, count: rows.length };
  }
  const pairs: string[] = [];
  for (const [line, text] of rows) {
    const p = text.split('|').map((s) => s.trim());
    if (p.length !== 2 || !isValidFeedName(p[0]) || !isValidFeedUrl(p[1])) return { payload: null, errorLine: line, count: rows.length };
    pairs.push(p[0], p[1]);
  }
  return { payload: { relay, key, feeds: pairs.join('|') }, errorLine: 0, count: rows.length };
}

export const rssPayload = (draft: RssSubscriptions) => validateRssDraft(draft).payload;
