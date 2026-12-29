"use strict";
const $ = id => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
const log = $("log"), hello = $("hello");
let chat = "", busy = false, files = [];

async function api(path, opt = {}) {
  let r;
  try { r = await fetch(path, { ...opt, headers: { "X-Fred": "1" } }); }
  catch { throw new Error("Fred is not running."); }
  if (!r.ok) { let m = "Something went wrong."; try { m = (await r.json()).error || m; } catch { } throw new Error(m); }
  return r;
}
const post = (path, body) => api(path, { method: "POST", body: JSON.stringify(body) });
const q = o => new URLSearchParams(o).toString();

/* ---- settings kept in this browser ---- */
const VOICE = { rate: 200, pitch: 100, inflection: 0.55 };
const store = { get(k, d) { try { return JSON.parse(localStorage.getItem("fred." + k)) ?? d; } catch { return d; } }, set(k, v) { try { localStorage.setItem("fred." + k, JSON.stringify(v)); } catch { } } };
const voice = { ...VOICE, ...store.get("voice", {}) };
function showVoice() { for (const k in VOICE) { $(k).value = voice[k]; $(k).nextElementSibling.value = voice[k]; } }
for (const k in VOICE) $(k).oninput = () => { voice[k] = +$(k).value; store.set("voice", voice); showVoice(); };
showVoice();
for (const k of ["speak", "think"]) { $(k).checked = store.get(k, false); $(k).onchange = () => { store.set(k, $(k).checked); if (k === "speak" && !$(k).checked) speaker.stop(); }; }

/* ---- Fred's face: a 16 by 16 grid; the mouth follows the sound ---- */
const face = $("face").getContext("2d");
function drawFace(open = 0, blink = false) {
  const css = getComputedStyle(document.documentElement), ink = css.getPropertyValue("--ink"), paper = css.getPropertyValue("--paper"), s = 6;
  const box = (x, y, w, h, c) => { face.fillStyle = c; face.fillRect(x * s, y * s, w * s, h * s); };
  face.clearRect(0, 0, 96, 96);
  box(1, 0, 14, 16, ink); box(0, 1, 16, 14, ink); box(2, 2, 12, 12, paper);
  if (blink) { box(4, 6, 2, 1, ink); box(10, 6, 2, 1, ink); } else { box(4, 4, 2, 3, ink); box(10, 4, 2, 3, ink); }
  const h = Math.round(open * 3);
  box(4, 10, 8, 1, ink);
  if (h) { box(4, 11, 1, h, ink); box(11, 11, 1, h, ink); box(5, 10 + h, 6, 1, ink); }
}
drawFace();
if (!matchMedia("(prefers-reduced-motion: reduce)").matches) setInterval(() => { if (!speaker.source) { drawFace(0, true); setTimeout(() => speaker.source || drawFace(), 130); } }, 4200);

/* ---- speech: sentences are spoken as soon as they are complete ---- */
const speaker = {
  ctx: null, queue: [], source: null, run: 0, buf: "", fence: false,
  start() { this.stop(); this.ctx ??= new AudioContext(); this.ctx.resume(); },
  stop() { this.run++; this.queue = []; this.buf = ""; this.fence = false; if (this.source) { this.source.onended = null; try { this.source.stop(); } catch { } } this.source = null; drawFace(); },
  feed(t, end) {
    this.buf += t;
    for (;;) {
      if (this.fence) {
        const m = /(^|\n)[ \t]*```[^\n]*(\n|$)/.exec(this.buf);
        if (!m || (!end && m[2] === "")) { if (end) this.buf = ""; return; }
        this.buf = this.buf.slice(m.index + m[0].length); this.fence = false; continue;
      }
      const f = /(^|\n)[ \t]*```[^\n]*\n/.exec(this.buf);
      const s = /(?<!(?:^|\n)[ \t]*\d{1,3})[.!?:][)"'*_]*\s|\n/.exec(this.buf);
      if (f && (!s || f.index <= s.index + s[0].length)) { this.say(this.buf.slice(0, f.index)); this.buf = this.buf.slice(f.index + f[0].length); this.fence = true; continue; }
      if (s) { const n = s.index + s[0].length; if (/^[ \t]*`{1,3}$/.test(this.buf.slice(0, n).trim())) return; this.say(this.buf.slice(0, n)); this.buf = this.buf.slice(n); continue; }
      if (end) { this.say(this.buf); this.buf = ""; }
      return;
    }
  },
  say(text) {
    if (!/[\p{L}\p{N}]/u.test(text)) return;
    const run = this.run;
    const wav = post("/api/speak", { text, ...voice }).then(r => r.arrayBuffer()).then(b => this.ctx.decodeAudioData(b));
    wav.catch(() => { });
    this.queue.push(wav);
    if (this.queue.length === 1 && !this.source) this.next(run);
  },
  async next(run) {
    if (run !== this.run) return;
    if (!this.queue.length) { this.source = null; drawFace(); return; }
    let b;
    try { b = await this.queue[0]; } catch { if (run === this.run) { this.queue.shift(); this.next(run); } return; }
    if (run !== this.run) return;
    this.queue.shift();
    const s = this.source = this.ctx.createBufferSource(), a = this.ctx.createAnalyser(), d = new Uint8Array(256);
    a.fftSize = 256; s.buffer = b; s.connect(a); a.connect(this.ctx.destination);
    s.onended = () => this.next(run);
    s.start();
    const move = () => { if (this.source !== s) return; a.getByteTimeDomainData(d); let p = 0; for (const v of d) p = Math.max(p, Math.abs(v - 128)); drawFace(Math.min(1, p / 60)); requestAnimationFrame(move); };
    move();
  },
};

/* ---- Markdown, built as elements so nothing in a reply can run ---- */
function inline(parent, s) {
  const re = /(`+)([\s\S]*?[^`])\1(?!`)|\*\*([^\n]+?)\*\*|\*([^\s*][^\n*]*?)\*|\[([^\]\n]+)\]\((https?:[^)\s]+)\)/g;
  let at = 0, m;
  while ((m = re.exec(s))) {
    parent.append(s.slice(at, m.index));
    if (m[1]) parent.append(el("code", "", m[2]));
    else if (m[3]) { const b = el("strong"); inline(b, m[3]); parent.append(b); }
    else if (m[4]) { const i = el("em"); inline(i, m[4]); parent.append(i); }
    else { const a = el("a", "", m[5]); a.href = m[6]; a.target = "_blank"; a.rel = "noreferrer"; parent.append(a); }
    at = re.lastIndex;
  }
  parent.append(s.slice(at));
}
function codeBox(text, lang) {
  const box = el("div", "code"), bar = el("div", "bar"), b = el("button", "", "Copy"), pre = el("pre");
  b.type = "button";
  b.onclick = async () => { try { await navigator.clipboard.writeText(text); } catch { const r = document.createRange(); r.selectNodeContents(pre); getSelection().removeAllRanges(); getSelection().addRange(r); document.execCommand("copy"); } b.textContent = "Copied"; setTimeout(() => b.textContent = "Copy", 1200); };
  bar.append(el("span", "", lang || "text"), b);
  pre.append(el("code", "", text));
  box.append(bar, pre);
  return box;
}
