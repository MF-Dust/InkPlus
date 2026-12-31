import assert from 'node:assert/strict';
import test from 'node:test';
import { prepareTxtForUpload } from '../src/utils/txtEncoding';

test('prepareTxtForUpload passes through non-txt, valid UTF-8, and UTF-16 BOM', async () => {
  const bin = new File([new Uint8Array([0x80, 0xff])], 'img.bmp', { type: 'image/bmp' });
  assert.equal((await prepareTxtForUpload(bin)).convertedFrom, null);

  const utf8 = new File(['你好 InkSlip'], 'a.txt', { type: 'text/plain' });
  assert.equal((await prepareTxtForUpload(utf8)).convertedFrom, null);

  const utf16 = new File([new Uint8Array([0xff, 0xfe, 0x60, 0x4f])], 'b.txt', { type: 'text/plain' });
  assert.equal((await prepareTxtForUpload(utf16)).convertedFrom, null);
});

test('prepareTxtForUpload converts GBK bytes to UTF-8 when decoder is available', async () => {
  // GBK bytes for "中文"
  const gbkBytes = new Uint8Array([0xd6, 0xd0, 0xce, 0xc4]);
  const file = new File([gbkBytes], 'novel.txt', { type: 'text/plain' });
  const res = await prepareTxtForUpload(file);
  assert.equal(res.convertedFrom, 'GBK');
  assert.equal(await res.blob.text(), '中文');
});
