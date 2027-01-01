import type { RssSubscriptions } from '../generated/schema';
import { utf8ByteLength } from './format';

export const RSS_MAX_FEEDS = 8;
export interface RssFeedItem { name: string; url: string }
export interface RssDraft extends RssSubscriptions {
  edit?: RssFeedItem & { index: number };
  bulk?: boolean;
}

export const rssLines = (f: string) => f.replace(/([^|]+\|[^|]+)\|/g, '$1\n');

export const isValidFeedName = (n: string) => !!n && utf8ByteLength(n) <= 30 && !/[\x00-\x1f\x7f|]/.test(n);
export const isValidFeedUrl = (u: string) => !!u && u.length <= 192 && /^https?:\/\/[^/?:]/.test(u) && !/[^!-~]|[#@\\|]/.test(u);

export function inferFeedName(url: string): string {
  const host = (url.trim().replace(/^https?:\/\//i, '').split(/[/?#:]/)[0] || 'RSS').replace(/^www\./i, '');
  return host.slice(0, 30) || 'RSS'; // Valid feed URLs are ASCII.
}

function feedLines(text: string) {
  const rows: (RssFeedItem & { line: number })[] = [];
  text.split('\n').forEach((raw, i) => {
    const value = raw.trim();
    if (!value) return;
    const p = value.indexOf('|');
    rows.push({
      line: i + 1,
      name: p < 0 ? inferFeedName(value) : value.slice(0, p).trim(),
      url: value.slice(p + 1).trim(),
    });
  });
  return rows;
}

export const parseRssFeedList = (text: string): RssFeedItem[] =>
  feedLines(text).map(({ name, url }) => ({ name, url }));

export const serializeRssFeedList = (items: RssFeedItem[], separator = '\n') =>
  items.map((x) => `${x.name}|${x.url}`).join(separator);

export function validateRssDraft({ relay, key = '', feeds, edit }: RssDraft) {
  relay = relay.trim();
  const items = feedLines(feeds);
  const rows = items.slice();
  // The settings Save button and Enter in the editor use the same pending row.
  if (edit) {
    const url = edit.url.trim();
    rows[edit.index] = { name: edit.name.trim() || inferFeedName(url), url, line: edit.index + 1 };
  }
  const count = rows.length;
  const relayInvalid = !!(relay || key || count) && (relay.length > 127 ||
    !/^http:\/\/[a-zA-Z0-9.-]+(\/[!-~]*)?$/.test(relay) || /[?#@|:\\]/.test(relay.slice(7)));
  const keyInvalid = !/^[a-zA-Z0-9_-]{0,64}$/.test(key);
  let error: 'rssLimit' | 'rssMissing' | 'rssErrName' | 'rssErrUrl' | 'rssErrDup' | undefined;
  let errorLine = 0;
  if (count > RSS_MAX_FEEDS) error = 'rssLimit';
  else if (!count && (relay || key)) error = 'rssMissing';
  else {
    for (const [index, { name, url, line }] of rows.entries()) {
      if (!isValidFeedName(name)) error = 'rssErrName';
      else if (!isValidFeedUrl(url)) error = 'rssErrUrl';
      else if (edit?.index === index && items.some((x, i) => i !== index && x.url === url)) error = 'rssErrDup';
      if (error) {
        errorLine = line;
        break;
      }
    }
  }
  const payload = error || relayInvalid || keyInvalid ? null :
    { relay, key, feeds: serializeRssFeedList(rows, '|') };
  return { payload, items, rows, count, error, errorLine, relayInvalid, keyInvalid };
}

export const rssPayload = (draft: RssDraft) => validateRssDraft(draft).payload;
