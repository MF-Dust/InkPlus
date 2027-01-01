import assert from 'node:assert/strict';
import test from 'node:test';
import {
  inferFeedName,
  parseRssFeedList,
  rssLines,
  rssPayload,
  serializeRssFeedList,
  validateRssDraft,
} from '../src/utils/rss';
import { getRss, putRss, setAuthToken, clearAuthToken } from '../src/api';
import { API_HEADERS, API_ENDPOINTS } from '../src/generated/schema';

const relay = 'http://relay.invalid/';
const line = '阅读|https://example.invalid/feed?a=b&c=d';

test('RSS keeps names paired with each URL across edits and validates byte limits', () => {
  const feeds = line + '\nNews | http://example.invalid/rss';
  const payload = rssPayload({ relay, feeds });
  assert.equal(rssLines(payload!.feeds), feeds.replace(' | ', '|'));
  assert.equal(rssPayload({ relay, feeds: '文'.repeat(11) + line }), null);
  assert.equal(rssPayload({ relay, feeds: line + '|' }), null);
  assert.equal(rssPayload({ relay: 'https://relay.invalid/', feeds }), null);
  assert.equal(rssPayload({ relay, feeds: 'x|file:///books' }), null);
  assert.equal(rssPayload({ relay, feeds: Array(9).fill(line).join('\n') }), null);
  assert.ok(rssPayload({ relay, feeds: Array(8).fill(line).join('\n') }));
  assert.deepEqual(rssPayload({ relay: '', feeds: '' }), { relay: '', feeds: '', key: '' });
  assert.equal(validateRssDraft({ relay, feeds: line + '\nbad-line' }).errorLine, 2);
  assert.equal(inferFeedName('https://www.example.com/rss.xml'), 'example.com');
  const parsed = parseRssFeedList(line + '\nNews|http://example.invalid/rss');
  assert.equal(parsed.length, 2);
  assert.equal(serializeRssFeedList(parsed), line + '\nNews|http://example.invalid/rss');
});

test('RSS uses the authenticated device queue and sends the write header only on PUT', async () => {
  const restore = globalThis.fetch;
  let busy = false;
  const calls: string[] = [];
  setAuthToken('test-only');
  globalThis.fetch = async (url, init) => {
    assert.equal(busy, false);
    busy = true;
    assert.equal(url, API_ENDPOINTS.rssGet.path);
    const headers = new Headers(init?.headers);
    assert.ok(headers.has(API_HEADERS.authToken));
    calls.push(init!.method!);
    assert.equal(headers.has(API_HEADERS.csrf), init?.method === 'PUT');
    await Promise.resolve();
    busy = false;
    return Response.json(init?.method === 'GET' ? { relay, feeds: line } : { ok: true });
  };
  try {
    const [cfg] = await Promise.all([getRss(), putRss({ relay, feeds: line })]);
    assert.deepEqual(cfg, { relay, feeds: line });
    assert.deepEqual(calls, ['GET', 'PUT']);
  } finally {
    clearAuthToken();
    globalThis.fetch = restore;
  }
});
test('RSS accepts bare URLs, keeps UTF-8 limits and reports the original text line', () => {
  const feed = 'https://www.news.invalid/rss';
  const raw = '\r\n ' + feed + ' \r\n\n' + line;
  const checked = validateRssDraft({ relay, feeds: raw });
  assert.equal(checked.count, 2);
  assert.equal(checked.payload?.feeds, 'news.invalid|' + feed + '|' + line);
  assert.equal(validateRssDraft({ relay, feeds: raw + '\nhttps://?x=1' }).errorLine, 5);
  assert.equal(validateRssDraft({ relay, feeds: '文'.repeat(11) + '|' + feed }).error, 'rssErrName');
  assert.equal(validateRssDraft({ relay, feeds: feed + 'x'.repeat(193) }).error, 'rssErrUrl');
  assert.equal(validateRssDraft({ relay: 'https://bad.invalid', feeds: raw }).relayInvalid, true);
  assert.equal(validateRssDraft({ relay, key: 'x'.repeat(65), feeds: raw }).keyInvalid, true);
  assert.equal(validateRssDraft({ relay, feeds: '' }).error, 'rssMissing');
  assert.equal(validateRssDraft({ relay, feeds: Array(9).fill(feed).join('\n') }).error, 'rssLimit');
});

test('RSS global save includes the pending row and does not submit editor metadata', () => {
  const edit = { index: 1, name: '', url: 'https://news.invalid/rss' };
  const draft = { relay, feeds: line, edit };
  assert.deepEqual(rssPayload(draft), { relay, key: '', feeds: line + '|news.invalid|' + edit.url });
  assert.equal(validateRssDraft({ ...draft, edit: { ...edit, url: line.split('|')[1] } }).error, 'rssErrDup');
  assert.equal(rssPayload({ ...draft, edit: { ...edit, name: '订阅', index: 0 } })?.feeds, '订阅|' + edit.url);
  assert.equal(rssPayload({ ...draft, edit: { ...edit, url: '' } }), null);
  assert.equal(rssPayload({ ...draft, edit: { ...edit, name: 'X|Y' } }), null);
  assert.deepEqual(rssPayload({ relay, feeds: line, bulk: true }), { relay, key: '', feeds: line });
});
