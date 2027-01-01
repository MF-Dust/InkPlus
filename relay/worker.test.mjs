import test from 'node:test';
import assert from 'node:assert/strict';
import { serve } from './worker.mjs';

const feed = 'https://feed.invalid/rss?a=1&b=2';
const env = { RSS_KEY: 'test-only' };
const article = '<item><title>每日新闻 / 今天</title><guid>100</guid><link>/post</link>' +
  '<pubDate>2026-12-31T12:00:00Z</pubDate><description>summary</description></item>';
const embedded = '<item><title>' + '中文'.repeat(22) + '</title><guid>101</guid>' +
  '<content:encoded><![CDATA[<p>正文 &amp; 阅读</p><p>第二段</p>]]></content:encoded></item>';
const rss = (...items) => '<rss><channel>' + items.join('') + '</channel></rss>';

function request(fetcher, id, overrides) {
  const url = new URL('https://relay.invalid/rss');
  url.search = new URLSearchParams({ k: env.RSS_KEY, u: feed, ...overrides });
  if (id !== undefined) url.searchParams.set('id', id);
  return serve(new Request(url), env, fetcher);
}

async function unpack(response) {
  assert.equal(response.status, 200);
  const bytes = Buffer.from(await response.arrayBuffer());
  assert.equal(bytes.toString('ascii', 0, 7), 'A7RSS2 ');
  assert.equal(Number(bytes.toString('ascii', 10, 16)), bytes.length);
  const count = Number(bytes.toString('ascii', 7, 9));
  const utf8 = new TextDecoder('utf-8', { fatal: true });
  const rows = [];
  for (let i = 1; i <= count; ++i) {
    const row = bytes.subarray(80 * i, 80 * (i + 1));
    assert.equal(row[79], 10);
    const id = row.toString('ascii', 0, 12);
    assert.match(id, /^[\w-]{12}$/);
    rows.push({ id, date: row.toString('ascii', 13, 18), title: utf8.decode(row.subarray(19, 79)).trim() });
  }
  return { rows, size: bytes.length, body: utf8.decode(bytes.subarray(80 * (count + 1))) };
}

test('directory never fetches pages, then only the chosen article is fetched despite reordering', async () => {
  const calls = [];
  let xml = rss(article, embedded);
  const fetcher = async (url, init) => {
    calls.push(url);
    assert.equal(init.redirect, 'manual');
    return new Response(url === feed ? xml :
      '<body><nav>menu</nav><article><p>paragraph 1</p><script>skip</script><p>全文</p></article></body>');
  };
  const list = await unpack(await request(fetcher));
  assert.equal(list.size, 240);
  assert.equal(list.body, '');
  assert.equal(list.rows[0].date, '12-31');
  assert.equal(list.rows[1].title, '中文'.repeat(10));
  assert.deepEqual(calls, [feed]);
  xml = rss(embedded, article);
  const chosen = await unpack(await request(fetcher, list.rows[0].id));
  assert.deepEqual(chosen.rows, [list.rows[0]]);
  assert.equal(chosen.body, '每日新闻 / 今天\n12-31\n\nparagraph 1\n全文\n');
  assert.deepEqual(calls, [feed, feed, 'https://feed.invalid/post']);
  const full = await unpack(await request(fetcher, list.rows[1].id));
  assert.match(full.body, /正文 & 阅读\n第二段/);
  assert.equal(calls.length, 4);
  xml = rss(embedded);
  assert.equal((await request(fetcher, list.rows[0].id)).status, 404);
});

test('Atom links, escaped HTML, deduplication, version changes and the 20-row limit', async () => {
  const entry = '<entry><title>Story &amp; news</title><id>urn:test</id>' +
    '<link rel="alternate" href="/ignored"/><content type="html">&lt;p&gt;body&lt;/p&gt;</content></entry>';
  let xml = '<feed>' + entry.repeat(2) + '</feed>';
  const fetcher = async url => { assert.equal(url, feed); return new Response(xml); };
  const { rows } = await unpack(await request(fetcher));
  assert.equal(rows.length, 1);
  assert.equal(rows[0].title, 'Story & news');
  assert.match((await unpack(await request(fetcher, rows[0].id))).body, /\nbody\n$/);
  xml = xml.replaceAll('body', 'updated');
  assert.equal((await request(fetcher, rows[0].id)).status, 404);
  xml = rss(...Array.from({ length: 25 }, (_, i) => article.replace('100', String(i))));
  const list = await unpack(await request(fetcher));
  assert.equal(list.size, 1680);
  assert.equal(list.rows.length, 20);
});

test('device-selected feeds share one relay without sharing article IDs', async () => {
  const second = 'http://other.invalid/new-feed';
  const calls = [];
  const fetcher = async url => {
    calls.push(url);
    return new Response(rss(embedded));
  };
  const first = await unpack(await request(fetcher));
  const list = await unpack(await request(fetcher, undefined, { u: second }));
  assert.notEqual(first.rows[0].id, list.rows[0].id);
  assert.equal((await request(fetcher, first.rows[0].id, { u: second })).status, 404);
  const full = await unpack(await request(fetcher, list.rows[0].id, { u: second }));
  assert.match(full.body, /正文/);
  assert.deepEqual(calls, [feed, second, second, second]);
});

test('rejects unauthorized requests and prevents fetching unapproved article hosts or redirects', async () => {
  let calls = 0;
  const fetcher = async () => { calls++; return new Response(rss(article.replace('/post', 'https://other.invalid/'))); };
  assert.equal((await request(fetcher, undefined, { k: '' })).status, 403);
  for (const u of ['', 'file:///feed', 'https://', 'https://u@feed.invalid/', feed + 'x'.repeat(192)]) {
    assert.equal((await request(fetcher, undefined, { u })).status, 400);
  }
  for (const u of ['http://localhost/', 'http://127.0.0.1/', 'http://[::1]/', 'https://a.local/',
                   'http://192.168.1.1/', 'https://feed.invalid:8000/']) {
    assert.equal((await request(fetcher, undefined, { u })).status, 403);
  }
  assert.equal((await request(fetcher, '../')).status, 400);
  assert.equal(calls, 0);
  const list = await unpack(await request(fetcher));
  assert.equal((await request(fetcher, list.rows[0].id)).status, 403);
  assert.equal(calls, 2);
  const redirect = async () => Response.redirect('https://other.invalid/');
  assert.equal((await request(redirect)).status, 403);
});

test('empty, invalid, too large and inaccessible content never becomes a valid article', async () => {
  for (const xml of ['<feed/>', '<rss><item><title>x</title>', '<!DOCTYPE rss><rss/>']) {
    assert.equal((await request(async () => new Response(xml))).status, 502);
  }
  assert.equal((await request(async () => new Response('a'.repeat(1024 * 1024 + 1)))).status, 413);
  const large = async () => new Response(rss(embedded.replace('第二段', 'a'.repeat(60000))));
  const { rows } = await unpack(await request(large));
  assert.equal((await request(large, rows[0].id)).status, 413);
  const down = async url => url === feed ? new Response(rss(article)) : new Response(null, { status: 503 });
  const list = await unpack(await request(down));
  assert.equal((await request(down, list.rows[0].id)).status, 502);
});
