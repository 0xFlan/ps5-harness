#!/usr/bin/env node
// Drives the real PS5 page with a simulated DualSense. It opens the Model
// panel, changes Reasoning effort with the controller, activates Apply with
// Cross, and then makes a real provider request. The same path runs again with
// the on-device model, where the request must not carry reasoning_effort.
//
// Chrome and its DevTools endpoint are the only browser prerequisites. The
// test has no npm dependency and skips clearly when Chrome or WebSocket is
// unavailable.

import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import {
  closeSync, existsSync, mkdirSync, mkdtempSync, openSync, readFileSync,
  rmSync, writeFileSync
} from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const ROOT = process.cwd();
const HARNESS = join(ROOT, 'build', 'harness_e2e');
const TOKEN = 'ps5-controls-token-0123456789';
const KEY_ENV = 'PS5H_PS5_CONTROLS_KEY';
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function findBrowser() {
  const candidates = [
    process.env.CHROME_BIN,
    '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
    '/Applications/Chromium.app/Contents/MacOS/Chromium',
    '/usr/bin/google-chrome',
    '/usr/bin/google-chrome-stable',
    '/usr/bin/chromium',
    '/usr/bin/chromium-browser'
  ];
  for (const candidate of candidates) {
    if (candidate && existsSync(candidate)) return candidate;
  }
  for (const name of ['google-chrome', 'google-chrome-stable', 'chromium', 'chromium-browser']) {
    try {
      const found = execFileSync('which', [name], { encoding: 'utf8' }).trim();
      if (found) return found;
    } catch (_) {
      // Try the next executable name.
    }
  }
  return '';
}

const CHROME = findBrowser();

function tail(path) {
  try {
    const text = readFileSync(path, 'utf8');
    return text.length > 4000 ? text.slice(-4000) : text;
  } catch (_) {
    return '';
  }
}

async function freePort() {
  const server = net.createServer();
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const port = server.address().port;
  await new Promise((resolve) => server.close(resolve));
  return port;
}

async function waitForHttp(url, timeout = 20000) {
  const deadline = Date.now() + timeout;
  let last = '';
  while (Date.now() < deadline) {
    try {
      const response = await fetch(url);
      if (response.ok) return;
      last = 'HTTP ' + response.status;
    } catch (error) {
      last = String(error.message || error);
    }
    await sleep(100);
  }
  throw new Error('timeout waiting for ' + url + ': ' + last);
}

async function startStub(label) {
  const requests = [];
  const server = http.createServer((request, response) => {
    let body = '';
    request.on('data', (chunk) => { body += chunk; });
    request.on('end', () => {
      requests.push({
        label,
        url: request.url || '',
        body,
        authorization: request.headers.authorization || ''
      });
      if (!String(request.url || '').endsWith('/chat/completions')) {
        response.writeHead(404, { 'Content-Type': 'application/json' });
        response.end('{}');
        return;
      }
      response.writeHead(200, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify({
        id: label + '-1',
        object: 'chat.completion',
        choices: [{
          index: 0,
          message: { role: 'assistant', content: 'stub reply from ' + label },
          finish_reason: 'stop'
        }],
        usage: { prompt_tokens: 1, completion_tokens: 1, total_tokens: 2 }
      }));
    });
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  return {
    port: server.address().port,
    requests,
    close: () => new Promise((resolve) => server.close(resolve))
  };
}

async function startPeerStub(label, peerToken) {
  const requests = [];
  let computeEnabled = false;
  const server = http.createServer((request, response) => {
    let body = '';
    request.on('data', (chunk) => { body += chunk; });
    request.on('end', () => {
      const url = String(request.url || '');
      requests.push({
        url,
        method: request.method || '',
        body,
        authorization: request.headers.authorization || ''
      });
      if (request.method === 'GET' && url === '/api/node') {
        response.writeHead(200, { 'Content-Type': 'application/json' });
        response.end(JSON.stringify({
          ok: true, service: 'ps5-harness', protocol: 2, node: label,
          platform: 'linux', build: 'test', model: 'stub-peer-model',
          busy: false, compute: computeEnabled,
          compute_model: computeEnabled ? 'stub-peer-model' : '',
          peer_turns: true
        }));
        return;
      }
      if (request.method === 'POST' && url === '/api/peer/ask') {
        if (request.headers.authorization !== 'Bearer ' + peerToken) {
          response.writeHead(401, { 'Content-Type': 'application/json' });
          response.end('{"ok":false,"error":"bad peer token"}');
          return;
        }
        let payload = {};
        try { payload = JSON.parse(body || '{}'); } catch (_) { payload = {}; }
        response.writeHead(200, { 'Content-Type': 'application/json' });
        response.end(JSON.stringify({
          ok: true,
          answer: 'peer echo: ' + String(payload.task || ''),
          node: label,
          usage: { total_tokens: 3, steps: 1 },
          steps: 1
        }));
        return;
      }
      response.writeHead(404, { 'Content-Type': 'application/json' });
      response.end('{}');
    });
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  return {
    port: server.address().port,
    requests,
    setCompute: (value) => { computeEnabled = !!value; },
    close: () => new Promise((resolve) => server.close(resolve))
  };
}

class CDP {
  constructor(url) {
    this.url = url;
    this.nextId = 0;
    this.pending = new Map();
  }

  open() {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(this.url);
      this.ws = ws;
      ws.addEventListener('open', () => resolve());
      ws.addEventListener('error', (event) =>
        reject(new Error('DevTools WebSocket failed: ' + (event.message || 'error'))));
      ws.addEventListener('message', (event) => this.handle(event));
      ws.addEventListener('close', () => {
        for (const item of this.pending.values()) {
          item.reject(new Error('DevTools WebSocket closed'));
        }
        this.pending.clear();
      });
    });
  }

  handle(event) {
    let message;
    try { message = JSON.parse(String(event.data)); }
    catch (_) { return; }
    if (!message.id) return;
    const item = this.pending.get(message.id);
    if (!item) return;
    this.pending.delete(message.id);
    if (message.error) item.reject(new Error(message.error.message || 'CDP error'));
    else item.resolve(message.result || {});
  }

  send(method, params = {}, sessionId) {
    const id = ++this.nextId;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      const message = { id, method, params };
      if (sessionId) message.sessionId = sessionId;
      try {
        this.ws.send(JSON.stringify(message));
      } catch (error) {
        this.pending.delete(id);
        reject(error);
      }
    });
  }

  close() {
    try { this.ws && this.ws.close(); } catch (_) { /* already closed */ }
  }
}

async function waitForChrome(profile, timeout = 20000) {
  const activeFile = join(profile, 'DevToolsActivePort');
  const deadline = Date.now() + timeout;
  while (Date.now() < deadline) {
    if (existsSync(activeFile)) {
      const active = readFileSync(activeFile, 'utf8').trim().split('\n');
      if (active.length >= 2 && active[0]) return active;
    }
    await sleep(100);
  }
  throw new Error('Chrome DevTools endpoint did not start');
}

async function main() {
  if (typeof WebSocket !== 'function' || typeof fetch !== 'function') {
    console.log('ps5 controls: SKIP (node WebSocket/fetch unavailable)');
    return;
  }
  if (!CHROME) {
    console.log('ps5 controls: SKIP (Chrome unavailable)');
    return;
  }
  if (!existsSync(HARNESS)) {
    throw new Error('missing ' + HARNESS + '; run make build/harness_e2e');
  }

  const root = mkdtempSync(join(tmpdir(), 'ps5h-controls-'));
  const workspace = join(root, 'ws');
  mkdirSync(workspace, { recursive: true });
  const profile = join(root, 'chrome');
  const configPath = join(root, 'config.json');
  const sessionPath = join(workspace, 'session.json');
  const logPath = join(root, 'harness.log');
  const cloud = await startStub('cloud');
  const peer = await startPeerStub('stub-peer', 'peer-token-0123456789');
  let chrome = null;
  let harness = null;
  let cdp = null;

  try {
    const config = {
      model: {
        base_url: 'http://127.0.0.1:' + cloud.port + '/v1',
        model: 'stub-cloud',
        api_key_env: KEY_ENV,
        temperature: 0.2,
        max_tokens: 0,
        // Published model limits. The composer must reach the reply ceiling
        // and the transcript budget must follow the context window.
        max_output_tokens: 65536,
        context_window: 1048576
      },
      peers: [{
        name: 'stub-peer',
        url: 'http://127.0.0.1:' + peer.port,
        token: 'peer-token-0123456789'
      }],
      sandbox: 'workspace-write',
      approvals: 'never',
      network: false,
      url_policy: { https_only: false }
    };
    writeFileSync(configPath, JSON.stringify(config, null, 2));

    const port = await freePort();
    const fd = openSync(logPath, 'a');
    harness = spawn(HARNESS, [
      '--config', configPath,
      '--workspace', workspace,
      '--serve', String(port),
      '--serve-token', TOKEN,
      '--session', sessionPath,
      '--log', logPath,
      '--test-allow-loopback-cleartext'
    ], {
      cwd: ROOT,
      stdio: ['ignore', fd, fd],
      env: { ...process.env, [KEY_ENV]: 'controls-test-key' }
    });
    closeSync(fd);
    await waitForHttp('http://127.0.0.1:' + port + '/.well-known/ps5h');

    chrome = spawn(CHROME, [
      '--headless=new',
      '--disable-gpu',
      '--no-first-run',
      '--no-default-browser-check',
      '--disable-background-networking',
      '--disable-component-update',
      '--remote-debugging-port=0',
      '--remote-allow-origins=*',
      '--user-data-dir=' + profile,
      'about:blank'
    ], { stdio: ['ignore', 'ignore', 'ignore'] });
    const active = await waitForChrome(profile);
    cdp = new CDP('ws://127.0.0.1:' + active[0] + active[1]);
    await cdp.open();
    const target = await cdp.send('Target.createTarget', { url: 'about:blank' });
    const attached = await cdp.send('Target.attachToTarget', {
      targetId: target.targetId,
      flatten: true
    });
    const session = attached.sessionId;
    await cdp.send('Page.enable', {}, session);
    await cdp.send('Runtime.enable', {}, session);
    await cdp.send('Emulation.setDeviceMetricsOverride', {
      width: 1440, height: 1000, deviceScaleFactor: 1, mobile: false
    }, session);

    // The page reads the same Gamepad API object a browser exposes. The test
    // mutates the button states directly, so every input goes through the real
    // requestAnimationFrame and handlePad path.
    const fakePad = `(() => {
      const buttons = Array.from({ length: 18 }, () => ({ pressed: false, value: 0 }));
      const pad = {
        index: 0,
        id: 'DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)',
        connected: true,
        mapping: 'standard',
        timestamp: 0,
        buttons,
        axes: [0, 0, 0, 0],
        touches: []
      };
      window.__ps5hPad = pad;
      Object.defineProperty(navigator, 'getGamepads', {
        configurable: true,
        value: () => [pad]
      });
    })();`;
    await cdp.send('Page.addScriptToEvaluateOnNewDocument', {
      source: fakePad
    }, session);
    await cdp.send('Page.navigate', {
      url: 'http://127.0.0.1:' + port + '/?token=' + encodeURIComponent(TOKEN)
    }, session);

    const evalPage = async (expression) => {
      const result = await cdp.send('Runtime.evaluate', {
        expression,
        returnByValue: true,
        awaitPromise: true,
        userGesture: true
      }, session);
      if (result.exceptionDetails) {
        const details = result.exceptionDetails;
        throw new Error('page evaluation failed: ' +
          (details.exception && details.exception.description || details.text));
      }
      return result.result ? result.result.value : undefined;
    };
    const waitPage = async (expression, timeout = 15000) => {
      const deadline = Date.now() + timeout;
      while (Date.now() < deadline) {
        try {
          const value = await evalPage(expression);
          if (value) return value;
        } catch (_) {
          // The page may still be navigating.
        }
        await sleep(100);
      }
      throw new Error('timeout waiting for page condition: ' + expression);
    };
    const api = async (path, options = {}) => {
      const response = await fetch('http://127.0.0.1:' + port + path, {
        method: options.method || 'GET',
        headers: {
          'Authorization': 'Bearer ' + TOKEN,
          'Content-Type': 'application/json'
        },
        body: options.body ? JSON.stringify(options.body) : undefined
      });
      const text = await response.text();
      let parsed = {};
      try { parsed = JSON.parse(text); }
      catch (_) { parsed = { raw: text }; }
      if (!response.ok) {
        throw new Error(path + ' returned HTTP ' + response.status + ': ' + text);
      }
      return parsed;
    };
    const padDown = async (index) => {
      await evalPage(`(() => {
        const button = window.__ps5hPad.buttons[${index}];
        button.pressed = true;
        button.value = 1;
        window.__ps5hPad.timestamp = performance.now();
      })()`);
      await sleep(140);
    };
    const padUp = async (index) => {
      await evalPage(`(() => {
        const button = window.__ps5hPad.buttons[${index}];
        button.pressed = false;
        button.value = 0;
        window.__ps5hPad.timestamp = performance.now();
      })()`);
      await sleep(110);
    };
    const tap = async (index) => { await padDown(index); await padUp(index); };
    const activeId = () => evalPage(
      "document.activeElement && document.activeElement.id || ''");

    await waitPage("document.readyState === 'complete'");
    await waitPage("document.body.classList.contains('has-pad')");
    assert.equal(await evalPage("document.getElementById('input-pill').textContent"),
      'Input · DUALSENSE');

    // L1/R1 cycle the inspector panels instead of jumping only between two.
    await tap(5); // R1
    assert.equal(await evalPage(
      "document.querySelector('.tabs button.active').dataset.tab"), 'tools');
    await tap(4); // L1
    assert.equal(await evalPage(
      "document.querySelector('.tabs button.active').dataset.tab"), 'activity');

    // Setup: open the Model panel. The controller change under test starts at
    // the first form control.
    await evalPage("document.getElementById('show-model').click()");
    await waitPage("document.getElementById('model-base-url').value.length > 0");
    await evalPage("document.getElementById('model-preset').focus()");

    let reached = false;
    for (let i = 0; i < 20; ++i) {
      if (await activeId() === 'model-reasoning') { reached = true; break; }
      await tap(13); // D-pad down
    }
    assert.ok(reached, 'controller focus did not reach model-reasoning; at ' +
      await activeId());
    assert.equal(await evalPage("document.getElementById('model-reasoning').value"), '');

    // Five right presses move provider default -> none -> minimal -> low ->
    // medium -> high. Every effort value is offered; none is dropped.
    await tap(15);
    await tap(15);
    await tap(15);
    await tap(15);
    await tap(15);
    assert.equal(await activeId(), 'model-reasoning');
    assert.equal(await evalPage("document.getElementById('model-reasoning').value"),
      'high');

    let onApply = false;
    for (let i = 0; i < 6; ++i) {
      if (await activeId() === 'model-apply') { onApply = true; break; }
      await tap(13);
    }
    assert.ok(onApply, 'controller focus did not reach model-apply; at ' +
      await activeId());
    await tap(0); // Cross activates the focused Apply button.

    const deadline = Date.now() + 20000;
    let state = null;
    while (Date.now() < deadline) {
      state = await api('/api/state');
      if (state.provider && state.provider.reasoning_effort === 'high') break;
      await sleep(150);
    }
    assert.equal(state.provider.reasoning_effort, 'high');
    assert.equal(await evalPage("document.getElementById('model-error').textContent"), '');

    // The composer Reasoning menu is a controller shortcut to the same field.
    // Open it with Cross, move to Low, choose it, then return to High.
    await evalPage("document.getElementById('reasoning-menu-button').focus()");
    await tap(0);
    await waitPage("!document.getElementById('reasoning-menu').classList.contains('hidden')");
    await waitPage("document.activeElement && " +
      "document.activeElement.closest('#reasoning-menu') !== null");
    await tap(12); // D-pad up: High -> Medium
    await tap(12); // Medium -> Low
    await tap(0);
    let quickDeadline = Date.now() + 15000;
    let quickState = null;
    while (Date.now() < quickDeadline) {
      quickState = await api('/api/state');
      if (quickState.provider && quickState.provider.reasoning_effort === 'low') break;
      await sleep(150);
    }
    assert.equal(quickState.provider.reasoning_effort, 'low');
    // The page learns the result from its own POST response, so wait for its
    // label instead of assuming it updated before the external state poll.
    await waitPage("document.getElementById('reasoning-menu-value').textContent === 'Low'");
    assert.equal(await activeId(), 'reasoning-menu-button');

    await tap(0);
    await waitPage("!document.getElementById('reasoning-menu').classList.contains('hidden')");
    await tap(13); // D-pad down: Low -> Medium
    await tap(13); // Medium -> High
    await tap(0);
    quickDeadline = Date.now() + 15000;
    while (Date.now() < quickDeadline) {
      quickState = await api('/api/state');
      if (quickState.provider && quickState.provider.reasoning_effort === 'high') break;
      await sleep(150);
    }
    assert.equal(quickState.provider.reasoning_effort, 'high');
    await waitPage("document.getElementById('reasoning-menu-value').textContent === 'High'");

    // The reply-budget menu follows the model's published ceiling. The last
    // row is the model's own maximum, not the fixed 16,384 quick row.
    await evalPage("document.getElementById('effort-menu-button').focus()");
    await tap(0);
    await waitPage("!document.getElementById('effort-menu').classList.contains('hidden')");
    await waitPage("document.activeElement && " +
      "document.activeElement.closest('#effort-menu') !== null");
    const modelMaxLabel = await evalPage("(() => { const row = " +
      "document.querySelector('#effort-menu-list [data-tokens=\"65536\"]'); " +
      "if (!row) return ''; row.focus(); return row.textContent; })()");
    assert.ok(modelMaxLabel.includes('Model max'),
      'the effort menu has no model-max row: ' + modelMaxLabel);
    assert.ok(modelMaxLabel.includes('65,536'),
      'the model-max row hides the ceiling: ' + modelMaxLabel);
    await tap(0); // Cross activates the focused row.
    let budgetDeadline = Date.now() + 15000;
    let budgetState = null;
    while (Date.now() < budgetDeadline) {
      budgetState = await api('/api/state');
      if (budgetState.provider && budgetState.provider.max_tokens === 65536) break;
      await sleep(150);
    }
    assert.equal(budgetState.provider.max_tokens, 65536);
    await waitPage("document.getElementById('effort-menu-value').textContent === 'Model max'");

    const cloudChat = await api('/api/chat', {
      method: 'POST',
      body: { message: 'prove the cloud request carries the effort' }
    });
    assert.equal(cloudChat.ok, true);
    const cloudRequest = cloud.requests.filter((entry) =>
      entry.url.endsWith('/chat/completions')).pop();
    assert.ok(cloudRequest, 'the cloud stub saw no completion request');
    const cloudBody = JSON.parse(cloudRequest.body);
    assert.equal(cloudBody.model, 'stub-cloud');
    assert.equal(cloudBody.reasoning_effort, 'high');
    assert.equal(cloudBody.max_tokens, 65536);

    // A small budget stays reachable and is forwarded as-is. The menu opens on
    // the active row, so move to the top first.
    await evalPage("document.getElementById('effort-menu-button').focus()");
    await tap(0);
    await waitPage("!document.getElementById('effort-menu').classList.contains('hidden')");
    await evalPage("document.querySelector('#effort-menu-list " +
      "[data-tokens=\"1024\"]').focus()");
    await tap(0); // Cross activates the focused row.
    budgetDeadline = Date.now() + 15000;
    while (Date.now() < budgetDeadline) {
      budgetState = await api('/api/state');
      if (budgetState.provider && budgetState.provider.max_tokens === 1024) break;
      await sleep(150);
    }
    assert.equal(budgetState.provider.max_tokens, 1024);
    const lightChat = await api('/api/chat', {
      method: 'POST',
      body: { message: 'prove the small budget is sent as-is' }
    });
    assert.equal(lightChat.ok, true);
    const lightRequest = cloud.requests.filter((entry) =>
      entry.url.endsWith('/chat/completions')).pop();
    assert.ok(lightRequest, 'the cloud stub saw no small-budget request');
    assert.equal(JSON.parse(lightRequest.body).max_tokens, 1024);

    // This node has no --local-model flag. The on-console checkbox must be
    // disabled with the start-up hint, and a direct switch attempt must be
    // refused instead of silently replacing the working provider.
    await waitPage("document.getElementById('model-local').disabled === true");
    assert.ok((await evalPage("document.getElementById('model-local').title"))
      .includes('--local-model'));
    const refusedLocal = await fetch('http://127.0.0.1:' + port + '/api/model', {
      method: 'POST',
      headers: {
        'Authorization': 'Bearer ' + TOKEN,
        'Content-Type': 'application/json'
      },
      body: JSON.stringify({
        base_url: 'http://127.0.0.1:18081/v1',
        model: 'stub-local',
        local: true,
        local_model_path: join(root, 'not-a-real-model.gguf')
      })
    });
    assert.equal(refusedLocal.status, 409);
    assert.ok(String((await refusedLocal.json()).error || '')
      .includes('--local-model'));
    state = await api('/api/state');
    assert.equal(state.provider.model, 'stub-cloud');
    assert.notEqual(state.provider.local, true);
    assert.equal(state.provider.reasoning_effort, 'high');

    // LAN peers: Auto stays visible but disabled before a shared-compute peer
    // answers. Check now probes the fixture; Auto then enables and routes this
    // session. The Tools panel sends a real peer ask through /api/peers/ask.
    await evalPage("document.querySelector('.tabs button[data-tab=\"compute\"]').click()");
    await waitPage("!!document.querySelector('#compute-peers [data-compute-peer=\"auto\"]')");
    assert.equal(await evalPage(
      "document.querySelector('#compute-peers [data-compute-peer=\"auto\"]').disabled"),
      true);
    assert.ok((await evalPage("document.getElementById('compute-peers').textContent"))
      .includes('Auto (LAN pool)'));
    peer.setCompute(true);
    await evalPage("document.querySelector('.tabs button[data-tab=\"tools\"]').click()");
    await waitPage("!!document.querySelector('#peer-ask-target option[value=\"stub-peer\"]')");
    await evalPage("document.getElementById('peer-check').click()");
    let peerDeadline = Date.now() + 15000;
    let peerList = null;
    while (Date.now() < peerDeadline) {
      peerList = await api('/api/peers');
      if (peerList.peers && peerList.peers.some((entry) =>
        entry.name === 'stub-peer' && entry.reachable && entry.compute)) break;
      await sleep(150);
    }
    assert.ok(peerList.peers.some((entry) =>
      entry.name === 'stub-peer' && entry.reachable && entry.compute));
    await evalPage("document.querySelector('.tabs button[data-tab=\"compute\"]').click()");
    await waitPage("(() => { const b = document.querySelector('#compute-peers " +
      "[data-compute-peer=\"auto\"]'); return b && !b.disabled; })()");
    await evalPage("document.querySelector('#compute-peers " +
      "[data-compute-peer=\"auto\"]').click()");
    let computeDeadline = Date.now() + 15000;
    let computeState = null;
    while (Date.now() < computeDeadline) {
      computeState = await api('/api/state');
      if (computeState.provider && computeState.provider.compute_peer === 'auto') break;
      await sleep(150);
    }
    assert.equal(computeState.provider.compute_peer, 'auto');
    await waitPage("document.getElementById('compute-active').textContent" +
      ".includes('automatic LAN compute pool')");
    assert.ok(await evalPage("!!document.getElementById('compute-stop')"));
    await evalPage("document.getElementById('compute-stop').click()");
    computeDeadline = Date.now() + 15000;
    while (Date.now() < computeDeadline) {
      computeState = await api('/api/state');
      if (computeState.provider && !computeState.provider.compute_peer) break;
      await sleep(150);
    }
    assert.ok(!computeState.provider.compute_peer);
    assert.equal(computeState.provider.model, 'stub-cloud');
    await evalPage("document.querySelector('.tabs button[data-tab=\"tools\"]').click()");
    await waitPage("document.getElementById('peer-ask-target').value === 'stub-peer'");
    await evalPage(`(() => {
      const task = document.getElementById('peer-ask-task');
      task.value = 'browser peer task';
      task.dispatchEvent(new Event('input', { bubbles: true }));
      document.getElementById('peer-ask-send').click();
    })()`);
    await waitPage("document.getElementById('peer-ask-reply').textContent" +
      ".includes('peer echo: browser peer task')");
    const peerAsk = peer.requests.filter((entry) =>
      entry.url === '/api/peer/ask').pop();
    assert.ok(peerAsk, 'the peer fixture saw no /api/peer/ask request');
    assert.equal(peerAsk.authorization, 'Bearer peer-token-0123456789');
    assert.equal(JSON.parse(peerAsk.body).task, 'browser peer task');

    // The access pill opens the live sandbox and approval switch with the
    // controller. A lower mode applies at once; full access first shows its
    // warning, and Cancel must leave the mode unchanged.
    await evalPage("document.getElementById('mode').focus()");
    await tap(0);
    await waitPage("!document.getElementById('access').classList.contains('hidden')");
    await waitPage("document.querySelectorAll('#access-modes .quick-item').length === 3");
    assert.equal(await evalPage(
      "document.querySelector('#access-modes .quick-item.active').dataset.sandbox"),
      'workspace-write');
    await tap(12); // D-pad up: workspace-write -> read-only
    await tap(0);
    let accessDeadline = Date.now() + 15000;
    let accessState = null;
    while (Date.now() < accessDeadline) {
      accessState = await api('/api/state');
      if (accessState.sandbox && accessState.sandbox.mode === 'read-only') break;
      await sleep(150);
    }
    assert.equal(accessState.sandbox.mode, 'read-only');
    assert.equal(await evalPage(
      "document.querySelector('#access-modes .quick-item.active').dataset.sandbox"),
      'read-only');
    await evalPage("document.getElementById('access-approvals')" +
      ".querySelector('[data-approvals=\"manual\"]').focus()");
    await tap(0);
    accessDeadline = Date.now() + 15000;
    while (Date.now() < accessDeadline) {
      accessState = await api('/api/state');
      if (accessState.sandbox && accessState.sandbox.approval_policy === 'manual') break;
      await sleep(150);
    }
    assert.equal(accessState.sandbox.approval_policy, 'manual');
    assert.equal(await evalPage(
      "document.querySelector('#access-approvals .quick-item.active').dataset.approvals"),
      'manual');
    await evalPage("document.getElementById('access-modes')" +
      ".querySelector('[data-sandbox=\"full-access\"]').focus()");
    await tap(0);
    await waitPage("!document.getElementById('access-warn').classList.contains('hidden')");
    assert.equal(await activeId(), 'access-confirm-full');
    assert.equal((await api('/api/state')).sandbox.mode, 'read-only');
    await evalPage("document.getElementById('access-cancel-full').focus()");
    await tap(0);
    await waitPage("document.getElementById('access-warn').classList.contains('hidden')");
    assert.equal((await api('/api/state')).sandbox.mode, 'read-only');
    await evalPage("document.getElementById('access-modes')" +
      ".querySelector('[data-sandbox=\"workspace-write\"]').focus()");
    await tap(0);
    accessDeadline = Date.now() + 15000;
    while (Date.now() < accessDeadline) {
      accessState = await api('/api/state');
      if (accessState.sandbox && accessState.sandbox.mode === 'workspace-write') break;
      await sleep(150);
    }
    assert.equal(accessState.sandbox.mode, 'workspace-write');
    await evalPage("document.getElementById('access-approvals')" +
      ".querySelector('[data-approvals=\"never\"]').focus()");
    await tap(0);
    accessDeadline = Date.now() + 15000;
    while (Date.now() < accessDeadline) {
      accessState = await api('/api/state');
      if (accessState.sandbox && accessState.sandbox.approval_policy === 'never') break;
      await sleep(150);
    }
    assert.equal(accessState.sandbox.approval_policy, 'never');

    // Full access needs the warning and a second Cross on Allow. Then restore
    // workspace-write so the test leaves the backend as it found it.
    await evalPage("document.getElementById('access-modes')" +
      ".querySelector('[data-sandbox=\"full-access\"]').focus()");
    await tap(0);
    await waitPage("!document.getElementById('access-warn').classList.contains('hidden')");
    await evalPage("document.getElementById('access-confirm-full').focus()");
    await tap(0);
    accessDeadline = Date.now() + 15000;
    while (Date.now() < accessDeadline) {
      accessState = await api('/api/state');
      if (accessState.sandbox && accessState.sandbox.mode === 'full-access') break;
      await sleep(150);
    }
    assert.equal(accessState.sandbox.mode, 'full-access');
    assert.equal(await evalPage(
      "document.querySelector('#access-modes .quick-item.active').dataset.sandbox"),
      'full-access');
    await evalPage("document.getElementById('access-modes')" +
      ".querySelector('[data-sandbox=\"workspace-write\"]').focus()");
    await tap(0);
    accessDeadline = Date.now() + 15000;
    while (Date.now() < accessDeadline) {
      accessState = await api('/api/state');
      if (accessState.sandbox && accessState.sandbox.mode === 'workspace-write') break;
      await sleep(150);
    }
    assert.equal(accessState.sandbox.mode, 'workspace-write');
    await tap(1); // Circle closes the dialog and returns to the access pill.
    await waitPage("document.getElementById('access').classList.contains('hidden')");
    assert.equal(await activeId(), 'mode');

    console.log('ps5 controls: ok cloud=high local=absent peer=ok auto=ok access=full');
  } catch (error) {
    console.error('ps5 controls: failed: ' + (error && error.stack || error));
    console.error('harness log:\n' + tail(logPath));
    throw error;
  } finally {
    try { cdp && cdp.close(); } catch (_) {}
    try { chrome && chrome.kill('SIGKILL'); } catch (_) {}
    try { harness && harness.kill('SIGKILL'); } catch (_) {}
    await cloud.close();
    await peer.close();
    await sleep(300);
    try { rmSync(root, { recursive: true, force: true }); } catch (_) {}
  }
}

main().catch((error) => {
  console.error(String(error && error.message || error));
  process.exit(1);
});
