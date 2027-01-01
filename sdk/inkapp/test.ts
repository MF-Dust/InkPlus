import { format22, foreground22, writeParts } from './index';

const limits = { requestBytes: 239, pathBytes: 239, dataBytes: foreground22.dataBytes };
const bytes = Uint8Array.from({length: 192}, (_, i) => i);
const parts = writeParts('data:/notes', bytes, false, limits);
bytes.fill(0);
if (format22 !== 'INKAPP 2.2' || parts.length !== 2 || parts[0].final || parts[0].data.length !== 96 ||
    parts[1].offset !== 96 || !parts[1].final || parts[1].replace || parts[1].data[95] !== 191)
  throw new Error('Invalid boundaries or borrowed mutable data');
const short = writeParts('data:/字', bytes.slice(0, 5), true, {...limits, requestBytes: 12});
if (short.length !== 2 || short[1].offset !== 3 || short[1].data.length !== 2) throw new Error('UTF-8 sizing');
for (const [name, length] of [['user:/a', 1], ['data:/a/b', 1], ['data:/x', 193], ['data:/x', 0]] as const) {
  try { writeParts(name, new Uint8Array(length), true, limits); }
  catch (error) { if (error instanceof TypeError || error instanceof RangeError) continue; throw error; }
  throw new Error('Invalid file accepted');
}
