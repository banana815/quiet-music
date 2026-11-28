// Optional integration check against a running QuietMusic window. No credentials are read.
// node tests/browser-smoke.mjs [--play | --pause | --inspect | --close]
import fs from 'node:fs/promises';
import path from 'node:path';
import assert from 'node:assert/strict';

const [port] = (await fs.readFile(path.join(process.env.LOCALAPPDATA,
  'QuietMusic/EdgeProfile/DevToolsActivePort'), 'utf8')).trim().split(/\r?\n/);
assert.match(port, /^\d+$/);
const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
const target = targets.find(t => t.type === 'page' && t.url.startsWith('https://music.apple.com/'));
assert.ok(target, 'Start QuietMusic first');
const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => { socket.onopen = resolve; socket.onerror = reject; });
let sequence = 0;
const pending = new Map();
socket.onmessage = event => {
  const data = JSON.parse(event.data);
  const callback = pending.get(data.id);
  if (callback) { pending.delete(data.id); callback(data); }
};
async function call(method, params = {}) {
  const id = ++sequence;
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => { pending.delete(id); reject(Error('CDP timeout')); }, 15000);
    pending.set(id, data => { clearTimeout(timer); data.error ? reject(Error(data.error.message)) : resolve(data.result); });
    socket.send(JSON.stringify({ id, method, params }));
  });
}
async function evaluate(expression) {
  const result = await call('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
  if (result.exceptionDetails) throw Error(result.exceptionDetails.text);
  return result.result.value;
}
try {
  if (process.argv.includes('--close')) {
    await call('Browser.close');
    process.exit(0);
  }
  if (process.argv.includes('--play')) {
    await call('Page.navigate', { url: 'https://music.apple.com/cn/search?term=Coldplay' });
    for (let i = 0; i < 30; i++) {
      await new Promise(resolve => setTimeout(resolve, 1000));
      if (await evaluate('!!document.querySelector(".track-lockup__play-button-wrapper button")')) break;
    }
    assert.ok(await evaluate(`(() => {
      const button = document.querySelector('.track-lockup__play-button-wrapper button');
      if (!button) return false;
      button.click(); return true;
    })()`), 'Song playback button is available');
    await new Promise(resolve => setTimeout(resolve, 5000));
  }
  if (process.argv.includes('--pause')) {
    await evaluate(`(async () => {
      const music = window.MusicKit?.getInstance();
      if (music) await music.pause();
    })()`);
  }
  const result = await evaluate(`(async () => {
    const visible = el => !!el.getClientRects().length && getComputedStyle(el).visibility !== 'hidden';
    let widevine = false;
    try {
      await navigator.requestMediaKeySystemAccess('com.widevine.alpha', [{
        initDataTypes: ['cenc'], audioCapabilities: [{contentType: 'audio/mp4; codecs="mp4a.40.2"'}]
      }]); widevine = true;
    } catch { }
    const music = window.MusicKit?.getInstance();
    return {
      minimalStyle: !!document.getElementById('quiet-music-style'),
      visibleArtwork: [...document.querySelectorAll('.artwork-component')].filter(visible).length,
      visibleVideoLinks: [...document.querySelectorAll('a[href*="/music-video/"]')].filter(visible).length,
      widevine,
      playbackState: music?.playbackState,
      playbackTime: music?.currentPlaybackTime,
      duration: music?.currentPlaybackDuration,
      media: [...document.querySelectorAll('audio,video')].map(el => ({paused:el.paused,time:el.currentTime,ready:el.readyState})),
      ...( ${process.argv.includes('--inspect')} ? {
        auth: document.querySelector('.auth-button')?.outerHTML,
        buttons: [...document.querySelectorAll('button')].map(el => ({text:el.textContent?.trim(),label:el.getAttribute('aria-label'),class:el.className})).filter(b=>/登录|登入|试用|Sign/i.test(b.text+' '+b.label))
      } : {})
    };
  })()`);
  console.log(JSON.stringify(result, null, 2));
  assert.equal(result.minimalStyle, true);
  assert.equal(result.visibleArtwork, 0);
  assert.equal(result.visibleVideoLinks, 0);
  assert.equal(result.widevine, true);
  if (process.argv.includes('--play')) assert.ok(result.playbackTime > 0 || result.media.some(m => !m.paused && m.time > 0), 'Audio time advances');
} finally { socket.close(); }
