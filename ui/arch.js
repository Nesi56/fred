"use strict";
/* The architecture page. Project: the experts of a project, what its folders are
   for, and how each expert performs. Model: the experts inside the model at work.
   It uses the helpers in app.js, which calls init() once they are there. */
const Arch = (() => {
  let on = false, map = null, model = null, back = "", picked = "", drawn = "", asked = "", tick = 0, poll = 0;
  const opened = new Set(["stages"]);
  const SETS = [
    ["software", "Software", "plan → build → test → review", "For changes to code."],
    ["writing", "Writing", "research → draft → edit", "From facts to a finished text."],
    ["security", "Security review", "scope → find → verify → report", "For what you own or may test."],
  ];
  const num = n => Math.round(n).toLocaleString(), name = p => p.replace(/^.*\//, ""), above = p => p.slice(0, Math.max(0, p.lastIndexOf("/")));
  const many = (n, one) => `${num(n)} ${one}${n === 1 ? "" : "s"}`;
  const project = () => $("project").value, tab = () => document.querySelector("[name=arch]:checked").value;
  const time = ms => { const s = Math.round(ms / 1000); return s < 1 ? "under 1 s" : s < 60 ? `${s} s` : s < 3600 ? `${Math.floor(s / 60)} min ${s % 60} s` : `${Math.floor(s / 3600)} h ${Math.round(s % 3600 / 60)} min`; };
  const button = (text, fn, cls, label) => { const b = el("button", cls, text); b.type = "button"; b.onclick = fn; if (label) b.setAttribute("aria-label", label); return b; };
  const fold = (title, ...x) => { const d = el("details"); d.append(el("summary", "", title), ...x); return d; };
  const say = text => { $("arch-note").textContent = text; };
  const first = s => s.charAt(0).toUpperCase() + s.slice(1);
  const byPath = (a, b) => a.path.localeCompare(b.path, undefined, { numeric: true });

  /* A label, a number and what it means; part (0 to 1) as a bar as well. */
  function tile(label, value, note, part) {
    const t = el("div"), v = el("dd", "", value);
    if (note) v.append(el("small", "", note));
    if (part != null) v.append(meter(part));
    t.append(el("dt", "", label), v);
    return t;
  }
  function meter(part) { const m = el("i", "meter"), f = el("i"); f.style.width = `${100 * Math.min(1, Math.max(0, part))}%`; m.append(f); return m; }
  /* One box for what is known about the thing pointed at, or reached with the keyboard. */
  function tip(x, y, head, text) {
    const t = $("tip");
    t.replaceChildren(el("b", "", head), el("span", "", text)); t.hidden = false;
    t.style.left = `${Math.max(6, Math.min(innerWidth - t.offsetWidth - 6, x + 12))}px`; t.style.top = `${y + t.offsetHeight + 24 > innerHeight ? y - t.offsetHeight - 10 : y + 16}px`;
  }
  const untip = () => { $("tip").hidden = true; };

  /* ---- how the work went ---- */
  function sum(runs) {
    const all = k => runs.reduce((a, r) => a + (r[k] || 0), 0), n = runs.length, read = all("read_ms"), write = all("write_ms"), ms = Math.max(all("ms"), read + write);
    return { n, all: ms, ms: ms / n, write: write / n, read: read / n, rest: (ms - read - write) / n, reads: read && 1000 * all("read") / read, writes: write && 1000 * all("wrote") / write };
  }
  function passed(lines) { /* how many pieces of work passed their check, and of how many */
    const last = new Map();
    for (const r of lines) if (/^(pass|fail|person)$/.test(r.result)) last.set(r.chat + r.expert, r.result);
    const v = [...last.values()].filter(r => r !== "person");
    return v.length ? `${v.filter(r => r === "pass").length} of ${v.length}` : "–";
  }
  /* For each [label, lines of the log]: the time for one task as a bar, and the speeds. */
  function times(rows, first, checks) {
    const list = rows.map(([label, lines]) => [label, sum(lines.filter(r => r.kind !== "verdict")), lines]).filter(r => r[1].n), most = Math.max(...list.map(r => r[1].ms));
    if (!list.length) return [el("p", "note", "Nothing has run yet. Times and speeds appear here after the first task.")];
    const PARTS = [["write", "Writing"], ["read", "Reading"], ["rest", "Tools and checks"]], key = el("p", "note key"), wide = el("div", "wide"), t = el("table", "times"), head = el("tr");
    for (const [k, text] of PARTS) { const s = el("span"); s.append(el("i", k), text); key.append(s); }
    [first, "Time for one task", "Reads", "Writes", "Tasks", ...checks ? ["Passed"] : []].forEach((h, i) => head.append(el("th", i > 1 ? "n" : "", h)));
    t.append(head);
    for (const [label, s, lines] of list) {
      const r = el("tr"), th = el("th", "", label), td = el("td"), line = el("div", "bars"), bar = el("div", "stack"), text = PARTS.map(([k, w]) => `${w} ${time(s[k])}`).join(", ");
      th.scope = "row"; bar.tabIndex = 0; bar.setAttribute("role", "img"); bar.setAttribute("aria-label", `${label}: ${time(s.ms)}. ${text}`);
      bar.style.width = `${Math.max(1.5, 70 * s.ms / most)}%`;
      for (const [k] of PARTS) if (s[k] / s.ms > 0.004) { const i = el("i", k); i.style.flexGrow = s[k] / s.ms; bar.append(i); }
      bar.onpointermove = e => tip(e.clientX, e.clientY, time(s.ms), text); bar.onpointerleave = bar.onblur = untip;
      bar.onfocus = () => { const b = bar.getBoundingClientRect(); tip(b.left, b.bottom - 12, time(s.ms), text); };
      line.append(bar, el("span", "", time(s.ms))); td.append(line);
      r.append(th, td, ...[s.reads ? s.reads.toFixed(1) : "–", s.writes ? s.writes.toFixed(1) : "–", num(s.n), ...checks ? [passed(lines)] : []].map(x => el("td", "n", x)));
      t.append(r);
    }
    wide.append(t);
    return [key, wide, el("p", "note", "Reads and Writes are in tokens per second. A token is about three quarters of a word.")];
  }

  /* ---- the experts of a project ---- */
  const live = e => map.live.find(l => l.expert === e.path);
  const shows = id => on && !!map && tab() === "project" && (map.live.some(l => l.chat === id) || map.runs.some(r => r.kind === "expert" && r.chat === id));
  const chatOf = e => (live(e) || map.runs.findLast(r => r.kind === "expert" && r.expert === e.path && !r.gone))?.chat || "";
  function stateOf(e) { /* sign, words, class */
    const l = live(e);
    if (l) return l.state === "asking" ? ["!", "Needs your answer", "now"] : l.state === "waiting" ? ["…", "Waits for its turn", ""] : ["▸", "Working", "now"];
    if (e.state !== "none" && e.late.length) return ["↻", `Out of date: ${name(e.late[0])} has changed since`, ""];
    if (e.state === "pass") return ["✓", "Passed", "good"];
    if (e.state === "fail") return ["✕", `Did not pass: ${e.why}`, "bad"];
    if (e.state === "made") return ["?", "Waits for your check", "now"];
    return e.needs.length ? ["○", `Needs ${name(e.needs[0])} first`, "dim"] : ["○", "Ready", ""];
  }
  function stateLine(e) {
    const [sign, text, cls] = stateOf(e), p = el("p", `is ${cls}`), s = el("span", "", sign), l = live(e);
    s.setAttribute("aria-hidden", true); p.append(s, ` ${text}`);
    if (l?.state === "working") { const c = el("span", "clock"); c.dataset.from = performance.now() - l.ms; p.append(c); }
    return p;
  }
  const doing = l => l.tool ? toolTitle(l.tool.name, l.tool) : { thinking: "Thinking", writing: "Writing", checking: "Checking the result" }[l.stage] || "Reading";
  const label = e => { const m = /^(\d+)[_ -]*(.+)$/.exec(name(e.path)); return m ? [m[1], m[2].replace(/[_-]+/g, " ")] : ["", name(e.path)]; };
  /* Those with a number work one after another, [folder, experts]; the others stand alone. */
  function groups() {
    const by = new Map();
    for (const e of [...map.experts].sort(byPath)) { const k = label(e)[0] ? above(e.path) : "\n"; by.set(k, [...by.get(k) || [], e]); }
    return [...by].sort((a, b) => (a[0] === "\n") - (b[0] === "\n"));
  }
  function card(e) {
    const li = el("li", "expert"), [no, words] = label(e), title = button("", () => pick(e.path), "title"), facts = el("dl"), row = el("div", "row"), l = live(e), chat = chatOf(e), id = name(e.path), runs = map.runs.filter(r => r.expert === e.path && r.kind === "expert"), s = sum(runs);
    if (no) title.append(el("b", "", no), " "); title.append(words);
    title.setAttribute("aria-expanded", picked === e.path); title.setAttribute("aria-controls", "expert");
    li.classList.toggle("picked", picked === e.path); li.classList.toggle("on", !!l);
    li.onclick = x => { if (!x.target.closest("button")) pick(e.path); };
    facts.append(el("dt", "", "Reads"), el("dd", "", e.reads.map(r => name(r.path)).join(", ") || "the task"), el("dt", "", "Writes"), el("dd", "", e.writes.map(name).join(", ") || "–"));
    if (l) row.append(button("Stop", () => post("/api/stop", { run: l.run }).catch(() => { }), "", `Stop ${id}`));
    else { const go = button("Run", () => start(e.path, false), "", `Run ${id}`); go.disabled = !!e.needs.length; row.append(go); }
    if (chat) row.append(button("Chat", () => openChat(chat), "", `Open the chat of ${id}`));
    if (!l && !e.late.length && (e.state === "made" || e.state === "fail")) row.prepend(button(e.state === "made" ? "Check it" : "See why", () => look(e.path), "inked", `${e.state === "made" ? "Check" : "See what is wrong with"} the work of ${id}`));
    li.append(title, stateLine(e), el("p", "job", first(e.job)), facts, el("p", "note", l ? doing(l) : s.n ? `${time(s.ms)}${s.writes ? `, ${s.writes.toFixed(1)} tokens per second` : ""}` : `About ${num(e.load)} tokens to read`), row);
    return li;
  }
  function pick(path) { picked = picked === path ? "" : path; draw(true); if (picked) $("expert").scrollIntoView({ block: "nearest" }); }
  const look = path => picked === path ? $("expert").scrollIntoView({ block: "nearest" }) : pick(path);
  function fileList(items) { /* [path, there, what] */
    const ul = el("ul");
    for (const [path, there, what] of items) {
      const li = el("li"), s = el("span", "", there ? "✓ " : "○ ");
      s.setAttribute("aria-hidden", true); li.append(s, there ? button(path, () => view(path), "link") : path, el("small", "", what)); ul.append(li);
    }
    return ul;
  }
  const BY = { person: () => "You check this one.", command: e => `Checked by running ${e.command}. Fred asks you first.`, fred: () => "Fred checks this one, with a fresh look at nothing but the files." };
  function details(e) {
    const head = el("div", "row"), cols = el("div", "cols"), part = (h, ...x) => { const d = el("div"); d.append(el("h3", "", h), ...x); cols.append(d); };
    head.append(el("h2", "", e.title), button("Edit its page", () => view(`${e.path}/CONTEXT.md`, true)), button("Close", () => pick(e.path)));
    part("Reads", e.reads.length ? fileList(e.reads.map(r => [r.path, r.found, r.found ? `${num(r.tokens)} tokens` : "not there"])) : el("p", "", "The task you give it."), el("p", "note", `About ${num(e.load)} tokens with its page. Up to 8,000 works best.`));
    part("Writes", fileList(e.made.length ? e.made.map(m => [m.path, true, new Date(m.changed * 1000).toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" })]) : e.writes.map(w => [`${e.path}/output/${name(w)}`, false, "not yet"])));
    part("Check", el("p", "", e.check || "None is written down."), el("p", "note", BY[e.by](e)));
    $("expert").replaceChildren(head, el("p", "", first(e.job)), cols);
    if (!live(e) && (e.state === "made" || e.state === "fail")) head.after(verdictBox({ result: e.state === "fail" ? "fail" : "person", why: e.why, check: e.check, made: e.made, back: e.back }, e.path, chatOf(e)));
    $("expert").hidden = false;
  }

  /* ---- is a result right? Also shown in the chat of an expert ---- */
  function verdictNote(c) {
    const text = c.result === "pass" ? `✓ Passed. ${{ fred: "Fred checked it.", command: "The command ran.", person: "You checked it." }[c.by] || ""}` : c.result === "fail" ? `✕ Did not pass: ${c.why}` : "This was not checked.";
    return c.notes ? fold(text, el("pre", "", c.notes)) : el("p", "note", text);
  }
  function verdictBox(c, expert, id) { /* c: {result, by, why, notes, check, made, back} */
    const box = el("div", "ask verdict"), row = el("div", "row"), body = el("div", "body"), failed = c.result === "fail", tell = text => (on ? say : problem)(text);
    const answer = async (pass, why = "") => {
      for (const b of row.children) b.disabled = true;
      try {
        const { next } = await (await post("/api/check", { project: project(), expert, chat: id, pass, why })).json();
        c = { result: pass ? "pass" : "fail", by: "person", why }; box.settle();
        loadFiles(); loadChats();
        if (next?.error) tell(next.error); else if (next && !on) nextNote(next);
        return true;
      } catch (e) { for (const b of row.children) b.disabled = false; tell(e.message); }
    };
    box.settle = () => box.replaceWith(verdictNote(c));
    const other = c.back, to = other || expert, back = `Send it back${other ? ` to ${name(to)}` : ""}`, files = (c.made || []).map(m => m.path);
    const again = async why => { /* to whoever can put it right, with what is wrong */
      why = why.replace(/[.\s]+$/, "");
      const text = other ? `${name(expert)} sends this back: ${why}. Read ${files.join(", ")}, put it right, and then bring your own results up to date.` : `This is not right yet: ${why}. Put that right.`;
      if (other && !map) await refresh();
      const run = other ? map ? chatOf({ path: to }) : "" : id;
      if (run && run !== chat) await openChat(run);
      if (run) send(text); else { $("text").value = text; start(to, !!other); }
    };
    const yes = button(failed ? "It is fine as it is" : "Looks right", () => answer(true), failed ? "" : "main");
    const no = failed ? button(back, () => again(c.why), "main") : button(other ? back : "Not right", () => reject(async why => { if (await answer(false, why)) again(why); }, other && name(to), files.map(name).join(", ")));
    const made = el("p"); for (const m of c.made || []) made.append(button(m.path, () => view(m.path), "link"), " ");
    body.append(el("p", "", failed ? c.why : c.check || "Look at the result."), made); if (failed && c.notes) body.append(fold("What the check found", el("pre", "", c.notes)));
    row.append(...failed ? [no, yes] : [yes, no]);
    box.append(el("h3", "", failed ? `${name(expert)} did not pass its check` : `Is the work of ${name(expert)} right?`), body, row);
    return box;
  }
  function reject(then, other, files) { /* the reason; it can stay empty if it goes to another expert, whose files say it */
    const box = $("reject-why");
    box.value = ""; box.required = !other; box.placeholder = other ? `${other} gets this together with ${files}. Leave it empty if that says it all.` : "The expert gets this and tries again.";
    $("reject").showModal(); box.focus();
    $("reject-form").onsubmit = e => { e.preventDefault(); const why = box.value.trim() || (other ? `see ${files}` : ""); if (why) { $("reject").close(); then(why); } };
  }
  function nextNote(d) { const p = el("p", "note", `${name(d.expert)} goes on from here. `); p.append(button("Watch", () => openChat(d.chat))); add(p); }
  function chatNote(expert) { const p = el("p", "note", `This is the work of the expert ${name(expert)}. `); p.append(button("Architecture", () => { picked = expert; document.querySelector("[name=arch][value=project]").checked = true; open(); })); return p; }

  /* ---- putting them to work ---- */
  async function start(path, row) {
    const text = $("text").value.trim(), e = map.experts.find(e => e.path === path);
    say("");
    if (on && !text && asked !== path && !e?.reads.some(r => r.kind === "working")) { asked = path; $("text").focus(); return say(`Type below what ${name(path)} should work on. If its page says it all, press Run again.`); }
    asked = "";
    try { (await post("/api/send", { project: project(), expert: path, text, row, think: $("think").value, online: $("online").checked, auto_edit: $("auto-edit").checked })).body.cancel().catch(() => { }); }
    catch (x) { return say(x.message); }
    if (on) $("text").value = "";
    await loadChats(); refresh();
  }
  async function fresh(question) {
    if (!confirm(question)) return false;
    try { await post("/api/experts", { project: project(), fresh: true }); } catch (e) { say(e.message); return false; }
    await loadFiles(); return true;
  }
  /* From the first that still has something to do, one after another. */
  async function all() {
    const text = $("text").value.trim(), g = groups().find(g => g[1].some(e => e.path === picked)) || groups()[0];
    if (!g) return;
    const todo = g[1].find(e => e.state !== "pass" || e.late.length), some = g[1].some(e => e.made.length);
    if (map.live.length) return say("An expert is at work. Wait for it, or stop it first.");
    if (g[0] === "\n") return picked ? start(picked, false) : say("These work on their own. Press Run on the one you need.");
    if (!text && !some) { $("text").focus(); return say("First type what the experts should work on."); }
    if (!text && !todo) { $("text").focus(); return say("They have all passed. Type what is next to start again."); }
    if (text && some) return await fresh("Start a new run? The results of the last one move into the folder _archive.") && start(g[1][0].path, true);
    if (/made|fail/.test(todo.state) && !todo.late.length) { look(todo.path); return say(todo.state === "made" ? `First say whether the work of ${name(todo.path)} is right.` : `${name(todo.path)} did not pass. Send it back, or say that it is fine.`); }
    start(todo.path, true);
  }

  /* ---- folders ---- */
  const HOLDS = { _shared: "Rules for every run", references: "Rules for every run", _archive: "Results of earlier runs", _templates: "Templates", output: "Results" };
  const OTHER = /\.(png|jpe?g|gif|bmp|webp|ico|heic|tiff?|pdf|docx?|pptx?|xlsx?|odt|zip|gz|xz|bz2|7z|tar|mp3|wav|ogg|mp4|webm|mov|ttf|otf|woff2?|gguf|bin|so|o|a|exe|dll|class|jar|pyc|db|sqlite)$/i;
  const weight = f => OTHER.test(f.path) ? 0 : f.size / 3.6; /* tokens, roughly; 0 if it is no text */
  const bytes = n => n < 1000 ? `${n} B` : n < 1e6 ? `${Math.round(n / 1000)} KB` : `${(n / 1e6).toFixed(1)} MB`;
  function tree() {
    const dir = path => ({ path, dirs: new Map(), files: [], tokens: 0, count: 0 }), root = dir("");
    for (const f of files) {
      const parts = f.path.split("/"), w = weight(f);
      let d = root; d.tokens += w; d.count++;
      for (let i = 1; i < parts.length; i++) { const p = parts.slice(0, i).join("/"); if (!d.dirs.has(p)) d.dirs.set(p, dir(p)); d = d.dirs.get(p); d.tokens += w; d.count++; }
      d.files.push(f);
    }
    return root;
  }
  function role(path, folder) { /* what a folder or a file is for */
    const by = map.experts.filter(e => e.reads.some(r => r.path === path)).sort(byPath).map(e => label(e).filter(Boolean).join(" ")), page = map.experts.some(e => `${e.path}/CONTEXT.md` === path);
    const text = folder ? first(map.experts.find(e => e.path === path)?.job || "") || map.folders.find(f => f.path === path)?.about || HOLDS[name(path)] : path === map.entry ? "Fred reads this first in Code mode" : page ? "Says what this expert reads, does and writes" : path.endsWith("/output/check.md") ? "What the check said" : "";
    return [text, by.length ? `Read by ${by.join(", ")}` : ""].filter(Boolean).join(" · ");
  }
  function line(node, path, folder, tokens, note, most) {
    const size = el("span", "size");
    size.append(meter(tokens ? Math.max(0.015, tokens / most) : 0), el("span", "", note));
    node.append(el("span", "name", name(path) + (folder ? "/" : "")), el("span", "about", role(path, folder)), size);
    return node;
  }
  function branch(d, most) {
    const ul = el("ul"), list = [...d.files].sort(byPath);
    for (const x of [...d.dirs.values()].sort(byPath)) {
      const li = el("li"), box = el("details"), fill = () => { if (box.open && box.children.length === 1) box.append(branch(x, most)); };
      box.append(line(el("summary"), x.path, true, x.tokens, `${many(x.count, "file")}, ${num(x.tokens)}`, most));
      box.open = opened.has(x.path); fill();
      box.ontoggle = () => { if (box.open) opened.add(x.path); else opened.delete(x.path); fill(); };
      li.append(box); ul.append(li);
    }
    for (const f of list.slice(0, 200)) { const li = el("li"), t = weight(f); li.append(line(button("", () => view(f.path), "file"), f.path, false, t, t ? num(t) : bytes(+f.size), most)); ul.append(li); }
    if (list.length > 200) ul.append(el("li", "note", `and ${num(list.length - 200)} more files`));
    return ul;
  }

  /* ---- the project ---- */
  function draw(force) {
    if (!on || !map || tab() !== "project") return;
    const now = JSON.stringify([map, picked, files.map(f => [f.path, f.size])], (k, v) => k === "ms" && v > 0 ? 1 : v);
    if (now === drawn && !force) return; /* new buttons would swallow a click that is under way */
    drawn = now;
    const some = map.experts.length, t = tree(), work = map.runs.filter(r => r.kind !== "verdict"), s = sum(work), done = map.experts.filter(e => e.state === "pass" && !e.late.length).length;
    const held = document.activeElement?.closest("#flow") && (document.activeElement.getAttribute("aria-label") || document.activeElement.textContent);
    $("arch-title").textContent = project(); $("arch-about").textContent = map.about || "";
    $("arch-none").hidden = !!some; $("arch-some").hidden = $("composer").hidden = !some; $("arch-fresh").hidden = !map.experts.some(e => e.made.length);
    $("arch-facts").replaceChildren(...[
      some && tile("Experts", num(some), `${done} passed${map.live.length ? `, ${map.live.length} at work` : ""}`, done / some),
      tile("Files", num(t.count), `about ${num(t.tokens)} tokens of text`),
      some && tile("One expert reads", num(map.experts.reduce((a, e) => a + e.load, 0) / some), "tokens before it starts, on average"),
      s.n && tile("Work so far", time(s.all), many(s.n, "task")),
      s.writes && tile("Writes", s.writes.toFixed(1), "tokens per second"),
    ].filter(Boolean));
    if (some) {
      const g = groups();
      $("flow").replaceChildren(...g.flatMap(([k, list]) => { const ol = el("ol", k === "\n" ? "alone" : ""); ol.append(...list.map(card)); return g.length > 1 ? [el("h3", "", k === "\n" ? "On their own" : k || "In this folder"), ol] : [ol]; }));
      if (held) [...$("flow").querySelectorAll("button")].find(b => (b.getAttribute("aria-label") || b.textContent) === held)?.focus({ preventScroll: true });
      $("arch-times").replaceChildren(...times([...map.experts].sort(byPath).map(e => [name(e.path), map.runs.filter(r => r.expert === e.path)]), "Expert", true));
    }
    const e = map.experts.find(e => e.path === picked);
    if (e) details(e); else $("expert").hidden = true;
    $("arch-bad").hidden = !map.problems.length;
    $("arch-bad").querySelector("ul").replaceChildren(...map.problems.map(p => { const li = el("li"); li.append(button(p.path, () => view(p.path, true), "link"), ` ${p.text}.`); return li; }), ...map.more ? [el("li", "note", `and ${num(map.more)} more`)] : []);
    $("tree").replaceChildren(t.count ? branch(t, Math.max(1, ...[...t.dirs.values()].map(d => d.tokens), ...t.files.map(weight))) : el("p", "note", "This project has no files yet."));
    clock();
  }
  const clock = () => { for (const c of document.querySelectorAll("#flow .clock")) c.textContent = ` for ${time(performance.now() - c.dataset.from)}`; };

  /* ---- the experts inside the model ---- */
  const STEPS = [0.01, 0.03, 0.08, 0.18, 0.35, 0.6, 1]; /* shares of all experts, from the most picked: one shade each */
  const TALL = 8; /* pixels for a layer */
  const heat = { uses: [], last: null, now: null, place: new Map(), at: [0, 0] };
  function paintHeat() {
    const m = model?.experts, box = $("heat"), just = document.querySelector("[name=heat]:checked").value === "now";
    $("model-experts").hidden = !m;
    if (!m) return;
    const uses = heat.uses = just ? heat.now || m.uses.map(() => 0) : m.uses, order = [...uses.keys()].filter(i => uses[i]).sort((a, b) => uses[b] - uses[a]), all = uses.reduce((a, b) => a + b, 0);
    heat.place = new Map(order.map((i, k) => [i, k]));
    const css = getComputedStyle(document.documentElement), shade = v => [1, 3, 5].map(i => parseInt(css.getPropertyValue(v).trim().slice(i, i + 2), 16)), none = shade("--heat-0"), steps = STEPS.map((_, i) => shade(`--heat-${7 - i}`));
    const small = el("canvas"); small.width = m.experts; small.height = m.layers;
    const g = small.getContext("2d"), d = g.createImageData(m.experts, m.layers);
    uses.forEach((n, i) => d.data.set([...n ? steps[STEPS.findIndex(s => heat.place.get(i) < s * uses.length)] : none, 255], i * 4));
    g.putImageData(d, 0, 0);
    const k = devicePixelRatio || 1, w = Math.max(m.experts * 2, box.parentElement.clientWidth);
    box.width = Math.round(w * k); box.height = Math.round(m.layers * TALL * k); box.style.width = `${w}px`; box.style.height = `${m.layers * TALL}px`;
    const c = box.getContext("2d"); c.imageSmoothingEnabled = false; c.drawImage(small, 0, 0, box.width, box.height);
    let half = 0; for (let s = 0; s < all / 2;) s += uses[order[half++]];
    $("heat-sum").textContent = all ? `${num(half)} of the ${num(uses.length)} experts did half of the work. ${num(uses.length - order.length)} were not needed at all.` : just ? "Fred is not writing at the moment. While he does, this shows which experts he used in the last seconds." : "They have not been used yet. Ask Fred something and look again.";
    const row = (tag, cells) => { const r = el("tr"); r.append(...cells.map(c => el(tag, "n", c))); return r; };
    $("heat-table").replaceChildren(row("th", ["Layer", "Expert", "Picked", "For how many words"]), ...order.slice(0, 20).map(i => { const l = Math.floor(i / m.experts), of = uses.slice(l * m.experts, (l + 1) * m.experts).reduce((a, b) => a + b, 0) / m.active; return row("td", [l + 1, i % m.experts + 1, num(uses[i]), `${Math.round(100 * uses[i] / of)}%`]); }));
    mark(false);
  }
  function mark(show) { /* a ring around the expert looked at, and what is known about it */
    const m = model?.experts, ring = $("heat-ring"), box = $("heat"), here = document.activeElement === box;
    ring.hidden = !m || !show && !here;
    if (ring.hidden) return;
    const [l, e] = heat.at, w = box.clientWidth / m.experts, i = l * m.experts + e, n = heat.uses[i], head = n ? `Picked ${num(n)} time${n === 1 ? "" : "s"}` : "Not picked", text = `Layer ${l + 1}, expert ${e + 1}${n ? `. Number ${num(heat.place.get(i) + 1)} of ${num(heat.uses.length)}` : ""}`;
    Object.assign(ring.style, { left: `${e * w - 3}px`, top: `${l * TALL - 3}px`, width: `${w + 6}px`, height: `${TALL + 6}px` });
    const r = ring.getBoundingClientRect(); tip(r.right, r.bottom, head, text);
    if (here) $("heat-said").textContent = `${text}. ${head}.`;
  }
  function drawModel() {
    const e = model.engine, m = model.experts;
    const gb = n => `${(n / 1e9).toFixed(1)} GB`, away = e && e.experts_fetched / (e.experts_found + e.experts_fetched) || 0;
    const full = e && e.experts_bytes < .97 * e.experts_all && e.memory_free < 2e9; /* not all of it is in memory, and there is no room for more */
    const slow = !e ? "" : e.too_hot || e.heat >= 90 ? `What slows Fred down: the processor is at ${Math.round(e.heat)} °C and holds itself back.`
      : away > .02 && full ? `What slows Fred down: not all of the model fits into the memory, so ${Math.round(100 * away)}% of the experts he needed came from the disk. Close other programs${e.experts_all > 9e9 ? ", or start him with MODEL=M, a smaller model" : ""}.` : "";
    $("model-facts").replaceChildren(...e ? [
      e.writes_per_second > 0 && tile("Writes", e.writes_per_second.toFixed(1), "tokens per second"),
      e.reads_per_second > 0 && tile("Reads", e.reads_per_second.toFixed(0), "tokens per second"),
      e.guessed > 0 && tile("Guesses ahead", `${Math.round(100 * e.guessed_right / e.guessed)}%`, "of them were right", e.guessed_right / e.guessed),
      e.experts_all > 0 && tile("Model in memory", gb(e.experts_bytes), `of ${gb(e.experts_all)}`, e.experts_bytes / e.experts_all),
      e.experts_found + e.experts_fetched > 0 && tile("Read from disk", `${Math.round(100 * e.experts_fetched / (e.experts_found + e.experts_fetched))}%`, "of the experts it needed", e.experts_fetched / (e.experts_found + e.experts_fetched)),
      e.memory_bytes > 0 && e.memory_all > 0 && tile("Memory", gb(e.memory_bytes), `of ${gb(e.memory_all)}`, e.memory_bytes / e.memory_all),
      e.memory_free > 0 && tile("Free memory", gb(e.memory_free), "for other programs"),
      e.not_read_again > 0 && tile("Not read again", short(e.not_read_again), "tokens of earlier messages"),
      e.context > 0 && tile("Chat in mind", short(e.chat_tokens), `of ${short(e.context)} tokens`, e.chat_tokens / e.context),
      e.heat > 0 && tile("Processor", `${Math.round(e.heat)} °C`, e.too_hot ? "slowed down by the heat" : `${e.threads} threads`),
      e.open > 0 && tile("Opened", e.open.toFixed(1), "refusals taken out"),
    ].filter(Boolean) : []);
    $("model-note").textContent = m ? slow : e ? "The engine on this computer is older than this page and does not count its experts yet. The script that starts Fred renews it." : room.most ? "This engine does not say how it is doing." : "The engine is not running.";
    if (m) $("model-about").textContent = `The model is ${m.layers} layers of ${num(m.experts)} experts each: small networks that have learned different things. For every word, each layer picks the ${m.active} that fit best, and only those do any work. That is ${Math.round(100 * m.active / m.experts)}% of them, which is why it can run without a graphics card.`;
    paintHeat();
    $("model-times").replaceChildren(...times([["Chats", "chat"], ["Code", "code"], ["Experts", "expert"]].map(([l, k]) => [l, model.runs.filter(r => r.kind === k)]), "Kind of work", false));
  }

  /* ---- keeping it up to date ---- */
  const get = more => api("/api/map?" + q({ project: project(), ...more })).then(r => r.json());
  async function refresh() {
    const p = project();
    if (on && tab() === "model") return peek();
    try {
      const m = await get();
      if (p !== project()) return;
      const done = map?.live.find(l => !m.live.some(x => x.expert === l.expert) && m.experts.some(e => e.path === l.expert && /made|fail/.test(e.state)));
      if (done && !picked) picked = done.expert; /* it wants something from the user */
      if (on) for (const r of m.runs) if (r.kind === "expert" && !m.live.some(l => l.chat === r.chat)) unread.delete(r.chat); /* the cards say how it went */
      map = m; count(); draw(); showChats();
    } catch (e) { if (on) say(e.message); }
  }
  async function peek() {
    let m;
    try { m = await (await api("/api/model")).json(); } catch (e) { return on && say(e.message); }
    if (!on || tab() !== "model") return;
    const uses = m.experts?.uses, was = heat.last;
    if (uses && was?.length === uses.length) { const d = uses.map((n, i) => Math.max(0, n - was[i])); if (d.some(Boolean)) heat.now = d; else if (!m.busy) heat.now = null; }
    heat.last = uses; model = m; drawModel();
  }
  async function pulse() { /* what they are doing now; all of it only when one has started or ended */
    if (document.hidden) return;
    if (tab() === "model") return peek();
    if (!map?.live.length && !chats.some(c => c.state)) return;
    const p = project(), who = a => a.map(l => l.run).join();
    let l;
    try { l = (await get({ live: 1 })).live; } catch { return; }
    if (!on || !map || p !== project()) return;
    if (who(l) !== who(map.live)) return refresh();
    map.live = l; draw();
  }
  function count() { $("arch-count").textContent = map?.experts.length ? many(map.experts.length, "expert") : ""; }
  function other() { map = null; picked = asked = ""; say(""); } /* another project was chosen */

  function open() {
    if (on) return;
    const from = chat;
    leave(); on = true; back = from; arrive("architecture");
    document.body.classList.add("arching"); $("arch").hidden = false; $("log").hidden = true;
    $("arch-open").setAttribute("aria-current", "true"); $("text").placeholder = "What should the experts work on?"; $("send").textContent = "Run all";
    showChats(); show(); $("arch").scrollTop = 0;
  }
  function show() {
    const m = tab() === "model";
    $("arch-project").hidden = m; $("arch-model").hidden = !m; $("arch-title").textContent = m ? "Inside the model" : project(); $("composer").hidden = m || !map?.experts.length;
    say(""); drawn = ""; clearInterval(tick); clearInterval(poll); tick = setInterval(clock, 1000); poll = setInterval(pulse, 2000);
    refresh();
  }
  function close() { /* app.js calls this before it shows something else */
    if (!on) return;
    on = false; clearInterval(tick); clearInterval(poll); untip(); say("");
    document.body.classList.remove("arching"); $("arch").hidden = true; $("log").hidden = $("composer").hidden = false;
    $("arch-open").removeAttribute("aria-current"); $("text").placeholder = "Message Fred"; $("send").textContent = "Send";
  }
  function goBack() { chats.some(c => c.id === back) ? openChat(back) : newChat(); } /* to the chat that was shown before */
  function init() {
    const code = () => { newChat(); document.querySelector("[name=mode][value=code]").click(); };
    $("arch-open").onclick = () => { if (on) document.body.classList.remove("side"); else open(); };
    $("arch-back").onclick = goBack;
    for (const i of document.getElementsByName("arch")) i.onchange = show;
    for (const i of document.getElementsByName("heat")) i.onchange = paintHeat;
    for (const [set, title, flow, text] of SETS) {
      const li = el("li");
      li.append(el("h3", "", title), el("p", "", flow), el("p", "note", text), button("Use this", async () => { say(""); try { await post("/api/experts", { project: project(), set }); } catch (e) { say(e.message); } loadFiles(); }, "", `Use the experts for ${title}`));
      $("sets").append(li);
    }
    $("propose").onsubmit = e => { e.preventDefault(); const t = $("propose-text").value.trim(); $("propose-text").value = ""; code(); send(`Look at this project and propose experts for it.${t ? ` What I want to do here: ${t}` : ""}`, { guide: true }); };
    $("arch-fresh").onclick = () => { say(""); fresh("Start a new run? The results of the last one move into the folder _archive."); };
    for (const id of ["arch-add", "arch-add-first"]) $(id).onclick = () => { $("recruit-form").reset(); $("recruit-note").textContent = ""; $("recruit").showModal(); };
    $("recruit-form").onsubmit = async e => {
      e.preventDefault();
      try { const { path } = await (await post("/api/experts", { project: project(), name: $("recruit-name").value, job: $("recruit-job").value })).json(); $("recruit").close(); picked = path; await loadFiles(); view(`${path}/CONTEXT.md`, true); }
      catch (x) { $("recruit-note").textContent = x.message; }
    };
    $("arch-ask").onclick = () => { const t = map.problems.map(p => `- ${p.path} ${p.text}`).join("\n"); code(); $("text").value = `Put this right in the project:\n${t}`; $("text").focus(); };
    for (const id of ["reject", "recruit"]) $(id).querySelector(".close").onclick = () => $(id).close();
    const box = $("heat"), to = (l, e) => { const m = model.experts; heat.at = [Math.min(m.layers - 1, Math.max(0, l)), Math.min(m.experts - 1, Math.max(0, e))]; mark(true); };
    box.onpointermove = box.onpointerdown = e => { const r = box.getBoundingClientRect(); to(Math.floor((e.clientY - r.top) / TALL), Math.floor((e.clientX - r.left) * model.experts.experts / r.width)); };
    box.onpointerleave = box.onblur = () => { untip(); mark(false); }; box.onfocus = () => mark(true);
    box.onkeydown = e => { const d = { ArrowUp: [-1, 0], ArrowDown: [1, 0], ArrowLeft: [0, -1], ArrowRight: [0, 1] }[e.key], n = e.shiftKey ? 10 : 1; if (d) { e.preventDefault(); to(heat.at[0] + d[0] * n, heat.at[1] + d[1] * n); } };
    addEventListener("resize", () => { if (on && tab() === "model") paintHeat(); });
    matchMedia("(prefers-color-scheme: dark)").addEventListener("change", () => { if (on && tab() === "model") paintHeat(); });
    $("arch").addEventListener("scroll", untip);
  }
  return { init, open, close, goBack, other, all, refresh, shows, verdictBox, verdictNote, nextNote, chatNote, get on() { return on; } };
})();
