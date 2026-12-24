'use strict';
// Compressed samples for catalog_test.cpp, made by the zstd library in node: every block and literal
// type, several levels, with and without content size and checksum. No game data.
//
// Usage: node zstd_samples.js <output folder>      writes sampleNN.zst and sampleNN.raw
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const out = process.argv[2], c = zlib.constants;

let seed = 1;
const random = n => { seed = Math.imul(seed, 1103515245) + 12345 >>> 0; return (seed >>> 8) % n; };
const make = (size, next) => Buffer.from(Uint8Array.from({ length: size }, (_, i) => next(i)));
const words = ['Holz', 'Stein', 'Eisen', 'Kupfer', 'Wolle', 'Leder', 'Garn', 'Harz', 'Salz', 'Lehm', 'Kohle', 'Sand'];
const text = size => { let s = ''; while (s.length < size) s += words[random(words.length)] + (random(5) ? ' ' : '_' + random(100) + '\n'); return Buffer.from(s.slice(0, size)); };
const structs = size => { const b = Buffer.alloc(size); for (let i = 0; i + 16 <= size; i += 16) { b.writeUInt32LE(i >> 2, i); b.writeUInt32LE(random(7), i + 4); b.writeFloatLE(random(100) / 8, i + 8); } return b; };

const inputs = [
  Buffer.alloc(0), Buffer.from('a'), Buffer.alloc(4096, 7), Buffer.alloc(300000, 0),
  make(4096, () => random(256)), make(200000, () => random(256)),            // stored
  text(300), text(4096), text(65536), text(400000), structs(4096), structs(8192), structs(262144),
  make(20480, () => random(3) ? 65 + random(4) : random(256)),
  make(12288, () => Math.min(random(256), random(256), random(256), random(256))),   // literals with long codes
  Buffer.concat([text(50000), make(50000, () => random(256)), text(50000)]),
  Buffer.concat([structs(4096), text(100), structs(4096)]),
];
let number = 0;
for (const raw of inputs)
  for (const [level, size, checksum] of [[1, 1, 0], [3, 0, 0], [9, 1, 1], [19, 0, 1]]) {
    const packed = zlib.zstdCompressSync(raw, { params: { [c.ZSTD_c_compressionLevel]: level, [c.ZSTD_c_contentSizeFlag]: size, [c.ZSTD_c_checksumFlag]: checksum } });
    const name = path.join(out, 'sample' + String(number++).padStart(2, '0'));
    fs.writeFileSync(name + '.zst', packed);
    fs.writeFileSync(name + '.raw', raw);
  }
console.log(number + ' samples');
