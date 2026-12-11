// Run: node CODE/zybo_2017_4/tests/test_dashboard_fusion.cjs
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const html = fs.readFileSync(path.join(__dirname, '../exam_dashboard.html'), 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const elements = new Map();
function element() {
  return {children: [], style: {}, appendChild(e) {this.children.push(e);},
    append() {}, prepend(e) {this.children.unshift(e);}, replaceChildren(...items) {this.children = items;},
    remove() {}, get lastChild() {return {remove() {}};}};
}
let now = 0;
const context = vm.createContext({console, performance: {now: () => now}, Date,
  document: {getElementById(id) {if (!elements.has(id)) elements.set(id, element()); return elements.get(id);}, createElement: element},
  requestAnimationFrame() {}, setInterval() {}, window: {addEventListener() {}}});
vm.runInContext(script, context, {filename: 'exam_dashboard.html'});
const run = code => vm.runInContext(code, context);
const handle = value => {context.event = value; run('handle(event)');};
function start(id = 1) {
  now = 0; run('writer = {}; ui(true)');
  handle({kind: 'exam', state: 'running', exam_id: id});
}
function sample(key, hit, options = {}) {
  handle(key === 'wifi'
    ? {kind: 'wifi_trend', exam_id: 1, slot: 0, valid: true, ready: true, unusual_activity: hit, ...options}
    : {kind: 'sensor', exam_id: 1, sensor: key, valid: true, hit, ...options});
}
const value = () => run('evaluateFusion(fusion, performance.now()).value');
function fill(hit) {for (let i = 0; i < 3; i++) for (const key of ['metal', 'coil', 'wifi']) sample(key, hit);}

start(); assert.equal(value(), null, 'unmeasured is not zero');
fill(false); assert.equal(value(), 0, 'all observed negative');
start(); fill(true); assert.equal(value(), 100, 'all observed positive');
start();
for (let i = 0; i < 3; i++) {sample('metal', true); sample('coil', false); sample('wifi', false);}
assert.equal(value(), 20, 'metal alone has limited weight');
start();
for (let i = 0; i < 3; i++) {sample('metal', i === 0); sample('coil', i < 2); sample('wifi', true);}
assert.equal(value(), 73, 'fractional evidence is weighted and rounded');
sample('wifi', true, {slot: 1}); sample('wifi', true, {slot: 2});
assert.equal(run('fusion.channels.wifi.samples.length'), 3, 'AP lines do not double count');
sample('coil', false, {valid: false}); assert.equal(value(), null, 'invalid cannot become a negative');
sample('coil', true); assert.notEqual(value(), null, 'fresh valid reading restores availability');
now = 10001; assert.equal(value(), null, 'silent connection expires even without new events');
start(); fill(true); sample('wifi', true, {ready: false});
assert.equal(value(), null, 'baseline collection is not an all-clear');
sample('wifi', undefined); assert.equal(value(), null, 'missing verdict is not zero');
start(); fill(true); run('ui(false)'); assert.equal(value(), null, 'disconnect invalidates live score');
run('ui(true)'); assert.equal(value(), null, 'reconnect cannot reuse an old observation window');
start(); fill(true); handle({kind: 'exam', state: 'stopped', exam_id: 1});
now = 60000; run('ui(false)'); assert.equal(value(), 100, 'completed score is frozen');
sample('coil', false); assert.equal(value(), 100, 'late result cannot change frozen score');
handle({kind: 'exam_summary', exam_id: 1}); assert.equal(value(), 100, 'summary does not reset score');
handle({kind: 'exam', state: 'running', exam_id: 2}); assert.equal(value(), null, 'new exam resets score');
start(); fill(true); handle({kind: 'ready', commands: 'S=start'});
assert.equal(value(), null, 'board reboot clears old evidence');
start(); fill(false); now = 31000;
for (let i = 0; i < 3; i++) for (const key of ['metal', 'coil', 'wifi']) sample(key, true);
assert.equal(value(), 100, 'samples outside the time window do not contribute');
for (let i = 0; i < 12; i++) sample('metal', false);
assert.equal(run('fusion.channels.metal.samples.length'), 6, 'bounded per-sensor history');
run('renderFusion()');
assert.equal(elements.get('fusion_value').textContent, '80%', 'widget renders the same model');
console.log('PASS: fusion weights, invalid/missing/stale data, AP deduplication, reset/reconnect/end, rendered score');
