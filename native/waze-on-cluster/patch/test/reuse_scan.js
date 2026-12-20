// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';

// test-fast only. Share only the pure one-buffer lookup. Each caller
// gets a fresh result, and all file reads and state checks still run.
const path = require('path');
const fs = require('fs');

// A shared folder may outlive this checkout and hold scans of every
// release. Key each scan by the locator's sources, not their location.
function sources(file, seen = new Map()) {
    if (seen.has(file)) return seen;
    const text = fs.readFileSync(file, 'utf8');
    seen.set(file, text);
    const local = require('module').createRequire(file);
    for (const [, id] of text.matchAll(/require\('(\.\.?\/[^']+)'\)/g)) sources(local.resolve(id), seen);
    return seen;
}

// Inputs seen in this thread, compared by content. Each is a private
// copy, so a caller may change its buffer afterwards.
const KEEP_BYTES = 32 << 20;
const recent = [];
let kept = 0;

function cached(script) {
    const file = path.join(path.dirname(script), path.basename(script, '_patch.js') + '_locate.js');
    const locator = require(file);
    const scan = locator.locate;
    let id;
    function locate(buf) {
        if (arguments.length !== 1 || !Buffer.isBuffer(buf)) return scan.apply(this, arguments);
        const crypto = require('crypto');
        const v8 = require('v8');
        if (!id) {
            const hash = crypto.createHash('sha256').update(process.version);
            for (const text of sources(file).values()) hash.update('\0' + text.length + '\0' + text);
            id = path.basename(file, '.js') + '-' + hash.digest('hex').slice(0, 32);
        }
        const i = recent.findIndex(e => e.id === id && e.buf.equals(buf));
        if (i >= 0) {
            const [hit] = recent.splice(i, 1);
            recent.unshift(hit);
            return v8.deserialize(hit.data);
        }
        const out = path.join(process.env.WOC_SCANS, id + '-' + crypto.createHash('sha256').update(buf).digest('hex'));
        let data, result;
        try {
            data = fs.readFileSync(out);
            result = v8.deserialize(data);
        } catch (e) {
            if (e.code && e.code !== 'ENOENT') throw e;
            data = v8.serialize(scan(buf));
            result = v8.deserialize(data);
            const temp = out + '.' + process.pid + '.' + require('worker_threads').threadId;
            fs.writeFileSync(temp, data);
            fs.renameSync(temp, out);
        }
        if (buf.length <= KEEP_BYTES) {
            recent.unshift({ id, buf: Buffer.from(buf), data });
            kept += buf.length;
            while (kept > KEEP_BYTES) kept -= recent.pop().buf.length;
        }
        return result;
    }
    return { ...locator, locate };
}

const script = path.resolve(process.argv[1] || '');
if (/^(carplay|aapd)_patch\.js$/.test(path.basename(script)) && path.dirname(script) === path.dirname(__dirname)) {
    const locator = require(script.replace(/_patch\.js$/, '_locate.js'));
    locator.locate = cached(script).locate;
}
module.exports = { cached };
