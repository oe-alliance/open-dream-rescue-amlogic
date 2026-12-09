import assert from 'node:assert/strict';
import {test} from 'node:test';

// Drive the shipped handlers: the hotspot card posts the typed network name and
// password to the API, and a rejected value never reaches the receiver.
test('Home Wi-Fi form posts the typed network and reports the job result', async () => {
  const nodes = new Map(), posts = [];
  let hash = '#home', accept = true, wifiRequest = {ssid:'Home Net', psk:'pass word+1'};
  const node = name => {
    if (!nodes.has(name)) nodes.set(name, {
      innerHTML:'', textContent:'', returnValue:'', events:{},
      addEventListener(event, callback) { this.events[event] = callback; },
      insertAdjacentHTML(_, html) { this.innerHTML += html; },
      querySelector() { return null; },
      setAttribute() {},
      showModal() { queueMicrotask(() => { this.returnValue = accept ? 'confirm' : 'cancel'; this.events.close?.(); }); }
    });
    return nodes.get(name);
  };
  const device = {mode:'rescue', model:'dreamtwo', modelLabel:'Dreambox Two', version:'1.2', layout:'gpt',
    bootProfile:'internal', slots:[], token:'session',
    wifi:{state:'ready', mode:'ap', ssid:'ODR-Two-123ABC', password:'rescue-test-1234', address:'192.168.4.1', message:'Recovery Wi-Fi is ready.'},
    hardware:{network:[], storage:[], memory:{totalBytes:0, availableBytes:0}}, firmware:{frontprocessor:'1.14'}};
  const original = Object.fromEntries(['window', 'document', 'location', 'fetch', 'FormData'].map(key => [key, globalThis[key]]));
  globalThis.window = node('window');
  globalThis.document = {querySelector:node, querySelectorAll: () => []};
  globalThis.location = {search:'', get hash() { return hash; }, set hash(value) { hash = '#' + value.replace(/^#/, ''); }};
  globalThis.FormData = class {
    constructor(form) { this.fields = new Map(form?.id === 'wifi-form' ? Object.entries(wifiRequest) : []); }
    get(key) { return this.fields.has(key) ? this.fields.get(key) : null; }
    has(key) { return this.fields.has(key); }
  };
  globalThis.fetch = async (path, options = {}) => {
    let value;
    if (options.method === 'POST') {
      posts.push(Object.fromEntries(options.body));
      value = {action:'wifi', state:'running', id:'1'};
    } else if (path.includes('overview.cgi')) value = device;
    else if (path.includes('action=status')) value = {action:'wifi', state:'complete', id:'1', log:'Connected to Home Net.'};
    else throw Error('Unexpected fetch: ' + path);
    return {ok:true, json:async () => structuredClone(value)};
  };
  try {
    const main = node('main');
    await import('../app.mjs?wifi-form=1');
    await main.events.submit({target:{id:'wifi-form'}, preventDefault() {}});
    assert.deepEqual(posts, [{action:'wifi', target:'connect', ssid:'Home Net', psk:'pass word+1', confirmed:'yes'}]);
    await new Promise(resolve => setTimeout(resolve, 1200));
    assert.match(main.innerHTML, /Wi-Fi settings applied/);
    // The same values in the raw form encoding must survive as typed.
    wifiRequest = {ssid:'', psk:'password123'};
    hash = '#home';
    accept = true;
    await main.events.submit({target:{id:'wifi-form'}, preventDefault() {}});
    assert.equal(posts.length, 1);
    assert.match(node('#notice').textContent, /network name/);
    // Cancelling the confirmation keeps the receiver on the hotspot.
    wifiRequest = {ssid:'Home Net', psk:'password123'};
    accept = false;
    await main.events.submit({target:{id:'wifi-form'}, preventDefault() {}});
    assert.equal(posts.length, 1);
  } finally {
    // The notice timer fires 7 s after a rejected value; keep a stub so the
    // module's late callback still works after this test's mocks are removed.
    globalThis.document = {querySelector: () => ({textContent:''}), querySelectorAll: () => []};
    for (const [key, value] of Object.entries(original)) {
      if (key === 'document') continue;
      if (value === undefined) delete globalThis[key]; else globalThis[key] = value;
    }
  }
});
