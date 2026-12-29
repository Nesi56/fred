"use strict";
/* Reads chats exported from other assistants, here in the browser, so an export
   of any size works and nothing leaves this machine. Every chat becomes
   { source, key, title, updated, messages: [{ role, content, display?, thinking? }] }. */
