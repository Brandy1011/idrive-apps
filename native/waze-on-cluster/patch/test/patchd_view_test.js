#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* patchd's CarPlay map view ({"cmd":"carplay-view"}): at its start the
 * preload's settings file in RAM (0644, its exact text) and the empty state
 * file the preload writes, owned by carplay.service's user, and nothing
 * saved; a change saved in carplay-view.json and the settings file, the
 * reply and a status carrying it; a bad value refused and nothing written;
 * the same value again writes nothing; the preload's state file read
 * strictly (hooks on, hooks off with its reason, anything else unknown),
 * each change of it a status; both files written again when the folder is
 * emptied; the choice kept across a restart. */
'use strict';
var cp = require('child_process');
var fs = require('fs');
var net = require('net');
var path = require('path');
var tmp = require('./tmp.js');

var PATCHD = path.join(__dirname, '..', 'patchd.js');
var dir = tmp.dir();
var SOCK = path.join(dir, 'sock', 'patch.sock');
var RUN = path.join(dir, 'run');
var SETTINGS = path.join(RUN, 'carplay-view');
var STATE = path.join(RUN, 'carplay-view.state');
var SAVED = path.join(dir, 'carplay-view.json');
var SYSTEMCTL = path.join(dir, 'systemctl');
var PASSWD = path.join(dir, 'passwd');
var UID = process.getuid(), GID = process.getgid();
fs.writeFileSync(SYSTEMCTL, '#!/bin/sh\necho "Environment="\necho "User=cpuser"\n', { mode: 0o755 });
fs.writeFileSync(PASSWD, 'root:x:0:0::/:/bin/sh\ncpuser:x:' + UID + ':' + GID + '::/:/bin/false\n');

var ENV = Object.assign({}, process.env, {
    WOC_PATCH_SOCK: SOCK,
    WOC_PATCH_GROUP: '',
    WOC_LOCAL_CONF: path.join(dir, 'local.conf'),
    WOC_STATE_DIR: dir,
    WOC_PRELOAD_DIR: RUN,
    WOC_SYSTEMCTL: SYSTEMCTL,
    WOC_PASSWD: PASSWD,
    WOC_CARPLAY: path.join(dir, 'no-carplay'),
    WOC_STREAM_STATE: path.join(dir, 'no-stream.json'),
    WOC_RESYNC_FILE: path.join(dir, 'resync.json'),
    WOC_RECMGR_CONF: path.join(dir, 'no-recmgr'),
    WOC_RECMGR_AT_BOOT: path.join(dir, 'no-recmgr-at-boot.json'),
    WOC_PROC_STAT: path.join(dir, 'no-stat'),
    WOC_BOOT_ID: path.join(dir, 'no-boot-id'),
    WOC_MOUNT: path.join(dir, 'no-mount'),
    WOC_PROC_MOUNTS: path.join(dir, 'no-mounts'),
    WOC_CAPTURE_SOCK: path.join(dir, 'no-capture.sock'),
    WOC_DLT_RECEIVE: path.join(dir, 'no-dlt-receive'),
    WOC_DLT_RETRY_MS: '600000',
    WOC_REMOUNT_LOCK: path.join(dir, 'remount.lock')
});
var out = '';
function start() {
    var c = cp.spawn(process.execPath, [PATCHD], { env: ENV, stdio: ['ignore', 'pipe', 'pipe'] });
    c.stdout.on('data', function (d) { out += d; });
    c.stderr.on('data', function (d) { out += d; });
    return c;
}
var p = start();

function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
function read(f) { try { return fs.readFileSync(f, 'utf8'); } catch (e) { return null; } }
function mode(f) { return fs.statSync(f).mode & 0o777; }

var passed = 0, total = 0;
function ok(name, cond) {
    total++;
    if (cond) passed++;
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + '\n');
}

/* A client keeping every message. */
function client() {
    var c = { msgs: [], buf: '' };
    c.s = net.connect(SOCK);
    c.s.setEncoding('utf8');
    c.s.on('data', function (d) {
        c.buf += d;
        var lines = c.buf.split('\n');
        c.buf = lines.pop();
        lines.forEach(function (l) { try { c.msgs.push(JSON.parse(l)); } catch (e) { /* not ours */ } });
    });
    /* The first message from index n on that passes test. */
    c.wait = async function (what, test, n) {
        for (var t = 0; t < 8000; t += 20) {
            var m = c.msgs.slice(n || 0).filter(test);
            if (m.length) return m[0];
            await sleep(20);
        }
        throw new Error('no ' + what);
    };
    c.ask = async function (obj) {
        var n = c.msgs.length;
        c.s.write(JSON.stringify(obj) + '\n');
        return c.wait(obj.cmd + ' reply', function (m) { return m.ev === 'carplay-view-reply' || (m.ev === 'refused' && m.cmd === obj.cmd); }, n);
    };
    c.status = async function (test) {
        var n = c.msgs.length;
        c.s.write('{"cmd":"status"}\n');
        return c.wait('status', function (m) { return m.ev === 'status' && (!test || test(m)); }, n);
    };
    return c;
}
async function listening(n) {
    for (var t = 0; t < 5000 && out.split('patchd listening on').length <= n; t += 50) await sleep(50);
}
function viewIs(v, want) { return JSON.stringify(v) === JSON.stringify(want); }
function settings(colours) { return 'wocview 1\ncolours ' + colours + '\npanels 0\nend\n'; }
/* The preload's report, written whole in one write as the preload does. */
function report(text) { fs.writeFileSync(STATE, text); }

(async function () {
    await listening(1);
    ok('at the start: the settings file, its exact text', read(SETTINGS) === settings('auto'));
    ok('the settings file and its folder readable by all (0644, 0755)', mode(SETTINGS) === 0o644 && mode(RUN) === 0o755);
    var st = fs.statSync(STATE);
    ok('the state file: empty, 0644, carplay.service\'s user\'s', st.size === 0 && mode(STATE) === 0o644 && st.uid === UID && st.gid === GID);
    ok('nothing saved at the start', !fs.existsSync(SAVED));
    var c = client();
    var s = await c.wait('status', function (m) { return m.ev === 'status'; });
    ok('the status: auto, the preload\'s hooks not known', viewIs(s.carplay_view, { colours: 'auto', supported: null, hooks_why: null }));

    var r = await c.ask({ cmd: 'carplay-view', colours: 'night' });
    ok('night: the reply carries it', r.ok === true && r.carplay_view.colours === 'night');
    ok('night: saved whole', read(SAVED) === '{"colours":"night"}\n' && mode(SAVED) === 0o644);
    ok('night: handed to the preload', read(SETTINGS) === settings('night'));
    s = await c.wait('a status after the change', function (m) { return m.ev === 'status' && m.carplay_view.colours === 'night'; });
    ok('night: a status to every client', !!s);
    var before = fs.statSync(SAVED);
    r = await c.ask({ cmd: 'carplay-view', colours: 'dusk' });
    ok('a colour that is not auto, day or night: refused, nothing written', r.ok === false && !!r.reason &&
        read(SAVED) === '{"colours":"night"}\n' && read(SETTINGS) === settings('night'));
    r = await c.ask({ cmd: 'carplay-view' });
    ok('nothing asked: refused', r.ok === false && !!r.reason);
    r = await c.ask({ cmd: 'carplay-view', colours: 'night' });
    var after = fs.statSync(SAVED);
    ok('the same colours again: ok, not written again', r.ok === true && after.ino === before.ino && after.mtimeMs === before.mtimeMs);
    r = await c.ask({ cmd: 'carplay-view', colours: 'day' });
    ok('day', r.ok && read(SAVED) === '{"colours":"day"}\n' && read(SETTINGS) === settings('day'));

    /* the preload's report */
    var n = c.msgs.length;
    report('wocviewstate 1\nhooks on\npanels-info -\npanels-dropped 0\nend\n');
    s = await c.wait('a status with the hooks on', function (m) { return m.ev === 'status' && m.carplay_view.supported === true; }, n);
    ok('hooks on: supported, a status without asking', viewIs(s.carplay_view, { colours: 'day', supported: true, hooks_why: null }));
    n = c.msgs.length;
    report('wocviewstate 1\nhooks off no colour mode function found\npanels-info -\npanels-dropped 0\nend\n');
    s = await c.wait('a status with the hooks off', function (m) { return m.ev === 'status' && m.carplay_view.supported === false; }, n);
    ok('hooks off: not supported, with the reason', s.carplay_view.hooks_why === 'no colour mode function found');
    var bad = [
        '',
        'wocviewstate 1\nhooks on\npanels-info -\npanels-dropped 0\n',
        'wocviewstate 2\nhooks on\npanels-info -\npanels-dropped 0\nend\n',
        'wocviewstate 1\nhooks on\nhooks on\npanels-info -\npanels-dropped 0\nend\n',
        'wocviewstate 1\nhooks on\nhooks off x\npanels-info -\npanels-dropped 0\nend\n',
        'wocviewstate 1\nhooks off\npanels-info -\npanels-dropped 0\nend\n',
        'wocviewstate 1\nhooks on now\npanels-info -\npanels-dropped 0\nend\n',
        'wocviewstate 1\npanels-info -\npanels-dropped 0\nend\n',
        'wocviewstate 1\nhooks on\npanels-info 2\npanels-dropped 0\nend\n',
        'wocviewstate 1\nhooks on\npanels-info -\nend\n',
        'wocviewstate 1\nhooks on\npanels-info -\npanels-dropped 0\nextra 1\nend\n',
        'wocviewstate 1\nhooks on\npanels-info -\npanels-dropped 0\nend\nmore\n'
    ];
    var unknown = true;
    for (var i = 0; i < bad.length; i++) {
        report(bad[i]);
        s = await c.status();
        if (s.carplay_view.supported !== null || s.carplay_view.hooks_why !== null) { unknown = false; process.stdout.write('  read as known: ' + JSON.stringify(bad[i]) + '\n'); }
    }
    ok('a malformed, partial or empty report: not known', unknown);

    /* the folder emptied (a removal): both files again at the next status */
    fs.unlinkSync(SETTINGS);
    fs.unlinkSync(STATE);
    fs.rmdirSync(RUN);
    s = await c.status();
    ok('the folder emptied: both files written again at the next status', read(SETTINGS) === settings('day') && read(STATE) === '' &&
        fs.statSync(STATE).uid === UID && s.carplay_view.supported === null);
    n = c.msgs.length;
    report('wocviewstate 1\nhooks on\npanels-info -\npanels-dropped 0\nend\n');
    s = await c.wait('a status with the hooks on', function (m) { return m.ev === 'status' && m.carplay_view.supported === true; }, n);
    ok('the new state file watched too', !!s);
    fs.unlinkSync(SETTINGS);
    r = await c.ask({ cmd: 'carplay-view', colours: 'day' });
    ok('the settings file gone: written again at a command', r.ok && read(SETTINGS) === settings('day'));
    c.s.end();

    /* a restart keeps the choice */
    p.kill();
    await new Promise(function (resolve) { p.on('exit', resolve); });
    fs.unlinkSync(SETTINGS);
    fs.unlinkSync(STATE);
    before = fs.statSync(SAVED);
    p = start();
    await listening(2);
    after = fs.statSync(SAVED);
    ok('started again: the saved choice handed to the preload, nothing saved', read(SETTINGS) === settings('day') && read(STATE) === '' &&
        after.mtimeMs === before.mtimeMs);
    c = client();
    s = await c.wait('status', function (m) { return m.ev === 'status'; });
    ok('started again: the status carries it', s.carplay_view.colours === 'day');
    c.s.end();
})().catch(function (e) {
    ok('no error: ' + e.message, false);
}).then(function () {
    p.kill();
    process.stdout.write(passed + '/' + total + ' passed\n');
    if (passed !== total) { process.stdout.write(out); process.exitCode = 1; }
});
