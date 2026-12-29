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

