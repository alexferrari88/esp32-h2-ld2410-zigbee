import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const converterPath = new URL('./esp32_h2_ld2410c.mjs', import.meta.url);
const source = fs.readFileSync(converterPath, 'utf8')
    .replace(/^import .*;\r?\n/gm, '')
    .replace('export default {', 'globalThis.definition = {');

const wrap = (kind) => (args = {}) => ({kind, args});
const numericWrites = [];
const numericReads = [];
const context = {
    setTimeout: (callback) => callback(),
    Zcl: {DataType: {BOOLEAN: 0x10, UINT8: 0x20, UINT16: 0x21}},
    m: {
        binary: wrap('binary'),
        deviceAddCustomCluster: (name, args) => ({kind: 'customCluster', name, args}),
        numeric: (args = {}) => ({
            kind: 'numeric',
            args,
            toZigbee: [{
                key: [args.name],
                convertSet: args.access === 'ALL' ? async (...callArgs) => {
                    numericWrites.push(callArgs);
                    return {state: {[args.name]: callArgs[2]}};
                } : undefined,
                convertGet: args.access === 'ALL' ? async (...callArgs) => {
                    numericReads.push(callArgs);
                } : undefined,
            }],
        }),
        occupancy: wrap('occupancy'),
    },
};
vm.runInNewContext(source, context, {filename: converterPath.pathname});

const binaries = context.definition.extend.filter((entry) => entry.kind === 'binary');
assert.equal(binaries.length, 2);
for (const binary of binaries) {
    assert.equal(binary.args.valueOn[0], true);
    assert.equal(binary.args.valueOn[1], 1);
    assert.equal(binary.args.valueOff[0], false);
    assert.equal(binary.args.valueOff[1], 0);
}
console.log('PASS: target booleans map numeric ZCL wire values');

const movingDistance = context.definition.extend.find(
    (entry) => entry.kind === 'numeric' && entry.args.name === 'moving_target_distance',
);
assert.ok(movingDistance);
assert.equal(movingDistance.args.fzConvert(null, {data: {movingDistance: 0xffff}}).moving_target_distance, null);
assert.equal(movingDistance.args.fzConvert(null, {data: {movingDistance: 123}}).moving_target_distance, 123);
console.log('PASS: unavailable distance sentinel maps to null');

assert.equal(context.definition.extend.filter((entry) => entry.kind === 'occupancy').length, 1);
console.log('PASS: standard occupancy extend remains unique');

const customCluster = context.definition.extend.find((entry) => entry.kind === 'customCluster');
assert.ok(customCluster);
assert.deepEqual(
    JSON.parse(JSON.stringify({
        presenceClearTimeout: customCluster.args.attributes.presenceClearTimeout,
        minimumDistanceGate: customCluster.args.attributes.minimumDistanceGate,
        maximumDistanceGate: customCluster.args.attributes.maximumDistanceGate,
    })),
    {
        presenceClearTimeout: {name: 'presenceClearTimeout', ID: 0x0100, type: 0x21, write: true},
        minimumDistanceGate: {name: 'minimumDistanceGate', ID: 0x0103, type: 0x20, write: true},
        maximumDistanceGate: {name: 'maximumDistanceGate', ID: 0x0104, type: 0x20, write: true},
    },
);
console.log('PASS: configuration attributes retain their wire contract');

const controls = context.definition.extend.filter(
    (entry) => entry.kind === 'numeric' && entry.args.access === 'ALL',
);
assert.equal(controls.length, 3);
const timeout = controls.find((entry) => entry.args.name === 'presence_clear_timeout');
assert.ok(timeout);
assert.equal(timeout.args.unit, 's');
assert.equal(timeout.args.valueMin, 5);
assert.equal(timeout.args.valueMax, 65535);
assert.equal(timeout.args.valueStep, 1);
assert.equal(timeout.args.access, 'ALL');
assert.equal(timeout.args.reporting, false);
for (const name of ['minimum_distance_gate', 'maximum_distance_gate']) {
    const control = controls.find((entry) => entry.args.name === name);
    assert.ok(control);
    assert.equal(control.args.valueMin, 0);
    assert.equal(control.args.valueMax, 13);
    assert.equal(control.args.valueStep, 1);
    assert.equal(control.args.access, 'ALL');
    assert.equal(control.args.reporting, false);
}
console.log('PASS: exactly three restrained configuration controls are writable');

const writeResult = await timeout.toZigbee[0].convertSet(
    null, timeout.args.name, 6, {mapped: true},
);
assert.equal(writeResult, undefined);
assert.equal(numericWrites.length, 1);
assert.equal(numericReads.length, 1);
assert.equal(numericReads[0][1], timeout.args.name);
console.log('PASS: writes discard optimistic state and read confirmed state');

const exposedNames = context.definition.extend
    .map((entry) => entry.args?.name)
    .filter((name) => typeof name === 'string');
for (const forbidden of ['sensitivity', 'factory', 'reset', 'bluetooth', 'restart']) {
    assert.ok(!exposedNames.some((name) => name.toLowerCase().includes(forbidden)));
}
assert.ok(!exposedNames.some((name) => /gate_[0-8]/i.test(name)));
console.log('PASS: hazardous and per-gate controls remain unexposed');
