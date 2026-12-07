import assert from 'node:assert/strict';
import {test} from 'node:test';
import {recoveryWifi, wifiCredentials} from '../model.mjs';

const ap = {state:'ready', mode:'ap', ssid:'ODR-Two-123ABC', password:'rescue-test-1234', address:'192.168.4.1', message:'Recovery Wi-Fi is ready.'};
const sta = {state:'ready', mode:'sta', ssid:'HomeNet', password:'', address:'192.168.1.42', message:'Connected to HomeNet.'};
const setup = {state:'starting', mode:'setup', ssid:'', password:'', address:'', message:'Select your Wi-Fi network on the TV.'};

test('Wi-Fi status only exposes validated ready credentials per mode', () => {
  assert.equal(recoveryWifi(undefined), null);
  const hotspot = recoveryWifi(ap);
  assert.equal(hotspot.ready, true);
  assert.equal(hotspot.mode, 'ap');
  assert.equal(hotspot.password, 'rescue-test-1234');
  const client = recoveryWifi(sta);
  assert.equal(client.ready, true);
  assert.equal(client.mode, 'sta');
  assert.equal(client.ssid, 'HomeNet');
  assert.equal(client.password, '');
  assert.equal(client.address, '192.168.1.42');
  assert.equal(recoveryWifi({...ap, mode:'weird'}).mode, 'off');
  for (const state of ['starting', 'failed', 'unavailable', 'unknown']) {
    const wifi = recoveryWifi({...ap, state});
    assert.equal(wifi.ready, false);
    assert.equal(wifi.ssid, '');
    assert.equal(wifi.password, '');
    assert.equal(wifi.address, '');
  }
  for (const change of [{ssid:''}, {ssid:'S'.repeat(33)}, {password:'short'}, {password:'p'.repeat(64)},
    {address:'192.168.4.999'}, {address:'127.0.0.1'}, {address:'0.0.0.0'}, {address:'224.0.0.1'},
    {address:'192.168.4.1/24'}, {ssid:'bad\nname'}, {password:'password\t'}]) {
    const wifi = recoveryWifi({...ap, ...change});
    assert.equal(wifi.state, 'failed');
    assert.equal(wifi.ready, false);
    assert.equal(wifi.password, '');
    assert.equal(wifi.address, '');
  }
  // A client mode status never carries the home password back to the browser.
  assert.equal(recoveryWifi({...sta, password:'leaked-pass'}).state, 'failed');
  const wizard = recoveryWifi(setup);
  assert.equal(wizard.mode, 'setup');
  assert.equal(wizard.ready, false);
  assert.equal(wizard.message, 'Select your Wi-Fi network on the TV.');
  assert.equal(recoveryWifi({...setup, state:'ready', ssid:'HomeNet', address:'192.168.1.42'}).state, 'failed');
});

test('Home Wi-Fi credentials are checked before they reach the API', () => {
  assert.deepEqual(wifiCredentials('Home Net', 'password123'), {ssid:'Home Net', password:'password123'});
  assert.deepEqual(wifiCredentials('a', 'p'.repeat(63)), {ssid:'a', password:'p'.repeat(63)});
  for (const [ssid, password] of [['', 'password123'], ['S'.repeat(33), 'password123'],
    ['Home', 'short'], ['Home', 'p'.repeat(64)], ['bad\nname', 'password123'], ['Home', 'pass\tword']]) {
    assert.throws(() => wifiCredentials(ssid, password));
  }
});

test('Overview, maintenance and network show Wi-Fi; failed refresh removes credentials', async () => {
  const nodes = new Map();
  const node = name => {
    if (!nodes.has(name)) nodes.set(name, {innerHTML:'', events:{}, addEventListener(event, callback) { this.events[event] = callback; }, insertAdjacentHTML(_, html) { this.innerHTML += html; }, querySelector() { return null; }});
    return nodes.get(name);
  };
  const original = Object.fromEntries(['window', 'document', 'location', 'fetch'].map(key => [key, globalThis[key]]));
  const device = {mode:'rescue', model:'dreamtwo', modelLabel:'Dreambox Two', version:'1.2', layout:'gpt', bootProfile:'internal', slots:[], wifi:{...ap}, hardware:{network:[], storage:[], memory:{totalBytes:0, availableBytes:0}}, firmware:{frontprocessor:'1.14'}};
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
      assert.match(main.innerHTML, /has no Internet connection/);
      assert.match(main.innerHTML, /id="wifi-form"/);
    }
    device.wifi = {...ap, state:'failed', message:'Wireless adapter unavailable.'};
    await main.events.click({target:{closest:() => ({dataset:{action:'refresh'}})}});
    assert.match(main.innerHTML, /Wireless adapter unavailable/);
    assert.doesNotMatch(main.innerHTML, /rescue-test-1234|ODR-Two-123ABC|http:\/\/192\.168\.4\.1/);
    device.wifi = {...ap, ssid:'ODR <test>', password:'a&"<test>123'};
    await main.events.click({target:{closest:() => ({dataset:{action:'refresh'}})}});
    assert.match(main.innerHTML, /ODR &lt;test&gt;/);
    assert.match(main.innerHTML, /a&amp;&quot;&lt;test&gt;123/);
    assert.doesNotMatch(main.innerHTML, /ODR <test>/);
    device.wifi = {...sta};
    await main.events.click({target:{closest:() => ({dataset:{action:'refresh'}})}});
    assert.match(main.innerHTML, /Home Wi-Fi/);
    assert.match(main.innerHTML, /HomeNet/);
    assert.match(main.innerHTML, /href="http:\/\/192\.168\.1\.42\/"/);
    assert.match(main.innerHTML, /data-action="wifi-ap"/);
    assert.doesNotMatch(main.innerHTML, /rescue-test-1234/);
    device.wifi = {...setup};
    await main.events.click({target:{closest: () => ({dataset:{action:'refresh'}})}});
    assert.match(main.innerHTML, /Wi-Fi setup is running on the TV/);
    assert.match(main.innerHTML, /Select your Wi-Fi network on the TV/);
    assert.match(main.innerHTML, /data-action="wifi-ap"/);
    assert.equal(requests, 10);
  } finally {
    for (const [key, value] of Object.entries(original)) {
      if (value === undefined) delete globalThis[key]; else globalThis[key] = value;
    }
  }
});
