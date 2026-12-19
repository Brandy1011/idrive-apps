// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';

const path = require('path');
const fs = require('fs');
const { Worker, MessageChannel, parentPort, workerData } = require('worker_threads');
const patch = path.dirname(__dirname);
const commands = new Map();

// The CLI entry points are synchronous. Give each call fresh argument,
// output and exit state. Reuse only compiled code and its dependencies.
function run(argv, env = process.env) {
    const file = argv[0];
    if (!commands.has(file)) {
        const locator = require('./reuse_scan.js').cached(file, true);
        const local = require('module').createRequire(file);
        const name = './' + path.basename(file, '_patch.js') + '_locate.js';
        const load = id => id === name ? locator : local(id);
        const source = fs.readFileSync(file, 'utf8').replace(/^#!.*/, '');
        const invoke = require('vm').compileFunction(source,
            ['process', 'require', 'module', '__dirname', '__filename'], { filename: file });
        commands.set(file, cli => {
            load.main = { exports: {} };
            invoke(cli, load, load.main, path.dirname(file), file);
        });
    }
    const result = { stdout: '', stderr: '', code: 0 };
    const cli = {
        env, argv: [process.execPath, ...argv],
        stdout: { write(s) { result.stdout += s; return true; } },
        stderr: { write(s) { result.stderr += s; return true; } },
        exit(code) { result.code = code; throw result; }
    };
    try { commands.get(file)(cli); }
    catch (e) { if (e !== result) throw e; }
    return result;
}

// A worker per daemon keeps its socket responsive. Custom NODE_OPTIONS
// fixtures replace this preload so delayed and truncated reads still use
// real processes. Leave low-priority reads and every other command alone.
function install() {
    const cp = require('child_process');
    const execFile = cp.execFile;
    const files = ['carplay_patch.js', 'aapd_patch.js'].map(name => path.join(patch, name));
    const hook = ['activate', 'deactivate'].includes(process.argv[2]);
    let worker;
    cp.execFile = function (file, args, opts, cb) {
        if (file !== process.execPath || !Array.isArray(args) || !files.includes(args[0]) ||
            !['status', 'plan', 'overlay'].includes(args[1]) || typeof cb !== 'function') {
            return execFile.apply(this, arguments);
        }
        const timeout = () => { throw Error('Timed out running ' + args[0] + ' ' + args[1]); };
        const finish = ({ code, stdout, stderr }) => {
            const error = code ? Object.assign(new Error(stderr), { code }) : null;
            cb(error, stdout, stderr);
        };
        // One-shot hooks have no socket to service. Their parent enforces
        // the process timeout even if a synchronous command hangs.
        if (hook) {
            const deadline = performance.now() + opts.timeout;
            setImmediate(() => {
                const result = run(args);
                if (performance.now() > deadline) timeout();
                finish(result);
            });
            return;
        }
        if (!worker) {
            worker = new Worker(__filename, { workerData: __filename });
            worker.unref();
        }
        const { port1, port2 } = new MessageChannel();
        const timer = setTimeout(timeout, opts.timeout);
        port1.once('message', result => {
            clearTimeout(timer);
            port1.close();
            finish(result);
        });
        worker.postMessage({ args, port: port2 }, [port2]);
    };
}

if (workerData === __filename) {
    parentPort.on('message', ({ args, port }) => port.postMessage(run(args)));
} else if (process.argv[1] === path.join(patch, 'patchd.js')) {
    install();
}

function invoke(argv, env = process.env) {
    if (process.env.WOC_SCANS) {
        const r = run(argv, env);
        return { code: r.code, out: r.stdout + r.stderr };
    }
    const r = require('child_process').spawnSync(process.execPath, argv, { encoding: 'utf8', env });
    if (r.error) throw r.error;
    return { code: r.status, out: r.stdout + r.stderr };
}
module.exports = { run, invoke };
