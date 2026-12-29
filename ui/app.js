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

