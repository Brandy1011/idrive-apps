// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';

// test-fast only. Repeated CLI invocations in one run often scan the
// very same firmware. Share only the pure one-buffer lookup. Each caller
// gets a fresh result, and all file reads and state checks still run.
const path = require('path');
const match = /^(carplay|aapd)_patch\.js$/.exec(path.basename(process.argv[1] || ''));
if (match && path.dirname(path.resolve(process.argv[1])) === path.dirname(__dirname)) {
    const fs = require('fs');
    const crypto = require('crypto');
    const v8 = require('v8');
    const locator = require('../' + match[1] + '_locate.js');
    const scan = locator.locate;
    locator.locate = function (buf) {
        if (arguments.length !== 1 || !Buffer.isBuffer(buf)) return scan.apply(this, arguments);
        const key = crypto.createHash('sha256').update(buf).digest('hex');
        const file = path.join(process.env.WOC_SCANS, match[1] + '-' + key);
        try { return v8.deserialize(fs.readFileSync(file)); }
        catch (e) { if (e.code !== 'ENOENT') throw e; }
        const result = scan(buf);
        const temp = file + '.' + process.pid;
        fs.writeFileSync(temp, v8.serialize(result));
        fs.renameSync(temp, file);
        return result;
    };
}
