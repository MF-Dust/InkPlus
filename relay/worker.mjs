// Cloudflare Worker. Only the device-to-relay hop uses A7RSS2.
const encoder = new TextEncoder();
const maxSource = 1024 * 1024;
const maxItems = 20;
const rowSize = 80;
const headers = { 'Cache-Control': 'private, no-store, no-transform', 'Content-Type': 'application/octet-stream' };

function fail(status) {
  throw new Response(null, { status, headers });
}

function entities(s) {
  const named = { lt: '<', gt: '>', amp: '&', quot: '"', apos: "'", nbsp: ' ', ndash: '–', mdash: '—' };
  return s.replace(/&(#x[\da-f]+|#\d+|[a-z]+);/gi, (whole, k) => {
    if (!k.startsWith('#')) return Object.hasOwn(named, k) ? named[k] : whole;
    const cp = Number(k.slice(1).replace(/^x/i, '0x'));
    return cp > 0 && cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff) ? String.fromCodePoint(cp) : '';
  });
}

function text(html) {
  return entities(html
    .replace(/<!--[\s\S]*?-->/g, '')
    .replace(/<(script|style|nav|aside|footer|noscript|svg|form)\b[^>]*>[\s\S]*?<\/\1\s*>/gi, '')
    .replace(/<\/?(?:p|br|div|li|h[1-6]|blockquote|tr|section|pre)\b[^>]*>/gi, '\n')
    .replace(/<\/?[a-z][^>]*>/gi, ''))
    .replace(/[\x00-\x09\x0b-\x1f\x7f \u00a0]+/g, ' ')
    .replace(/ *\n(?: *\n)* */g, '\n').trim();
}

// Read direct item/entry fields. CDATA and nested XHTML stay inside the
// current field, so embedded markup cannot create an extra feed entry.
function entries(xml) {
  if (/<!DOCTYPE/i.test(xml)) fail(502);
  const result = [];
  const tags = /<!\[CDATA\[([\s\S]*?)\]\]>|<!--[\s\S]*?-->|<\/?([\w:.-]+)(?:[^>"']|"[^"]*"|'[^']*')*>/g;
  let item, field, depth = 0, start = 0;
  for (const match of xml.matchAll(tags)) {
    const [tag, , qualified] = match;
    if (!qualified) continue;
    const name = qualified.toLowerCase().split(':').pop();
    const closing = tag.startsWith('</');
    const empty = tag.endsWith('/>');
    if (!item) {
      if (!closing && !empty && (name === 'item' || name === 'entry')) {
        item = Object.create(null);
        depth = 0;
      }
    } else if (closing) {
      if (depth === 0) {
        if (name !== 'item' && name !== 'entry') fail(502);
        if (item.title) result.push(item);
        if (result.length === maxItems) break;
        item = undefined;
      } else if (--depth === 0 && field) {
        if (name !== field) fail(502);
        const raw = xml.slice(start, match.index).trim();
        if (raw) item[field] = raw.startsWith('<![CDATA[') && raw.endsWith(']]>')
          ? raw.slice(9, -3) : entities(raw);
      }
    } else {
      if (depth === 0) {
        field = /^(title|guid|id|link|pubdate|published|updated|date|encoded|content|summary|description)$/.test(name)
          ? name : undefined;
        start = match.index + tag.length;
        if (name === 'link' && (!/\brel\s*=/i.test(tag) || /\brel\s*=\s*["']alternate["']/i.test(tag))) {
          const href = tag.match(/\bhref\s*=\s*["']([^"']+)["']/i);
          if (href) item.link = entities(href[1]);
        }
      }
      if (!empty) ++depth;
    }
  }
  if (!result.length || item && result.length < maxItems) fail(502);
  return result;
}

async function identify(feed, item) {
  const title = text(item.title).replace(/\s+/g, ' ');
  const stamp = item.pubdate || item.published || item.date || item.updated || '';
  const ms = Date.parse(stamp);
  const date = Number.isFinite(ms) ? new Date(ms).toISOString().slice(5, 10) : '-- --';
  const version = [feed, item.guid || item.id, item.link, title, stamp, item.updated,
                   item.encoded || item.content || item.description || item.summary];
  const digest = await crypto.subtle.digest('SHA-256', encoder.encode(JSON.stringify(version)));
  const id = btoa(String.fromCharCode(...new Uint8Array(digest, 0, 9))).replaceAll('+', '-').replaceAll('/', '_');
  return { ...item, title, date, id };
}

function packet(rows, article = '') {
  const body = encoder.encode(article);
  const size = (rows.length + 1) * rowSize + body.length;
  if (size > 60000) fail(413);
  const bytes = new Uint8Array(size).fill(32);
  const put = (at, str) => encoder.encodeInto(str, bytes.subarray(at, at + 79));
  put(0, 'A7RSS2 ' + String(rows.length).padStart(2, '0') + ' ' + String(size).padStart(6, '0'));
  bytes[79] = 10;
  rows.forEach(({ id, date, title }, i) => {
    const at = (i + 1) * rowSize;
    put(at, id + ' ' + date + ' ' + title);
    bytes[at + 79] = 10;
  });
  bytes.set(body, size - body.length);
  return new Response(bytes, { headers });
}

// The device supplies the feed, so check each target before making a request.
// Only DNS names are accepted, including after URL normalization and redirects.
function checkTarget(url) {
  const host = url.hostname.replace(/\.$/, '');
  if (!['https:', 'http:'].includes(url.protocol) || url.username || url.password || url.port ||
      !host.includes('.') || /^[\d.]+$/.test(host) || host.includes(':') ||
      /\.(localhost|local|internal|lan|localdomain|home\.arpa)$/.test(host) || host === 'home.arpa') fail(403);
}

async function download(url, hosts, signal, fetcher) {
  for (let redirects = 0; redirects <= 3; ++redirects) {
    checkTarget(url);
    if (!hosts.has(url.hostname)) fail(403);
    const response = await fetcher(url.href, {
      redirect: 'manual', signal, headers: { 'User-Agent': 'InkSlip-RSS/2' },
      cf: { cacheTtl: 90, cacheEverything: true },
    });
    if (response.status >= 300 && response.status < 400 && response.headers.has('location')) {
      await response.body?.cancel();
      url = new URL(response.headers.get('location'), url);
      continue;
    }
    if (response.status !== 200 || !response.body) fail(502);
    const decoder = new TextDecoder('utf-8', { fatal: true });
    let size = 0, data = '';
    for await (const chunk of response.body) {
      size += chunk.byteLength;
      if (size > maxSource) fail(413);
      data += decoder.decode(chunk, { stream: true });
    }
    return data + decoder.decode();
  }
  fail(502);
}

async function articleText(item, feed, hosts, signal, fetcher) {
  let body = text(item.encoded || item.content || '');
  if (!body && item.link) {
    const page = await download(new URL(item.link, feed), hosts, signal, fetcher);
    const main = page.match(/<article\b[^>]*>([\s\S]*?)<\/article>/i) ||
                 page.match(/<main\b[^>]*>([\s\S]*?)<\/main>/i) ||
                 page.match(/<body\b[^>]*>([\s\S]*?)<\/body>/i);
    if (main) body = text(main[1]);
  }
  if (!body) body = text(item.description || item.summary || '');
  if (!body) fail(502);
  return item.title + '\n' + item.date + '\n\n' + body + '\n';
}

const values = s => (s || '').split(/\s+/).filter(Boolean);

export async function serve(request, env, fetcher = fetch) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), 15000);
  try {
    if (request.method !== 'GET') fail(405);
    const query = new URL(request.url).searchParams;
    const feed = query.get('u');
    const id = query.get('id');
    if (!env.RSS_KEY || query.get('k') !== env.RSS_KEY) fail(403);
    if (!feed || feed.length > 192 || query.getAll('u').length !== 1 ||
        !/^https?:\/\/[^/]/.test(feed) || /[^!-~]|[#@\\|]/.test(feed)) fail(400);
    if (id !== null && !/^[a-zA-Z0-9_-]{12}$/.test(id)) fail(400);
    let url;
    try { url = new URL(feed); } catch { fail(400); }
    const hosts = new Set([url.hostname, ...values(env.RSS_ARTICLE_HOSTS)]);
    const xml = await download(url, hosts, controller.signal, fetcher);
    const items = await Promise.all(entries(xml).map(item => identify(feed, item)));
    const unique = new Map(items.filter(item => item.title).map(item => [item.id, item]));
    if (!unique.size) fail(502);
    if (!id) return packet([...unique.values()]);
    const item = unique.get(id);
    if (!item) fail(404);
    return packet([item], await articleText(item, feed, hosts, controller.signal, fetcher));
  } catch (err) {
    return err instanceof Response ? err : new Response(null, { status: 502, headers });
  } finally {
    clearTimeout(timer);
  }
}

export default { fetch(request, env) { return serve(request, env); } };
