"use strict";
/* Reads chats exported from other assistants, here in the browser, so an export
   of any size works and nothing leaves this machine. Every chat becomes
   { source, key, title, updated, messages: [{ role, content, display?, thinking? }] }. */
const Import = (() => {
  const isObj = x => x !== null && typeof x === "object" && !Array.isArray(x);
  const str = x => typeof x === "string" ? x : "";
  const YOU = /^(user|human|you|me|prompter|request|customer)$/i, BOT = /^(assistant|ai|bot|model|response|answer|gpt|chatgpt|grok|gemini|bard|copilot|deepseek)$/i;

  function role(m) {
    for (const x of [m.role, m.sender, m.from, m.author, m.author?.role, m.author?.name, m.type]) if (typeof x === "string") { if (YOU.test(x)) return "user"; if (BOT.test(x)) return "assistant"; }
    return "";
  }
  /* Seconds since 1970, from all the ways exports write a time. */
  function when(x) {
    if (isObj(x)) return when(x.$date ?? x.$numberLong);
    if (typeof x === "string" && !/^\d+(\.\d+)?$/.test(x)) { const t = Date.parse(x); return isNaN(t) ? 0 : t / 1000; }
    let n = Number(x) || 0;
    while (n > 1e11) n /= 1000;
    return n;
  }
  const clean = s => s.replace(/\ue200[^\ue201]*\ue201/g, "").replace(/[\ue000-\uf8ff]/g, "").replace(/【\d+[^】\n]*†[^】\n]*】/g, "").replace(/\r\n?/g, "\n").trim();
  const fence = (name, text, lang = "") => `${name ? `**${name}**\n` : ""}\`\`\`${lang}\n${text.replace(/\n$/, "")}\n\`\`\``;

  /* The text of a message in whatever pieces it comes. Reasoning is put aside, tools are left out. */
  function text(x, think = []) {
    if (typeof x === "string") return x;
    if (Array.isArray(x)) return x.map(p => text(p, think)).filter(Boolean).join("\n");
    if (!isObj(x)) return "";
    const t = str(x.type) || str(x.content_type);
    if (/^(thinking|reasoning|think)$/i.test(t)) { think.push(str(x.thinking) || str(x.text) || str(x.content)); return ""; }
    if (/image/i.test(t)) return "[Picture]";
    if (/^(tool|function)/i.test(t)) return "";
    for (const k of ["text", "content", "value", "parts", "message"]) if (x[k] != null) { const s = text(x[k], think); if (s) return s; }
    return "";
  }
  const names = list => (Array.isArray(list) ? list : []).map(f => typeof f === "string" ? f : str(f?.file_name) || str(f?.name) || str(f?.filename) || str(f?.title)).filter(Boolean).map(n => `[Attached: ${n}]`);

  function chat(source, key, title, updated, messages) {
    const out = [];
    for (const m of messages) {
      if (!m || !m.role) continue;
      const content = clean(m.content || ""), display = m.display == null ? "" : clean(m.display), thinking = clean(m.thinking || "");
      if (!content && !thinking) continue;
      const last = out[out.length - 1];
      if (last && last.role === m.role) {
        if (display || last.display) last.display = [last.display || last.content, display || content].filter(Boolean).join("\n\n");
        last.content = [last.content, content].filter(Boolean).join("\n\n");
        if (thinking) last.thinking = [last.thinking, thinking].filter(Boolean).join("\n\n");
      } else out.push({ role: m.role, content, ...(display && { display }), ...(thinking && { thinking }) });
    }
    const kept = out.filter(m => m.content), first = kept.find(m => m.role === "user");
    if (!first) return null;
    title = clean(str(title)).split("\n")[0] || (first.display || first.content).split("\n")[0];
    return { source, key: str(key) || JSON.stringify([title, kept[0].content.slice(0, 500), kept.length]), title: title.length > 80 ? title.slice(0, 79) + "…" : title, updated: updated || 0, messages: kept };
  }
  /* Edited and regenerated messages make a chat a tree. Follow the branch that ends at leaf. */
  function branch(byId, leaf, parent) {
    const path = [], seen = new Set();
    for (let id = leaf; id != null && byId.has(id) && !seen.has(id); id = parent(byId.get(id))) { seen.add(id); path.push(byId.get(id)); }
    return path.reverse();
  }

  /* ChatGPT, and DeepSeek, which copied the layout. */
  function mapped(c) {
    const byId = new Map(Object.entries(c.mapping)), up = n => n?.parent;
    let leaf = c.current_node, deepseek = false;
    if (!byId.has(leaf)) { leaf = [...byId.keys()].find(k => !byId.has(up(byId.get(k)))); for (let next, n = 0; n++ < byId.size && (next = byId.get(leaf)?.children?.at(-1)) && byId.has(next);) leaf = next; }
    let turn = 0;
    const messages = branch(byId, leaf, up).map(n => {
      const m = n?.message;
      if (!isObj(m)) return null;
      if (Array.isArray(m.fragments)) {
        deepseek = true;
        const of = t => m.fragments.filter(f => f?.type === t).map(f => str(f.content)).join("\n\n"), asked = of("REQUEST");
        return asked ? { role: "user", content: [asked, ...names(m.files)].join("\n\n") } : { role: "assistant", content: of("RESPONSE"), thinking: of("THINK") };
      }
      if (!m.author && !m.role) { deepseek = true; return { role: turn++ % 2 ? "assistant" : "user", content: text(m.content), thinking: str(m.reasoning_content) }; }
      const type = str(m.content?.content_type), who = role(m);
      if (!who || m.metadata?.is_visually_hidden_from_conversation || /_editable_context$/.test(type)) return null;
      if (type === "thoughts") return { role: who, thinking: (m.content.thoughts || []).map(t => [str(t?.summary), str(t?.content)].filter(Boolean).join("\n")).join("\n\n") };
      if (type === "reasoning_recap") return null;
      const to = str(m.recipient);
      if (/^canmore\.create/.test(to)) { try { const d = JSON.parse(text(m.content)); return { role: who, content: fence(str(d.name), str(d.content), str(d.type).split("/")[1]) }; } catch { return null; } }
      if (to && to !== "all") return null;
      const parts = Array.isArray(m.content?.parts) ? m.content.parts.map(p => isObj(p) && /asset_pointer/.test(str(p.content_type)) ? /image/.test(p.content_type) ? "[Picture]" : "" : text(p)).filter(Boolean).join("\n") : text(m.content);
      return { role: who, content: [parts, ...names(m.metadata?.attachments)].join("\n\n") };
    });
    return chat(deepseek ? "DeepSeek" : "ChatGPT", c.conversation_id || c.id, c.title, when(c.update_time ?? c.updated_at ?? c.create_time ?? c.inserted_at), messages);
  }

  function chatMessages(c) { /* a list with "sender" and typed pieces; text files come along as text */
    let list = c.chat_messages;
    if (list.length && list.every(m => m?.uuid && m.parent_message_uuid)) list = branch(new Map(list.map(m => [m.uuid, m])), c.current_leaf_message_uuid || list.at(-1).uuid, m => m.parent_message_uuid);
    const messages = list.map(m => {
      const think = [], pieces = Array.isArray(m.content) ? m.content : [], papers = [];
      for (const p of pieces) { const i = p?.type === "tool_use" && p.input, body = isObj(i) && (str(i.content) || str(i.file_text)); if (body) papers.push(fence(str(i.title) || str(i.path), body, str(i.language))); }
      const said = text(pieces, think) || str(m.text), attached = Array.isArray(m.attachments) ? m.attachments : [], tail = names(m.files);
      const content = [said, ...papers, ...attached.map(a => str(a?.extracted_content) ? `[Attached: ${str(a.file_name) || "text"}]\n${a.extracted_content}` : names([a])[0] || ""), ...tail].join("\n\n");
      return { role: role(m), content, thinking: think.join("\n\n"), ...(attached.some(a => a?.extracted_content) && { display: [said, ...names(attached.map(a => a.file_name || "text")), ...tail].join("\n\n") }) };
    });
    return chat("Another assistant", c.uuid, c.name, when(c.updated_at ?? c.created_at), messages);
  }

  function grok(c) {
    const info = c.conversation || {}, list = c.responses.map(r => r?.response || r).filter(isObj), id = r => r._id ?? r.id ?? r.response_id, parent = r => r.parent_response_id;
    const linked = list.length > 1 && list.slice(1).every(r => id(r) && parent(r));
    const path = linked ? branch(new Map(list.map(r => [id(r), r])), id(list.at(-1)), parent) : list;
    return chat("Grok", info.id || info.conversation_id, info.title, when(info.modify_time ?? info.create_time), path.map(r => ({ role: role(r), content: [text(r.message ?? r.content), ...names(r.file_attachments)].join("\n\n"), thinking: str(r.thinking_trace) })));
  }

  /* Reasoning written into the reply itself, as local programs do. */
  function apart(m) {
    if (m.role !== "assistant" || !m.content) return m;
    const think = [m.thinking || ""];
    m.content = m.content.replace(/<details type="reasoning"[^>]*>([\s\S]*?)<\/details>|<think>([\s\S]*?)<\/think>/g, (_, a, b) => { think.push((a ? a.replace(/<summary>[\s\S]*?<\/summary>/, "").replace(/^(>|&gt;) ?/gm, "") : b).trim()); return ""; });
    m.thinking = think.filter(Boolean).join("\n\n");
    return m;
  }
  function openWebUi(c) {
    const h = c.chat.history, byId = new Map(Object.entries(h?.messages || {})), list = byId.size ? branch(byId, h.currentId, m => m.parentId) : c.chat.messages || [];
    return chat("Open WebUI", c.id, c.title || c.chat.title, when(c.updated_at ?? c.timestamp ?? c.created_at), list.map(m => apart({ role: role(m), content: [text(m.content), ...names(m.files)].join("\n\n") })));
  }
  function lmStudio(c) {
    const messages = c.messages.map(m => {
      const v = m.versions?.[m.currentlySelected || 0] || {}, think = [], said = [];
      for (const s of v.type === "multiStep" ? v.steps || [] : [v]) if (s?.content) (s.style?.type === "thinking" ? think : said).push(text(s.content));
      return apart({ role: role(v), content: said.join("\n\n"), thinking: think.join("\n\n") });
    });
    return chat("LM Studio", c.createdAt ? "lm" + c.createdAt : "", c.name, when(c.assistantLastMessagedAt ?? c.userLastMessagedAt ?? c.createdAt), messages);
  }
  function aiStudio(c, name) { return chat("Google AI Studio", "", name, 0, c.chunkedPrompt.chunks.map(k => ({ role: role(k), ...(k.isThought ? { thinking: text(k) } : { content: text(k) }) }))); }

  /* Google keeps single questions with their answers. Those of one conversation are put together by
     its address where that is given, and otherwise when less than half an hour lies between them. */
  function gemini(items) {
    const groups = new Map();
    let last = 0, gap = 0;
    for (const i of items.filter(i => i.asked && i.time).sort((a, b) => a.time - b.time)) {
      const id = /gemini\.google\.com\/(?:u\/\d+\/)?app\/(\w+)/.exec(i.url || "")?.[1];
      if (i.time - last > 1800) gap = i.time;
      last = i.time;
      const k = id || "g" + gap;
      if (!groups.has(k)) groups.set(k, []);
      groups.get(k).push(i);
    }
    return [...groups].map(([k, g]) => chat("Gemini", k, "", g.at(-1).time, g.flatMap(i => [{ role: "user", content: i.asked }, { role: "assistant", content: i.answer }])));
  }
  const ASKED = /^(?:Prompted|Said|Asked|You said|Eingegebener Prompt|Prompt|Pregunta|Peticion|Solicitud)\s*:?\s+/i;
  const isActivity = x => isObj(x) && typeof x.title === "string" && (/gemini|bard/i.test(str(x.header)) || (x.products || []).some?.(p => /gemini|bard/i.test(p)));
  function activity(list) {
    return gemini(list.filter(isActivity).map(x => {
      const answer = (Array.isArray(x.safeHtmlItem) ? x.safeHtmlItem : [x.safeHtmlItem]).map(h => fromHtml(str(h?.html) || str(h))).filter(Boolean).join("\n\n");
      const files = names(x.attachedFiles);
      return { asked: answer || ASKED.test(x.title) ? [x.title.replace(ASKED, ""), ...files].join("\n\n") : "", answer, time: when(x.time), url: str(x.titleUrl) };
    }));
  }
  function activityPage(html) {
    const doc = new DOMParser().parseFromString(html, "text/html"), items = [];
    for (const cell of doc.querySelectorAll(".outer-cell")) {
      const box = [...cell.querySelectorAll(".content-cell")].find(c => c.textContent.trim());
      if (!box || !/gemini|bard/i.test(cell.querySelector(".header-cell, .mdl-typography--title")?.textContent || "gemini")) continue;
      const nodes = [...box.childNodes], line = n => n.textContent.replace(/[\u00a0\u202f]/g, " ").trim();
      const at = nodes.findIndex(n => n.nodeType === 3 && /\d{1,2}[:.]\d{2}[:.]\d{2}/.test(line(n)) && line(n).length < 60);
      if (at < 1) continue;
      const rest = doc.createElement("div"); rest.append(...nodes.slice(at + 1));
      const asked = nodes.slice(0, at).map(n => n.nodeName === "BR" ? "\n" : n.textContent).join("").replace(/\u00a0/g, " ").trim(), answer = fromDom(rest);
      const day = line(nodes[at]).replace(/\s[A-Z]{3,5}$/, "");
      if (isNaN(Date.parse(day))) throw new Error("The dates in this Gemini page are in a form I cannot read. In Google Takeout, choose JSON instead of HTML for My Activity.");
      if (answer || ASKED.test(asked)) items.push({ asked: asked.replace(ASKED, ""), answer, time: Date.parse(day) / 1000, url: box.querySelector("a[href*='gemini.google.com']")?.href });
    }
    return gemini(items);
  }

  /* Web text to Markdown. Parsing this way runs no scripts and loads no pictures. */
  function fromHtml(html) { return typeof DOMParser === "undefined" ? html.replace(/<[^>]+>/g, "") : fromDom(new DOMParser().parseFromString(html, "text/html").body); }
  function fromDom(root) {
    const kids = (n, list) => [...n.childNodes].map(c => walk(c, list)).join("");
    function walk(n, list = "") {
      if (n.nodeType === 3) return n.textContent.replace(/\s+/g, " ");
      if (n.nodeType !== 1) return "";
      const t = n.nodeName;
      if (/^(SCRIPT|STYLE)$/.test(t)) return "";
      if (t === "BR") return "\n";
      if (t === "HR") return "\n\n---\n\n";
      if (t === "IMG") return "[Picture]";
      if (t === "PRE") return `\n\n${fence("", n.textContent)}\n\n`;
      if (t === "CODE") return "`" + n.textContent + "`";
      if (/^(B|STRONG)$/.test(t)) { const s = kids(n).trim(); return s ? `**${s}**` : ""; }
      if (/^(I|EM)$/.test(t)) { const s = kids(n).trim(); return s ? `*${s}*` : ""; }
      if (/^H[1-6]$/.test(t)) return `\n\n${"#".repeat(+t[1])} ${kids(n).trim()}\n\n`;
      if (t === "A") { const h = n.getAttribute("href") || "", s = kids(n).trim(); return /^https?:/.test(h) && s && s !== h ? `[${s}](${h})` : s; }
      if (/^[OU]L$/.test(t)) { let i = +n.getAttribute("start") || 1; return (list ? "\n" : "\n\n") + [...n.children].map(c => `${list}${t === "OL" ? `${i++}.` : "-"} ${walk(c, list + "  ").trim()}`).join("\n") + (list ? "" : "\n\n"); }
      if (t === "TABLE") { const r = [...n.querySelectorAll("tr")].map(r => `| ${[...r.children].map(c => kids(c).trim().replace(/\s+/g, " ")).join(" | ")} |`); r.splice(1, 0, `|${" --- |".repeat(n.querySelector("tr")?.children.length || 1)}`); return `\n\n${r.join("\n")}\n\n`; }
      return /^(P|DIV|SECTION|ARTICLE|BLOCKQUOTE)$/.test(t) ? `${list ? "" : "\n\n"}${kids(n, list)}${list ? "" : "\n\n"}` : kids(n, list);
    }
    return walk(root).replace(/[ \t]+\n/g, "\n").replace(/\n[ \t]+(?![-\d ])/g, "\n").replace(/\n{3,}/g, "\n\n").trim();
  }

  const isTalk = a => Array.isArray(a) && a.some(m => isObj(m) && role(m) && (text(m) || m.content === ""));
  function plain(list, c = {}, name = "") {
    const time = Math.max(0, ...list.map(m => when(m?.createdAt ?? m?.created_at ?? m?.create_time ?? m?.timestamp)));
    return chat(str(c.source) || "Another assistant", c.id || c.uuid || c.conversation_id || list[0]?.chatId, c.title || c.name || name, when(c.updated_at ?? c.updatedAt ?? c.created_at ?? c.createdAt ?? c.create_time) || time,
      list.filter(isObj).map(m => { const think = []; const content = text(m.content ?? m.text ?? m.value ?? m.message ?? m.parts, think); return apart({ role: role(m), content, thinking: think.join("\n\n") || str(m.reasoning_content) || str(m.reasoning) }); }));
  }

  function fromData(x, name = "", depth = 0) {
    if (depth > 4) return [];
    if (Array.isArray(x)) {
      if (x.some(isActivity)) return activity(x);
      if (isTalk(x)) return [plain(x, {}, name)];
      return x.flatMap(c => { try { return fromData(c, "", depth + 1); } catch { return []; } });
    }
    if (!isObj(x)) return [];
    if (isObj(x.mapping)) return [mapped(x)];
    if (Array.isArray(x.chat_messages)) return [chatMessages(x)];
    if (Array.isArray(x.responses)) return [grok(x)];
    if (isObj(x.chat) && (x.chat.history || x.chat.messages)) return [openWebUi(x)];
    if (Array.isArray(x.chunkedPrompt?.chunks)) return [aiStudio(x, name)];
    if (Array.isArray(x.messages) && x.messages.some(m => Array.isArray(m?.versions))) return [lmStudio(x)];
    for (const k of ["messages", "conversations", "conversation", "history", "turns"]) if (isTalk(x[k])) return [plain(x[k], x, name)];
    for (const k of ["conversations", "chats", "data", "items", "threads"]) if (Array.isArray(x[k])) return fromData(x[k], name, depth + 1);
    return [];
  }

  /* A chat copied or saved as text: turns start with a name and a colon, or a heading that is just a name. */
  const TURN = /^\s*(#{1,6}\s*)?([*_]{2})?\s*(you|user|human|me|prompt|assistant|ai|bot|model|response|answer|chatgpt|gpt[-\w.]*|gemini|bard|copilot|grok|deepseek)( said)?\s*(:)?\s*([*_]{2})?\s*(:)?\s*(.*)$/i;
  function fromText(s, name = "") {
    const turns = [];
    let code = false, title = "";
    for (const line of s.replace(/\r\n?/g, "\n").split("\n")) {
      if (/^\s*```/.test(line)) code = !code;
      const m = !code && TURN.exec(line), marked = m && (m[5] || m[7] || ((m[1] || (m[2] && m[6])) && !m[8]));
      if (marked) turns.push({ role: /^(you|user|human|me|prompt)$/i.test(m[3]) ? "user" : "assistant", content: m[8] });
      else if (turns.length) turns.at(-1).content += "\n" + line;
      else title ||= /^#\s+(.+)/.exec(line)?.[1] || "";
    }
    if (!turns.some(t => t.role === "user") || !turns.some(t => t.role === "assistant")) return [];
    return [chat("Another assistant", "", title || name, 0, turns.map(apart))];
  }

  function fromFile(name, s) {
    s = s.replace(/^\ufeff/, "");
    const base = name.replace(/^.*\//, "").replace(/\.(conversation\.)?\w+$/, "");
    let found = null;
    if (/^\s*[[{]/.test(s)) {
      try { found = fromData(JSON.parse(s), base); }
      catch { const rows = []; for (const l of s.split("\n")) if (l.trim()) try { rows.push(JSON.parse(l)); } catch { } found = rows.length ? fromData(rows, base) : null; }
    } else if (/^\s*</.test(s)) found = activityPage(s);
    return (found ?? fromText(s, base)).filter(Boolean);
  }

  /* ---- zip files, read in place: an export may hold gigabytes of pictures that are not needed ---- */
  async function unzip(file) {
    const read = async (at, n) => new DataView(await file.slice(at, at + n).arrayBuffer()), bad = () => new Error("This zip file is damaged or not complete.");
    const from = Math.max(0, file.size - 65557), tail = await read(from, 65557);
    let e = tail.byteLength - 22;
    while (e >= 0 && tail.getUint32(e, true) !== 0x06054b50) e--;
    if (e < 0) throw bad();
    let size = tail.getUint32(e + 12, true), at = tail.getUint32(e + 16, true);
    if ((at === 0xffffffff || size === 0xffffffff || tail.getUint16(e + 10, true) === 0xffff) && e >= 20 && tail.getUint32(e - 20, true) === 0x07064b50) {
      const big = await read(Number(tail.getBigUint64(e - 12, true)), 56);
      size = Number(big.getBigUint64(40, true)); at = Number(big.getBigUint64(48, true));
    }
    const dir = await read(at, size), out = [];
    for (let p = 0; p + 46 <= dir.byteLength;) {
      if (dir.getUint32(p, true) !== 0x02014b50) throw bad();
      const n = dir.getUint16(p + 28, true), extra = dir.getUint16(p + 30, true), note = dir.getUint16(p + 32, true);
      const f = { name: new TextDecoder().decode(new Uint8Array(dir.buffer, p + 46, n)), locked: dir.getUint16(p + 8, true) & 1, how: dir.getUint16(p + 10, true), packed: dir.getUint32(p + 20, true), size: dir.getUint32(p + 24, true), at: dir.getUint32(p + 42, true) };
      for (let x = p + 46 + n, end = x + extra; x + 4 <= end;) {
        const id = dir.getUint16(x, true), len = dir.getUint16(x + 2, true);
        if (id === 1) { let y = x + 4; for (const k of ["size", "packed", "at"]) if (f[k] === 0xffffffff && y + 8 <= end) { f[k] = Number(dir.getBigUint64(y, true)); y += 8; } }
        x += 4 + len;
      }
      f.text = async () => {
        if (f.locked) throw new Error("This zip file has a password. Unpack it first, then choose the files in it.");
        const h = await read(f.at, 30);
        if (h.byteLength < 30 || h.getUint32(0, true) !== 0x04034b50) throw bad();
        const start = f.at + 30 + h.getUint16(26, true) + h.getUint16(28, true), data = file.slice(start, start + f.packed);
        if (f.how !== 0 && f.how !== 8) throw new Error("This zip file is packed in a way I cannot read. Unpack it first, then choose the files in it.");
        return new Response(f.how ? data.stream().pipeThrough(new DecompressionStream("deflate-raw")) : data).text();
      };
      out.push(f);
      p += 46 + n + extra + note;
    }
    return out;
  }

  /* All chats in these files, newest first. */
  async function open(list, progress = () => { }) {
    const chats = new Map(), problems = [];
    const take = async (name, get) => {
      progress(name);
      await new Promise(r => setTimeout(r));
      try { for (const c of fromFile(name, await get())) { const k = `${c.source}:${c.key}`; if (!(chats.get(k)?.messages.length > c.messages.length)) chats.set(k, c); } }
      catch (e) { problems.push(`${name}: ${e instanceof RangeError || /string length|allocation/i.test(e.message) ? "This file is too big for the browser." : e.message}`); }
    };
    for (const f of list) {
      const zip = /\.(zip|dms)$/i.test(f.name) || new TextDecoder().decode(await f.slice(0, 4).arrayBuffer()) === "PK\x03\x04";
      if (!zip) { await take(f.webkitRelativePath || f.name, () => f.text()); continue; }
      try {
        const all = (await unzip(f)).filter(e => !/(^|\/)(__MACOSX|\.)/.test(e.name)), json = all.filter(e => /\.jsonl?$/i.test(e.name)), page = all.filter(e => /activity[^/]*\.html$/i.test(e.name));
        /* the same activity may be there twice; other programs export only text */
        for (const e of json.length ? json : page.length ? page : all.filter(e => /\.(md|txt)$/i.test(e.name))) await take(e.name, e.text);
        if (json.length && !chats.size) for (const e of page) await take(e.name, e.text);
      } catch (e) { problems.push(`${f.name}: ${e.message}`); }
    }
    return { chats: [...chats.values()].sort((a, b) => b.updated - a.updated).map(c => ({ ...c, id: id(`${c.source}:${c.key}`) })), problems };
  }
  /* The same chat always gets the same id, so it is not added twice. */
  function id(s) {
    let h = 0xcbf29ce484222325n;
    for (const b of new TextEncoder().encode(s)) h = BigInt.asUintN(64, (h ^ BigInt(b)) * 0x100000001b3n);
    return h.toString(16).padStart(16, "0");
  }
  return { open, fromFile };
})();
if (typeof module !== "undefined") module.exports = Import;
