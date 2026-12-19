// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';

// test-fast only. Share only the pure one-buffer lookup. Each caller
// gets a fresh result, and all file reads and state checks still run.
const path = require('path');
const fs = require('fs');
const crypto = require('crypto');
const v8 = require('v8');

function cached(script, warm) {
    const dir = path.dirname(script);
    const name = path.basename(script, '_patch.js');
    const prefix = dir === path.dirname(__dirname) ? name : 'earlier-' + name;
    const locator = require(path.join(dir, name + '_locate.js'));
    const scan = locator.locate;
    let first, serialized;
    function locate(buf) {
        if (arguments.length !== 1 || !Buffer.isBuffer(buf)) return scan.apply(this, arguments);
        // A worker normally sees the stock image again after each overlay.
        // Keep one private snapshot so a caller can safely mutate its buffer.
        if (first && first.equals(buf)) return v8.deserialize(serialized);
        const key = crypto.createHash('sha256').update(buf).digest('hex');
        const file = path.join(process.env.WOC_SCANS, prefix + '-' + key);
        let data;
        try { data = fs.readFileSync(file); }
        catch (e) {
            if (e.code !== 'ENOENT') throw e;
            data = v8.serialize(scan(buf));
            const temp = file + '.' + process.pid;
            fs.writeFileSync(temp, data);
            fs.renameSync(temp, file);
        }
        if (warm && !first) {
            first = Buffer.from(buf);
            serialized = data;
        }
        return v8.deserialize(data);
    }
    return { ...locator, locate };
}

const script = path.resolve(process.argv[1] || '');
if (/^(carplay|aapd)_patch\.js$/.test(path.basename(script)) && path.dirname(script) === path.dirname(__dirname)) {
    const locator = require(script.replace(/_patch\.js$/, '_locate.js'));
    locator.locate = cached(script, false).locate;
}
module.exports = { cached };
