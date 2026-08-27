import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const converterPath = new URL('./esp32_h2_ld2410c.mjs', import.meta.url);
const source = fs.readFileSync(converterPath, 'utf8')
    .replace(/^import .*;\r?\n/gm, '')
    .replace('export default {', 'globalThis.definition = {');

const wrap = (kind) => (args = {}) => ({kind, args});
const context = {
    Zcl: {DataType: {BOOLEAN: 0x10, UINT8: 0x20, UINT16: 0x21}},
    m: {
        binary: wrap('binary'),
        deviceAddCustomCluster: wrap('customCluster'),
        numeric: wrap('numeric'),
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
