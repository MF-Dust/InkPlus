// Virtual TCP peripheral for net/a7_network.h. HTTP, pairing, and storage run on the LX106.
'use strict';

const fs = require('node:fs');
const http = require('node:http');
const net = require('node:net');
const path = require('node:path');

const directory = process.env.INKSLIP_SIM_DIR;
const base = 0x6003f000;
const port = 8080;
const queueLimit = 8;
const bufferSize = 4096;
const writeQueueLimit = 64 * 1024;
const maxUpstreamBytes = 131072;
const upstreamTimeoutMs = 15000;
const sample = fs.readFileSync(path.join(directory, 'sample.rss'));
// Physical offsets from a7_sim's eagle.flash.4m2m.ld layout.
const filesystemStart = 0x200000;
const filesystemEnd = 0x3fa000;

function errorResponse(status = '502 Bad Gateway') {
  return Buffer.from(`HTTP/1.0 ${status}\r\nContent-Length: 0\r\n\r\n`);
}

function parseOutboundRequest(reqText) {
  const line = reqText.match(/^GET (\S+) HTTP\/1\.[01]\r?\n/i);
  const rawHost = reqText.match(/^Host: ([^\r\n]+)/im)?.[1]?.trim();
  if (!line || !rawHost) return null;
  const hostMatch = rawHost.match(/^([a-zA-Z0-9.-]+)(?::(\d+))?$/);
  if (!hostMatch) return null;
  const port = hostMatch[2] ? Number(hostMatch[2]) : 80;
  if (!Number.isInteger(port) || port < 1 || port > 65535) return null;
  return { hostname: hostMatch[1].toLowerCase(), port, reqPath: line[1] };
}

// Forward outbound read-only HTTP GET requests so the simulator matches real hardware.
// Never forward cookies, auth headers, or device credentials.
function forwardHttpRequest({ hostname, port, reqPath }, onDone) {
  let settled = false;
  const finish = response => {
    if (settled) return;
    settled = true;
    onDone(response);
  };
  const req = http.get({
    hostname,
    port,
    path: reqPath,
    headers: {
      'User-Agent': 'InkSlip/2',
      'Accept-Encoding': 'identity',
      Connection: 'close',
    },
    timeout: upstreamTimeoutMs,
  }, res => {
    const chunks = [];
    let total = 0;
    res.on('data', chunk => {
      total += chunk.length;
      if (total > maxUpstreamBytes) {
        res.destroy(new Error('response_too_large'));
        return;
      }
      chunks.push(chunk);
    });
    res.on('end', () => {
      const body = Buffer.concat(chunks);
      const status = `${res.statusCode || 502} ${res.statusMessage || 'OK'}`;
      const head = Buffer.from(`HTTP/1.0 ${status}\r\nContent-Length: ${body.length}\r\n\r\n`);
      finish(Buffer.concat([head, body]));
    });
    res.on('error', () => finish(errorResponse()));
  });
  req.on('timeout', () => {
    req.destroy();
    finish(errorResponse('504 Gateway Timeout'));
  });
  req.on('error', () => finish(errorResponse()));
  return req;
}

// Local fixtures for offline relay/weather tests.
// Derive the directory and single-article packets from the same offline fixture.
function rssPacket(id) {
  const count = Number(sample.toString('ascii', 7, 9));
  const rows = [];
  let text = Buffer.alloc(0);
  for (let i = 0; i < count; i++) {
    const row = Buffer.from(sample.subarray((i + 1) * 80, (i + 2) * 80));
    const key = 'sim-' + String(i).padStart(8, '0');
    if (id && id !== key) continue;
    if (id) {
      const offset = Number(row.toString('ascii', 0, 6));
      text = sample.subarray(offset, offset + Number(row.toString('ascii', 7, 12)));
    }
    row.write(key, 0, 'ascii');
    rows.push(row);
  }
  if (!rows.length) return null;
  const size = 80 + rows.length * 80 + text.length;
  const head = Buffer.from(sample.subarray(0, 80));
  head.write('A7RSS2 ' + String(rows.length).padStart(2, '0') + ' ' + String(size).padStart(6, '0'));
  return Buffer.concat([head, ...rows, text]);
}

function simulateResponse(hostname, reqPath) {
  let body;
  if (hostname === 'relay.sim') {
    const query = new URL(reqPath, 'http://relay.sim').searchParams;
    body = rssPacket(query.get('id'));
    if (!body) return errorResponse('404 Not Found');
  } else if (hostname === 'weather.sim') {
    body = Buffer.from(JSON.stringify({
      city: 'InkSlip', condition: 'Clear', condCode: 1, tempTenths: 235, humidityPct: 60,
      minTenths: 180, maxTenths: 265, windScale: 3,
      days: [{ label: 'Today', cond: 'Clear', lowC: 18, highC: 26, condCode: 1, labelSlot: 1, popPct: 10 }],
    }));
  } else {
    return null;
  }
  const head = 'HTTP/1.0 200 OK\r\nContent-Length: ' + body.length + '\r\n\r\n';
  return Buffer.concat([Buffer.from(head), body]);
}

class Channel {
  constructor(socket) {
    this.socket = socket;
    this.input = Buffer.alloc(0);
    this.offset = 0;
    this.output = Buffer.alloc(bufferSize);
    this.used = 0;
    this.pending = false;
    this.closed = false;
    this.activeReq = null;
  }

  available() {
    if (this.socket && this.offset === this.input.length && this.socket.readableLength) {
      this.input = this.socket.read();
      this.offset = 0;
    }
    return this.input.length - this.offset;
  }

  read(register) {
    switch (register) {
      case 0: // connected
        if (this.pending) return 1;
        if (this.available()) return 1;
        if (this.socket) return Number(this.socket.readable);
        return Number(this.input.length === 0 && this.used < this.output.length);
      case 4: return this.available();
      case 8: return this.input[this.offset++];
      case 12: return this.input[this.offset];
      case 16: return this.writable();
      default: return 0;
    }
  }

  writable() {
    const space = this.output.length - this.used;
    if (!this.socket) return (this.input.length === 0 && !this.pending) ? space : 0;
    if (!this.socket.writable) return 0;
    return Math.max(0, Math.min(space, writeQueueLimit - this.socket.writableLength - this.used));
  }

  flush() {
    if (this.used && this.socket?.writable) {
      this.socket.write(Buffer.from(this.output.subarray(0, this.used)));
    }
    this.used = 0;
  }

  send(byte) {
    if (this.used === this.output.length) return;
    this.output[this.used++] = byte;
    if (this.socket) {
      if (this.used === 1) setImmediate(() => this.flush());
      if (this.used === this.output.length) this.flush();
    } else if (byte === 10 && this.used >= 4 && this.output.readUInt32BE(this.used - 4) === 0x0d0a0d0a) {
      const reqText = this.output.toString('ascii', 0, this.used);
      const parsed = parseOutboundRequest(reqText);
      if (!parsed) {
        this.input = errorResponse('400 Bad Request');
        this.offset = 0;
      } else {
        const simulated = simulateResponse(parsed.hostname, parsed.reqPath);
        if (simulated) {
          this.input = simulated;
          this.offset = 0;
        } else {
          this.pending = true;
          this.activeReq = forwardHttpRequest(parsed, response => {
            this.activeReq = null;
            if (this.closed) return;
            this.input = response;
            this.offset = 0;
            this.pending = false;
          });
        }
      }
    }
  }

  close() {
    this.closed = true;
    this.pending = false;
    if (this.activeReq) {
      this.activeReq.destroy();
      this.activeReq = null;
    }
    this.flush();
    this.socket?.end();
  }
}

class Network {
  baseAddr = base;
  pending = [];
  startTransfer = process.env.INKSLIP_TRANSFER === '1';

  constructor(flash) {
    this.filesystem = flash.subarray(filesystemStart, filesystemEnd);
  }

  reset() {
    this.server?.close();
    this.server = null;
    this.inbound?.close();
    this.inbound = null;
    this.outbound?.close();
    this.outbound = null;
    for (const socket of this.pending) socket.destroy();
    this.pending = [];
  }

  listen() {
    if (this.server) return;
    const server = net.createServer(socket => {
      if (this.pending.length >= queueLimit) return socket.destroy();
      this.pending.push(socket);
      socket.setTimeout(30000, () => socket.destroy());
      socket.on('error', () => socket.destroy());
      socket.on('close', () => {
        this.pending = this.pending.filter(item => item !== socket);
      });
      // Keep the stream paused until firmware reads from it.
      socket.on('readable', () => {});
    });
    this.server = server;
    server.on('error', error => {
      if (this.server !== server) return;
      this.server = null;
      console.error(`[InkSlip] 127.0.0.1:${port} unavailable (${error.code}). Exit TransferMode and retry.`);
    });
    server.listen(port, '127.0.0.1', () => console.error(`[InkSlip] http://127.0.0.1:${port}/`));
  }

  readUint32(address) {
    const reg = address - base;
    if (reg === 4) return this.pending.filter(socket => socket.readableLength).length;
    if (reg === 8) {
      const index = this.pending.findIndex(socket => socket.readableLength);
      if (index === -1 || this.inbound) return 0;
      this.inbound = new Channel(this.pending.splice(index, 1)[0]);
      return 1;
    }
    if (reg === 12) {
      const start = this.startTransfer;
      this.startTransfer = false;
      return Number(start);
    }
    if (reg === 68) return Math.floor(Date.now() / 1000);
    if (reg === 64) return Number(this.filesystem.every(byte => byte === 0xff));
    if (reg >= 40) return this.outbound?.read(reg - 40) ?? 0;
    return this.inbound?.read(reg - 16) ?? 0;
  }

  writeUint32(address, value) {
    switch (address - base) {
      case 0:
        if (value) this.listen();
        else this.reset();
        break;
      case 32: this.inbound?.send(value); break;
      case 36:
        this.inbound?.close();
        this.inbound = null;
        break;
      case 40:
        this.outbound?.close();
        this.outbound = new Channel();
        break;
      case 56: this.outbound?.send(value); break;
      case 60:
        this.outbound?.close();
        this.outbound = null;
        break;
    }
  }
}

// The supplied SDL launcher chooses its own --out directory. Keep all InkSlip
// frames and Flash state separate from the daily firmware's files.
process.argv.splice(2, 0, '--no-web', '--no-auto-key3', '--out', directory, '--fs', '/dev/null');
const cpuFile = require.resolve(path.join(path.dirname(process.argv[1]), 'cpu.cjs'));
const { ESP8266 } = require(cpuFile);
class InkSlipBoard extends ESP8266 {
  constructor(...args) {
    super(...args);
    const device = new Network(this.flash);
    this.peripheralMap[base] = device;
    this.peripherals.push(device);
  }
}
require.cache[cpuFile].exports = { ESP8266: InkSlipBoard };
