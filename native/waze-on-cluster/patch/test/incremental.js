// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';

// Local developer shortcut. Only test-fast reads previous passes. Build,
// native tests and Clippy always run. No cached code or test output.
const cp = require('child_process');
const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');
const tmp = require('./tmp.js');

function git(...args) {
    return cp.execFileSync('git', args, { encoding: 'utf8' }).trim();
}

function add(hash, ...values) {
    for (const value of values) hash.update(String(Buffer.byteLength(value)) + ':').update(value);
}

function file(hash, name) {
    const stat = fs.statSync(name);
    add(hash, name, String(stat.mode));
    if (stat.isDirectory()) {
        for (const child of fs.readdirSync(name).sort()) {
            const next = path.join(name, child);
            if (!/^patch\/test\/[^/]+_test\.js$/.test(next)) file(hash, next);
        }
    } else {
        add(hash, fs.readFileSync(name));
    }
}

const inputs = {
    collect_logs: ['tools/collect-logs.sh'],
    head_unit: ['../cluster-render/test/head_unit_cases.jsonl'],
    patchd_layouts: ['js/cluster_map_layouts.js'],
    units: ['daemon/THIRD_PARTY_NOTICES', 'fonts', 'LICENSES']
};

function keys(targets, bin) {
    const common = crypto.createHash('sha256');
    add(common, os.platform(), os.release(), os.arch(), JSON.stringify(process.versions),
        git('--version'), git('for-each-ref', '--format=%(refname) %(objectname)', 'refs/tags/waze-on-cluster@*'));
    for (const name of ['PATH', 'LANG', 'LC_ALL', 'TZ', 'NODE_OPTIONS', 'NODE_PATH']) add(common, process.env[name] || '');
    for (const name of ['Makefile', 'patch', 'systemd', 'component.json', 'waze-on-cluster.conf',
        'daemon/src', 'daemon/Cargo.lock', 'daemon/Cargo.toml', 'daemon/rust-toolchain.toml']) file(common, name);
    for (const binary of ['woc-recovery', 'woc-journal']) add(common, fs.readFileSync(path.join(bin, binary)));
    for (const name of ['CARPLAY_BIN', 'CARPLAY_BINS', 'AAPD_BIN', 'AAPD_BINS', 'AAPD_CONF',
        'CINEMO_CP_LIB', 'CINEMO_CP_LIBS', 'CINEMO_AA_LIB', 'CINEMO_AA_LIBS']) {
        add(common, name);
        for (const fixture of (process.env[name] || '').split(':').filter(Boolean)) file(common, fixture);
    }
    const result = {};
    for (const target of targets) {
        const hash = common.copy();
        add(hash, target);
        const name = target.slice(5).split('.')[0];
        file(hash, 'patch/test/' + name + '_test.js');
        for (const extra of inputs[name] || []) file(hash, extra);
        result[target] = hash.digest('hex');
    }
    return result;
}

function plan(args, bin) {
    const targets = args.filter(a => a.startsWith('node-'));
    const env = process.env;
    if (!targets.length || env.CI || env.NODE_OPTIONS || env.NODE_PATH || env.TEST_ONLY || env.PATCHD_DLT_TEST_FAULT ||
        Object.keys(env).some(k => k.startsWith('WOC_'))) return { args };
    const dir = path.join(git('rev-parse', '--git-common-dir'), 'woc-test-results');
    const before = keys(targets, bin);
    const pending = args.filter(a => !before[a] || !fs.existsSync(path.join(dir, before[a])));
    console.log('Reusing ' + (args.length - pending.length) + ' of ' + targets.length + ' Node targets');
    const passes = tmp.dir();
    return { args: pending, passes, save() {
        const after = keys(targets, bin);
        fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
        for (const a of pending) {
            if (before[a] && after[a] === before[a] && fs.existsSync(path.join(passes, a))) fs.writeFileSync(path.join(dir, before[a]), '');
        }
    } };
}

module.exports = { plan };
