"use strict";
/* The readers for other assistants' exports. Run by test_fred.py, or: node tests/import_test.js ZIP... */
const assert = require("node:assert"), fs = require("node:fs"), Import = require("../ui/import.js");
const read = (x, name = "conversations.json") => Import.fromFile(name, typeof x === "string" ? x : JSON.stringify(x));
const turns = c => c.messages.map(m => `${m.role[0]}:${m.content}`);
const node = (id, parent, children, role, content, more = {}) => ({ [id]: { id, parent, children, message: role && { author: { role }, content: typeof content === "string" ? { content_type: "text", parts: [content] } : content, recipient: "all", metadata: {}, ...more } } });

