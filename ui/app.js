"use strict";
const $ = id => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
const log = $("log"), hello = $("hello");
let chat = "", busy = false;
const LEAST = 8192; /* the shortest context, in tokens */

async function api(path, opt = {}) {
  let r;
  try { r = await fetch(path, { ...opt, headers: { "X-Fred": "1" } }); }
  catch { throw new Error("Fred is not running."); }
  if (!r.ok) { let m = "Something went wrong."; try { m = (await r.json()).error || m; } catch { } throw new Error(m); }
  return r;
}
const post = (path, body) => api(path, { method: "POST", body: JSON.stringify(body) });
const q = o => new URLSearchParams(o).toString();

/* 131072 is 128K, as these sizes are usually written */
const short = n => n >= LEAST && n % 1024 === 0 ? n >= 1048576 ? `${+(n / 1048576).toFixed(2)}M` : `${n / 1024}K` : n >= 1e6 ? `${+(n / 1e6).toFixed(1)}M` : n >= 1000 ? `${Math.round(n / 1000)}K` : `${Math.round(n)}`;

/* ---- settings kept in this browser ---- */
const VOICE = { rate: 200, pitch: 100, inflection: 0.55 };
const store = { get(k, d) { try { return JSON.parse(localStorage.getItem("fred." + k)) ?? d; } catch { return d; } }, set(k, v) { try { localStorage.setItem("fred." + k, JSON.stringify(v)); } catch { } } };
const voice = { ...VOICE, ...store.get("voice", {}) };
function showVoice() { for (const k in VOICE) { $(k).value = voice[k]; $(k).nextElementSibling.value = voice[k]; } }
for (const k in VOICE) $(k).oninput = () => { voice[k] = +$(k).value; store.set("voice", voice); showVoice(); };
showVoice();
$("speak").checked = store.get("speak", false);
$("speak").onchange = () => { const on = $("speak").checked; store.set("speak", on); $("voice-tip").hidden = !on; if (!on) speaker.stop(); };
$("think").value = store.get("effort", ""); $("think").onchange = () => store.set("effort", $("think").value);

/* ---- Fred's face: a 16 by 16 grid; the mouth follows the sound ---- */
const LOOKS = { original: { name: "Original" }, pea: { name: "Pea soup", inside: "#8bac0f", lines: "#000000" }, amber: { name: "Amber", inside: "#ffb000", lines: "#2b1600" }, blue: { name: "Blueprint", inside: "#2f6fd0", lines: "#0b1f42" }, own: { name: "Your own" } };
const look0 = store.get("look", {}), logo = { look: LOOKS[look0.look] ? look0.look : "original", inside: look0.inside || "#f2a7c3", lines: look0.lines || "#40102a" };
function colours(look = logo.look) {
  const css = getComputedStyle(document.documentElement);
  return look === "original" ? { lines: css.getPropertyValue("--ink"), inside: css.getPropertyValue("--paper") } : look === "own" ? logo : LOOKS[look];
}
function paintFace(canvas, { lines, inside }, open = 0, blink = false) {
  const face = canvas.getContext("2d"), s = canvas.width / 16;
  const box = (x, y, w, h, c) => { face.fillStyle = c; face.fillRect(x * s, y * s, w * s, h * s); };
  face.clearRect(0, 0, canvas.width, canvas.height);
  box(1, 0, 14, 16, lines); box(0, 1, 16, 14, lines); box(2, 2, 12, 12, inside);
  if (blink) { box(4, 6, 2, 1, lines); box(10, 6, 2, 1, lines); } else { box(4, 4, 2, 3, lines); box(10, 4, 2, 3, lines); }
  const h = Math.round(open * 3);
  box(4, 10, 8, 1, lines);
  if (h) { box(4, 11, 1, h, lines); box(11, 11, 1, h, lines); box(5, 10 + h, 6, 1, lines); }
}
function drawFace(open = 0, blink = false) { const c = colours(); paintFace($("face"), c, open, blink); paintFace($("logo"), c, open, blink); }
const icon0 = $("icon").href;
function showLook() {
  drawFace();
  $("icon").href = logo.look === "original" ? icon0 : $("logo").toDataURL();
  $("own-look").hidden = logo.look !== "own"; $("look-inside").value = logo.inside; $("look-lines").value = logo.lines;
  for (const i of $("looks").querySelectorAll("input")) { i.checked = i.value === logo.look; paintFace(i.nextElementSibling.firstChild, colours(i.value)); }
}
for (const [k, v] of Object.entries(LOOKS)) {
  const label = el("label"), i = el("input"), words = el("span"), c = el("canvas");
  i.type = "radio"; i.name = "look"; i.value = k; c.width = c.height = 64;
  i.onchange = () => { logo.look = k; store.set("look", logo); showLook(); };
  words.append(c, v.name); label.append(i, words); $("looks").append(label);
}
for (const [id, k] of [["look-inside", "inside"], ["look-lines", "lines"]]) $(id).oninput = () => { logo[k] = $(id).value; store.set("look", logo); showLook(); };
matchMedia("(prefers-color-scheme: dark)").addEventListener("change", showLook);
showLook();

/* theme (system / light / dark) and the size of the text in the chat, kept in this browser */
const SIZES = ["smallest", "smaller", "normal", "larger", "largest"];
const asked = store.get("size", "normal");
const appear = { theme: store.get("theme", "system"), size: SIZES.includes(asked) ? asked : asked === "large" ? "larger" : "normal" };
const isDark = () => appear.theme === "dark" || appear.theme === "system" && matchMedia("(prefers-color-scheme: dark)").matches;
/* The things he made live in frames of their own, so the size of the chat's text has to be handed
   to them; they cannot be reloaded to pick it up, since that would lose whatever the user had set. */
const chatPx = () => parseFloat(getComputedStyle(document.documentElement).getPropertyValue("--chat")) || 16;
function sizeFrames(one) {
  for (const f of one ? [one] : document.querySelectorAll(".visual iframe")) f.contentWindow?.postMessage({ fred: "size", px: chatPx(), calm: writing === look }, "*");
}
function applyAppear() { const h = document.documentElement; h.dataset.theme = appear.theme; h.dataset.size = appear.size; showLook(); sizeFrames(); }
function showAppear() {
  for (const i of document.getElementsByName("theme")) i.checked = i.value === appear.theme;
  for (const i of document.getElementsByName("size")) i.checked = i.value === appear.size;
}
for (const i of document.getElementsByName("theme")) i.onchange = () => { appear.theme = i.value; store.set("theme", appear.theme); applyAppear(); };
for (const i of document.getElementsByName("size")) i.onchange = () => { appear.size = i.value; store.set("size", appear.size); applyAppear(); };
applyAppear();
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
  b.onclick = async () => { try { await navigator.clipboard.writeText(pre.textContent); } catch { const r = document.createRange(); r.selectNodeContents(pre); getSelection().removeAllRanges(); getSelection().addRange(r); document.execCommand("copy"); } b.textContent = "Copied"; setTimeout(() => b.textContent = "Copy", 1200); };
  bar.append(el("span", "", lang || "text"), b);
  pre.append(el("code", "", text));
  box.append(bar, pre);
  return box;
}
function markdown(box, src) { /* what is there already stays: while he writes, only the end changes */
  const root = document.createDocumentFragment();
  const L = src.replace(/\r/g, "").split("\n");
  const item = /^(\s*)([-*+]|\d+[.)])\s+(.*)$/;
  for (let i = 0; i < L.length;) {
    let m;
    if (!L[i].trim()) { i++; continue; }
    if ((m = /^\s*```\s*([\w+#.-]*)/.exec(L[i]))) { const c = []; for (i++; i < L.length && !/^\s*```\s*$/.test(L[i]); i++) c.push(L[i]); i++; root.append(codeBox(c.join("\n"), m[1])); continue; }
    if ((m = /^(#{1,6})\s+(.*)$/.exec(L[i]))) { const h = el("h3"); inline(h, m[2]); root.append(h); i++; continue; }
    if (/^\s*(---+|\*\*\*+)\s*$/.test(L[i])) { root.append(el("hr")); i++; continue; }
    if (L[i].includes("|") && /^\s*\|?[\s:|-]*-[\s:|-]*$/.test(L[i + 1] || "") && L[i + 1].includes("|")) {
      const t = el("table"), row = (s, tag) => { const r = el("tr"); for (const c of s.trim().replace(/^\||\|$/g, "").split("|")) { const d = el(tag); inline(d, c.trim()); r.append(d); } t.append(r); };
      row(L[i], "th");
      for (i += 2; i < L.length && L[i].includes("|"); i++) row(L[i], "td");
      root.append(t); continue;
    }
    if (item.test(L[i])) {
      const stack = [];
      for (; i < L.length && ((m = item.exec(L[i])) || (/^\s{2,}\S/.test(L[i]) && !/^\s*```/.test(L[i]))); i++) {
        if (!m) { const top = stack[stack.length - 1]; top.list.lastChild.append(" "); inline(top.list.lastChild, L[i].trim()); continue; }
        const depth = m[1].length;
        while (stack.length > 1 && depth < stack[stack.length - 1].depth) stack.pop();
        if (!stack.length || depth > stack[stack.length - 1].depth + 1) {
          const list = el(/\d/.test(m[2]) ? "ol" : "ul");
          if (list.tagName === "OL") list.start = parseInt(m[2], 10);
          (stack.length ? stack[stack.length - 1].list.lastChild : root).append(list);
          stack.push({ depth, list });
        }
        const li = el("li"); inline(li, m[3]); stack[stack.length - 1].list.append(li);
      }
      continue;
    }
    const p = [];
    for (; i < L.length && L[i].trim() && !/^\s*(```|#{1,6}\s)/.test(L[i]) && !(p.length && item.test(L[i])); i++) p.push(L[i].replace(/^>\s?/, ""));
    const e = el("p"); inline(e, p.join("\n")); root.append(e);
  }
  const was = [...box.childNodes], is = [...root.childNodes];
  const stays = (a, b) => {
    if (a.className !== "code" || b.className !== "code" || a.querySelector("span").textContent !== b.querySelector("span").textContent) return a.isEqualNode(b);
    const has = a.querySelector("code"), now = b.querySelector("code").textContent;
    if (has.textContent !== now) has.textContent = now; /* only its new lines: its button may just have been pressed */
    return true;
  };
  let same = 0;
  while (same < was.length && same < is.length && stays(was[same], is[same])) same++;
  for (const n of was.slice(same)) n.remove();
  box.append(...is.slice(same));
}

/* ---- the context window: how much of a chat Fred can have in mind ---- */
const room = { size: 0, most: 0, at: 0, used: 0 };
let choosing = 0; /* a size being chosen, not yet saved */
const sizes = () => { const s = []; for (let n = LEAST; n < room.most; n *= 2) s.push(n); s.push(room.most); return s; };
function showContext() {
  const size = choosing || room.size;
  const part = room.size ? Math.min(1, room.used / room.size) : 0;
  $("context-open").textContent = room.size ? `Context ${short(room.used)} of ${short(room.size)} · ${Math.round(100 * part)}%` : "Context";
  $("context-open").style.setProperty("--full", `${(100 * part).toFixed(1)}%`);
  $("context-open").classList.toggle("tight", part > 0.85);
  if (!room.most) return;
  const s = sizes(), at = s.findIndex(n => n >= size), slider = $("context-size");
  slider.max = s.length - 1; slider.value = at < 0 ? s.length - 1 : at; slider.setAttribute("aria-valuetext", `${size.toLocaleString()} tokens`);
  if (document.activeElement !== $("context-exact")) $("context-exact").value = size;
  $("context-exact").max = room.most;
  const sums = size === room.size ? room.at : Math.round(room.at * size / room.size), gb = size * 13312 / 1e9;
  $("context-tip").textContent = `Fred sums up the older part of a chat at about ${short(sums)} tokens, roughly ${Math.max(1, Math.round(sums / 500)).toLocaleString()} pages of text. A chat that long takes about ${gb < 1 ? `${Math.round(gb * 1000)} MB` : `${gb.toFixed(1)} GB`} of disk space, and the longer a chat gets, the slower he writes. The most here is ${room.most.toLocaleString()} tokens.`
    + (room.used > sums ? " This chat is already longer, so he will sum it up when you send your next message." : "");
}
async function setContext(n) {
  if (!room.most || !n) return showContext();
  n = Math.min(room.most, Math.max(LEAST, Math.round(n)));
  try { await post("/api/settings", { context: n >= room.most ? 0 : n }); } catch (e) { problem(e.message); }
  choosing = 0; await status(); showContext();
}
$("context-size").oninput = () => { choosing = sizes()[+$("context-size").value]; showContext(); };
$("context-size").onchange = () => setContext(sizes()[+$("context-size").value]);
$("context-exact").onchange = () => setContext(+$("context-exact").value);
$("context-exact").onblur = showContext;
$("context-exact").onkeydown = e => { if (e.key === "Enter") { e.preventDefault(); setContext(+$("context-exact").value); $("context-exact").blur(); } };
$("context-open").onclick = () => openSettings("set-context"); /* the size is only changed in Settings */

/* ---- where files are: every chat has its own, and only Code mode has projects ---- */
let home = "", files = []; /* the project the open chat works on, once it has one, and the files of the project that is chosen */
const coding = () => document.body.classList.contains("coding");
function setMode(m) {
  for (const r of document.getElementsByName("mode")) r.checked = r.value === m;
  document.body.classList.toggle("coding", m === "code");
  loadFiles();
}
/* A chat to put files into before anything is said in it. Its first message gives it a better name. */
const makeChat = async title => (await (await post("/api/chats", { title, mode: coding() ? "code" : "chat", project: $("project").value })).json()).id;
/* Puts something into a chat under its own name, or one beside it if that is taken. Once is enough, also when sending failed. */
async function putInto(id, f) {
  if (f.home !== id) { f.path = (await (await api("/api/file?" + q({ chat: id, path: f.path, new: 1 }), { method: "PUT", body: f.blob })).json()).path; f.home = id; }
  return f.path;
}
const fileName = (name, other) => (name || other).replace(/[^\p{L}\p{N}._-]+/gu, "-").replace(/^[-.]+/, "").slice(-60) || other;
const copyLink = (path, place, text = "Save a copy") => { const a = el("a", "button", text); a.href = "/api/file?" + q({ ...place, path, save: 1 }); a.download = path.split("/").pop(); return a; };

/* ---- conversation ---- */
function add(node) { hello.hidden = true; const low = log.scrollHeight - log.scrollTop - log.clientHeight < 90; log.append(node); if (low) log.scrollTop = log.scrollHeight; return node; }
function follow(fn) { const low = log.scrollHeight - log.scrollTop - log.clientHeight < 90; fn(); if (low) log.scrollTop = log.scrollHeight; }
const problem = t => add(el("div", "bad-note", t));
const parse = s => { try { return JSON.parse(s) || {}; } catch { return {}; } };
/* chats/ID/list.txt belongs to another chat, and people know that by its title */
function whose(path) {
  const m = /^chats\/([0-9a-f]{1,16})\/(?:sent\/)?(.+)/.exec(path || ""), c = m && chats.find(c => c.id === m[1]);
  return m ? `${m[2]} from ${c ? `“${c.title}”` : "another chat"}` : path;
}
function toolTitle(name, a) {
  const other = chats.find(c => c.id === a.id), file = whose(a.path) || "a file";
  return { list_files: `Looked ${/^[.\/]*$/.test(a.folder || "") ? coding() ? "at the files of the project" : "at the files in this chat" : `in ${a.folder}`}`, search_files: `Searched for “${a.query}”`, read_file: `Read ${file}${a.start > 1 ? ` from line ${a.start}` : ""}`,
    write_file: `${a.append ? "Add to" : "Write"} ${file}`, edit_file: `Edit ${file}`, run_command: `Run ${a.command || "a command"}`, web_search: `Searched the web for “${a.query}”`, read_page: `Read ${a.url}`,
    github_issues: a.number ? `Read issue ${a.number} on GitHub` : "Looked at the issues on GitHub", save_to_github: `Save to GitHub: ${a.message}`,
    list_chats: a.query ? `Looked for other chats about “${a.query}”` : "Looked at your other chats", read_chat: other ? `Read the chat “${other.title}”` : "Read another chat",
    show_picture: a.about ? `Showed a picture: ${a.about}` : `Showed ${a.path ? file : "a picture"}`,
    show_visual: !a.title && !a.ready && !a.html && !a.old_text ? "Wanted to show something" : a.ready && !a.html ? `Opened a visual${a.title ? `: ${a.title}` : ""}` : (a.old_text && !a.html ? "Changed it" : "Made something to try") + (a.title ? `: ${a.title}` : "") }[name] || name;
}
function toolBox(name, args) { const d = el("details"), s = el("summary", "", toolTitle(name, parse(args))); d.dataset.tool = name; if (name === "show_picture") d.dataset.args = args; d.append(s); return add(d); }
function toolResult(d, r) { d.append(el("pre", "", r)); if (/^(Error|The user refused|Exit code [1-9]|Stopped|Not run)/.test(r)) d.firstChild.textContent += ` — ${r.split("\n")[0].slice(0, 120)}`; }

function lines(pre, text, cls, mark) { for (const l of text.replace(/\n$/, "").split("\n")) pre.append(el("span", cls, `${mark} ${l}\n`)); }
function showDiff(pre, text) { pre.replaceChildren(); for (const l of text.replace(/\n$/, "").split("\n")) pre.append(el("span", /^\+(?!\+\+ )/.test(l) ? "add" : /^-(?!-- )/.test(l) ? "del" : "", l + "\n")); }
function askBox(a, focus) {
  const box = el("div", "ask"), pre = el("pre"), row = el("div", "row"), yes = el("button", "main", "Allow"), no = el("button", "", "Refuse"), g = a.args || {};
  const title = a.tool === "save_to_github" ? `Fred wants to send this to ${g.repo} on GitHub` : a.tool === "read_page" ? "Fred wants to open this address. It was not in a search result or your messages" : a.tool === "run_command" ? "Fred wants to run this command" : g.of && (a.tool === "edit_file" || g.append) ? `Fred wants to put a copy of ${whose(g.of)} into the project, as ${g.path}, with this change` : a.tool === "edit_file" ? `Fred wants to edit ${g.path}` : `Fred wants to ${g.append ? "add this to the end of" : a.before == null ? "create" : "replace"} ${g.path}`;
  if (a.tool === "run_command") pre.textContent = g.command;
  else if (a.tool === "read_page") pre.textContent = g.url;
  else if (a.tool === "save_to_github") showDiff(pre, a.before);
  else if (a.tool === "edit_file") { lines(pre, g.old_text || "", "del", "-"); lines(pre, g.new_text || "", "add", "+"); }
  else { if (a.before != null) lines(pre, a.before, "del", "-"); lines(pre, g.content || "", "add", "+"); }
  const answer = async allow => { yes.disabled = no.disabled = true; try { await post("/api/approve", { id: a.id, allow }); box.remove(); } catch (e) { row.replaceChildren(e.message); } };
  yes.type = no.type = "button"; yes.onclick = () => answer(true); no.onclick = () => answer(false);
  row.append(yes, no); box.append(el("h3", "", title), pre, row);
  add(box); box.scrollIntoView({ block: "nearest" }); if (focus && !$("text").value) no.focus({ preventScroll: true });
  return box;
}

/* ---- pictures: sized and turned upright here (small ones are enlarged, because the model
   misreads small print), kept in the chat's pictures folder ---- */
let pictures = [], vision = false;
const MAX_PICTURES = 4;
function showPictures() {
  const list = $("pictures"); list.replaceChildren(); list.hidden = $("picture-tip").hidden = !pictures.length;
  for (const p of pictures) {
    const li = el("li"), img = el("img"), x = el("button", "", "×");
    img.src = p.url; img.alt = p.name; x.type = "button"; x.ariaLabel = `Remove ${p.name}`;
    x.onclick = () => { URL.revokeObjectURL(p.url); pictures = pictures.filter(o => o !== p); showPictures(); $("text").focus(); };
    li.append(img, x); list.append(li);
  }
}
async function addPictures(list) {
  if (!vision) return problem("Fred is not set up to see pictures. The README says how to add vision.");
  for (const f of list) {
    if (pictures.length >= MAX_PICTURES) { problem(`Fred can look at ${MAX_PICTURES} pictures at a time.`); break; }
    try {
      const b = await createImageBitmap(f), side = Math.max(b.width, b.height), k = Math.min(2048 / side, Math.max(1, Math.min(2, Math.sqrt(589824 / (b.width * b.height))))), c = el("canvas"), g = c.getContext("2d");
      c.width = Math.max(1, Math.round(b.width * k)); c.height = Math.max(1, Math.round(b.height * k));
      const type = f.type === "image/jpeg" ? "image/jpeg" : "image/png";
      g.imageSmoothingQuality = "high"; g.fillStyle = "#fff"; g.fillRect(0, 0, c.width, c.height); g.drawImage(b, 0, 0, c.width, c.height);
      const blob = await new Promise(r => c.toBlob(r, type, 0.92)), base = fileName((f.name || "").replace(/\.[^.]*$/, ""), "picture");
      pictures.push({ blob, url: URL.createObjectURL(blob), name: f.name || "picture", path: `pictures/${base}.${type === "image/jpeg" ? "jpg" : "png"}` });
    } catch { problem(`${f.name || "That picture"} could not be opened. Try a PNG or JPEG.`); }
  }
  showPictures();
}
/* ---- files put on the message: a PDF, a document, anything he can read. They are kept with
   the chat, and he is told to read them whether or not the message names one ---- */
let attached = [];
const MAX_ATTACHED = 5, BIGGEST = 48 << 20;
function showAttached() {
  const list = $("attached"); list.replaceChildren(); list.hidden = !attached.length;
  for (const a of attached) {
    const li = el("li"), x = el("button", "", "\u00d7");
    x.type = "button"; x.ariaLabel = `Remove ${a.name}`;
    x.onclick = () => { attached = attached.filter(o => o !== a); showAttached(); $("text").focus(); };
    li.append(el("span", "", a.name), x); list.append(li);
  }
}
/* One button for both: what the browser can draw goes along as a picture, the rest as files. */
const drawn = f => f.type.startsWith("image/") && !f.type.includes("svg");
async function addToMessage(list) {
  addAttached(list.filter(f => !drawn(f)));
  if (list.some(drawn)) await addPictures(list.filter(drawn));
  $("text").focus();
}
function addAttached(list) {
  for (const f of list) {
    if (attached.length >= MAX_ATTACHED) { problem(`Fred can take ${MAX_ATTACHED} files on one message. Add the rest on the left.`); break; }
    if (f.size > BIGGEST) { problem(`${f.name} is too big to put on a message. Add it on the left instead.`); continue; }
    attached.push({ blob: f, name: f.name || "file", path: `sent/${fileName(f.name, "file")}` });
  }
  showAttached();
}
/* mine: one the user put on their own message, which sits with it on the right. Without it, one Fred
 * showed, which belongs with his answer on the left and is smaller. from: the web address he had it from. */
function shot(path, id, mine = false, from = "") {
  const img = el("img", mine ? "shot mine" : "shot"); img.alt = path;
  img.onload = () => URL.revokeObjectURL(img.src);
  img.onerror = () => { URL.revokeObjectURL(img.src); img.replaceWith(el("p", "note", `${path} is there, but the browser cannot read it as a picture.`)); };
  /* Ask again once, since a picture asked for while Fred is busy can be left waiting, and then
     say what really happened: that its file is gone is only one of the things that can. */
  const show = b => follow(() => { img.src = URL.createObjectURL(b); });
  const get = () => api("/api/file?" + q({ chat: id, path })).then(r => r.blob());
  get().then(show, async first => {
    try { show(await get()); } catch (e) {
      const gone = /no such|not allowed/i.test(e.message || first.message || ""), p = el("p", "note gone", gone ? `The file ${path} is gone. ` : `${path} cannot be shown: ${e.message}`);
      if (gone && /^https?:/.test(from)) {
        const b = el("button", "link", `Get it again from ${new URL(from).host}`);
        b.type = "button";
        b.onclick = async () => { b.disabled = true; try { await post("/api/again", { chat: id, path }); p.replaceWith(shot(path, id, mine, from)); loadFiles(); } catch (x) { p.textContent = `The file ${path} is gone, and it could not be fetched again: ${x.message}`; } };
        p.append(b);
      }
      img.replaceWith(p);
    }
  });
  return img;
}
/* A working thing he made. It runs walled off: its own empty origin, no way into this page and
 * no way onto the network, so the worst it can do is misbehave in its own box. Drag the bottom
 * edge to make it bigger. */
function visual(path, title, id) {
  const fig = el("figure", "visual"), cap = el("figcaption", "", title || "A thing to try"), box = el("div", "visual-box");
  const frame = document.createElement("iframe");
  fig.dataset.path = path;
  frame.sandbox = "allow-scripts";
  frame.title = title || "A thing to try";
  frame.loading = "lazy";
  /* src, not srcdoc: a srcdoc frame is given this page's own rules, which forbid the inline
   * script every one of these is made of. Loaded as a page of its own it brings its own. */
  frame.src = "/api/visual?" + q({ chat: id, path, look: isDark() ? "dark" : "light" });
  frame.onload = () => { sizeFrames(frame); setTimeout(() => { frame.dataset.look ??= "light"; }, 2000); }; /* it is hidden until it says what it looks like */
  box.append(frame); fig.append(cap, box);
  box.addEventListener("pointerdown", () => { box.dataset.own = "1"; }, { once: true });
  return fig;
}
/* It cannot be looked into from here: it is walled off on purpose. So it says how tall it is,
 * and is believed only until the user drags the box, after which the size is theirs. It also says
 * whether it is drawn for a light page or a dark one. When that is not the theme, now or after the
 * user changes it, style.css turns it over as it stands: loading it again would lose what was set. */
addEventListener("message", e => {
  const frame = e.data?.fred === "height" && [...document.querySelectorAll(".visual iframe")].find(f => f.contentWindow === e.source);
  if (!frame) return;
  if (e.data.look) frame.dataset.look = e.data.look === "dark" ? "dark" : "light";
  if (!frame.parentNode.dataset.own) frame.parentNode.style.height = Math.min(Math.max(+e.data.px + 4, 80), 900) + "px";
  const fig = frame.closest(".visual");
  if (!e.data.fault || fig.querySelector(".fault")) return;
  const p = el("p", "note fault", `There is a mistake in this one, so it may not work: ${String(e.data.fault).slice(0, 200)} `), fix = el("button", "link", "Ask Fred to fix it");
  fix.type = "button";
  fix.onclick = async () => { const wrong = await whatIsWrong(e.data, frame.src); if (!busy && !run) send(`“${frame.title}” does not work. The browser says: ${wrong} Find the mistake and make it again.`); };
  p.append(fix); fig.append(p);
});
/* Something a visual has made, such as a board for KiCad. Its box may not save anything itself. Only right after a
 * click, so that no page can fill a disk on its own, and only kinds of files that nothing runs. */
addEventListener("message", e => {
  const d = e.data, frame = d?.fred === "file" && [...document.querySelectorAll(".visual iframe")].find(f => f.contentWindow === e.source);
  if (!frame || navigator.userActivation?.isActive === false) return;
  const a = el("a"), name = String(d.name).replace(/[^\p{L}\p{N}._ -]+/gu, "-").slice(-80);
  a.download = /\.(kicad_pcb|csv|txt|svg|json)$/.test(name) ? name : `${name}.txt`;
  a.href = URL.createObjectURL(new Blob([String(d.text)], { type: "text/plain" }));
  a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 10000);
});
/* With the line it is in, which he can find again. A page cannot read its own text, but this one can. */
async function whatIsWrong({ fault, line, at }, src) {
  const his = s => s.replace(/fred\.on\(\),?/g, ""), lines = his(line || at ? await api(src).then(r => r.text()).catch(() => "") : "").split("\n"), none = /\bfred\.(\w+) is not a function/.exec(fault);
  at = his(at || lines[line - 1] || "").trim();
  const name = /(?:declaration|access|Identifier) '([\w$]+)'/.exec(fault)?.[1] ?? /redeclaration of .*?([\w$]+)$/.exec(fault)?.[1]; /* made twice, or used before it is made: he sees one line, and needs the other */
  const word = name && `(?<![\\w$.])${name.replaceAll("$", "\\$")}(?![\\w$])`, makes = name ? lines.filter(l => RegExp(`\\b(const|let|var|function|class)\\b[^=(]*${word}`).test(l)).map(l => l.trim().slice(0, 120)) : [];
  return `${String(fault).slice(0, 400)}${at ? ` In this line: ${at.slice(0, 200)}` : ""}`.replace(/[^.]$/, "$&.")
    + (/before init/.test(fault) && RegExp(`${word}\\s*=(?![=>])[^;]*${word}`).test(at) ? ` This line makes a new ${name} and uses it at the same time. If the old one is meant, give the new one another name.` : makes.length && /before init/.test(fault) ? ` ${name} is only made further down, in the line: ${makes.at(-1)}` : makes.length > 1 ? ` ${name} is made more than once, in these lines: ${makes.slice(0, 3).join(" and ")} Only one of them can stay.${makes[0] === makes[1] ? " They read the same, so give one in old_text together with the line after it." : ""}` : "")
    + (none ? ` There is no fred.${none[1]}, only slider, choice, button, number, graph, drawing and fit. What depends on a slider is worked out again by itself.` : "");
}
/* A page he made is tried before it is shown, out of sight, and what is wrong goes back to him. */
async function tryPage({ id, path }, own) {
  const frame = el("iframe", "trying");
  frame.sandbox = "allow-scripts"; frame.ariaHidden = "true"; frame.tabIndex = -1;
  const said = new Promise(tell => {
    const hear = e => { if (e.source === frame.contentWindow && e.data?.fred === "tried") end(e.data); };
    const end = d => { removeEventListener("message", hear); tell(d); };
    addEventListener("message", hear); setTimeout(end, 10000, {});
  });
  frame.src = "/api/visual?" + q({ chat: own, path, look: isDark() ? "dark" : "light", try: 1 });
  document.body.append(frame);
  const d = await said;
  const wrong = d.fault ? await whatIsWrong(d, frame.src) + (d.empty ? " There is nothing to see." : "") : ""; /* agent.c knows it by these words */
  frame.remove();
  post("/api/tried", { id, wrong, says: String(d.says || "").slice(0, 3000) }).catch(() => { });
}
/* A file he was asked for. It is in the chat: to look at here, or to save somewhere else. One card for each
 * file in an answer, however often he changed it. */
function made(path, id) {
  const box = el("div", "made"), open = el("button", "", "Open"), asked = [...log.querySelectorAll(".msg.user")].pop();
  for (const c of log.querySelectorAll(".made")) if (c.dataset.path === path && (!asked || asked.compareDocumentPosition(c) & Node.DOCUMENT_POSITION_FOLLOWING)) c.remove();
  box.dataset.path = path; open.type = "button"; open.onclick = () => view(path, false, { chat: id });
  box.append(el("span", "", path), open, copyLink(path, { chat: id }));
  add(box);
}
function userMsg(m, id) { for (const p of m.images || []) if (!m.sources?.includes(p)) add(shot(p, id, true)); add(el("div", "msg user", m.display ?? m.content)); if (m.sources?.length) add(el("p", "note", "From your files: " + m.sources.join(", "))); }
function clearLog() { for (const n of [...log.children]) if (n !== hello) n.remove(); hello.hidden = false; room.used = 0; showContext(); }
function compacted(text) { const d = el("details"); d.append(el("summary", "", "Fred summed up everything above to make room"), el("pre", "", text)); return d; }
function cutNote() { return el("p", "note", "Fred began to write the same lines over and over, so the rest was left out."); }
function fullNote() { return el("p", "note", "This is as long as one answer can get. Say “go on” and Fred continues."); }
function thoughts(text) { const d = el("details"); d.append(el("summary", "", "Fred's reasoning"), el("pre", "", text)); return d; }

/* Once an answer is finished, everything on the way to it goes into one line that opens again on a
 * click: the reads, the searches, the reasoning and the remarks in between. What came out of the work
 * stays where it is — the answer, the pictures, the things to try, a question waiting to be answered,
 * and anything that went wrong. A thing to try is never moved: moving a frame loads its page again,
 * and whatever the user had set in it would be lost. */
const A_STEP = "details:not(.steps), .msg:not(.user)";
function foldSteps() {
  const all = [...log.children], starts = all.flatMap((n, i) => n.matches(".msg.user") ? i : []);
  starts.forEach((begin, k) => {
    const stop = k + 1 < starts.length ? starts[k + 1] : all.length;
    let answer = -1;
    for (let i = begin + 1; i < stop; i++) if (all[i].matches(".msg:not(.user)")) answer = i;
    if (answer < 0) return; /* he is still working, or was stopped before he said anything */
    const steps = all.slice(begin + 1, answer).filter(n => n.matches(A_STEP) || (n.matches("p.note:not(.gone)") && !n.querySelector("button")));
    if (steps.length < 2) return; /* one line folds into one line */
    const d = el("details", "steps"), s = el("summary", "", `How he got there · ${steps.length} steps`);
    steps[0].before(d);
    d.append(s, ...steps); /* moving them in keeps the order they were in */
  });
}
/* ---- tasks go on in the background; the page shows the one in the open chat ---- */
let run = "", look = 0, writing = null; /* the task shown, a number that changes when something else is shown, and the one that Fred is working in */
const drafts = new Map(), unread = new Set();
function leave() { /* before another chat is shown */
  drafts.set(chat, { text: $("text").value, pictures, attached }); Arch.close(); closePage(); document.body.classList.remove("by-expert");
  look++; run = ""; speaker.stop(); clearLog(); showButtons();
}
function arrive(id) {
  chat = id; home = ""; unread.delete(id);
  const d = drafts.get(id); drafts.delete(id); $("text").value = d?.text || ""; pictures = d?.pictures || []; attached = d?.attached || []; showPictures(); showAttached();
  document.body.classList.remove("side"); $("menu").setAttribute("aria-expanded", false);
}
function showButtons() { const b = !!run || busy; $("send").hidden = b; $("stop").hidden = !b; $("stop").disabled = !run; }

async function openChat(id, again = 0) {
  const mine = look + 1;
  leave(); arrive(id);
  try {
    const c = await (await api("/api/chat?" + q({ id }))).json(), calls = {};
    if (mine !== look) return;
    home = c.project || "";
    if ([...$("project").options].some(o => o.value === home)) $("project").value = home;
    setMode(c.mode === "code" ? "code" : "chat"); /* the way it was left */
    if (c.source) add(el("p", "note", `Imported from ${c.source.replace(/^A/, "a")}.${c.used > 6000 && !c.messages.some(m => m.tokens) ? ` It has about ${short(c.used)} tokens. Fred reads them when you send your next message, which can take a while the first time.` : ""}`));
    room.used = c.used || 0; showContext();
    if (c.expert) { document.body.classList.add("by-expert"); add(Arch.chatNote(c.expert)); }
    const last = c.messages[c.messages.length - 1];
    for (const m of c.messages) {
      if (m.summary) add(compacted(m.summary));
      if (m.role === "user") userMsg(m, id);
      else if (m.role === "assistant") {
        if (m.thinking) add(thoughts(m.thinking));
        if (m.content) { markdown(add(el("div", "msg")), m.content); if (m.cut) add(cutNote()); else if (m.full && !m.tool_calls) add(fullNote()); }
        for (const t of m.tool_calls || []) calls[t.id] = toolBox(t.function.name, t.function.arguments);
        for (const path of m.made || []) made(path, id); /* it stood in his answer */
        if (m.check) add(m === last && !c.run && m.check.result !== "pass" ? Arch.verdictBox(m.check, c.expert, id) : Arch.verdictNote(m.check));
      } else if (calls[m.tool_call_id]) {
        const d = calls[m.tool_call_id];
        if (m.args) d.firstChild.textContent = toolTitle(d.dataset.tool, parse(m.args));
        toolResult(d, m.content);
        if (m.shown) for (const path of m.images || []) add(shot(path, id, false, parse(m.args || d.dataset.args).path)); /* a picture he showed is part of the chat */
        (m.visuals || []).forEach((path, i) => add(visual(path, m.titles?.[i], id)));
        for (const path of m.made || []) made(path, id);
      }
    }
    foldSteps(); /* everything but the last answer is finished, so it is folded away at once */
    log.scrollTop = log.scrollHeight;
    showChats();
    if (!c.run) return;
    run = c.run; showButtons();
    let r;
    try { r = await api("/api/run?" + q({ id: run })); } catch (e) { if (mine === look && again < 3) return openChat(id, again + 1); throw e; } /* it ended just now */
    await watch(r, mine, false);
  } catch (e) { if (mine === look) problem(e.message); }
}

/* Shows a task from its events until it ends or something else is shown. */
async function watch(response, mine, sent) {
  const wait = add(el("p", "note", "Reading…")), began = Date.now();
  let saying = "Reading…"; /* what it is doing now; the clock is added to it */
  const clock = ms => { const s = ms / 1000; return s < 10 ? `${s.toFixed(1)}s` : s < 60 ? `${Math.round(s)}s` : `${Math.floor(s / 60)}m ${String(Math.round(s) % 60).padStart(2, "0")}s`; };
  const tick = () => { if (!wait.hidden) wait.textContent = `${saying} · ${clock(Date.now() - began)}`; };
  const ticking = setInterval(tick, 1000);
  let speak = sent && $("speak").checked, live = sent, body = null, src = "", think = null, tool = null, ask = null, frame = 0, speed = null, full = null, stage = "Reading", ended = false, spent = null, expert = "", thought = "";
  /* Ten times a second and not for every word. All cores work for Fred, and each time the page is drawn they wait for it: that made him an eighth slower. */
  const paint = () => { frame = 0; if (thought) { const s = thought; thought = ""; follow(() => think.lastChild.append(s)); } if (body) follow(() => markdown(body, src)); };
  const closeText = () => { clearTimeout(frame); paint(); body = null; src = ""; think = null; };
  const instead = text => { if (!body) return; src = text; if (!text) body.remove(); closeText(); };
  writing = mine; sizeFrames();
  const show = text => { saying = text; wait.hidden = false; log.append(wait); tick(); };
  const on = {
    chat(d) { const fresh = !chat; chat = d.id; run = d.run; expert = d.expert; if (coding()) home ||= $("project").value; showButtons(); if (fresh) loadChats(); },
    user(d) { if (sent) return; for (const p of d.pictures) wait.before(shot(p, chat, true)); wait.before(el("div", "msg user", d.text)); log.scrollTop = log.scrollHeight; },
    live() { live = true; if ($("speak").checked) { speaker.start(); speak = true; } },
    queued(d) { show(`Waiting for Fred to finish a step in “${d.title}”…`); loadChats(); },
    go() { show("Reading…"); loadChats(); },
    sources(d) { wait.before(el("p", "note", "From your files: " + d.files.join(", "))); },
    reading(d) { if (d.total) show(`${d.picture ? "Looking at the picture" : stage} ${Math.round(100 * d.processed / d.total)}%`); },
    compacting() { closeText(); stage = "Making room: rereading the chat"; show("Making room: summing up the earlier part of this chat…"); },
    summary() { show("Making room: writing the summary…"); },
    compacted(d) { stage = "Reading"; wait.before(compacted(d.summary)); show("Reading…"); },
    context(d) { full = d; room.used = d.used; showContext(); },
    thinking(d) { wait.hidden = true; if (!think) think = add(thoughts("")); thought += d.text; frame ||= setTimeout(paint, 100); },
    text(d) { wait.hidden = true; if (!body) { body = add(el("div", "msg")); src = ""; } src += d.text; if (speak) speaker.feed(d.text); frame ||= setTimeout(paint, 100); },
    full() { closeText(); add(fullNote()); },
    made(d) { closeText(); for (const path of d.made) made(path, chat); if (live) loadFiles(); },
    said(d) { if (speak) { speaker.start(); speaker.feed(d.text); } instead(d.text); }, /* not all of it was meant to be read, or he begins again */
    cut(d) { instead(d.text); add(cutNote()); },
    tool(d) { closeText(); if (speak) speaker.feed("\n", true); wait.hidden = true; tool = toolBox(d.name, d.arguments); },
    approve(d) { ask?.remove(); ask = askBox(d, live); loadChats(); },
    answered() { ask?.remove(); ask = null; loadChats(); },
    try(d) { show("Trying it out…"); if (live) tryPage(d, chat); },
    result(d) {
      toolResult(tool, d.result);
      for (const path of d.pictures || []) add(shot(path, chat, false, parse(d.arguments).path)); /* show_picture: in the chat, not as an address */
      if (d.instead) log.querySelector(`.visual[data-path="${CSS.escape(d.instead)}"]`)?.remove(); /* he put a number right */
      (d.visuals || []).forEach((path, i) => add(visual(path, d.titles?.[i], chat))); /* show_visual: something to take hold of */
      for (const path of d.made || []) made(path, chat);
      show("Reading…");
      if (live && /^(write_file|edit_file|run_command|save_to_github|show_picture|show_visual)$/.test(d.name)) loadFiles();
    },
    writing() { closeText(); show("Writing…"); },
    checking(d) { if (!d.by) return; closeText(); stage = "Checking the result:"; show("Checking the result…"); },
    check(d) { wait.hidden = true; add(d.result === "pass" ? Arch.verdictNote(d) : Arch.verdictBox(d, expert, chat)); if (live) loadFiles(); },
    next(d) { if (d.error) problem(d.error); else Arch.nextNote(d); },
    speed(d) { if (d.predicted_per_second) speed = d.predicted_per_second; },
    error(d) { closeText(); problem(d.text); },
    done(d) { ended = true; spent = d; },
  };
  const rd = response.body.pipeThrough(new TextDecoderStream()).getReader();
  try {
    for (let buf = ""; ;) {
      const { value, done } = await rd.read();
      if (mine !== look) { rd.cancel().catch(() => { }); break; }
      if (done) break;
      buf += value;
      let n, at = 0;
      while ((n = buf.indexOf("\n\n", at)) >= 0) { const e = parse(buf.slice(at + 6, n)); at = n + 2; on[e.type]?.(e.data); }
      buf = buf.slice(at);
    }
  } catch { } finally { if (mine !== look) clearTimeout(frame); }
  clearInterval(ticking);
  if (writing === mine) { writing = null; sizeFrames(); }
  if (mine !== look) return;
  closeText(); ask?.remove(); wait.remove(); run = "";
  if (!ended) problem("The connection to Fred was lost.");
  if (speak) speaker.feed("", true);
  const facts = [], ms = spent?.ms || Date.now() - began;
  facts.push(clock(ms));
  if (speed) facts.push(`${speed.toFixed(1)} tokens per second`);
  if (full && document.body.classList.contains("coding")) facts.push(`${Math.round(full.used).toLocaleString()} of ${full.of.toLocaleString()} tokens of context used (${Math.round(100 * full.used / full.of)}%)`);
  const p = el("p", "note", facts.join(" · "));
  if (spent?.steps) { /* where the time went, for anyone who wonders */
    const other = Math.max(0, ms - spent.read_ms - spent.write_ms), part = [];
    if (spent.read) part.push(`read ${Math.round(spent.read).toLocaleString()} tokens in ${clock(spent.read_ms)} (${(spent.read / (spent.read_ms / 1000 || 1)).toFixed(0)} a second)`);
    if (spent.wrote) part.push(`wrote ${Math.round(spent.wrote).toLocaleString()} in ${clock(spent.write_ms)} (${(spent.wrote / (spent.write_ms / 1000 || 1)).toFixed(1)} a second)`);
    if (other > 1500) part.push(`${clock(other)} on tools and files`);
    if (spent.steps > 1) part.push(`${spent.steps} turns with the model`);
    p.title = part.join(", ");
  }
  follow(() => foldSteps()); /* he is through: the way he got there folds into one line */
  add(p);
}

async function send(text, more = {}) {
  const sent = pictures, put = attached, project = $("project").value, mode = coding() ? "code" : "chat", mine = look;
  let to = chat;
  pictures = []; attached = []; showPictures(); showAttached(); $("voice-tip").hidden = true;
  if ($("speak").checked) speaker.start(); else speaker.stop();
  busy = true; showButtons();
  for (const b of log.querySelectorAll(".verdict")) b.settle(); /* work goes on, so the last check is over */
  for (const p of sent) { const i = add(el("img", "shot")); i.alt = p.name; i.src = p.url; }
  add(el("div", "msg user", text)); log.scrollTop = log.scrollHeight;
  try {
    if (!to && (sent.length || put.length)) { to = await makeChat(text); if (mine === look) chat = to; }
    for (const f of [...sent, ...put]) await putInto(to, f);
    if (mine === look && (sent.length || put.length)) loadFiles();
    const r = await post("/api/send", { chat: to, pictures: sent.map(p => p.path), files: put.map(a => a.path), project, mode, text, think: $("think").value, auto_edit: $("auto-edit").checked, online: $("online").checked, ...more });
    busy = false; loadChats();
    if (mine === look) await watch(r, mine, true); else r.body.cancel().catch(() => { });
  } catch (e) {
    busy = false;
    if (mine === look) { problem(e.message); if (!$("text").value) $("text").value = text; if (!pictures.length) { pictures = sent; showPictures(); } if (!attached.length) { attached = put; showAttached(); } }
    else { drafts.set(to, { text, pictures: sent, attached: put }); problem(`Your message “${text.slice(0, 60)}” was not sent: ${e.message}`); }
  }
  showButtons(); loadChats(); if (mine === look) $("text").focus();
}

/* ---- side panel ---- */
function row(list, label, open, remove, what) {
  const li = el("li"), a = el("button", "", label), x = el("button", "x", "×");
  a.title = label; a.onclick = open; x.setAttribute("aria-label", `Delete ${label}`);
  x.onclick = async () => { try { if (confirm(`Delete ${await what()}? This cannot be undone.`)) await remove(); } catch (e) { problem(e.message); } };
  li.append(a, x); list.append(li); return a;
}
async function loadProjects(pick) {
  const p = await (await api("/api/projects")).json(), s = $("project"), want = pick || s.value || store.get("project", "Home");
  s.replaceChildren(...p.map(n => new Option(n, n)));
  s.value = p.includes(want) ? want : p[0] || "";
  store.set("project", s.value);
  await loadFiles();
}
/* Deleting a project. What goes with it is said first, and whether some of it is nowhere else. */
const many = (n, what) => `${n} ${what}${n === 1 ? "" : "s"}`;
$("delete-project").onclick = async () => {
  const project = $("project").value, its = place => api(place + "?" + q({ project })).then(r => r.json());
  if (!project) return;
  try {
    const [list, g] = await Promise.all([its("/api/files"), its("/api/git"), loadChats()]), n = chats.filter(c => c.project === project).length, lost = [];
    const what = [list.length && many(list.length, "file"), n && many(n, "chat")].filter(Boolean);
    $("remover-title").textContent = `Delete “${project}”?`; $("remover").dataset.project = project;
    $("remover-what").textContent = what.length ? `${what.length > 1 || (list.length || n) > 1 ? "These go" : "This goes"} with it: ${what.join(" and ")}. This cannot be undone.` : "There is nothing in it.";
    if (g.repo && g.files.length) lost.push(`${many(g.files.length, "changed file")} ${g.files.length === 1 ? "is" : "are"} not on GitHub yet, and would be lost.`); else if (g.repo && g.ahead) lost.push("Some changes are not on GitHub yet, and would be lost.");
    $("remover-hub").textContent = g.repo ? [...lost, `What is in ${g.repo} on GitHub stays there.`].join(" ") : g.branch ? "It also has a history of changes (git), which is only here." : "";
    $("remover-chats").hidden = !n; $("remover-keep").checked = false; $("remover-note").textContent = "";
    $("remover-chats").querySelector("span").textContent = `Keep the ${n === 1 ? "chat. It goes" : `${n} chats. They go`} on in Chat mode, without the files of the project.`;
    $("remover").showModal();
  } catch (e) { problem(e.message); }
};
$("remover-form").onsubmit = async e => {
  e.preventDefault();
  const project = $("remover").dataset.project, keep = $("remover-keep").checked, go = $("remover-form").querySelector("button.main"), its = chats.filter(c => c.project === project).map(c => c.id), mine = its.includes(chat);
  go.disabled = true; $("remover-note").textContent = "Deleting…";
  try {
    const { left } = await (await api("/api/project?" + q({ project, chats: keep ? "" : 1 }), { method: "DELETE" })).json();
    if (!keep) for (const id of its) { drafts.delete(id); unread.delete(id); }
    $("remover").close();
    if (home === project) home = "";
    if (Arch.on) Arch.other(); else if (mine && !keep) { chat = ""; newChat(); }
    await loadProjects(); await loadChats();
    if (mine && keep && !Arch.on) openChat(chat); /* as an ordinary one */
    if (left) problem(`Some files of “${project}” could not be deleted. They are in ${left}.`);
  } catch (x) { $("remover-note").textContent = x.message; }
  go.disabled = false;
};
/* Files as they lie in their folders. Only what is open is built, as a project can have thousands. */
const unfolded = new Map(); /* folders the user opened or closed */
const byName = (a, b) => a.name.localeCompare(b.name, undefined, { numeric: true });
function folders(list, all, place) {
  const empty = name => ({ name, dirs: new Map(), files: [], count: 0 }), root = empty("");
  for (const f of all) {
    const parts = f.path.split("/"), name = parts.pop();
    let d = root;
    for (const p of parts) { if (!d.dirs.has(p)) d.dirs.set(p, empty(p)); d = d.dirs.get(p); d.count++; }
    d.files.push({ name, path: f.path });
  }
  const build = (ul, d, at) => {
    for (const sub of [...d.dirs.values()].sort(byName)) {
      const li = el("li", "folder"), box = el("details"), s = el("summary", "", sub.name), inner = el("ul"), key = JSON.stringify(place) + at + sub.name;
      const show = () => { if (!inner.childElementCount) build(inner, sub, at + sub.name + "/"); };
      s.append(el("small", "", sub.count)); box.append(s, inner); li.append(box); ul.append(li);
      s.onclick = () => unfolded.set(key, !box.open);
      box.ontoggle = () => { if (box.open) show(); };
      if (unfolded.get(key) ?? all.length <= 30) { box.open = true; show(); }
    }
    for (const f of d.files.sort(byName).slice(0, 300)) {
      row(ul, f.name, () => view(f.path, false, place), async () => { await api("/api/file?" + q({ ...place, path: f.path }), { method: "DELETE" }); loadFiles(); }, () => `the file “${f.path}”`).title = f.path;
    }
    if (d.files.length > 300) ul.append(el("li", "none", `and ${d.files.length - 300} more`));
  };
  build(list, root, "");
}
let listing = 0;
async function loadFiles() {
  const mine = ++listing, code = coding(), project = $("project").value, own = Arch.on ? "" : chat, list = $("files");
  const get = place => api("/api/files?" + q(place)).then(r => r.json()).catch(() => []);
  const [theirs, ours] = await Promise.all([code ? get({ project }) : [], own ? get({ chat: own }) : []]);
  if (mine !== listing) return; /* something else is shown by now */
  const now = theirs.filter(f => !/(^|\/)_archive\//.test(f.path)), old = theirs.length - now.length, at = list.scrollTop; /* results of earlier runs are on the architecture page */
  files = theirs;
  $("files-title").textContent = code ? "Files in the project" : "Files in this chat";
  list.replaceChildren();
  folders(list, now, { project });
  if (old) list.append(el("li", "none", `and ${old} from earlier runs, in _archive`));
  if (code && ours.length) list.append(el("li", "part", "Files in this chat"));
  folders(list, ours, { chat: own });
  if (!list.childElementCount) list.append(el("li", "none", code ? "Drop files here to add them." : "What you add here, and what Fred makes or shows here, stays in this chat."));
  list.scrollTop = at;
  if (code) { loadGit(); await Arch.refresh(); }
}

/* ---- projects from GitHub ---- */
let git = {}, repos = null;
async function loadGit() {
  const project = $("project").value;
  let g = {};
  try { g = await (await api("/api/git?" + q({ project }))).json(); } catch { }
  if (project !== $("project").value) return;
  if (g.repo !== git.repo) $("git-note").textContent = "";
  git = g; $("git").hidden = !g.repo;
  if (!g.repo) return;
  const n = g.files.length;
  $("git").querySelector("span").textContent = [g.repo, `branch ${g.branch}`, n ? `${n} changed file${n === 1 ? "" : "s"}` : g.ahead ? "changes not on GitHub yet" : "no changes"].join(" · ");
  $("git-save").disabled = !n && !g.ahead && !!g.main;
}
async function working(ids, note, text, fn) {
  for (const id of ids) $(id).disabled = true;
  $(note).textContent = text;
  try { $(note).replaceChildren(...await fn()); } catch (e) { $(note).textContent = e.message; } finally { for (const id of ids) $(id).disabled = false; }
}
/* The server's words, with an address in them as a link. */
function linked(text) {
  const m = /^(.*?) ?([^:.]*): (https?:\S+)$/.exec(text);
  if (!m) return [text];
  const a = el("a", "", m[2]); a.href = m[3]; a.target = "_blank"; a.rel = "noreferrer";
  return [m[1] + " ", a];
}
$("git-update").onclick = () => working(["git-update", "git-save"], "git-note", "Asking GitHub…", async () => { const r = await (await post("/api/git/update", { project: $("project").value })).json(); setTimeout(loadFiles); return [r.text]; });
$("git-save").onclick = async () => {
  await loadGit();
  const project = $("project").value;
  $("saver-branch").value = git.branch; $("saver-note").textContent = ""; $("saver-diff").hidden = true;
  $("saver-message").required = git.files.length > 0;
  $("saver-tip").textContent = "Type a new name to put the changes on their own branch, which you can look over on GitHub before they join the others." + (git.files.some(f => f.secret) ? " Files that may hold a password are not ticked." : "");
  $("saver-files").replaceChildren(...git.files.map(f => {
    const li = el("li"), label = el("label"), box = el("input"), words = el("span"), see = el("button", "", "View");
    box.type = "checkbox"; box.value = f.path; box.checked = !f.secret && f.state !== "conflict"; box.disabled = f.state === "conflict";
    words.append(el("span", "name", f.path), el("small", "", { new: "New", deleted: "Deleted", changed: "Changed", conflict: "Conflict: put this right first" }[f.state]));
    see.type = "button"; see.setAttribute("aria-label", `View ${f.path}`);
    see.onclick = async () => { const d = $("saver-diff"); try { showDiff(d, await (await api("/api/git/diff?" + q({ project, path: f.path }))).text()); d.hidden = false; d.scrollIntoView({ block: "nearest" }); } catch (e) { $("saver-note").textContent = e.message; } };
    label.append(box, words); li.append(label, see); return li;
  }));
  $("saver").showModal(); $("saver-message").focus();
};
$("saver-form").onsubmit = async e => {
  e.preventDefault();
  const project = $("project").value, files = [...$("saver-files").querySelectorAll("input:checked")].map(i => i.value), go = $("saver-form").querySelector("button.main");
  if (git.files.length && !files.length && !git.ahead) { $("saver-note").textContent = "Tick at least one file."; return; }
  go.disabled = true; $("saver-note").textContent = "Sending to GitHub…";
  try {
    const r = await (await post("/api/git/save", { project, files, branch: $("saver-branch").value.trim(), message: $("saver-message").value.trim() || "Update" })).json();
    $("saver-message").value = ""; $("saver").close(); await loadGit(); $("git-note").replaceChildren(...linked(r.text));
  } catch (x) { $("saver-note").textContent = x.message; loadGit(); }
  go.disabled = false;
};
function showRepos() {
  const list = $("hub-list"), typed = $("hub-find").value.trim(), t = typed.toLowerCase(), m = (repos || []).filter(r => (r.repo + " " + r.about).toLowerCase().includes(t)).slice(0, 200);
  const named = /^(?:(?:https?:\/\/)?(?:www\.)?github\.com\/)?([\w-]+\/[\w.-]+?)(?:\.git)?\/?$/.exec(typed);
  if (named && !m.some(r => r.repo.toLowerCase() === named[1].toLowerCase())) m.unshift({ repo: named[1], about: "" });
  list.replaceChildren(...m.map(r => {
    const li = el("li"), what = el("div", "what"), b = el("button", "", "Open");
    what.append(el("span", "name", r.repo), el("small", "", [r.private ? "Private" : "", r.about, r.pushed ? new Date(r.pushed).toLocaleDateString(undefined, { dateStyle: "medium" }) : ""].filter(Boolean).join(" · ")));
    b.type = "button"; b.setAttribute("aria-label", `Open ${r.repo}`); b.onclick = () => openRepo(r.repo);
    li.append(what, b); return li;
  }));
  if (!m.length && repos) list.append(el("li", "none", typed ? "None of your projects matches." : "This access token includes no projects."));
}
async function openRepo(repo) {
  for (const b of $("hub-list").querySelectorAll("button")) b.disabled = true;
  $("hub-note").textContent = `Getting ${repo}. A large project can take a few minutes…`;
  try {
    const p = (await (await post("/api/github/open", { repo })).json()).project;
    await loadProjects(p); newChat(); $("hub-note").textContent = ""; $("hub").close();
    document.querySelector("[name=mode][value=code]").click(); /* what one usually wants here */
  } catch (e) { $("hub-note").textContent = e.message; }
  showRepos();
}
async function showHub(state) {
  $("hub-out").hidden = state.connected; $("hub-in").hidden = !state.connected; $("hub-gh").hidden = !state.gh;
  $("hub-in").firstElementChild.textContent = `Connected as ${state.login}`; $("hub-token").value = "";
  repos = null; showRepos();
  if (!state.connected) return;
  $("hub-note").textContent = "Asking GitHub for your projects…";
  try { repos = await (await api("/api/github/repos")).json(); $("hub-note").textContent = ""; } catch (e) { $("hub-note").textContent = e.message; }
  showRepos();
}
async function connect(body) {
  $("hub-note").textContent = "Asking GitHub…";
  try { const s = await (await post("/api/github", body)).json(); $("hub-note").textContent = ""; await showHub(s); } catch (e) { $("hub-note").textContent = e.message; }
}
$("hub-open").onclick = async () => { $("hub-find").value = ""; $("hub-note").textContent = ""; $("hub").showModal(); try { await showHub(await (await api("/api/github")).json()); } catch (e) { $("hub-note").textContent = e.message; } };
$("hub-form").onsubmit = e => { e.preventDefault(); const token = $("hub-token").value.trim(); if (token) connect({ token }); };
$("hub-gh").onclick = () => connect({ gh: true });
$("hub-forget").onclick = () => connect({ forget: true });
$("hub-find").oninput = showRepos;
$("hub-find").onkeydown = e => { if (e.key === "Enter") { e.preventDefault(); $("hub-list").querySelector("button")?.click(); } };

/* ---- settings ---- */
async function showKey() { try { const k = (await (await api("/api/search-key")).json()).key; $("search-forget").hidden = !k; $("search-key").value = ""; $("search-key").placeholder = k ? "A key is saved" : "Brave Search key"; } catch { } }
let page = ""; /* which one is open in place of the chat: settings, visuals or none */
function openPage(name) {
  closePage();
  if (Arch.on) Arch.goBack(); /* so that there is a chat under it */
  page = name;
  $("log").hidden = $("composer").hidden = $("arch").hidden = true;
  $(`${name}-open`).setAttribute("aria-current", "true");
  $(`${name}-page`).hidden = false; $(`${name}-page`).scrollTop = 0;
}
function closePage() {
  if (!page) return;
  $(`${page}-page`).hidden = true; $(`${page}-open`).removeAttribute("aria-current"); page = "";
  $("log").hidden = $("composer").hidden = false;
}
function openSettings(section) {
  if (page === "settings") return;
  openPage("settings");
  $("search-note").textContent = ""; showLook(); showKey(); showVoice(); showAppear();
  /* Both of these used to move the page itself, not just the panel, and the top of Settings
   * ended up above the window: focusing scrolls what you focus into view unless told not to,
   * and scrollIntoView walks every scrolling parent. Scroll the panel by hand instead. */
  if (section) $("settings-page").scrollTop = $(section).closest(".set").offsetTop - 12; /* counted from the panel, which is what it is placed in */
  $("settings-page").focus({ preventScroll: true });
}
$("settings-open").onclick = () => page === "settings" ? closePage() : openSettings();
$("settings-back").onclick = $("visuals-back").onclick = closePage;
$("settings-import").onclick = () => { closePage(); openImporter(); };

/* ---- the visuals that come with Fred ---- */
let shelf = null;
async function openVisuals() {
  openPage("visuals"); $("visuals-page").focus({ preventScroll: true });
  try { shelf ??= await (await api("/api/ready")).json(); showShelf(); } catch (e) { $("visuals-list").replaceChildren(el("p", "note", e.message)); }
}
function showShelf() {
  const words = $("visuals-find").value.toLowerCase().split(/\s+/).filter(Boolean);
  const some = shelf.filter(v => { const t = `${v.title} ${v.about} ${v.also} ${v.group}`.toLowerCase(); return words.every(w => t.includes(w)); });
  $("visuals-list").replaceChildren(...[...new Set(some.map(v => v.group))].map(g => {
    const s = el("section", "set"), ul = el("ul", "shelf");
    for (const v of some) if (v.group === g) { const li = el("li"), b = el("button"); b.type = "button"; b.append(el("strong", "", v.title), el("span", "", /^.*?[.](?= |$)/.exec(v.about)?.[0] ?? v.about)); b.onclick = () => putVisual(v); li.append(b); ul.append(li); }
    s.append(el("h2", "", g), ul);
    return s;
  }));
  if (!some.length) $("visuals-list").append(el("p", "note", "There is none like that yet. Ask Fred for it in the chat, and he builds one."));
}
async function putVisual(v) { /* into the open chat, or a new one */
  const mine = look;
  closePage();
  try {
    const to = chat || await makeChat(v.title);
    if (mine === look) chat = to;
    const d = await (await post("/api/ready", { chat: to, name: v.name })).json();
    loadChats();
    if (mine !== look) return;
    const asked = add(el("div", "msg user", d.asked));
    add(visual(d.path, d.title, to)); markdown(add(el("div", "msg")), d.text);
    log.scrollTop = asked.offsetTop - 12;
    loadFiles();
  } catch (e) { problem(e.message); }
}
$("visuals-open").onclick = () => page === "visuals" ? closePage() : openVisuals();
$("hello-visuals").onclick = openVisuals;
$("visuals-find").oninput = showShelf;
async function saveKey(key, text) { try { await post("/api/search-key", { key }); $("search-note").textContent = text; } catch (e) { $("search-note").textContent = e.message; } showKey(); }
$("search-form").onsubmit = e => { e.preventDefault(); const k = $("search-key").value.trim(); if (k) saveKey(k, "Saved."); };
$("search-forget").onclick = () => saveKey("", "Removed.");
for (const id of ["hub", "saver", "remover"]) $(id).querySelector(".close").onclick = () => $(id).close();
$("online").checked = store.get("online", false);
const showOnline = () => { $("online-tip").hidden = !$("online").checked; };
$("online").onchange = () => { store.set("online", $("online").checked); showOnline(); status(); };
showOnline();
const DOING = { working: "Working", waiting: "Waiting", asking: "Needs your answer" };
let chats = [], timer = 0, shown = "";
async function loadChats() {
  const before = new Map(chats.filter(c => c.state).map(c => [c.id, c])), states = () => chats.map(c => c.id + c.state).join(), was = states();
  try { chats = await (await api("/api/chats")).json(); } catch { return; }
  for (const c of chats) if (before.has(c.id) && !c.state && c.id !== chat) unread.add(c.id);
  showChats(); if (Arch.on && was !== states()) Arch.refresh();
  clearTimeout(timer);
  if (chats.some(c => c.state)) timer = setTimeout(loadChats, 2000);
}
/* A line above the open chat about what goes on in others. */
function showOthers() {
  const list = chats.filter(c => c.id !== chat && (c.state || unread.has(c.id)) && (c.state === "asking" || !Arch.shows(c.id))), c = list.find(c => c.state === "asking") || list.find(c => c.state === "working") || list.find(c => c.state) || list[0], bar = $("others");
  document.title = chats.some(c => c.state === "asking") ? "Fred needs your answer" : chats.some(c => c.state) ? "Fred is working…" : "Fred";
  bar.hidden = !c;
  if (!c) return;
  const text = (c.state === "asking" ? `Fred needs your answer in “${c.title}”` : c.state ? `Fred is ${c.state === "waiting" ? "about to start" : "working"} in “${c.title}”` : `Fred is done in “${c.title}”`) + (list.length > 1 ? `, and ${list.length - 1} more` : "");
  if (bar.firstElementChild.textContent !== text) bar.firstElementChild.textContent = text;
  $("others-open").onclick = () => openChat(c.id);
}
function showChats() {
  const list = $("chats"), find = $("find-chat").value.trim().toLowerCase(), c = chats.filter(x => x.title.toLowerCase().includes(find));
  $("find-chat").hidden = chats.length < 13 && !find;
  showOthers();
  const now = JSON.stringify([c, chat, [...unread], find]);
  if (now === shown) return; /* a new list would swallow a click that is under way */
  shown = now;
  list.replaceChildren();
  if (!c.length) list.append(el("li", "none", find ? "No chat has that in its title." : "No chats yet."));
  for (const x of c) {
    const gone = async () => { const n = (await (await api("/api/files?" + q({ chat: x.id }))).json()).length; return `the chat “${x.title}”${n ? ` and its ${n === 1 ? "file" : `${n} files`}` : ""}`; };
    const b = row(list, x.title, () => openChat(x.id), async () => { await api("/api/chat?" + q({ id: x.id }), { method: "DELETE" }); if (x.id === chat) { chat = ""; newChat(); } drafts.delete(x.id); loadChats(); }, gone);
    if (x.project && !x.state && !unread.has(x.id)) { const of = el("span", "of", x.project); of.title = `About the project ${x.project}`; b.after(of); }
    if (x.state || unread.has(x.id)) b.after(el("span", "state" + (x.state === "asking" ? " asking" : ""), DOING[x.state] || "Done"));
    if (x.id === chat) b.setAttribute("aria-current", "true");
  }
}
/* A file, to look at and to change. text is null unless it is just what the file holds. */
const viewed = { address: "", text: null };
async function fileText(address) {
  const r = await api(address);
  if (r.headers.get("Content-Type").startsWith("image/")) return { picture: await r.blob() };
  const text = new TextDecoder("utf-8", { ignoreBOM: true }).decode(await r.arrayBuffer());
  return { text, plain: r.headers.has("X-Plain") && !text.includes("\ufffd") };
}
function editing(on) {
  $("viewer").querySelector("pre").hidden = on; $("viewer-text").hidden = $("viewer-save").hidden = !on; $("viewer-edit").hidden = on || viewed.text == null;
  if (on) { const t = $("viewer-text"); t.value = viewed.text; t.focus(); t.setSelectionRange(0, 0); t.scrollTop = 0; }
}
async function view(path, edit, place = { project: $("project").value }) {
  try {
    const address = "/api/file?" + q({ ...place, path }), f = await fileText(address), d = $("viewer"), pre = d.querySelector("pre"), img = d.querySelector("img");
    const copy = copyLink(path, place); copy.id = "viewer-copy"; $("viewer-copy").replaceWith(copy);
    viewed.address = address; viewed.text = f.plain ? f.text : null;
    d.querySelector("strong").textContent = path; if (/\.diff$/.test(path)) showDiff(pre, f.text || ""); else pre.textContent = f.text || ""; img.hidden = !f.picture; img.alt = path;
    if (f.picture) { img.onload = () => URL.revokeObjectURL(img.src); img.src = URL.createObjectURL(f.picture); }
    if (!d.open) d.showModal();
    editing(!!edit && f.plain); if (f.picture) pre.hidden = true;
  } catch (e) { alert(`${path}: ${e.message}`); }
}
/* A text field turns every line end into \n; a file that has \r\n gets them back. */
const edited = () => viewed.text.includes("\r\n") ? $("viewer-text").value.replace(/\n/g, "\r\n") : $("viewer-text").value;
const closeViewer = () => $("viewer-text").hidden || edited() === viewed.text || confirm("Close without saving?");
$("viewer-edit").onclick = () => editing(true);
$("viewer-save").onclick = async () => {
  try {
    const now = await fileText(viewed.address).catch(() => ({ text: viewed.text }));
    if (now.text !== viewed.text && !confirm("This file has changed since you opened it. Replace it?")) return;
    await api(viewed.address, { method: "PUT", body: edited() }); $("viewer").close(); loadFiles();
  } catch (e) { alert(e.message); }
};
$("viewer").querySelector(".close").onclick = () => { if (closeViewer()) $("viewer").close(); };
$("viewer").oncancel = e => { if (!closeViewer()) e.preventDefault(); };
async function upload(list) { /* into the project, or into the chat in Chat mode */
  const code = coding(), project = $("project").value, items = [...list].map(f => [f, f.webkitRelativePath || f.name]).filter(([, p]) => !/(^|\/)(\.git|node_modules|__pycache__)\//.test(p));
  if (!items.length) return;
  const have = new Set(files.map(f => f.path)), clash = code ? items.filter(([, p]) => have.has(p)) : [];
  if (clash.length && !confirm(`Replace ${clash.length === 1 ? clash[0][1] : clash.length + " files"} already in ${project}?`)) return;
  const bad = [];
  let n = 0;
  try {
    if (!code && !chat) { const mine = look, id = await makeChat(items[0][1].split("/")[0]); if (mine !== look) return; chat = id; loadChats(); }
  } catch (e) { return alert(e.message); }
  const to = code ? { project } : { chat, new: 1 };
  for (const [f, path] of items) {
    $("files").replaceChildren(el("li", "none", `Adding ${++n} of ${items.length}…`));
    try { await api("/api/file?" + q({ ...to, path: code ? path : `sent/${path}` }), { method: "PUT", body: f }); } catch (e) { bad.push(`${path}: ${e.message}`); }
  }
  if (bad.length) alert("Not added:\n" + bad.slice(0, 10).join("\n"));
  loadFiles();
}
function newChat() { leave(); arrive(""); showChats(); loadFiles(); $("text").focus(); }

/* ---- chats from other assistants ---- */
let found = [];
const picks = () => [...$("import-list").querySelectorAll("input")], ready = () => picks().filter(i => i.checked && !i.disabled);
function countPicks() {
  const n = ready().length, shown = picks().filter(i => !i.closest("li").hidden && !i.disabled);
  $("import-go").textContent = n ? `Import ${n.toLocaleString()} chat${n === 1 ? "" : "s"}` : "Import"; $("import-go").disabled = !n;
  $("import-all").checked = shown.length > 0 && shown.every(i => i.checked); $("import-all").disabled = !shown.length;
}
async function readExport(list) {
  const note = $("import-note"), have = new Set(chats.map(c => c.id));
  $("import-found").hidden = true; $("import-pick").disabled = true;
  const r = await Import.open(list, name => note.textContent = `Reading ${name.replace(/^.*\//, "")}…`);
  $("import-pick").disabled = false; found = r.chats;
  const old = found.filter(c => have.has(c.id)).length;
  note.textContent = [found.length ? `${found.length.toLocaleString()} chat${found.length === 1 ? "" : "s"} found${old ? `, ${old.toLocaleString()} already here` : ""}.` : r.problems.length ? "" : "No chats were found in that.", ...r.problems.slice(0, 5)].filter(Boolean).join(" ");
  $("import-found").hidden = !found.length; $("import-find").value = "";
  $("import-list").replaceChildren(...found.map((c, i) => {
    const li = el("li"), label = el("label"), box = el("input"), words = el("span");
    box.type = "checkbox"; box.value = i; box.disabled = have.has(c.id); box.checked = !box.disabled;
    words.append(el("span", "name", c.title), el("small", "", [box.disabled ? "Already here" : c.source, `${c.messages.length} messages`, c.updated ? new Date(c.updated * 1000).toLocaleDateString(undefined, { dateStyle: "medium" }) : ""].filter(Boolean).join(" · ")));
    label.append(box, words); li.append(label); return li;
  }));
  countPicks();
}
function openImporter() { $("import-found").hidden = true; $("import-note").textContent = ""; $("importer").showModal(); }
$("import-close").onclick = () => $("importer").close();
$("import-pick").onclick = () => $("pick-import").click();
$("pick-import").onchange = async e => { const f = [...e.target.files]; e.target.value = ""; if (f.length) await readExport(f); };
$("import-list").onchange = countPicks;
$("import-find").oninput = () => { const t = $("import-find").value.trim().toLowerCase(); for (const i of picks()) i.closest("li").hidden = !found[i.value].title.toLowerCase().includes(t); countPicks(); };
$("import-all").onchange = () => { for (const i of picks()) if (!i.disabled && !i.closest("li").hidden) i.checked = $("import-all").checked; countPicks(); };
$("import-go").onclick = async () => {
  const list = ready().map(i => found[i.value]), bad = [];
  let n = 0;
  for (const id of ["import-go", "import-pick", "import-close"]) $(id).disabled = true;
  for (const c of list) {
    $("import-note").textContent = `Adding ${(++n).toLocaleString()} of ${list.length.toLocaleString()}…`;
    try { await post("/api/import", c); } catch (e) { bad.push(`“${c.title}”: ${e.message}`); if (bad.length === 5) break; }
  }
  for (const id of ["import-pick", "import-close"]) $(id).disabled = false;
  await loadChats();
  if (bad.length) { $("import-found").hidden = true; $("import-note").textContent = `Not added: ${bad.join(" ")}`; return; }
  $("importer").close();
  if (list.length === 1) openChat(list[0].id);
};
$("find-chat").oninput = showChats;

const elsewhere = () => { if (Arch.on) Arch.other(); else if (home) newChat(); }; /* another project was chosen. A chat stays with the one it has */
$("project").onchange = () => { store.set("project", $("project").value); elsewhere(); loadFiles(); };
$("new-project").onclick = async () => { const name = prompt("Name for the new project")?.trim(); if (!name) return; try { await post("/api/projects", { name }); elsewhere(); await loadProjects(name); } catch (e) { alert(e.message); } };
$("new-chat").onclick = newChat;
$("add-files").onclick = () => $("pick-files").click();
$("add-folder").onclick = () => $("pick-folder").click();
for (const id of ["pick-files", "pick-folder"]) $(id).onchange = async e => { await upload(e.target.files); e.target.value = ""; };
$("menu").onclick = () => $("menu").setAttribute("aria-expanded", document.body.classList.toggle("side"));
$("plus").onclick = () => $("pick-any").click();
$("pick-any").onchange = e => { const f = [...e.target.files]; e.target.value = ""; addToMessage(f); };
$("text").onpaste = e => { const f = [...e.clipboardData.files]; if (f.length) { e.preventDefault(); addToMessage(f); } };
$("voice-open").onclick = () => openSettings("voice");
$("voice-reset").onclick = () => { Object.assign(voice, VOICE); store.set("voice", voice); showVoice(); };
const demo = () => { speaker.start(); speaker.feed("Hello, I am Fred. I run entirely on this computer.", true); };
$("voice-test").onclick = demo; $("say-hello").onclick = demo;
for (const r of document.getElementsByName("mode")) r.onchange = () => setMode(r.value);
$("stop").onclick = () => { if (!run) return; speaker.stop(); $("stop").disabled = true; post("/api/stop", { run }).catch(() => { }); };
$("composer").onsubmit = e => { e.preventDefault(); if (Arch.on) return Arch.all(); const t = $("text").value.trim() || (pictures.length ? "What is in this picture?" : attached.length ? "Read this and tell me what is in it." : ""); if (!t || busy || run) return; $("text").value = ""; send(t); };
$("text").onkeydown = e => { if (e.key === "Enter" && !e.shiftKey && !e.isComposing) { e.preventDefault(); $("composer").requestSubmit(); } };
for (const t of ["dragover", "dragleave", "drop"]) addEventListener(t, e => { e.preventDefault(); if ($("importer").open) { if (t === "drop" && e.dataTransfer.files.length && !$("import-pick").disabled) readExport([...e.dataTransfer.files]); return; } if (document.querySelector("dialog[open]")) return; document.body.classList.toggle("drop", t === "dragover"); if (t !== "drop" || !e.dataTransfer.files.length) return;
  const f = [...e.dataTransfer.files]; if (!Arch.on && (e.target.closest?.("#composer") || (!coding() && f.length <= MAX_ATTACHED && !e.target.closest?.("#side")))) addToMessage(f); else upload(f); }); /* on the message, or into the files on the left */

async function status() {
  const s = $("status");
  try { const j = await (await api("/api/status")).json(); s.textContent = j.engine ? `Running ${j.model || "locally"}, ${$("online").checked ? "online" : "offline"}` : "The engine is not running"; s.className = j.engine ? "" : "bad"; vision = !!j.vision; Object.assign(room, { size: j.context, most: j.engine ? j.context_most : 0, at: j.compact_at }); for (const id of ["context-size", "context-exact"]) $(id).disabled = !j.engine; if (!choosing) showContext(); }
  catch (e) { s.textContent = e.message; s.className = "bad"; }
}
Arch.init(); status(); setInterval(() => { if (!document.hidden) { status(); if (!chats.some(c => c.state)) loadChats(); } }, 15000);
document.body.classList.toggle("coding", document.querySelector("[name=mode]:checked").value === "code"); /* a browser may still have it ticked from before */
loadProjects().catch(e => problem(e.message)); loadChats();
