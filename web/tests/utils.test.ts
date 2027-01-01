import assert from 'node:assert/strict';
import test from 'node:test';
import {
  displayResolution,
  fitsUploadPath,
  formatBytes,
  formatUptime,
  formatUtcDateTime,
  formatUtcOffset,
  formatUtcTime,
  joinVfsPath,
  parentVfsPath,
  resolveUtcOffsetMinutes,
  utf8ByteLength,
} from '../src/utils/format';
import { ditherTo1Bit, parsePbmP4 } from '../src/utils/pbm';

test('format helpers produce expected strings and paths', () => {
  assert.equal(formatBytes(512), '512 B');
  assert.equal(formatBytes(2048), '2.0 KB');
  assert.equal(formatUptime(125 * 60_000), '2h 5m');
  assert.equal(formatUtcTime(1700000000, 480), '06:13');
  assert.equal(formatUtcTime(1700000000, 0, 'shanghai'), '06:13');
  // Berlin DST boundaries in 2026: 2026-03-29 01:00 UTC (+60 -> +120), 2026-10-25 01:00 UTC (+120 -> +60).
  const marBefore = Math.floor(Date.UTC(2026, 2, 29, 0, 59, 0) / 1000);
  const marAfter = Math.floor(Date.UTC(2026, 2, 29, 1, 0, 0) / 1000);
  const octBefore = Math.floor(Date.UTC(2026, 9, 25, 0, 59, 0) / 1000);
  const octAfter = Math.floor(Date.UTC(2026, 9, 25, 1, 0, 0) / 1000);
  assert.equal(resolveUtcOffsetMinutes(marBefore, 'berlin', 0), 60);
  assert.equal(resolveUtcOffsetMinutes(marAfter, 'berlin', 0), 120);
  assert.equal(resolveUtcOffsetMinutes(octBefore, 'berlin', 0), 120);
  assert.equal(resolveUtcOffsetMinutes(octAfter, 'berlin', 0), 60);
  assert.equal(formatUtcDateTime(marAfter, 0, 'berlin'), '2026-03-29 03:00');
  assert.equal(formatUtcDateTime(octAfter, 0, 'berlin'), '2026-10-25 02:00');
  assert.equal(formatUtcOffset(480), 'UTC+08:00');
  assert.equal(formatUtcOffset(-330), 'UTC-05:30');
  assert.equal(formatUtcOffset(0), 'UTC+00:00');
  assert.equal(utf8ByteLength('中文'), 6);
  assert.equal(joinVfsPath('/books/', '/demo.txt'), '/books/demo.txt');
  assert.equal(parentVfsPath('/books/sub/a'), '/books/sub');
  assert.equal(parentVfsPath('/mnt/mmcblk0p1'), '/mnt/mmcblk0p1');
  assert.equal(parentVfsPath('/mnt/mmcblk0p1/books/a'), '/mnt/mmcblk0p1/books');
  assert.equal(formatBytes(2 * 1024 * 1024 * 1024), '2.00 GB');
  assert.deepEqual(displayResolution(0), { width: 296, height: 128 });
  assert.deepEqual(displayResolution(1 << 4), { width: 400, height: 300 });
});

test('parsePbmP4 parses binary PBM payload with comments', () => {
  const header = new TextEncoder().encode('P4\n# test\n8 2\n');
  const buf = new Uint8Array(header.length + 2);
  buf.set(header, 0);
  buf[header.length] = 0b10101010;
  buf[header.length + 1] = 0b01010101;
  const parsed = parsePbmP4(buf.buffer);
  assert.equal(parsed.width, 8);
  assert.equal(parsed.height, 2);
  assert.deepEqual(Array.from(parsed.data), [0b10101010, 0b01010101]);
});

test('ditherTo1Bit produces exact framebuffer sizes for 296x128 and 400x300', () => {
  const small = ditherTo1Bit(new Uint8ClampedArray(296 * 128 * 4), 296, 128, 'atkinson', 128, false);
  assert.equal(small.byteLength, 4736);
  const large = ditherTo1Bit(new Uint8ClampedArray(400 * 300 * 4), 400, 300, 'bayer', 128, false);
  assert.equal(large.byteLength, 15000);
});

test('upload checks UTF-8 byte lengths for the target volume and entire path', () => {
  const path = '/mnt/mmcblk0p1/' + '书'.repeat(73) + 'A.txt';
  assert.equal(new TextEncoder().encode(path).length, 239);
  assert.equal(fitsUploadPath(path, 'esp8266'), true);
  assert.equal(fitsUploadPath('/books/' + '书'.repeat(10) + 'a', 'esp8266'), true);
  assert.equal(fitsUploadPath('/books/' + '书'.repeat(10) + 'ab', 'esp8266'), false);
  assert.equal(fitsUploadPath(path + 'a'), false);
  assert.equal(fitsUploadPath('/books/' + '书'.repeat(21)), true);
  assert.equal(fitsUploadPath('/books/' + '书'.repeat(21) + 'a'), false);
});
