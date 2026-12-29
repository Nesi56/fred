"use strict";
/* The readers for other assistants' exports. Run by test_fred.py, or: node tests/import_test.js ZIP... */
const assert = require("node:assert"), fs = require("node:fs"), Import = require("../ui/import.js");
const read = (x, name = "conversations.json") => Import.fromFile(name, typeof x === "string" ? x : JSON.stringify(x));
const turns = c => c.messages.map(m => `${m.role[0]}:${m.content}`);
const node = (id, parent, children, role, content, more = {}) => ({ [id]: { id, parent, children, message: role && { author: { role }, content: typeof content === "string" ? { content_type: "text", parts: [content] } : content, recipient: "all", metadata: {}, ...more } } });

const chatgpt = { title: "Ferry times", conversation_id: "g1", create_time: 1700000000.5, update_time: 1700000900.25, current_node: "f", mapping: {
  ...node("r", null, ["s"]), ...node("s", "r", ["a"], "system", ""), ...node("a", "s", ["b", "x"], "user", { content_type: "multimodal_text", parts: [{ content_type: "image_asset_pointer", asset_pointer: "file-service://1" }, "When does it go?"] }, { metadata: { attachments: [{ name: "map.png" }] } }),
  ...node("x", "a", [], "assistant", "An answer that was replaced"), ...node("b", "a", ["c"], "assistant", { content_type: "thoughts", thoughts: [{ summary: "Looking", content: "at the table" }] }),
  ...node("c", "b", ["d"], "assistant", { content_type: "code", text: "search('ferry')" }, { recipient: "web" }), ...node("d", "c", ["e"], "tool", "results"),
  ...node("e", "d", ["f"], "assistant", "At 6:52 \ue200cite\ue202turn0search1\ue201in the morning【4†source】."), ...node("f", "e", [], "assistant", { content_type: "text", parts: ['{"name":"Plan","type":"code/python","content":"print(1)"}'] }, { recipient: "canmore.create_textdoc" }) } };

const tests = {
  chatgpt() {
    const [c] = read([chatgpt, { id: "not a chat" }]);
    assert.deepEqual(turns(c), ["u:[Picture]\nWhen does it go?\n\n[Attached: map.png]", "a:At 6:52 in the morning.\n\n**Plan**\n```python\nprint(1)\n```"]);
    assert.equal(c.messages[1].thinking, "Looking\nat the table");
    assert.deepEqual([c.source, c.key, c.title, c.updated], ["ChatGPT", "g1", "Ferry times", 1700000900.25]);
    const lost = structuredClone(chatgpt); delete lost.current_node; lost.mapping.f.children = ["f"];
    assert.equal(read(lost).length, 1); /* a loop must not hang */
    const hidden = structuredClone(chatgpt); hidden.mapping.a.message.metadata.is_visually_hidden_from_conversation = true;
    assert.deepEqual(read([hidden]), []);
  },
  deepseek() {
    const f = (id, parent, children, fragments) => ({ [id]: { id, parent, children, message: fragments && { model: "m", fragments, files: [] } } });
    const [c] = read([{ id: "d1", title: "T", inserted_at: "2026-01-02T03:04:05.000+08:00", updated_at: "2026-01-02T04:04:05.000+08:00", mapping: { ...f("root", null, ["1"]), ...f("1", "root", ["2", "3"], [{ type: "REQUEST", content: "Q" }]), ...f("2", "1", [], [{ type: "RESPONSE", content: "old" }]), ...f("3", "1", [], [{ type: "THINK", content: "hm" }, { type: "SEARCH", results: [] }, { type: "RESPONSE", content: "A" }]) } }]);
    assert.deepEqual([c.source, turns(c), c.messages[1].thinking, c.updated], ["DeepSeek", ["u:Q", "a:A"], "hm", Date.parse("2026-01-01T20:04:05Z") / 1000]);
    const old = read([{ id: "d2", title: "T", mapping: { root: { id: "root", parent: null, children: ["1"], message: null }, 1: { id: "1", parent: "root", children: ["2"], message: { content: "Q" } }, 2: { id: "2", parent: "1", children: [], message: { content: "A", reasoning_content: "hm" } } } }]);
    assert.deepEqual([old[0].source, turns(old[0]), old[0].messages[1].thinking], ["DeepSeek", ["u:Q", "a:A"], "hm"]);
  },
  sender_and_pieces() {
    const chat = { uuid: "u1", name: "", updated_at: "2026-02-03T04:05:06Z", chat_messages: [
      { uuid: "1", sender: "human", text: "Read this", content: [{ type: "text", text: "Read this" }], attachments: [{ file_name: "a.txt", extracted_content: "forty two" }], files: [{ file_name: "b.png" }] },
      { uuid: "2", sender: "assistant", text: "", content: [{ type: "thinking", thinking: "let me see" }, { type: "text", text: "It says 42." }, { type: "tool_use", name: "artifacts", input: { title: "Note", content: "42" } }, { type: "tool_result", content: [{ type: "text", text: "OK" }] }] }] };
    const [c] = read([chat, { uuid: "u2", name: "empty", chat_messages: [] }]);
    assert.deepEqual(turns(c), ["u:Read this\n\n[Attached: a.txt]\nforty two\n\n[Attached: b.png]", "a:It says 42.\n\n**Note**\n```\n42\n```"]);
    assert.equal(c.messages[0].display, "Read this\n\n[Attached: a.txt]\n\n[Attached: b.png]");
    assert.deepEqual([c.title, c.messages[1].thinking], ["Read this", "let me see"]);
  },
  grok() {
    const r = (id, sender, message, parent) => ({ response: { _id: id, sender, message, parent_response_id: parent, create_time: { $date: { $numberLong: "1760000000000" } } } });
    const [c] = read({ conversations: [{ conversation: { id: "k1", title: "Rockets", modify_time: "2026-01-01T00:00:00Z" }, responses: [r("1", "human", "Hi"), r("2", "ASSISTANT", "first try", "1"), r("3", "assistant", "Hello", "1")] }], projects: [] });
    assert.deepEqual([c.source, c.title, turns(c)], ["Grok", "Rockets", ["u:Hi", "a:Hello"]]);
  },
  gemini() {
    const g = (title, time, html, more = {}) => ({ header: "Gemini Apps", title, time, products: ["Gemini Apps"], ...(html && { safeHtmlItem: [{ html }] }), ...more });
    const all = read([g("Prompted third", "2026-01-01T15:00:00Z", "<p>3</p>"), g("Prompted second", "2026-01-01T10:10:00Z", "<p>2</p>"), g("Used an app", "2026-01-01T10:05:00Z"), g("Prompted first", "2026-01-01T10:00:00Z", "<p>1</p>"),
      g("Prompted a", "2026-01-02T10:00:00Z", "A", { titleUrl: "https://gemini.google.com/app/abc123" }), g("Eingegebener Prompt b", "2026-01-05T10:00:00Z", "B", { titleUrl: "https://gemini.google.com/app/abc123" })], "MyActivity.json");
    assert.deepEqual(all.map(turns), [["u:first", "a:1", "u:second", "a:2"], ["u:third", "a:3"], ["u:a", "a:A", "u:b", "a:B"]]);
  },
  local_programs() {
    const [w] = read([{ id: "w1", title: "Web", updated_at: 1760000000, chat: { history: { currentId: "3", messages: { 1: { id: "1", parentId: null, role: "user", content: "Q" }, 2: { id: "2", parentId: "1", role: "assistant", content: "no" }, 3: { id: "3", parentId: "1", role: "assistant", content: '<details type="reasoning" done="true">\n<summary>Thought</summary>\n&gt; hm\n</details>\nA' } } } } }]);
    assert.deepEqual([w.source, turns(w), w.messages[1].thinking], ["Open WebUI", ["u:Q", "a:A"], "hm"]);
    const block = (text, style) => ({ type: "contentBlock", content: [{ type: "text", text }], ...(style && { style: { type: style } }) });
    const [l] = read({ name: "LM", createdAt: 1760000000000, messages: [{ versions: [{ type: "singleStep", role: "user", content: [{ type: "text", text: "old" }] }, { type: "singleStep", role: "user", content: [{ type: "text", text: "Q" }] }], currentlySelected: 1 }, { versions: [{ type: "multiStep", role: "assistant", steps: [block("hm", "thinking"), block("A"), { type: "debugInfoBlock" }] }], currentlySelected: 0 }] }, "17600.conversation.json");
    assert.deepEqual([l.source, l.title, turns(l), l.messages[1].thinking, l.updated], ["LM Studio", "LM", ["u:Q", "a:A"], "hm", 1760000000]);
  },
  plain_lists() {
    assert.deepEqual(turns(read({ messages: [{ role: "system", content: "S" }, { role: "user", content: [{ type: "text", text: "Q" }, { type: "image_url", image_url: {} }] }, { role: "assistant", content: "<think>hm</think>A" }] })[0]), ["u:Q\n[Picture]", "a:A"]);
    assert.deepEqual(turns(read([{ conversations: [{ from: "human", value: "Q" }, { from: "gpt", value: "A" }] }])[0]), ["u:Q", "a:A"]);
    assert.deepEqual(turns(read([{ role: "user", content: "Q", chatId: "m1", createdAt: "2026-01-01T00:00:00Z" }, { role: "assistant", content: "A" }], "chat-m1.json")[0]), ["u:Q", "a:A"]);
    assert.deepEqual(read('{"messages":[{"role":"user","content":"Q"},{"role":"assistant","content":"A"}]}\n{"messages":[{"role":"user","content":"R"},{"role":"assistant","content":"B"}]}\n', "x.jsonl").map(turns), [["u:Q", "a:A"], ["u:R", "a:B"]]);
    assert.deepEqual(turns(read({ chunkedPrompt: { chunks: [{ role: "user", text: "Q" }, { role: "model", text: "hm", isThought: true }, { role: "model", text: "A" }] } })[0]), ["u:Q", "a:A"]);
  },
  text() {
    assert.deepEqual(turns(read("# Trip\n\n**You:** Where to?\nAnd when?\n\n**ChatGPT:**\nThe island.\n```\nUser: not a turn\n```\n", "a.md")[0]), ["u:Where to?\nAnd when?", "a:The island.\n```\nUser: not a turn\n```"]);
    assert.deepEqual(turns(read("## User\n\nQ\n\n## Assistant\n\nYou can do that.\nYou decide.\n", "a.md")[0]), ["u:Q", "a:You can do that.\nYou decide."]);
    assert.deepEqual(turns(read("You said:\nQ\nChatGPT said:\nA", "a.txt")[0]), ["u:Q", "a:A"]);
    for (const s of ["", "Just some notes.\nYou and me.", "{ broken", "{}", "[]", "null", "[1,null,{\"mapping\":{}},{\"messages\":[null]},{\"responses\":[]},{\"chat\":{\"messages\":[]}}]"]) assert.deepEqual(read(s, "n.json"), [], s);
  },
  async files(zips) {
    const as = f => { const b = new Blob([fs.readFileSync(f)]); b.name = f; return b; };
    for (const z of zips) {
      const { chats, problems } = await Import.open([as(z)]);
      if (/broken/.test(z)) { assert.equal(chats.length, 0); assert.match(problems[0], /damaged/); continue; }
      assert.deepEqual(problems, []); assert.deepEqual(chats.map(c => c.title), ["Two", "One"], z);
      assert.ok(chats.every(c => /^[0-9a-f]{16}$/.test(c.id)));
      assert.deepEqual((await Import.open([as(z), as(z)])).chats.map(c => c.id), chats.map(c => c.id)); /* the same twice is still one */
    }
  },
};
(async () => { for (const [name, f] of Object.entries(tests)) { try { await f(process.argv.slice(2)); } catch (e) { console.error(name, e); process.exitCode = 1; } } })();
