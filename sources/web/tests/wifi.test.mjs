import assert from 'node:assert/strict';
import {test} from 'node:test';
import {recoveryWifi} from '../model.mjs';

const ready = {state:'ready', ssid:'ODR-Two-123ABC', password:'rescue-test-1234', address:'192.168.4.1', message:'Recovery Wi-Fi is ready.'};

test('Recovery Wi-Fi only exposes validated ready credentials', () => {
  assert.equal(recoveryWifi(undefined), null);
  assert.equal(recoveryWifi(ready).ready, true);
  for (const state of ['starting', 'failed', 'unavailable', 'unknown']) {
    const wifi = recoveryWifi({...ready, state});
    assert.equal(wifi.ready, false);
    assert.equal(wifi.ssid, '');
    assert.equal(wifi.password, '');
    assert.equal(wifi.address, '');
  }
  for (const change of [{ssid:''}, {ssid:'S'.repeat(33)}, {password:'short'}, {password:'p'.repeat(64)},
    {address:'192.168.4.999'}, {address:'127.0.0.1'}, {address:'0.0.0.0'}, {address:'224.0.0.1'},
    {address:'192.168.4.1/24'}, {ssid:'bad\nname'}, {password:'password\t'}]) {
    const wifi = recoveryWifi({...ready, ...change});
    assert.equal(wifi.state, 'failed');
    assert.equal(wifi.ready, false);
    assert.equal(wifi.password, '');
    assert.equal(wifi.address, '');
  }
});

test('Overview, maintenance and network show Wi-Fi; failed refresh removes credentials', async () => {
  const nodes = new Map();
  const node = name => {
    if (!nodes.has(name)) nodes.set(name, {innerHTML:'', events:{}, addEventListener(event, callback) { this.events[event] = callback; }, insertAdjacentHTML(_, html) { this.innerHTML += html; }});
    return nodes.get(name);
  };
  const original = Object.fromEntries(['window', 'document', 'location', 'fetch'].map(key => [key, globalThis[key]]));
  const device = {mode:'rescue', model:'dreamtwo', modelLabel:'Dreambox Two', version:'1.1', layout:'gpt', bootProfile:'internal', slots:[], wifi:{...ready}, hardware:{network:[], storage:[], memory:{totalBytes:0, availableBytes:0}}, firmware:{frontprocessor:'1.14'}};
  let hash = '#home', requests = 0;
  globalThis.window = node('window');
  globalThis.document = {querySelector:node, querySelectorAll:() => []};
  globalThis.location = {search:'', get hash() { return hash; }};
  globalThis.fetch = async (path, options = {}) => {
    assert.ok(!options.method || options.method === 'GET');
    requests++;
    const value = path.endsWith('overview.cgi') ? device : path.endsWith('action=status') ? {state:'idle'} : null;
    assert.ok(value);
    return {ok:true, json:async () => structuredClone(value)};
  };
  try {
    const main = node('main');
    for (const route of ['home', 'maintenance', 'network']) {
      hash = '#' + route;
      await import(`../app.mjs?wifi=${route}`);
      assert.match(main.innerHTML, /Recovery Wi-Fi/);
      assert.match(main.innerHTML, /ODR-Two-123ABC/);
      assert.match(main.innerHTML, /rescue-test-1234/);
      assert.match(main.innerHTML, /href="http:\/\/192\.168\.4\.1\/"/);
      assert.match(main.innerHTML, /does not provide Internet access/);
    }
    device.wifi = {...ready, state:'failed', message:'Wireless adapter unavailable.'};
    await main.events.click({target:{closest:() => ({dataset:{action:'refresh'}})}});
    assert.match(main.innerHTML, /Wireless adapter unavailable/);
    assert.doesNotMatch(main.innerHTML, /rescue-test-1234|ODR-Two-123ABC|http:\/\/192\.168\.4\.1/);
    device.wifi = {...ready, ssid:'ODR <test>', password:'a&"<test>123'};
    await main.events.click({target:{closest:() => ({dataset:{action:'refresh'}})}});
    assert.match(main.innerHTML, /ODR &lt;test&gt;/);
    assert.match(main.innerHTML, /a&amp;&quot;&lt;test&gt;123/);
    assert.doesNotMatch(main.innerHTML, /ODR <test>/);
    assert.equal(requests, 8);
  } finally {
    for (const [key, value] of Object.entries(original)) {
      if (value === undefined) delete globalThis[key]; else globalThis[key] = value;
    }
  }
});
