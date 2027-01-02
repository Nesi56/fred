"""Tests for fred and fred-say. Standard library only.
Set FRED_BIN / FRED_SAY to test other builds, for example with sanitizers."""
import random, base64, http.client, http.server, io, json, os, re, shutil, socket, struct, subprocess, tempfile, threading, time, unittest, urllib.parse, wave, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FRED = os.environ.get("FRED_BIN", str(ROOT / "fred"))
SAY = os.environ.get("FRED_SAY", str(ROOT / "fred-say"))

def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0)); return s.getsockname()[1]

class Engine(http.server.BaseHTTPRequestHandler):
    """Replays scripted replies in the engine's streaming format."""
    script, seen, slow, vision, ctx, count, pages, own, unread = [], [], False, True, 32768, None, {}, False, 0
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path.startswith("/tarkh/") or self.path in ("/state", "/experts"):
            b = json.dumps(Engine.pages.get(self.path, {})).encode()
            self.send_response(200 if self.path in Engine.pages else 404); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b); return
        b = json.dumps({"data": [{"id": "test-model", "supports_vision": Engine.vision, "max_ctx": Engine.ctx, **({"engine": "fred"} if Engine.own else {})}]}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        asked = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.path == "/measure": # how much it would have to read, as Fred's own engine says it
            b = json.dumps({"read": Engine.unread(asked) if callable(Engine.unread) else Engine.unread, "known": 0, "per_second": 50}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b); return
        Engine.seen.append(asked)
        if Engine.script[:1] == ["REFUSE"]:
            Engine.script.pop(0); b = b'{"error":{"message":"stbi decode failed"}}'
            self.send_response(400); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b); return
        size = Engine.count(Engine.seen[-1]) if Engine.count else 0
        if size > Engine.ctx: # as Tarkh v2.4.3 says it
            b = json.dumps({"error": {"message": f"Prompt ({size} tokens) exceeds the available context size ({Engine.ctx} tokens)"}}).encode()
            self.send_response(400); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b); return
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        def ev(d): self.wfile.write(b"data: " + json.dumps(d).encode() + b"\n\n"); self.wfile.flush()
        def delta(d, fin=None): ev({"choices": [{"index": 0, "delta": d, "finish_reason": fin}]})
        try:
            delta({"role": "assistant"})
            step = Engine.script.pop(0) if Engine.script else "ok"
            if Engine.slow:
                for i in range(200): delta({"content": f"word {i} "}); time.sleep(0.05)
            if step == "THINK ONLY": step = {"think": "hmm"}
            full = isinstance(step, dict) and "full" in step # it reached its longest length
            if full: step = step["full"]
            if isinstance(step, dict):
                for i in range(0, len(step["think"]), 7): delta({"reasoning_content": step["think"][i:i + 7]})
                step = step.get("then", "")
            if isinstance(step, str):
                for i in range(0, len(step), 7): delta({"content": step[i:i + 7]})
                delta({}, "length" if full else "stop")
            else:
                if isinstance(step[0], str): delta({"content": step[0]}); step = step[1:] # said before the call
                for i, (name, args) in enumerate(step):
                    a = json.dumps(args) if not isinstance(args, str) else args
                    delta({"tool_calls": [{"index": i, "id": f"c{i}", "type": "function", "function": {"name": name, "arguments": ""}}]})
                    for k in range(0, len(a), 9): delta({"tool_calls": [{"index": i, "function": {"arguments": a[k:k + 9]}}]})
                delta({}, "length" if full else "tool_calls")
            speed = {"timings": {"prompt_n": 100, "prompt_ms": 2000, "predicted_n": 19, "predicted_ms": 2000, "predicted_per_second": 9.5}}
            ev({"choices": [], **speed}); ev({"choices": [], **speed, **({"usage": {"prompt_tokens": size, "completion_tokens": 5}} if size else {})}) # Tarkh says it twice, too
            self.wfile.write(b"data: [DONE]\n\n")
        except (BrokenPipeError, ConnectionResetError): pass

WORDS = "".join(f"word {i} " for i in range(200)) # what the slow engine writes first
STAMP = re.compile(r"\n\n\(Today is [^()]*\)")
def said(m): # without the day and time that Fred adds to every message, but with anything else he adds
    c = m["content"] if isinstance(m, dict) else m
    return STAMP.sub("", c) if isinstance(c, str) else c
PNG = b"\x89PNG\r\n\x1a\n" + bytes(range(250))
def seen_pictures(request): return [p["image_url"]["url"] for m in request["messages"] if isinstance(m["content"], list) for p in m["content"] if p["type"] == "image_url"]

class Server(unittest.TestCase):
    extra = []
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(); cls.port, ep = port(), port()
        cls.engine = http.server.ThreadingHTTPServer(("127.0.0.1", ep), Engine); cls.engine.daemon_threads = True
        threading.Thread(target=cls.engine.serve_forever, daemon=True).start()
        env = {**os.environ, "FRED_ENGINE_PORT": str(ep), "FRED_KEY": "k" * 20}
        cls.err = open(cls.dir + "/stderr", "w+")
        cls.proc = subprocess.Popen([FRED, "--port", str(cls.port), "--data", cls.dir + "/d", *cls.extra], env=env, stdout=subprocess.PIPE, stderr=cls.err, text=True)
        cls.banner = cls.proc.stdout.readline()
        cls.home = Path(cls.dir, "d/projects/Home")
    @classmethod
    def tearDownClass(cls):
        alive = cls.proc.poll() is None
        cls.proc.terminate(); cls.proc.wait(); cls.proc.stdout.close(); cls.engine.shutdown(); cls.engine.server_close()
        cls.err.seek(0); err = cls.err.read(); cls.err.close(); shutil.rmtree(cls.dir)
        assert alive and not err, "server crashed or complained: " + err
    def setUp(self): Engine.script, Engine.seen, Engine.slow, Engine.vision, Engine.ctx, Engine.count, Engine.pages, Engine.own, Engine.unread = [], [], False, True, 32768, None, {}, False, 0
    def req(self, method, url, body=None, headers=None, raw=False, **query):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        if query: url += "?" + urllib.parse.urlencode(query)
        if isinstance(body, dict): body = json.dumps(body)
        c.request(method, url, body, {"X-Fred": "1"} if headers is None else headers)
        r = c.getresponse(); b = r.read(); c.close()
        return (r.status, b, r) if raw else (r.status, json.loads(b) if r.getheader("Content-Type") == "application/json" else b)
    def chat(self, files=(), **kw): # an empty chat with files in it, as the page makes one when they come before the first message
        id = self.req("POST", "/api/chats", {"title": "x", **kw})[1]["id"]
        for name, data in dict(files).items(): self.assertEqual(self.req("PUT", "/api/file", data, chat=id, path=name)[0], 200)
        return id
    def own(self, chat): return Path(self.dir, "d/chats", chat if isinstance(chat, str) else chat[0][1]["id"]) # a chat's folder, by its id or by what send() gave
    def send(self, text, allow=None, stop_after=None, wrong=(), says=(), **kw):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("POST", "/api/send", json.dumps({"text": text, "project": "Home", **kw}), {"X-Fred": "1"})
        r, out, wrong, says = c.getresponse(), [], list(wrong), list(says)
        if r.status != 200: b = r.read(); c.close(); return r.status, json.loads(b)
        for line in r:
            if not line.startswith(b"data: "): continue
            e = json.loads(line[6:]); out.append((e["type"], e["data"]))
            if e["type"] == "approve": self.assertEqual(self.req("POST", "/api/approve", {"id": e["data"]["id"], "allow": bool(allow)})[0], 200)
            if e["type"] == "try": self.req("POST", "/api/tried", {"id": e["data"]["id"], "wrong": wrong.pop(0) if wrong else "", "says": says.pop(0) if says else ""}) # as the page does, when it has tried it
            if stop_after and len(out) == stop_after: self.req("POST", "/api/stop", {})
        c.close()
        return out

class TestChat(Server):
    def test_reply_is_streamed_and_saved(self):
        Engine.script = ["Hello **there**, naïve ☃ \U0001F600."]
        ev = self.send("Hi Fred")
        self.assertEqual("".join(d["text"] for t, d in ev if t == "text"), "Hello **there**, naïve ☃ \U0001F600.")
        self.assertEqual([d for t, d in ev if t == "speed"][0]["predicted_per_second"], 9.5)
        chat = ev[0][1]["id"]
        Engine.script = ["Again."]
        self.send("More", chat=chat)
        self.assertEqual([said(m) for m in Engine.seen[1]["messages"][1:]], ["Hi Fred", "Hello **there**, naïve ☃ \U0001F600.", "More"])
        saved = self.req("GET", "/api/chat", id=chat)[1]
        self.assertEqual([len(saved["messages"]), saved["title"]], [4, "Hi Fred"])
        self.assertIn(chat, [c["id"] for c in self.req("GET", "/api/chats")[1]])
        self.assertEqual(self.req("DELETE", "/api/chat", id=chat)[0], 200)
        self.assertEqual(self.req("GET", "/api/chat", id=chat)[0], 404)
    def test_he_knows_the_day_and_the_time(self):
        """He has no clock. Offline too: "what time is it" used to depend on Online being ticked."""
        Engine.script = ["Half past nine."]
        ev = self.send("what time is it?")
        sent = Engine.seen[0]["messages"][-1]["content"]
        now = time.strftime("(Today is %A %-d %B %Y. The time is %-I:%M %p.)")
        self.assertIn(now, sent)
        self.assertTrue(sent.startswith("what time is it?"))                 # what was typed comes first
        saved = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"][0]
        self.assertEqual(saved.get("display", saved["content"]), "what time is it?")  # the chat shows what was typed
    def test_files_put_on_a_message_are_read(self):
        """Attaching a file reads it, even when the message never names it: the other files of
        the chat are only brought in when the words match, which is no good for "read this"."""
        z = io.BytesIO()
        with zipfile.ZipFile(z, "w") as f: f.writestr("word/document.xml", "<w:p><w:t>The quarterly figure is 41 tonnes.</w:t></w:p>")
        chat = self.chat({"sent/report.docx": z.getvalue(), "sent/other.txt": "Nothing to do with it.\n"})
        Engine.script = ["41 tonnes."]
        ev = self.send("what does it say?", chat=chat, files=["sent/report.docx"])
        sent = Engine.seen[0]["messages"][-1]["content"]
        self.assertIn("The files the user put on this message", sent)
        self.assertIn("41 tonnes", sent)                                      # read, though nothing named it
        self.assertNotIn("Nothing to do with it", sent)                       # only what was put on the message
        self.assertEqual([d["files"] for t, d in ev if t == "sources"], [["sent/report.docx"]])
        saved = self.req("GET", "/api/chat", id=chat)[1]["messages"][0]
        self.assertEqual(saved.get("display"), "what does it say?")            # the chat shows what was typed
        Engine.seen = []; Engine.script = ["ok"]
        self.send("and this?", chat=chat, files=["sent/nope.docx"])            # one that is not there
        self.assertIn("could not be read", Engine.seen[0]["messages"][-1]["content"])
        Engine.seen = []; Engine.script = ["ok"]
        self.send("and this?", chat=chat, files=["../../../../etc/passwd"])    # nothing outside the chat
        said = Engine.seen[0]["messages"][-1]["content"]
        self.assertIn("is not in this chat", said); self.assertNotIn("root:", said)
    def test_a_compiled_program_is_called_one(self):
        """He cannot read one, and says what it is rather than only that it is not text."""
        for name, start, known in (("tool", b"\x7fELF\x02\x01\x01\0", True), ("setup.exe", b"MZ\x90\0\x03\0\0\0", True), ("game", b"\xcf\xfa\xed\xfe\x07\0\0\1", True),
                                   ("app.apk", b"PK\3\4\x14\0\0\0", True), ("big", b"\x7fELF" + bytes(9 << 20), True), ("songs.zip", b"PK\3\4\x14\0\0\0", False), ("photo.raw", b"II*\0", False)):
            with self.subTest(name=name):
                Engine.seen = []; Engine.script = ["ok"]
                self.send("what does it do?", chat=self.chat({name: start + bytes(60)}), files=[name])
                got = Engine.seen[0]["messages"][-1]["content"]
                self.assertIn("could not be read", got)
                self.assertEqual("it is a compiled program" in got, known)
    def test_documents_reach_the_model(self):
        z = io.BytesIO()
        with zipfile.ZipFile(z, "w") as f: f.writestr("word/document.xml", "<w:p><w:t>The reactor code word is</w:t></w:p><w:p><w:t>marmalade &amp; toast.</w:t></w:p>")
        chat = self.chat({"docs/plan.docx": z.getvalue(), "fruit.txt": "Bananas are yellow.\n" * 200})
        ev = self.send("What is the code word for the reactor?", chat=chat)
        self.assertEqual([d["files"][0] for t, d in ev if t == "sources"], ["docs/plan.docx:1"])
        self.assertIn("marmalade & toast.", Engine.seen[0]["messages"][-1]["content"])
        self.send("Summarise fruit.txt please", chat=chat)
        self.assertIn("[fruit.txt]", Engine.seen[1]["messages"][-1]["content"])
        self.assertEqual({t["function"]["name"] for t in Engine.seen[0]["tools"]}, {"list_files", "search_files", "read_file", "write_file", "edit_file", "list_chats", "read_chat", "show_picture", "show_visual"})
    def test_a_single_digit_is_no_reason_to_bring_a_file(self):
        """An address in a question has a 0 and a 1 in it, and so does every table. What comes along has to be read, which takes time."""
        chat = self.chat({"planets.csv": "name,moons\nVenus,0\nEarth,1\nx,127\n"})
        brought = lambda text: [d["files"] for t, d in self.send(text, chat=chat) if t == "sources"]
        self.assertEqual([brought("show me http://10.0.0.1/red-panda.png"), brought("what is x?"), brought("how many moons has venus?")], [[], [["planets.csv:1"]], []]) # the third one: it is in the chat already
    @unittest.skipUnless(shutil.which("pdftotext"), "needs pdftotext")
    def test_pdf(self):
        text = b"BT /F1 24 Tf 72 700 Td (Quarterly marzipan report) Tj ET"
        objs = [b"<</Type/Catalog/Pages 2 0 R>>", b"<</Type/Pages/Kids[3 0 R]/Count 1>>", b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>",
                b"<</Length %d>>stream\n%s\nendstream" % (len(text), text), b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>"]
        pdf, off = b"%PDF-1.4\n", []
        for i, o in enumerate(objs, 1): off.append(len(pdf)); pdf += b"%d 0 obj%s endobj\n" % (i, o)
        x = len(pdf); pdf += b"xref\n0 6\n0000000000 65535 f \n" + b"".join(b"%010d 00000 n \n" % o for o in off) + b"trailer<</Size 6/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF" % x
        self.req("PUT", "/api/file", pdf, project="Home", path="q.pdf")
        self.assertIn(b"Quarterly marzipan report", self.req("GET", "/api/file", project="Home", path="q.pdf")[1])
        self.req("DELETE", "/api/file", project="Home", path="q.pdf")
    def test_stop_and_busy(self):
        Engine.slow = True
        res = {}
        t = threading.Thread(target=lambda: res.update(ev=self.send("long", stop_after=12))); t0 = time.time(); t.start(); time.sleep(0.3)
        busy = [c["id"] for c in self.req("GET", "/api/chats")[1] if c.get("state")]
        self.assertEqual(len(busy), 1); self.assertEqual(self.send("second", chat=busy[0])[0], 409)
        self.assertEqual(self.req("DELETE", "/api/chat", id=busy[0])[0], 409)
        t.join()
        self.assertLess(time.time() - t0, 6)
        self.assertEqual(res["ev"][-1][0], "done")

class TestFiles(Server):
    """What is put in a chat, and what Fred makes or shows there, belongs to that chat. A project is for Code mode."""
    def files(self, **where): return [f["path"] for f in self.req("GET", "/api/files", **where)[1]]
    def told(self, n=-1): return [m["content"] for m in Engine.seen[n]["messages"] if m["role"] == "tool"]
    def ask(self, *calls, text="go", **kw): # what he is told when he does these one after the other, and the events
        Engine.seen = []; Engine.script = [[c] for c in calls] + ["Done."]
        ev = self.send(text, **kw)
        return self.told()[-len(calls):], ev
    def test_a_file_is_in_its_own_chat_and_no_other(self):
        one, two = self.chat({"sent/notes.txt": "The boat is called Heron."}), self.chat({"sent/notes.txt": "The boat is called Plover.", "sent/two.txt": "2"})
        (self.home / "plan.txt").write_text("The boat is called Dipper.")
        self.assertEqual((self.files(chat=one), self.files(chat=two)), (["sent/notes.txt"], ["sent/notes.txt", "sent/two.txt"]))
        got, _ = self.ask(("list_files", {}), ("search_files", {"query": "boat"}), ("read_file", {"path": "sent/notes.txt"}), ("read_file", {"path": "plan.txt"}), ("read_file", {"path": "../" + two + "/sent/two.txt"}), chat=one)
        self.assertEqual(got[0], "sent/notes.txt (25 bytes)\n")
        self.assertIn("Heron", got[1]); self.assertNotIn("Plover", got[1]); self.assertNotIn("Dipper", got[1])
        self.assertIn("Heron", got[2]); self.assertIn("no such file", got[3]); self.assertIn("outside", got[4])
        Engine.script = ["Plover."]; ev = self.send("What does notes.txt say?", chat=two)
        self.assertEqual([d["files"] for t, d in ev if t == "sources"], [["sent/notes.txt"]]); self.assertIn("Plover", Engine.seen[-1]["messages"][-1]["content"])
        self.assertEqual(self.req("GET", "/api/chat", id=two)[1].get("project"), None)
        (self.home / "plan.txt").unlink()
    def test_what_he_is_asked_for_is_made_in_the_chat(self):
        """Without asking first: there is nothing in there but what this chat is about."""
        got, ev = self.ask(("write_file", {"path": "planets.csv", "content": "name,moons\nMars,2\n"}), ("edit_file", {"path": "planets.csv", "old_text": "Mars,2", "new_text": "Mars,2\nEarth,1"}), text="make me a csv of the planets")
        self.assertEqual([t for t, d in ev if t == "approve"], [])
        self.assertEqual([d["made"] for t, d in ev if t == "result"], [["planets.csv"]] * 2)
        self.assertEqual((self.own(ev) / "planets.csv").read_text(), "name,moons\nMars,2\nEarth,1\n")
        self.assertFalse((self.home / "planets.csv").exists())
        chat = ev[0][1]["id"]; self.assertEqual(self.files(chat=chat), ["planets.csv"])
        self.assertEqual([m.get("made") for m in self.req("GET", "/api/chat", id=chat)[1]["messages"] if m["role"] == "tool"], [["planets.csv"]] * 2) # so the card is there when the chat is opened again
        for path in ("../x.txt", str(self.home / "x.txt"), "../../projects/Home/x.txt"): self.assertIn("outside", self.ask(("write_file", {"path": path, "content": "x"}), chat=chat)[0][0], path)
        self.assertIn("can be read, but not written", self.ask(("write_file", {"path": "report.docx", "content": "x"}), chat=chat)[0][0])
        self.assertIn("no tool called run_command", self.ask(("run_command", {"command": "touch no"}), chat=chat)[0][0]) # that is for Code mode
        self.assertEqual(self.files(chat=chat), ["planets.csv"])
    def test_what_the_user_gave_him_stays_as_it_is(self):
        chat = self.chat({"sent/list.txt": "tea\nmilk\nsugar\n", "sent/shop/js/main.js": "let n = 1;\n"}); read = lambda *files: [(self.own(chat) / f).read_text() for f in files]
        change = lambda a, b, path="sent/list.txt": ("edit_file", {"path": path, "old_text": a, "new_text": b})
        # Several changes at once are one piece of work, so they all go into one copy. Each had its own before, with that one change in it.
        Engine.seen, Engine.script = [], [[change("tea", "coffee"), change("milk", "oat milk"), change("wine", "beer"), change("sugar", "honey")], [("write_file", {"path": "sent/list.txt", "content": "salt\n", "append": True})], "Done."]
        ev = self.send("change these", chat=chat); got = [d["result"] for t, d in ev if t == "result"]
        self.assertEqual(read("sent/list.txt", "list.txt"), ["tea\nmilk\nsugar\n", "coffee\noat milk\nhoney\nsalt\n"]); self.assertEqual(self.files(chat=chat), ["list.txt", "sent/list.txt", "sent/shop/js/main.js"])
        self.assertIn("sent/list.txt stays as it is. This is done in a copy of it, list.txt: go on with that one.", got[0]); self.assertIn("old_text was not found", got[2])
        self.assertEqual([d.get("made") for t, d in ev if t == "result"], [["list.txt"], ["list.txt"], None, ["list.txt"], ["list.txt"]])
        # the next message begins with the original again
        got, ev = self.ask(change("milk", "rum"), change("none of it", "x"), change("milk", "milk"), change("n = 1", "n = 2", "sent/shop/js/main.js"), chat=chat)
        self.assertEqual(read("list.txt", "list-2.txt", "sent/list.txt", "shop/js/main.js"), ["coffee\noat milk\nhoney\nsalt\n", "tea\nrum\nsugar\n", "tea\nmilk\nsugar\n", "let n = 2;\n"])
        self.assertIn("nothing would change", got[2])
        # one that could not be done leaves no copy behind
        self.ask(change("nowhere", "x", "sent/shop/js/main.js"), chat=chat); self.assertEqual(self.files(chat=chat), ["list-2.txt", "list.txt", "sent/list.txt", "sent/shop/js/main.js", "shop/js/main.js"])
    def test_he_knows_the_lines_of_a_copy(self):
        chat = self.chat({"sent/game.js": "".join(f"let n{i} = {i};\n" for i in range(60))})
        got, _ = self.ask(("read_file", {"path": "sent/game.js"}), ("edit_file", {"path": "sent/game.js", "old_text": "n30 = 30", "new_text": "n30 = 31"}), ("read_file", {"path": "game.js"}), chat=chat)
        self.assertIn("let n59 = 59;", got[0]); self.assertIn("let n30 = 31;", got[1]); self.assertIn("has not changed: you have lines 1-60 above", got[2])
    def test_a_change_that_changes_nothing(self):
        """The small model took the number in front of a line for a mistake in the file. It "repaired" that, was told that the file is changed now, and read it again, forty times over."""
        table = "planet,km\nVenus,6052\nEarth,6371\nMars,3390\nJupiter,69911\n"; chat = self.chat({"planets.csv": table})
        round_ = [("read_file", {"path": "planets.csv"}), ("edit_file", {"path": "planets.csv", "old_text": "5\tJupiter,69911", "new_text": "Jupiter,69911"}), ("write_file", {"path": "planets.csv", "content": table})]
        Engine.own, Engine.seen, Engine.script = True, [], [[c] for c in round_ + round_[:2]] + ["Done."]
        ev = self.send("go", chat=chat); got = [d["result"] for t, d in ev if t == "result"]
        self.assertIn("Nothing has changed: planets.csv says exactly this already. A number in front of a line only counts the lines", got[1]); self.assertIn("Nothing has changed: planets.csv says exactly this already. Answer", got[2])
        self.assertEqual([x.split(":")[0] for x in got[3:]], ["Not run"] * 2); self.assertEqual([r.get("tool_choice") for r in Engine.seen], [None] * 5 + ["none"]) # after that he has no tools, and can only answer
        self.assertEqual((self.own(chat) / "planets.csv").read_text(), table); self.assertFalse(any(d.get("made") for t, d in ev if t == "result"))
        # a real change in between, and the same steps are worth taking again
        Engine.seen, Engine.script = [], [[c] for c in (round_[0], ("edit_file", {"path": "planets.csv", "old_text": "Mars,3390", "new_text": "Mars,3389"}), round_[0], round_[2], round_[0])] + ["Done."]
        ev = self.send("go", chat=chat); self.assertFalse([d["result"] for t, d in ev if t == "result" and "Not run" in d["result"]])
    def test_a_visual_nobody_asked_for(self):
        """Once he had looked into another chat, the small model answered "which key makes the car jump?" with a visual in two of three tries."""
        page = [("show_visual", {"title": "Car", "html": "<script>\n" + "".join(f"fred.slider('Speed {i * i}', 1, {i + 2}, {i % 2 + 1});\n" for i in range(40)) + "</script>"})]; chat = self.chat({"car.js": "const jump = 'KeyJ';\n"})
        def go(text, *script, **kw):
            Engine.seen, Engine.script = [], list(script); ev = self.send(text, **kw)
            return [(d["name"], d["arguments"], d["result"]) for t, d in ev if t == "result"], "".join(d["text"] for t, d in ev if t == "text")
        got, said = go("Which key makes the car jump in car.js?", page, "It is J.", chat=chat)
        self.assertEqual((got[0][:2], said), (("show_visual", "{}"), "It is J.")); self.assertIn("did not ask to see anything", got[0][2]); self.assertLess(len(json.dumps(Engine.seen[1]["messages"][-2:])), 500) # stopped as it began
        for text in ("How does a hash table work?", "Explain car.js to me", "Draw a chart of the numbers in planets.csv", "Make me a slider for the list", "How does a gearbox work?", "Show me the code as a diagram", "Plot the table"):
            with self.subTest(text=text): self.assertIn("It is in the chat now", go(text, page, "There.")[0][0][2])
        # he has one in front of him, so it may be about that
        there = self.chat({}); go("Draw a car", page, "There.", chat=there); self.assertIn("It is in the chat now", go("The words in it are wrong, use other text", page, "There.", chat=there)[0][0][2])
    def test_in_code_mode_the_copy_goes_into_the_project(self):
        other = self.chat({"race.js": "let speed = 88;\n"}); chat = self.chat({"sent/a.txt": "one\n"}, mode="code", project="Home")
        race = ("edit_file", {"path": f"chats/{other}/race.js", "old_text": "88", "new_text": "99"})
        for allow in (False, True):
            got, ev = self.ask(race, ("edit_file", {"path": "sent/a.txt", "old_text": "one", "new_text": "two"}), chat=chat, mode="code", allow=allow)
            self.assertEqual([(d["args"]["path"], d["args"]["of"]) for t, d in ev if t == "approve"], [("race.js", f"chats/{other}/race.js"), ("a.txt", "sent/a.txt")])
            self.assertEqual([(self.home / f).read_text() if (self.home / f).exists() else None for f in ("race.js", "a.txt")], ["let speed = 99;\n", "two\n"] if allow else [None, None], got)
        self.assertEqual(((self.own(other) / "race.js").read_text(), (self.own(chat) / "sent/a.txt").read_text()), ("let speed = 88;\n", "one\n"))
    def test_a_name_that_is_taken(self):
        chat = self.chat({"sent/photo.tar.gz": "1"})
        put = lambda **kw: self.req("PUT", "/api/file", "2", chat=chat, path="sent/photo.tar.gz", **kw)[1]["path"]
        self.assertEqual([put(new=1), put(new=1), put()], ["sent/photo.tar-2.gz", "sent/photo.tar-3.gz", "sent/photo.tar.gz"])
        self.assertEqual(len(self.files(chat=chat)), 3)
    def test_a_chat_that_begins_with_files(self):
        chat = self.req("POST", "/api/chats", {"title": "report.pdf"})[1]["id"]
        mine = lambda: [c for c in self.req("GET", "/api/chats")[1] if c["id"] == chat][0]
        self.assertEqual((mine()["title"], self.req("GET", "/api/chat", id=chat)[1]["messages"]), ("report.pdf", []))
        self.send("What is this about?", chat=chat); self.assertEqual(mine()["title"], "What is this about?") # its first message names it
        self.send("And that?", chat=chat); self.assertEqual(mine()["title"], "What is this about?")
        self.assertEqual(self.req("PUT", "/api/file", "x", chat="f" * 16, path="a.txt")[0], 404)   # there is no such chat
        self.assertEqual(self.req("GET", "/api/files", chat="../projects/Home")[0], 404)
    def test_a_deleted_chat_takes_its_files_along(self):
        chat = self.chat({"sent/a.txt": "a", "b.txt": "b"}); out = Path(self.dir, "outside"); out.mkdir(); (out / "keep.txt").write_text("keep")
        (self.own(chat) / "sent/link").symlink_to(out); (self.own(chat) / "one").symlink_to(out / "keep.txt")
        self.assertEqual(self.req("DELETE", "/api/chat", id=chat)[0], 200)
        self.assertFalse(self.own(chat).exists()); self.assertEqual((out / "keep.txt").read_text(), "keep") # a link goes, and what it leads to stays
    def test_to_keep_a_copy_elsewhere(self):
        data = b"<html><script>1</script>\0\xff"; chat = self.chat({"page.html": data})
        st, b, r = self.req("GET", "/api/file", raw=True, chat=chat, path="page.html", save=1)
        self.assertEqual((st, b, r.getheader("Content-Type"), r.getheader("Content-Disposition")), (200, data, "application/octet-stream", "attachment"))
        self.assertEqual(self.req("GET", "/api/file", chat=chat, path="gone.html", save=1)[0], 404)
    def test_files_on_a_message_in_code_mode(self):
        """They are in the chat and not in the project, and a command can reach them."""
        (self.home / "main.py").write_text("x = 1\n"); chat = self.chat({"sent/a b.csv": "tea,3\n"}, mode="code", project="Home")
        got, ev = self.ask(("run_command", {"command": 'cat "$CHAT_FILES/sent/a b.csv"; ls'}), ("list_files", {}), ("read_file", {"path": "sent/a b.csv"}), ("search_files", {"query": "tea"}), ("write_file", {"path": "new.py", "content": "y = 2\n"}),
                           chat=chat, mode="code", files=["sent/a b.csv"], allow=True)
        self.assertIn('"$CHAT_FILES/sent/a b.csv" is its path', Engine.seen[0]["messages"][-1]["content"]); self.assertIn("tea,3", Engine.seen[0]["messages"][-1]["content"])
        self.assertIn("tea,3\n", got[0]); self.assertIn("main.py", got[0]); self.assertNotIn("sent", got[0].split("tea,3")[1])
        self.assertRegex(got[1], r"(?s)main\.py .*\nNot in the project, but put in this chat:\nsent/a b\.csv"); self.assertIn("[sent/a b.csv, line 1]", got[3])
        self.assertEqual(((self.home / "new.py").read_text(), self.files(chat=chat)), ("y = 2\n", ["sent/a b.csv"])) # what he makes in Code mode goes into the project
        self.assertFalse([d for t, d in ev if "made" in d])
        for f in ("main.py", "new.py"): (self.home / f).unlink()
    def test_a_chat_about_code_keeps_its_project(self):
        self.req("POST", "/api/projects", {"name": "Boat"})
        ev = self.send("hi", mode="code", project="Boat"); chat = ev[0][1]["id"]; c = lambda: self.req("GET", "/api/chat", id=chat)[1]
        self.assertEqual((c()["mode"], c()["project"]), ("code", "Boat"))
        self.ask(("write_file", {"path": "w.txt", "content": "x\n"}), chat=chat, mode="code", project="Home", auto_edit=True)
        self.assertTrue(Path(self.dir, "d/projects/Boat/w.txt").is_file()); self.assertFalse((self.home / "w.txt").exists())
        self.assertEqual([x.get("project") for x in self.req("GET", "/api/chats")[1] if x["id"] == chat], ["Boat"])
        chat = self.send("hi")[0][1]["id"]; self.assertEqual((c()["mode"], c().get("project")), ("chat", None))
        self.send("now code", chat=chat, mode="code", project="Boat"); self.assertEqual((c()["mode"], c()["project"]), ("code", "Boat")) # it had none yet
    def test_a_project_is_deleted(self):
        where, names = Path(self.dir, "d/projects"), lambda: self.req("GET", "/api/projects")[1]
        gone = lambda **kw: self.req("DELETE", "/api/project", **kw)
        out = Path(self.dir, "elsewhere"); out.mkdir(); (out / "keep.txt").write_text("keep")
        for chats in "1", "":
            self.req("POST", "/api/projects", {"name": "Old"}); (where / "Old/src").mkdir(); (where / "Old/src/a.c").write_text("x"); (where / "Old/link").symlink_to(out)
            its, other = [self.send("hi", mode="code", project=p)[0][1]["id"] for p in ("Old", "Home")]; talk = self.send("hi")[0][1]["id"]
            self.req("PUT", "/api/file", "mine", chat=its, path="sent/a.txt")
            before = [c["id"] for c in self.req("GET", "/api/chats")[1]]
            self.assertEqual(len(self.req("GET", "/api/map", project="Old")[1]["runs"]), 1)
            self.assertEqual(gone(project="Old", chats=chats), (200, {}))
            self.assertFalse((where / "Old").exists()); self.assertEqual([p for p in where.iterdir() if p.name.startswith(".")], []); self.assertEqual((out / "keep.txt").read_text(), "keep")
            self.assertNotIn("Old", names()); self.assertEqual(self.req("GET", "/api/chat", id=other)[1]["project"], "Home"); self.assertEqual(self.req("GET", "/api/chat", id=talk)[0], 200)
            st, c = self.req("GET", "/api/chat", id=its)
            if chats: self.assertEqual((st, self.own(its).exists()), (404, False)); self.req("DELETE", "/api/chat", id=other)
            else: # it goes on as an ordinary chat, where it stood in the list, and with the files that are its own
                self.assertEqual((c["mode"], c.get("project"), len(c["messages"]), (self.own(its) / "sent/a.txt").read_text()), ("chat", None, 2, "mine"))
                self.assertEqual([x["id"] for x in self.req("GET", "/api/chats")[1]], before)
                self.assertEqual(self.send("and now?", chat=its)[-1][0], "done")
            self.req("POST", "/api/projects", {"name": "Old"}); self.assertEqual(self.req("GET", "/api/map", project="Old")[1]["runs"], []) # another of that name starts afresh
            self.assertEqual(gone(project="Old")[0], 200)
        for name in "Old", "", "../chats", ".", "..": self.assertEqual(gone(project=name)[0], 404, name)
        self.assertEqual(self.req("DELETE", "/api/project", headers={}, project="Home")[0], 403)
    def test_a_project_he_works_in_is_not_deleted(self):
        self.req("POST", "/api/projects", {"name": "Busy"}); got = []
        def run(): got.extend(self.send("count", mode="code", project="Busy"))
        Engine.slow = True; t = threading.Thread(target=run); t.start()
        while not got and not [c for c in self.req("GET", "/api/chats")[1] if c.get("project") == "Busy" and c.get("state")]: time.sleep(.01)
        st, why = self.req("DELETE", "/api/project", project="Busy", chats=1); self.assertEqual(st, 409); self.assertIn("at work in that project", why["error"])
        self.assertTrue(Path(self.dir, "d/projects/Busy").is_dir())
        self.req("POST", "/api/stop", {}); t.join(); Engine.slow = False
        self.assertEqual(self.req("DELETE", "/api/project", project="Busy", chats=1)[0], 200)
    def test_there_is_always_a_project(self):
        for p in self.req("GET", "/api/projects")[1]: self.assertEqual(self.req("DELETE", "/api/project", project=p)[0], 200)
        self.assertEqual((self.req("GET", "/api/projects")[1], self.req("GET", "/api/files", project="Home")), (["Home"], (200, [])))
        self.req("POST", "/api/projects", {"name": "Only"}); self.req("DELETE", "/api/project", project="Home"); self.assertEqual(self.req("GET", "/api/projects")[1], ["Only"])
        self.req("DELETE", "/api/project", project="Only"); self.assertEqual(self.req("GET", "/api/projects")[1], ["Home"])
    def test_he_is_told_the_same_whether_or_not_there_are_files(self):
        """The engine keeps what it read at the start of every chat. One other word in it, and a chat's first file would cost a minute."""
        for mode in "chat", "code":
            Engine.seen = []
            self.send("hello", mode=mode); self.send("hello", mode=mode, chat=self.chat({"sent/a.txt": "a", "pictures/a.png": PNG}, mode=mode, project="Home"))
            first, second = Engine.seen
            self.assertEqual((first["tools"], first["messages"][0]), (second["tools"], second["messages"][0]))

    def test_his_other_chats_and_their_files(self):
        """Asked about something from before, he looks there. Nothing in them can be changed from here."""
        def old(id, title, said, when, files=(), **kw):
            Path(self.dir, f"d/chats/{id}.json").write_text(json.dumps({"id": id, "title": title, "updated": str(when), "mode": "chat", "messages": [{"role": r, "content": c} for r, c in said], **kw}))
            for name, data in dict(files).items(): f = self.own(id) / name; f.parent.mkdir(parents=True, exist_ok=True); f.write_bytes(data)
        # newest of all, so that these are at the top of the list whatever other tests have left behind
        game, milk, bare = "aaaa0000aaaa0001", "bbbb0000bbbb0002", "cccc0000cccc0003"
        self.req("POST", "/api/projects", {"name": "Racer"}); Path(self.dir, "d/projects/Racer/main.js").write_text("let speed = 88;\n")
        old(game, "Racing game", [("user", "Build a racing car game"), ("assistant", "Here is the game loop in main.js.")], 9999999999991, {"sent/track.txt": b"Left, right, left."}, mode="code", project="Racer")
        old(milk, "Grocery list", [("user", "remind me to buy milk")], 9999999999992, {"list.txt": b"milk\n", "pictures/cow.png": PNG})
        old(bare, "Who I am", [("user", "I am Sam, and " + "word " * 900 + "I keep otters in the shed."), ("assistant", "Noted.")], 9999999999993)
        try:
            got, ev = self.ask(("list_chats", {}), text="continue the racing game"); me = ev[0][1]["id"]
            self.assertIn("leave them alone until the user refers to one", Engine.seen[0]["messages"][0]["content"])
            lines = got[0].split("\n"); self.assertRegex(lines[0], f'^{bare}: "Who I am", \\d+ .*, 1 message$'); self.assertTrue(lines[2].startswith(f'{milk}: "Grocery list"') and lines[2].endswith(", 1 message, 2 files"), lines[2])
            self.assertIn(f'{game}: "Racing game"', got[0]); self.assertNotIn(me, got[0])       # of every project, and this chat is not one of the others
            got, _ = self.ask(("list_chats", {"query": "otters shed"}), ("list_chats", {"query": "xylophone"}), ("read_chat", {"id": game}), ("read_chat", {"id": bare, "about": "otters"}), ("read_chat", {"id": "deadbeef"}), ("read_chat", {"id": me}), chat=me)
            self.assertIn("I keep otters in the shed.", got[0]); self.assertNotIn(game, got[0])  # the piece that fits, not the beginning
            self.assertIn('No other chat has "xylophone" in it', got[1]); self.assertIn(game, got[1])
            self.assertIn("about the project Racer", got[2]); self.assertIn("game loop in main.js", got[2])
            for f in (f"chats/{game}/sent/track.txt", f"chats/{game}/main.js"): self.assertIn(f, got[2]) # what was put in it, and its project
            self.assertIn("I keep otters in the shed.", got[3]); self.assertIn("there is no chat with that id", got[4]); self.assertIn("That is this chat", got[5])
            got, ev = self.ask(("read_file", {"path": f"chats/{game}/main.js"}), ("read_file", {"path": f"chats/{game}/sent/track.txt"}), ("show_picture", {"path": f"chats/{milk}/pictures/cow.png"}), ("read_file", {"path": f"chats/{milk}/../../settings.json"}), ("read_file", {"path": f"chats/{milk}/nope.txt"}), ("show_picture", {"path": f"chats/{milk}/list.txt"}), chat=me)
            self.assertIn("let speed = 88;", got[0]); self.assertIn("Left, right, left.", got[1]); self.assertEqual([d["pictures"] for t, d in ev if "pictures" in d and t == "result"], [["pictures/cow.png"]])
            self.assertEqual((self.own(me) / "pictures/cow.png").read_bytes(), PNG)              # shown here, so it is in this chat as well
            self.assertTrue(all(x.startswith("Error") for x in got[3:]), got[3:]); self.assertIn("read_file reads it", got[5])
            self.ask(("write_file", {"path": f"chats/{milk}/list.txt", "content": "rum\n"}), chat=me); self.assertEqual((self.own(milk) / "list.txt").read_text(), "milk\n")
            self.ask(("edit_file", {"path": f"chats/{game}/main.js", "old_text": "88", "new_text": "1"}), chat=me); self.assertEqual(Path(self.dir, "d/projects/Racer/main.js").read_text(), "let speed = 88;\n")
            self.assertEqual([(self.own(me) / f).read_text() for f in ("list.txt", "main.js")], ["rum\n", "let speed = 1;\n"]) # he was told that there is no such file, and went round in circles
            got, ev = self.ask(("edit_file", {"path": f"chats/{milk}/list.txt", "old_text": "milk", "new_text": "milk"}), ("write_file", {"path": f"chats/{milk}/new.txt", "content": "x\n"}), ("list_files", {"folder": f"chats/{milk}"}), ("list_files", {"folder": f"chats/{bare}/"}), ("list_files", {"folder": "chats"}), chat=me)
            self.assertIn("nothing would change", got[0]); self.assertIn("Nothing is put into another chat. It is here, as new.txt", got[1]); self.assertEqual((self.own(me) / "new.txt").read_text(), "x\n"); self.assertFalse((self.own(milk) / "new.txt").exists())
            self.assertIn(f"chats/{milk}/list.txt (5 bytes)", got[2]); self.assertEqual(got[3], "That chat has no files."); self.assertIn("read_chat names the files", got[4]); self.assertFalse((self.own(me) / "chats").exists())
            got, _ = self.ask(("list_chats", {"query": "racing"}), ("read_file", {"path": f"chats/{milk}/list.txt"}), mode="code"); self.assertIn("Racing game", got[0]); self.assertIn("milk", got[1]) # in Code mode too
        finally:
            for id in (game, milk, bare): self.req("DELETE", "/api/chat", id=id)

    def test_another_chat_is_looked_up_before_he_says_a_word(self):
        """Asked what he had been told about a garden, the small model made it all up: a chat, its number, and a garden in Scotland."""
        def looked(text, chat=None, **kw):
            Engine.seen, Engine.script = [], ["Well."]
            ev = self.send(text, chat=chat, **kw)
            return [(d["name"], json.loads(d["arguments"]).get("query")) for t, d in ev if t == "result"], ev
        _, ev = looked("I planted tomatoes in the garden today"); there = next(d["id"] for t, d in ev if t == "chat")
        got, ev = looked("What did I tell you about my garden?"); here = next(d["id"] for t, d in ev if t == "chat")
        self.assertEqual((got, len(Engine.seen)), ([("list_chats", "garden")], 1)) # the model has not been asked yet, and then it has it in front of it
        roles = [(m["role"], m["content"]) for m in Engine.seen[0]["messages"][-3:]]
        self.assertEqual([r for r, c in roles], ["user", "assistant", "tool"]); self.assertIn(f'{there}: "I planted tomatoes in the garden today"', roles[2][1])
        for text, want in (("In another chat you made me a CSV of the planets. Which planet in it is the largest?", "CSV planets largest"), ("in a seperate chat i asked you for a pancake list, what was on it", "pancake list"),
                           ("Continue the racing game we made", "racing game"), ("Do you remember the letter to my landlord?", "letter landlord"), ("I told you about my dog, what is it called?", "dog called"), ("open the chat about tomatoes", "tomatoes"),
                           ("Have I told you my name?", "name"), ("the one from before, but in blue", "blue"), ("look at my other chats and find the recipe", "recipe"), ("What did we talk about last time?", None)):
            with self.subTest(text=text): self.assertEqual(looked(text)[0], [("list_chats", want)])
        for text in ("Can you create a CSV of the planets", "Did you know that honey does not go bad?", "Remember that I like tea", "Write an app for other users to chat", "I made a cake and it fell, what did I do wrong?", "Is this chat saved?",
                     "My last job was awful, how do I write a letter about it?", "I told my boss that I quit, was that smart?", "Import my chats from ChatGPT", "Have you heard of the double slit experiment?", "we need a plan for the weekend"):
            with self.subTest(text=text): self.assertEqual(looked(text)[0], [])
        self.assertEqual(looked("What did I tell you about it?", here)[0], [])                        # that may well have been said right here
        self.assertEqual(looked("In the other chat you made a list", here)[0], [("list_chats", "list")])
        self.assertEqual(looked("Continue the racing game we made", mode="code")[0], [("list_chats", "racing game")])

class TestAgent(Server):
    def test_edit_needs_permission(self):
        f = self.home / "a.py"; f.write_text("x = 1\ny = 2\n"); f.chmod(0o755)
        edit = [("edit_file", {"path": "a.py", "old_text": "x = 1", "new_text": "x = 5"})]
        Engine.script = [edit, "ok"]
        ev = self.send("change x", allow=False, mode="code")
        self.assertEqual(f.read_text(), "x = 1\ny = 2\n")
        self.assertIn("refused", Engine.seen[1]["messages"][-1]["content"])
        Engine.script = [edit, "done"]
        self.send("change x", allow=True, mode="code")
        self.assertEqual((f.read_text(), f.stat().st_mode & 0o777), ("x = 5\ny = 2\n", 0o755))
        Engine.script = [[("edit_file", {"path": "a.py", "old_text": "y = 2", "new_text": "y = 3"})], "done"]
        ev = self.send("change y", mode="code", auto_edit=True)
        self.assertNotIn("approve", [t for t, _ in ev]); self.assertIn("y = 3", f.read_text())
    def test_he_is_never_told_to_use_a_tool_he_was_not_given(self):
        """The prompt line and the tool list must agree, or he writes the tool's name as text."""
        for kw in ({}, {"mode": "code"}, {"online": True}, {"mode": "code", "online": True}):
            Engine.seen = []; Engine.script = ["ok"]; self.send("hello", **kw)
            asked = Engine.seen[0]
            sent = {t["function"]["name"] for t in asked.get("tools", [])}
            prompt = asked["messages"][0]["content"]
            for tool in ("list_chats", "read_chat", "read_file", "write_file", "run_command", "web_search"):
                if tool in prompt: self.assertIn(tool, sent, f"{kw}: the prompt names {tool} but it was not sent")
            self.assertNotEqual(asked.get("tools"), [], f"{kw}: an empty tool list is broken JSON")
    def test_commands_and_parallel_calls(self):
        Engine.script = [[("write_file", {"path": "src/new.txt", "content": "héllo\n"}), ("run_command", {"command": "cat src/new.txt; pwd; exit 3"})], "done"]
        self.send("go", allow=True, mode="code")
        out = Engine.seen[1]["messages"][-1]["content"]
        self.assertIn("Exit code 3.\nhéllo", out); self.assertIn("projects/Home", out)
        Engine.script = [[("run_command", {"command": "sleep 60 & echo started"})], "done"]
        t = time.time(); self.send("bg", allow=True, mode="code"); self.assertLess(time.time() - t, 5)
        self.assertIn("started", Engine.seen[-1]["messages"][-1]["content"])
        Engine.script = [[("run_command", {"command": "touch no"})], "ok"]
        self.send("x", allow=False, mode="code", auto_edit=True); self.assertFalse((self.home / "no").exists())
    def test_bad_calls_do_no_harm(self):
        secret = Path(self.dir, "secret.txt"); secret.write_text("s3cret")
        (self.home / "link").symlink_to(self.dir); (self.home / "twice.txt").write_text("a a")
        calls = [("read_file", {"path": "../../../secret.txt"}), ("read_file", {"path": "link/secret.txt"}), ("read_file", {"path": str(secret)}), ("write_file", {"path": "link/evil", "content": "x"}),
                 ("edit_file", {"path": "twice.txt", "old_text": "a", "new_text": "b"}), ("read_file", "{broken"), ("nonsense", {}), ("write_file", {"path": "twice.txt"})]
        Engine.script = [calls, "ok"]
        self.send("x", allow=True, mode="code")
        got = [m["content"] for m in Engine.seen[1]["messages"] if m["role"] == "tool"]
        self.assertEqual(len(got), 8); self.assertTrue(all(g.startswith("Error") for g in got), got)
        self.assertFalse(Path(self.dir, "evil").exists()); self.assertEqual((self.home / "twice.txt").read_text(), "a a")
        (self.home / "link").unlink()
    def test_arguments_under_other_names(self):
        """After a few steps the model mixes up the names of its tools' arguments with those of other programs."""
        (self.home / "a.py").write_text("x = 1\ny = 2\n")
        Engine.script = [[("edit_file", {"file_path": "a.py", "old_string": "x = 1", "new_string": "x = 5"}), ("search_files", {"query_str": "y"}), ("list_files", {"path": "."}), ("edit_file", {"path": "a.py", "before": "y"}),
                          ("write_file", {"path": "a.py"}), ("edit_file", {"path": "a.py", "old": "", "new": "z"})], "ok"]
        ev = self.send("go", mode="code", auto_edit=True)
        got = [m["content"] for m in Engine.seen[1]["messages"] if m["role"] == "tool"]
        self.assertEqual((self.home / "a.py").read_text(), "x = 5\ny = 2\n"); self.assertIn("y = 2", got[1]); self.assertIn("a.py (", got[2])
        self.assertEqual(got[3:5], ["Error: old_text is missing. edit_file takes path, old_text, new_text.", "Error: content is missing. write_file takes path, content, append."]); self.assertIn("old_text is empty", got[5])
        self.assertEqual(json.loads([d for t, d in ev if t == "tool"][0]["arguments"]), {"path": "a.py", "old_text": "x = 1", "new_text": "x = 5"}) # the page shows it by the right names
    def test_going_in_circles(self):
        """Caught writing the same lines over and over, the model would go on for minutes, until its limit."""
        note = {"path": "n.md", "content": "The plan: \n" + "It says 5320?\n  Or does it say 5320?\n" * 120}
        Engine.script = [[("write_file", note)], [("write_file", {"path": "n.md", "content": "It says 5320."})], "Noted."]
        ev = self.send("go", mode="code", auto_edit=True)
        self.assertEqual([(self.home / "n.md").read_text(), len(Engine.seen)], ["It says 5320.", 3])
        call, answer = Engine.seen[1]["messages"][-2:]
        self.assertEqual([call["tool_calls"][0]["function"]["arguments"], answer["content"][:44], Engine.seen[1]["temperature"], Engine.seen[2]["temperature"]], ["{}", "Not run: you wrote the same lines over and o", 1.0, 0.6])
        Engine.script = [[("write_file", note)], [("write_file", {**note, "content": note["content"] * 2})], "not asked for"]; Engine.seen.clear()
        ev = self.send("go", mode="code", auto_edit=True); self.assertEqual(len(Engine.seen), 2); self.assertIn("kept repeating", str([d for t, d in ev if t == "error"]))
        Engine.script = [[("write_file", note)], [("write_file", {**note, "content": "0, " * 700})], "ok"] # more often is fine if it insists
        self.send("go", mode="code", auto_edit=True); self.assertEqual((self.home / "n.md").read_text(), "0, " * 700)
        Engine.script = ["So: é " + "so it is é. " * 200 + "The end."]
        ev = self.send("tell me"); chat = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"][-1]
        self.assertEqual([[d["text"] for t, d in ev if t == "cut"], chat["content"], chat["cut"]], [["So: é so it is é."], "So: é so it is é.", True])
        Engine.script = [{"think": "Wait. " * 400}, "It is."]
        ev = self.send("why", think="short"); self.assertEqual([d["text"] for t, d in ev if t == "text"], ["It is."])
        table = "".join(f"| {i} | - | - | - |\n" for i in range(200)) + "-" * 900 # long, but no circle
        Engine.script = [table]; self.assertEqual("".join(d["text"] for t, d in self.send("a table") if t == "text"), table)
    def test_windows_line_ends_stay(self):
        f = self.home / "w.txt"; f.write_bytes(b"one\r\ntwo\r\nthree\r\n")
        Engine.script = [[("read_file", {"path": "w.txt"}), ("edit_file", {"path": "w.txt", "old_text": "one\ntwo", "new_text": "1\n2\n2b"})], "ok"]
        self.send("go", mode="code", auto_edit=True)
        self.assertEqual([f.read_bytes(), Engine.seen[1]["messages"][-2]["content"]], [b"1\r\n2\r\n2b\r\nthree\r\n", "one\ntwo\nthree\n"])
        Engine.script = [[("write_file", {"path": "w.txt", "content": "a\nb\n"})], "ok"]
        self.send("go", mode="code", auto_edit=True); self.assertEqual(f.read_bytes(), b"a\r\nb\r\n")
    def test_chat_mode_cannot_change_things(self):
        (self.home / "k.txt").write_text("keep")
        Engine.script = [[("write_file", {"path": "k.txt", "content": "gone"}), ("run_command", {"command": "rm k.txt"})], "ok"]
        self.send("hello", allow=True)
        self.assertEqual((self.home / "k.txt").read_text(), "keep")
    def test_repeating_itself_is_caught(self):
        (self.home / "n.txt").write_text("")
        go = [("run_command", {"command": "echo x >> n.txt"})]
        Engine.script = [go] * 20
        ev = self.send("go", allow=True, mode="code")
        self.assertEqual((self.home / "n.txt").read_text(), "x\n"); self.assertIn("repeating", [d["text"] for t, d in ev if t == "error"][0]); self.assertEqual(len(Engine.seen), 5)
        read, edit = [("read_file", {"path": "n.txt"})], [("write_file", {"path": "n.txt", "content": "y"})]
        test = [("run_command", {"command": "cat n.txt"})]
        Engine.script = [read, test, edit, test, read, "ok"]; Engine.seen = []
        self.send("go", allow=True, mode="code")
        self.assertFalse([m for m in Engine.seen[-1]["messages"] if "Not run" in m["content"]])
    def test_empty_replies(self):
        Engine.script = ["THINK ONLY", "Here."]
        ev = self.send("go", mode="code", think="short")
        self.assertEqual("".join(d["text"] for t, d in ev if t == "text"), "Here.")
        self.assertEqual([r["messages"][-1]["content"] for r in Engine.seen], ["<think>", "<think></think>"])
        Engine.script = ["THINK ONLY"] * 9
        self.assertIn("empty", [d["text"] for t, d in self.send("go") if t == "error"][0])
    def test_thinking_effort(self):
        for think, word in (("short", "low"), ("long", "high")):
            Engine.script, Engine.seen = [[("list_files", {})], "ok"], []
            self.send("go", mode="code", think=think)
            for r in Engine.seen:
                self.assertEqual(r["messages"][0], {"role": "system", "content": f"Reasoning effort is set to {word}."}); self.assertEqual(r["messages"][1]["role"], "system")
                self.assertEqual(r["messages"][-1], {"role": "assistant", "content": "<think>"}); self.assertTrue(r["continue_final_message"])
        Engine.seen = []; self.send("go")
        self.assertFalse(Engine.seen[0]["chat_template_kwargs"]["enable_thinking"]); self.assertNotIn("Reasoning effort", json.dumps(Engine.seen))
    def test_thinking_does_not_make_the_engine_read_again(self):
        Engine.own = True # it goes on from what it has read, as long as each request begins with all of the one before
        (self.home / "keep.py").write_text("x = 1\n")
        Engine.script = [[("read_file", {"path": "keep.py"})], "THINK ONLY", "One.", "Two.", "Three."]
        chat = self.send("go", mode="code", think="long")[0][1]["id"]
        self.send("more", chat=chat, mode="code"); self.send("and", chat=chat, mode="code", think="short")
        self.assertEqual([r["reasoning_effort"] for r in Engine.seen], ["high", "high", "off", "off", "low"])
        for a, b in zip(Engine.seen, Engine.seen[1:]): self.assertEqual([b["messages"][:len(a["messages"])], b["tools"]], [a["messages"], a["tools"]])
        self.assertFalse([x for x in ("<think>", "Reasoning effort", "continue_final") if x in json.dumps(Engine.seen)])
    def test_long_file_is_paged(self):
        (self.home / "big.txt").write_text("".join(f"line {i} é\n" for i in range(1, 3000)))
        Engine.script = [[("read_file", {"path": "big.txt"}), ("read_file", {"path": "big.txt", "start": 2990})], "ok"]
        self.send("read", mode="code")
        a, b = [m["content"] for m in Engine.seen[1]["messages"] if m["role"] == "tool"]
        self.assertIn("read again with start=", a); self.assertLess(len(a), 7500); self.assertTrue(b.startswith("[from line 2990]\nline 2990 é\n"))
    def answers(self): return [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"]
    def test_nothing_is_read_twice(self):
        text = "".join(f"let v{i} = {i};\n" for i in range(1, 41))
        look = lambda path="t.js", **k: [("read_file", {"path": path, **k})]
        Engine.script = [[("write_file", {"path": "t.js", "content": text})], look(), look(), look(), "Done."]
        ev = self.send("go", mode="code", auto_edit=True); chat = ev[0][1]["id"]; got = self.answers()
        self.assertEqual(got[1], "t.js has not changed: you have lines 1-40 above, just as they are now.") # he wrote it himself
        self.assertTrue(got[2].startswith("1\tlet v1 = 1;\n")); self.assertEqual(got[2].count("\n"), 40) # he asks again, so he gets it
        self.assertIn("you already did exactly this", got[3]) # but not for ever
        (self.home / "t.js").write_text(text.replace("let v9 = 9;", "let nine = 9;"))
        Engine.script = [look("./t.js"), "Done."]
        self.send("I changed something", chat=chat, mode="code")
        self.assertEqual(self.answers()[-1], "[lines 1-6 have not changed, you have them above]\n7\tlet v7 = 7;\nlet v8 = 8;\nlet nine = 9;\n10\tlet v10 = 10;\nlet v11 = 11;\n[lines 12-40 have not changed, you have them above]\n")
        Engine.script = [[("edit_file", {"path": "t.js", "old_text": "let v20 = 20;", "new_text": "let twenty = 20;"})], look(), [("edit_file", {"path": "t.js", "old_text": "let v30 = 31;\nlet v31 = 31;", "new_text": "x"})], look(start=25, lines=8), "Done."]
        self.send("next", chat=chat, mode="code", auto_edit=True); got = self.answers()[-4:]
        self.assertRegex(got[0], r"^Updated t\.js \(\d+ bytes\)\. Now it says:\n18\tlet v18 = 18;\nlet v19 = 19;\n20\tlet twenty = 20;\nlet v21 = 21;\nlet v22 = 22;\n$")
        self.assertEqual(got[1], "t.js has not changed: you have lines 1-40 above, just as they are now.")
        self.assertIn("old_text was not found. The lines that come closest are:\n28\tlet v28 = 28;", got[2]); self.assertTrue(got[3].startswith("25\tlet v25 = 25;\nlet v26 = 26;")); self.assertEqual(got[3].count("\n"), 8) # after that he is shown it in full
        self.assertNotIn("saw", json.dumps(Engine.seen[-1])); self.assertEqual(len([m for m in self.req("GET", "/api/chat", id=chat)[1]["messages"] if m.get("saw")]), 1)
    def test_a_file_too_long_for_one_answer(self):
        """Half a file used to be saved as if it were all of it."""
        part = lambda *calls: {"full": list(calls)}
        Engine.script = [part(("write_file", {"path": "g/long.js", "content": "let a = 1;\nlet b = 2;\nfunction go() {\n  let c = "})), [("write_file", {"path": "g/long.js", "content": "  let c = 3;\n}\n", "append": True})], "Done."]
        ev = self.send("go", mode="code", allow=True); got = self.answers(); f = self.home / "g/long.js"
        self.assertEqual(f.read_text(), "let a = 1;\nlet b = 2;\nfunction go() {\n  let c = 3;\n}\n")
        self.assertIn("But this is only a part: your answer reached its longest length. The last line in the file is line 3:\nfunction go() {\nNow call write_file with the same path, append true", got[0]); self.assertNotIn("mistake", got[0])
        self.assertEqual(got[1], "Updated g/long.js (53 bytes). Now it says:\n2\tlet b = 2;\nfunction go() {\n  let c = 3;\n5\t}\n")
        self.assertEqual([[d["tool"], d["before"] if "before" in d else None, d["args"].get("append")] for t, d in ev if t == "approve"], [["write_file", None, None], ["write_file", None, True]]) # nothing of the file is taken away
        before = f.read_text() # other calls are of no use by halves, but what came before them is
        Engine.script = [part(("read_file", {"path": "g/long.js"}), ("edit_file", {"path": "g/long.js", "old_text": "let a = 1;", "new_text": "let a"})), part(("write_file", {"path": "g/x.js", "content": "one line"})), part(("run_command", {"command": "echo hi > g/no"})), "Done."]
        self.send("go", mode="code", auto_edit=True, allow=True); got = self.answers()
        self.assertTrue(got[0].startswith("1\tlet a = 1;")); self.assertEqual([g[:51] for g in got[1:]], ["Not run: your answer reached its longest length befo"[:51]] * 3)
        self.assertEqual([f.read_text(), (self.home / "g/x.js").exists(), (self.home / "g/no").exists()], [before, False, False])
        Engine.script = [{"full": "A long story"}]; ev = self.send("tell me"); self.assertEqual([t for t, d in ev if t in ("full", "error")], ["full"])
        self.assertTrue(self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"][-1]["full"]); shutil.rmtree(self.home / "g")
    def test_an_answer_may_be_as_long_as_there_is_room(self):
        Engine.ctx = 131072; self.send("hi"); self.assertEqual(Engine.seen[-1]["max_tokens"], 16384)
        Engine.ctx = 16384; self.send("hi"); self.assertTrue(12000 < Engine.seen[-1]["max_tokens"] < 16000, Engine.seen[-1]["max_tokens"])
        Engine.own = True; self.send("hi", think="long"); self.assertEqual([Engine.seen[-1][k] for k in ("reasoning_effort", "thinking_budget")], ["high", 4000])
        self.send("hi", think="short"); self.assertEqual([Engine.seen[-1][k] for k in ("reasoning_effort", "thinking_budget")], ["low", 1000])
    @unittest.skipUnless(shutil.which("node") and shutil.which("python3") and shutil.which("bash"), "needs node, python3 and bash")
    def test_mistakes_in_code_are_found_at_once(self):
        good = {"a.js": "import { b } from './b.js';\nexport const c = b(1);\n", "b.cjs": "const f = require('x');\nwith (f) { }\n", "wait.js": "const x = await fetch('/');\n", "view.js": "const v = <p>Hello</p>;\n", "c.py": "def f(x):\n    return x\n", "d.json": "{\"a\": [1, 2]}", "ts.json": "{\n  // a remark\n  \"a\": 1,\n}", "e.sh": "if true; then echo; fi\n",
                "f.html": "<script src=x.js></script>\n<script type=\"importmap\">{\"imports\": {}}</script>\n<script>let a = 1;</script>", "g.txt": "(((", "h.js": "", "i.css": "a { "}
        bad = {"a.js": ("import { b } from './b.js';\nexport const c = b(1;\n", "line 2: SyntaxError: missing ) after argument list\n    export const c = b(1;"), "b.js": ("let a = 1;\nfunction go() {\n", "line 3: SyntaxError: Unexpected end of input"), "c.py": ("def f(x):\n  y = (1,\n", "line 2: '(' was never closed\n    y = (1,"),
               "d.json": ("{\"a\": [1, 2}", "this is not valid JSON"), "e.sh": ("if true; then\n  echo\n", "line 3: syntax error"), "f.html": ("<html>\n<body>\n<script>\nlet a = 1;\nlet b = ];\n</script>", "line 5: SyntaxError: Unexpected token ']'\n    let b = ];")}
        Engine.script = [[("write_file", {"path": f"s/{p}", "content": c}) for p, c in list(good.items())[:8]], [("write_file", {"path": f"s/{p}", "content": c}) for p, c in list(good.items())[8:]], "Done."]
        self.send("go", mode="code", auto_edit=True); self.assertEqual([g for g in self.answers() if "mistake" in g], []); self.assertEqual(len(self.answers()), len(good))
        Engine.script = [[("write_file", {"path": f"s/{p}", "content": c[0]}) for p, c in bad.items()], [("edit_file", {"path": "s/b.js", "old_text": "function go() {", "new_text": "function go() { }"})], "Done."]
        self.send("go", mode="code", auto_edit=True); got = self.answers()
        for g, (p, c) in zip(got, bad.items()): self.assertIn("But it has a mistake in " + c[1], g, p)
        self.assertNotIn("mistake", got[-1]); shutil.rmtree(self.home / "s")
    def test_edits_that_are_not_copied_exactly(self):
        f = self.home / "e.js"; f.write_text("class Car {\n    go(dt) {\n        this.x += dt;\n    }\n}\nlet a = 1;\nlet b = 1;\nlet a = 1;\n")
        Engine.script = [[("edit_file", {"path": "e.js", "old_text": "go(dt) {\n    this.x += dt;", "new_text": "go(dt) {\n    this.x += dt * 2;"})], [("edit_file", {"path": "e.js", "old_text": "let a = 1;", "new_text": "let a = 2;"})], "Done."]
        ev = self.send("go", mode="code", allow=True)
        self.assertIn("        this.x += dt * 2;\n    }\n", f.read_text()) # it was only set in by less
        self.assertEqual([[d["args"]["old_text"], d["args"]["new_text"]] for t, d in ev if t == "approve"], [["    go(dt) {\n        this.x += dt;", "    go(dt) {\n        this.x += dt * 2;"]]) # the user is asked about what will really be done
        self.assertIn("more than once, at line 6, 8.", self.answers()[1])
    def test_a_question_does_not_bring_the_same_text_twice(self):
        chat = self.chat({"boat.txt": "The boat is called Heron.\nIt is blue.\n", "long.txt": "".join(f"The zebra number {i} sleeps.\n" for i in range(90))})
        Engine.script = ["Heron.", "Blue.", "Asleep.", "Still."]
        self.send("What does boat.txt say?", chat=chat); self.assertIn("The boat is called Heron.", Engine.seen[-1]["messages"][-1]["content"])
        self.send("Which colour, by boat.txt?", chat=chat); last = Engine.seen[-1]["messages"][-1]["content"]
        self.assertNotIn("Heron", last); self.assertIn("boat.txt has not changed: you have lines 1-2 above", last)
        self.send("What about the zebra sleeps?", chat=chat); first = Engine.seen[-1]["messages"][-1]["content"]; self.assertIn("The zebra number", first)
        ev = self.send("What about the zebra sleeps?", chat=chat); self.assertNotIn("The zebra number", Engine.seen[-1]["messages"][-1]["content"]); self.assertEqual([d for t, d in ev if t == "sources"], [])

def dense(request): return sum(len(m["content"] if isinstance(m["content"], str) else json.dumps(m["content"])) + len(json.dumps(m.get("tool_calls", ""))) for m in request["messages"]) # one token a byte: worse than any guess

class TestCompact(Server):
    """A chat that reaches the end of the context is summed up, not cut off or refused."""
    def summaries(self): return [r for r in Engine.seen if "write a summary that will replace everything above" in str(r["messages"][-1]["content"])]
    def test_long_chat_is_summed_up(self):
        chat, note = "", "SUMMARY: the user counts and likes marmalade."
        Engine.script = ["ok"] * 2 + [note, "fine"]
        for i in range(3):
            ev = self.send(f"{i} " + "x" * 30000, chat=chat); chat = ev[0][1]["id"]
        self.assertEqual([k for k, d in ev if k in ("compacting", "compacted")], ["compacting", "compacted"]); self.assertEqual("".join(d["text"] for k, d in ev if k == "text"), "fine")
        self.assertEqual(len(self.summaries()), 1); self.assertEqual(self.summaries()[0]["tools"] if "tools" in self.summaries()[0] else None, Engine.seen[0].get("tools"))
        self.assertEqual(self.summaries()[0]["messages"][:-1], Engine.seen[1]["messages"] + [{"role": "assistant", "content": "ok"}]) # the same start, so the engine need not read it again
        last = Engine.seen[-1]["messages"]
        self.assertEqual([m["role"] for m in last], ["system", "user"]); self.assertIn(note, last[0]["content"]); self.assertTrue(last[1]["content"].startswith("2 "))
        saved = self.req("GET", "/api/chat", id=chat)[1]["messages"]
        self.assertEqual(len(saved), 6); self.assertTrue(saved[0]["content"].startswith("0 ")); self.assertEqual(saved[4]["summary"], note)
        Engine.script = ["yes"]; self.send("more", chat=chat); last = Engine.seen[-1]["messages"]
        self.assertIn(note, last[0]["content"]); self.assertEqual([m["content"][:4] for m in last[1:]], ["2 xx", "fine", "more"])
    def test_the_engines_own_count_decides(self):
        Engine.count = lambda r: 100 * len(r["messages"]); Engine.ctx = 1048576
        ev = self.send("y" * 200000); chat = ev[0][1]["id"]
        self.assertEqual([d for k, d in ev if k == "context"], [{"used": 205, "of": 1048576}]); self.assertNotIn("compacting", [k for k, d in ev])
        self.assertNotIn("compacting", [k for k, d in self.send("z" * 200000, chat=chat)])
    def test_wrong_guess_recovers(self):
        Engine.count, chat = dense, ""
        for i in range(12):
            ev = self.send(f"{i} " + "7" * 6000, chat=chat); chat = ev[0][1]["id"]
            self.assertNotIn("error", [k for k, d in ev], ev); self.assertEqual("".join(d["text"] for k, d in ev if k == "text"), "ok")
        self.assertTrue(self.summaries())
    def test_a_long_chat_the_engine_no_longer_has(self):
        """It is not read again from the start: that can take an hour. Fred goes on from a short version."""
        Engine.own, measured = True, []
        def unread(r): measured.append(r); return 20000
        big = "".join(f"let v{i} = {i};\n" for i in range(400))
        Engine.script = [[("write_file", {"path": "g.js", "content": big})], [("run_command", {"command": "echo tested"}), ("edit_file", {"path": "g.js", "old_text": "no such", "new_text": "x"})], "I made the game. " + "".join(f"Detail {i}. " for i in range(700)),
                         "Second answer.", "Third.", "Fourth.", "Fifth.", "Sixth."]
        ev = self.send("Design me a racing game with three cars", mode="code", auto_edit=True, allow=True); chat = ev[0][1]["id"]
        ev = self.send("Make it faster", chat=chat, mode="code"); self.assertNotIn("shortened", [k for k, d in ev]) # the engine still has all of it
        Engine.unread = unread
        ev = self.send("Now add a timer", chat=chat, mode="code"); told = [d for k, d in ev if k == "shortened"]
        self.assertEqual([[d["tokens"], d["seconds"]] for d in told], [[20000, 400]])
        self.assertEqual(measured[0]["messages"][-1]["content"], "Second answer.") # the new question has to be read anyway, so it does not count
        last = Engine.seen[-1]["messages"]; text = last[1]["content"]
        self.assertEqual([m["role"] for m in last], ["system", "user", "user", "assistant", "user"]); self.assertEqual([m["content"] for m in last[2:]], ["Make it faster", "Second answer.", "Now add a timer"])
        self.assertEqual(last[0], Engine.seen[0]["messages"][0]) # the same instructions, so those are not read again either
        for part in ("User: Design me a racing game with three cars", "wrote g.js; ran `echo tested` (exit code 0)", "You: I made the game.", "[...]"): self.assertIn(part, text)
        for part in ("let v300", "no such"): self.assertNotIn(part, text)
        self.assertLess(len(text), 11000)
        saved = self.req("GET", "/api/chat", id=chat)[1]["messages"]
        self.assertIn("let v300", json.dumps(saved)); self.assertEqual([m.get("short") for m in saved if m.get("summary")], [20000]) # the chat itself is whole
        Engine.unread = 100; self.send("Thanks", chat=chat, mode="code")
        self.assertEqual(Engine.seen[-1]["messages"][:5], last) # it stays as it is while the engine has it
        self.assertEqual(self.req("POST", "/api/settings", {"long_chats": "nonsense"})[0], 400); self.assertEqual(self.req("POST", "/api/settings", {"long_chats": "whole"})[0], 200)
        try:
            Engine.unread = 20000; ev = self.send("And now?", chat=chat, mode="code"); self.assertNotIn("shortened", [k for k, d in ev])
            self.assertIn("let v300", json.dumps(Engine.seen[-1])); self.assertEqual(self.req("GET", "/api/settings")[1]["long_chats"], "whole")
        finally: self.req("POST", "/api/settings", {"long_chats": "short"})
        ev = self.send("Last one", chat=chat, mode="code"); self.assertIn("shortened", [k for k, d in ev])
    def test_smaller_context_than_before(self):
        chat = ""; Engine.ctx = 1048576; Engine.count = dense
        for i in range(10): chat = self.send(f"{i} " + "w " * 10000, chat=chat)[0][1]["id"]
        Engine.ctx, Engine.seen = 32768, []
        ev = self.send("and now?", chat=chat)
        self.assertNotIn("error", [k for k, d in ev], ev); self.assertGreater(len(self.summaries()), 1); self.assertEqual(Engine.seen[-1]["messages"][-1]["content"], "and now?")
    def test_in_the_middle_of_a_task(self):
        (self.home / "big.txt").write_text("".join(f"line {i} of a long file\n" for i in range(9000)))
        Engine.count = dense; step = [0]
        def play(r):
            if "write a summary" in str(r["messages"][-1]["content"]): Engine.script = ["Read some of big.txt."]
            elif step[0] < 12: Engine.script = [[("read_file", {"path": "big.txt", "start": 1 + 200 * step[0]})]]; step[0] += 1
            else: Engine.script = ["All read."]
            return dense(r)
        Engine.count = play
        ev = self.send("Read all of the big file", mode="code")
        self.assertNotIn("error", [k for k, d in ev], ev[-3:]); self.assertEqual("".join(d["text"] for k, d in ev if k == "text"), "All read."); self.assertTrue(self.summaries())
        for r in Engine.seen: # every result follows its call, and the question is never lost
            m = [x for x in r["messages"] if x["role"] != "system"]
            self.assertEqual(m[0]["role"], "user"); self.assertIn("Read all of the big file", m[0]["content"])
            for a, b in zip(m, m[1:]): self.assertTrue(b["role"] != "tool" or a.get("tool_calls") or a["role"] == "tool")
    def test_too_long_to_read_at_all(self):
        ev = self.send("q" * 300000)
        self.assertIn("longer than Fred can read", [d for k, d in ev if k == "error"][0]["text"])
    def test_useless_summary_does_not_end_the_chat(self):
        Engine.script = ["ok", "ok", "", "", " ", "", "still here"]; chat = ""
        for i in range(3): ev = self.send(f"{i} " + "x" * 30000, chat=chat); chat = ev[0][1]["id"]
        self.assertEqual("".join(d["text"] for k, d in ev if k == "text"), "still here"); self.assertIn("could not be summed up", Engine.seen[-1]["messages"][0]["content"])

class TestImport(Server):
    """Chats from other assistants. The browser reads the export (ui/import.js); the server keeps the chats."""
    chat = {"id": "00000000000000aa", "title": "Old chat", "source": "ChatGPT", "updated": 1700000000.5, "messages": [
        {"role": "user", "content": "My boat is called Heron.", "display": "Boat"}, {"role": "tool", "content": "x"}, {"role": "assistant", "content": "Nice.", "thinking": "hm", "tokens": 5, "summary": "x"}, {"role": "assistant", "content": ""}]}
    def put(self, **change): return self.req("POST", "/api/import", {**self.chat, **change})
    def test_import_and_go_on(self):
        self.assertEqual(self.put()[0], 200); self.assertEqual(self.put()[0], 409)
        c = self.req("GET", "/api/chat", id=self.chat["id"])[1]
        self.assertEqual(c["messages"], [{"role": "user", "content": "My boat is called Heron.", "display": "Boat"}, {"role": "assistant", "content": "Nice.", "thinking": "hm"}])
        self.assertEqual((c["title"], c["source"], c["updated"], c["mode"], c.get("project")), ("Old chat", "ChatGPT", "1700000000", "chat", None)); self.assertGreater(c["used"], 1500)
        Engine.script = ["Heron."]; self.send("What is my boat called?", chat=self.chat["id"])
        self.assertEqual([said(m) for m in Engine.seen[-1]["messages"][1:]], ["My boat is called Heron.", "Nice.", "What is my boat called?"])
    def test_refuses_what_is_not_a_chat(self):
        for change in ({"id": "../../etc/x"}, {"id": ""}, {"messages": []}, {"messages": "x"}, {"messages": [{"role": "assistant", "content": "a"}]}, {"messages": [{"role": "user", "content": {"a": 1}}]}):
            self.assertEqual(self.put(**{"id": "00000000000000bb", **change})[0], 400, change)
        self.assertEqual(self.req("POST", "/api/import", self.chat, headers={})[0], 403)
    def test_a_long_import_is_summed_up(self):
        big = [{"role": r, "content": f"{i} " + "word " * 1500} for i in range(12) for r in ("user", "assistant")]
        self.put(id="00000000000000cc", messages=big); Engine.script = []; Engine.count = dense; Engine.ctx = 32768
        ev = self.send("Go on", chat="00000000000000cc")
        self.assertNotIn("error", [k for k, d in ev]); self.assertIn("compacted", [k for k, d in ev])
    def test_list_follows_changes(self):
        ids = [f"{i:016x}" for i in range(1, 60)]
        for i, x in enumerate(ids): self.put(id=x, title=f"t{i}", updated=1000 + i)
        mine = lambda: [c["title"] for c in self.req("GET", "/api/chats")[1] if c["id"] in ids]
        self.assertEqual(mine(), [f"t{i}" for i in range(58, -1, -1)]); self.assertEqual(mine()[0], "t58")
        self.req("DELETE", "/api/chat", id=ids[58]); self.send("hello", chat=ids[3]); Path(self.dir, f"d/chats/{ids[4]}.json").write_text("{ broken"); Path(self.dir, "d/chats/.x").write_text("")
        self.assertEqual(mine(), ["t3"] + [f"t{i}" for i in range(57, -1, -1) if i not in (3, 4)])
    @unittest.skipUnless(shutil.which("node"), "needs node")
    def test_formats(self):
        d = Path(self.dir); talk = lambda n, t: {"title": n, "id": n, "updated_at": t, "messages": [{"role": "user", "content": n + "?"}, {"role": "assistant", "content": "é" * 5000}]}
        with zipfile.ZipFile(d / "packed.zip", "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("conversations-000.json", json.dumps([talk("One", 1)])); z.writestr("conversations-001.json", json.dumps([talk("Two", 2)])); z.writestr("user.json", '{"id":1}'); z.writestr("chat.html", "<p>no</p>"); z.writestr("__MACOSX/._x.json", "no")
        with zipfile.ZipFile(d / "stored.zip", "w") as z:
            for n in ("One", "Two"):
                with z.open(zipfile.ZipInfo(f"a/{n}.json"), "w", force_zip64=True) as f: f.write(json.dumps(talk(n, 1 if n == "One" else 2)).encode())
        (d / "broken.zip").write_bytes((d / "packed.zip").read_bytes()[:900])
        r = subprocess.run(["node", ROOT / "tests/import_test.js", d / "packed.zip", d / "stored.zip", d / "broken.zip"], capture_output=True, text=True, timeout=60)
        self.assertEqual((r.returncode, r.stdout + r.stderr), (0, ""))

class TestContext(Server):
    """How long the context window is can be chosen while Fred runs."""
    def size(self, n): return self.req("POST", "/api/settings", {"context": n})[0]
    def tearDown(self): self.size(0)
    def test_choose(self):
        Engine.ctx = 1048576; now = lambda: [self.req("GET", "/api/status")[1][k] for k in ("context", "context_most")]
        self.assertEqual(now(), [1048576, 1048576])
        for n, want in ((131072, 131072), (100, 8192), (99999999, 1048576), (50000, 50000)): self.assertEqual(self.size(n), 200); self.assertEqual(now(), [want, 1048576])
        self.assertEqual(json.loads(Path(self.dir, "d/settings.json").read_text()), {"context": 50000, "long_chats": "short"})
        Engine.ctx = 32768; self.assertEqual(now(), [32768, 32768]) # never more than the engine has
        self.assertEqual(self.size("x"), 400); self.assertEqual(self.size(None), 400); self.assertEqual(self.size(0), 200)
        Path(self.dir, "d/settings.json").unlink()
    def test_shorter_sums_up_in_one_go(self):
        Engine.ctx = 1048576; Engine.count = dense; chat = ""
        for i in range(10): chat = self.send(f"{i} " + "w " * 10000, chat=chat)[0][1]["id"]
        self.size(32768); Engine.seen = []; ev = self.send("and now?", chat=chat)
        self.assertNotIn("error", [k for k, d in ev], ev); self.assertEqual([d["of"] for k, d in ev if k == "context"], [32768])
        self.assertEqual(len(Engine.seen), 2) # the engine still knew all of it: one summary, one reply
        self.assertLess(dense(Engine.seen[-1]), 32768); self.assertEqual(Engine.seen[-1]["messages"][-1]["content"], "and now?")
    def test_what_was_read_is_not_changed(self):
        Engine.ctx = 1048576; Engine.count = lambda r: dense(r) // 4
        chat = self.send("w " * 11000)[0][1]["id"]; read = Engine.seen[-1]["messages"]
        self.size(8192); Engine.seen = []; self.send("and now?", chat=chat)
        self.assertEqual(Engine.seen[0]["messages"][:len(read)], read) # so the engine can go on from there

class TestTasks(Server):
    """Tasks go on in the background while other chats are open."""
    def setUp(self): super().setUp(); self.streams = []
    def tearDown(self):
        Engine.slow = False; self.req("POST", "/api/stop", {})
        for c in self.streams: c.close()
        self.until(lambda: not self.states())
    def until(self, f):
        for _ in range(200):
            x = f()
            if x: return x
            time.sleep(0.03)
        self.fail("waited too long")
    def start(self, text, leave=True, **kw):
        """Sends a message and reads only the first event."""
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("POST", "/api/send", json.dumps({"text": text, "project": "Home", **kw}), {"X-Fred": "1"})
        d = json.loads(c.getresponse().readline()[6:])["data"]
        if leave: c.close()
        else: self.streams.append(c)
        return d
    def join(self, run):
        status, b, _ = self.req("GET", "/api/run", raw=True, id=run); self.assertEqual(status, 200, b)
        return [(e["type"], e["data"]) for e in (json.loads(l[6:]) for l in b.decode().split("\n") if l.startswith("data: "))]
    def states(self): return {c["id"]: c["state"] for c in self.req("GET", "/api/chats")[1] if c.get("state")}
    def test_goes_on_when_the_page_leaves(self):
        Engine.slow = True; a = self.start("count"); self.assertEqual(self.states(), {a["id"]: "working"})
        c = self.req("GET", "/api/chat", id=a["id"])[1]; self.assertEqual((c["messages"], c["run"]), ([], a["run"])) # the rest comes from the task
        self.until(lambda: "text" in [k for k, d in self.peek(a["run"])]); Engine.slow = False; ev = self.join(a["run"]); kinds = [k for k, d in ev]
        self.assertEqual(kinds[:2], ["chat", "user"]); self.assertEqual(ev[1][1], {"text": "count", "pictures": []}); self.assertIn("live", kinds); self.assertEqual(kinds[-1], "done")
        self.assertEqual("".join(d["text"] for k, d in ev if k == "text"), WORDS + "ok")
        self.assertEqual("".join(d["text"] for k, d in self.join(a["run"]) if k == "text"), WORDS + "ok") # again, after the end
        c = self.req("GET", "/api/chat", id=a["id"])[1]; self.assertEqual([said(m) for m in c["messages"]], ["count", WORDS + "ok"]); self.assertNotIn("run", c)
        self.assertEqual(self.req("GET", "/api/run", id="0" * 16)[0], 404)
    def test_a_quiet_task_gives_a_sign_of_life(self):
        """When a network comes or goes, as when Docker starts something, Firefox closes what has been silent for five seconds."""
        Engine.script = [[("run_command", {"command": "echo hi"})], "Done."]
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30); self.streams.append(c)
        c.request("POST", "/api/send", json.dumps({"text": "run it", "project": "Home", "mode": "code"}), {"X-Fred": "1"})
        asked = None
        for line in c.getresponse():
            if b'"approve"' in line: asked = time.time()     # and now he waits for an answer
            if line == b":\n": break
        self.assertLess(time.time() - asked, 4)
    def test_a_question_waits_its_turn(self):
        Engine.slow = True; a = self.start("long one"); self.until(lambda: Engine.seen); b = self.start("short one")
        self.until(lambda: self.states() == {a["id"]: "working", b["id"]: "waiting"})
        self.req("POST", "/api/stop", {"run": a["run"]}); Engine.slow = False # stops only that one
        ev = self.join(b["run"]); self.assertEqual([(k, d.get("title")) for k, d in ev if k in ("queued", "go")], [("queued", "long one"), ("go", None)])
        self.assertEqual([d["text"] for k, d in ev if k == "text"], ["ok"]); self.until(lambda: not self.states())
        self.assertLess(len(self.req("GET", "/api/chat", id=a["id"])[1]["messages"][1]["content"]), 900)
    def test_stopped_while_waiting(self):
        Engine.slow = True; a = self.start("long one"); self.until(lambda: Engine.seen); b = self.start("never mind"); self.until(lambda: b["id"] in self.states())
        self.req("POST", "/api/stop", {"run": b["run"]}); self.until(lambda: b["id"] not in self.states())
        self.assertEqual(self.states(), {a["id"]: "working"}); self.assertEqual(len(Engine.seen), 1)
        self.assertEqual(self.req("GET", "/api/chat", id=b["id"])[1]["messages"], [{"role": "user", "content": "never mind"}])
    def test_questions_do_not_block_other_chats(self):
        def play(r): # answers by chat, as two run at once
            text = str(said(r["messages"][1]))
            Engine.script = ["fine"] if r["messages"][-1]["role"] == "tool" or text == "hello" else [[("write_file", {"path": text + ".txt", "content": text})]]
            return 0
        Engine.count = play
        one, two = self.start("one", mode="code"), self.start("two", mode="code")
        self.until(lambda: self.states() == {one["id"]: "asking", two["id"]: "asking"})
        self.assertEqual("".join(d["text"] for k, d in self.send("hello") if k == "text"), "fine")
        ask = {x["id"]: [d for k, d in self.peek(x["run"]) if k == "approve"][0] for x in (one, two)}
        self.assertEqual(ask[one["id"]]["args"]["path"], "one.txt")
        self.assertEqual(self.req("POST", "/api/approve", {"id": ask[two["id"]]["id"], "allow": True})[0], 200)
        self.assertEqual(self.req("POST", "/api/approve", {"id": ask[two["id"]]["id"], "allow": True})[0], 409)
        self.until(lambda: self.states() == {one["id"]: "asking"}); self.assertEqual((self.home / "two.txt").read_text(), "two"); self.assertFalse((self.home / "one.txt").exists())
        self.assertEqual(self.req("POST", "/api/approve", {"id": ask[one["id"]]["id"], "allow": False})[0], 200)
        ev = self.join(one["run"]); self.assertLess([k for k, d in ev].index("approve"), [k for k, d in ev].index("answered")); self.assertFalse((self.home / "one.txt").exists())
    def peek(self, run):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30); c.request("GET", "/api/run?id=" + run); r = c.getresponse(); out = []
        for line in r:
            if line.startswith(b"data: "):
                e = json.loads(line[6:])
                if e["type"] == "live": break
                out.append((e["type"], e["data"]))
        c.close(); return out
    def test_a_question_comes_between_the_steps_of_a_task(self):
        (self.home / "n.txt").write_text("n\n" * 5000); order = []
        def play(r):
            first = said(r["messages"][1]); order.append(first); n = order.count("task")
            if first == "task" and n == 2 and not self.streams: self.start("quick", leave=False); self.until(lambda: "waiting" in self.states().values())
            Engine.script = [[("read_file", {"path": "n.txt", "start": n * 10})]] if first == "task" and n < 5 else ["done"]
            return 0
        Engine.count = play; a = self.start("task", mode="code"); self.join(a["run"])
        self.assertEqual(order, ["task", "task", "quick", "task", "task", "task"])
    def test_coding_tasks_take_turns(self):
        order = []
        def play(r):
            first = said(r["messages"][1]); order.append(first); n = order.count(first)
            if len(order) == 1: self.until(lambda: list(self.states().values()).count("waiting") == 2) # it goes first, and the others stand in line
            Engine.script = [[("list_files", {"folder": "x" * n})]] if n < 3 else ["done"]
            return 0
        Engine.count = play; runs = [self.start("one", mode="code")]; self.until(lambda: order); runs += [self.start(t, mode="code") for t in ("two", "three")]
        for r in runs: self.join(r["run"])
        self.assertEqual(order, ["one"] * 3 + ["two"] * 3 + ["three"] * 3)
    def test_steps_are_saved_as_they_come(self):
        (self.home / "s.txt").write_text("s"); step = []
        def play(r):
            step.append(1)
            if len(step) == 2: step.append(json.loads(Path(self.dir, f"d/chats/{chat[0]}.json").read_text()))
            Engine.script = [[("read_file", {"path": "s.txt"})]] if len(step) == 1 else ["done"]
            return 0
        chat = [self.start("first")["id"]]; self.until(lambda: not self.states()); Engine.count = play
        self.join(self.start("read s.txt", chat=chat[0], mode="code")["run"])
        self.assertEqual([m["role"] for m in step[2]["messages"]], ["user", "assistant", "user", "assistant", "tool"])

class TestVision(Server):
    def put(self, name, data=PNG): (self.home / name).parent.mkdir(exist_ok=True); (self.home / name).write_bytes(data) # into the project
    def errors(self, ev): return [d["text"] for t, d in ev if t == "error"]
    def test_showing_a_picture_puts_it_in_the_chat(self):
        """He used to answer with the address of a picture. show_picture puts the picture itself
        in the chat, and gives it to the engine so he can say whether it is the right one."""
        self.put("shots/run.png")
        Engine.script = [[("show_picture", {"path": "shots/run.png", "about": "the game running"})], "That is it."]
        ev = self.send("show me what it looks like", mode="code")
        shown = [d for t, d in ev if t == "result"]
        self.assertEqual(shown[0]["pictures"], ["pictures/run.png"])                 # the browser is told to draw it
        self.assertEqual((self.own(ev) / "pictures/run.png").read_bytes(), PNG)      # the chat's own copy: the project can change
        self.assertIn("Shown in the chat", shown[0]["result"])
        self.assertEqual(seen_pictures(Engine.seen[1]).__len__(), 1)                 # and the engine is given it
        saved = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"]
        tool = [m for m in saved if m.get("role") == "tool"][0]
        self.assertEqual((tool["images"], tool["shown"]), (["pictures/run.png"], True)) # so it is still there when the chat is opened again
    def test_a_visual_is_put_in_the_chat_and_kept(self):
        """Asked to show rather than tell, he makes a small page the user can work, and it is
        still there when the chat is opened again."""
        page = ("<!DOCTYPE html><html><head><title>Beam</title></head><body>"
                "<input id=load type=range min=0 max=100><canvas id=c></canvas>"
                "<script>c.onclick=()=>{}</script></body></html>")
        Engine.script = [[("show_visual", {"title": "A beam bending under load", "html": page})],
                         "Drag the slider and watch the middle drop."]
        ev = self.send("show me how a beam bends, let me change the load", mode="code")
        r = [d for t, d in ev if t == "result"][0]
        self.assertEqual(len(r["visuals"]), 1)
        self.assertEqual(r["visuals"], ["visuals/a-beam-bending-under-load.html"])
        self.assertEqual(r["titles"], ["A beam bending under load"])
        kept = (self.own(ev) / r["visuals"][0]).read_text()
        self.assertIn("<canvas id=c>", kept)                                  # what he wrote is there
        self.assertIn("Content-Security-Policy", kept)                        # wrapped so it can reach nothing
        self.assertIn("default-src 'none'", kept)
        self.assertLess(kept.index("Content-Security-Policy"), kept.index("<canvas"))
        saved = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"]
        tool = [m for m in saved if m.get("role") == "tool"][0]
        self.assertEqual(tool["visuals"], r["visuals"])                       # so the chat still has it later
        self.assertEqual(tool["titles"], ["A beam bending under load"])

    def test_a_visual_that_is_no_good(self):
        r = random.Random(0)   # varied, or he is stopped for repeating himself before the size is looked at
        BIG = "".join(r.choice("abcdefghijklmnopqrstuvwxyz0123456789 <>/=\"") for _ in range(257 * 1024))
        for args, why in ((("", "<!DOCTYPE html><p>hi</p>"), None),
                          (("t", ""), "html is missing"),
                          (("t", "just some words"), "not a page"),
                          (("t", "<p>" + BIG), "the most is")):
            with self.subTest(why=why):
                Engine.script = [[("show_visual", {"title": args[0], "html": args[1]})], "Done."]
                r = [d for t, d in self.send("show me", mode="code") if t == "result"][0]
                if why is None:
                    self.assertEqual(r["titles"], ["A thing to try"])          # no title given, so one is supplied
                else:
                    self.assertIn(why, r["result"]); self.assertNotIn("visuals", r)

    def test_the_rule_goes_inside_the_head_when_there_is_one(self):
        """A meta tag outside <head> is ignored by the browser, so it has to go in."""
        Engine.script = [[("show_visual", {"title": "x", "html": "<!DOCTYPE html><html><head><meta charset=utf-8></head><body>hi</body></html>"})], "Done."]
        ev = self.send("show me", mode="code")
        kept = (self.own(ev) / [d for t, d in ev if t == "result"][0]["visuals"][0]).read_text()
        self.assertLess(kept.index("Content-Security-Policy"), kept.index("</head>"))
        self.assertIn("<meta charset=utf-8>", kept)

    def test_a_visual_is_served_as_a_page_in_a_box_of_its_own(self):
        """It has to be framed, so it cannot carry Fred's own headers: those forbid framing and
        forbid the inline script every one of these is made of. And it must be harmless opened
        on its own, so the sandbox is in the header, not only in the frame."""
        Engine.script = [[("show_visual", {"title": "x", "html": "<!DOCTYPE html><html><body>hi</body></html>"})], "Done."]
        ev = self.send("show me", mode="code")
        code, body, r = self.req("GET", "/api/visual", raw=True, chat=ev[0][1]["id"], path=[d for t, d in ev if t == "result"][0]["visuals"][0])
        self.assertEqual(code, 200)
        self.assertEqual(r.getheader("Content-Type"), "text/html; charset=utf-8")
        self.assertIsNone(r.getheader("X-Frame-Options"))                     # or the chat could not show it
        csp = [v for k, v in r.getheaders() if k.lower() == "content-security-policy"]
        self.assertEqual(len(csp), 1, "two policies would both have to pass, and Fred's forbids inline script")
        self.assertIn("sandbox allow-scripts", csp[0])                        # an origin of nobody's, however it is opened
        self.assertIn("default-src 'none'", csp[0])                           # so it cannot reach the network
        self.assertIn("frame-ancestors 'self'", csp[0])                       # and only Fred may frame it
        self.assertIn("script-src 'unsafe-inline'", csp[0])
        self.assertIn(b"hi", body)

    def test_the_page_itself_is_still_locked_down(self):
        _, _, r = self.req("GET", "/", raw=True)
        csp = [v for k, v in r.getheaders() if k.lower() == "content-security-policy"][0]
        self.assertIn("frame-src 'self'", csp)                                # default-src 'none' would block the frame
        self.assertIn("script-src 'self'", csp)                               # and Fred's own page stays strict
        self.assertEqual(r.getheader("X-Frame-Options"), "DENY")

    def test_only_a_visual_comes_out_of_that_door(self):
        chat = self.chat({"notes.txt": "hello", "shots/run.png": PNG, "visuals/a.html": "<p>"})
        self.assertEqual(self.req("GET", "/api/visual", chat=chat, path="visuals/a.html")[0], 200)
        for path in ("notes.txt", "visuals/../notes.txt", "visuals/nope.html", "visuals/.html", "shots/run.png"):
            with self.subTest(path=path):
                code, _ = self.req("GET", "/api/visual", chat=chat, path=path)
                self.assertIn(code, (400, 404))

    def made(self, html):
        """A page he made: its file, and what the browser gets."""
        Engine.script = [[("show_visual", {"title": "x", "html": html})], "Done."]
        ev = self.send("show me")
        path = [d for t, d in ev if t == "result"][0]["visuals"][0]
        return self.own(ev) / path, self.req("GET", "/api/visual", raw=True, chat=ev[0][1]["id"], path=path)[1].decode()

    def test_a_visual_looks_like_the_rest_of_fred(self):
        """His page is given Fred's colors, buttons and font when it is served, ahead of its own
        styles so that those still count. So pages made before this get them too."""
        path, body = self.made("<!DOCTYPE html><html><head><meta charset=utf-8><style>p{margin:0}</style></head><body>hi</body></html>")
        self.assertTrue(body.startswith("<!DOCTYPE html>"))
        self.assertLess(body.index("<head>"), body.index("--ink"))
        self.assertLess(body.index("--ink"), body.index("p{margin:0}"))
        self.assertNotIn("--ink", path.read_text())
        old = self.chat({"visuals/older.html": "<meta name=was><!DOCTYPE html><html lang=en><body><header>old</header></body></html>"})
        old = self.req("GET", "/api/visual", raw=True, chat=old, path="visuals/older.html")[1].decode()
        self.assertTrue(old.startswith("<!DOCTYPE html>"))                    # or the browser lays it out as in the nineties
        self.assertLess(old.index("<html lang=en>"), old.index("--ink"))      # <header> is not the head
        self.assertLess(old.index("--ink"), old.index("<header>"))
        bare = self.made("<p>just this</p>")[1]
        self.assertTrue(bare.startswith("<!DOCTYPE html>"))
        self.assertLess(bare.index("--ink"), bare.index("just this"))

    def test_a_visual_written_into_the_answer_is_shown_all_the_same(self):
        """Seen with the real model: a page in a tag he made up, or the call as plain JSON."""
        page = "<div id='a'>{ }</div>\n<script>const t = {\"a\": 1}; fred.slider('Mass', 1, 50, 10, 'kg')</script>"
        as_json = json.dumps({"title": "A \"good\" one", "html": page}, indent=2)
        for said, title, rest in ((f'Here it is.\n\n<fred_visual title="Sorting">\n{page}\n</fred_visual>\n\nTry it.', "Sorting", "Here it is.\n\nTry it."),
                                  (f"Here it is.\n\n{as_json}", 'A "good" one', "Here it is."), (f"Look:\n\n```json\n{as_json}\n```\nTry it.", 'A "good" one', "Look:\n\nTry it."),
                                  (f"<show_visual>{as_json}</show_visual> Try it.", 'A "good" one', "Try it."),
                                  (f"`x < y` {{}}\n```js\nlet a = {{\"b\": 1}};\n```\nHere:\n\n```html\n{page}\n```\n\nTry it.", "A thing to try", "`x < y` {}\n```js\nlet a = {\"b\": 1};\n```\nHere:\n\nTry it.")):
            with self.subTest(said=said[:40]):
                Engine.seen = []; Engine.script = [said]
                ev = self.send("show me")
                got = [d for t, d in ev if t == "result"]
                self.assertEqual([(d["name"], d["titles"]) for d in got], [("show_visual", [title])])
                self.assertIn(page, (self.own(ev) / got[0]["visuals"][0]).read_text())
                self.assertEqual([d["text"] for t, d in ev if t == "said"], [rest])
                self.assertEqual(len(Engine.seen), 1)          # he has said the rest already
                chat = self.req("GET", "/api/chat", id=dict(ev)["chat"]["id"])[1]
                self.assertEqual(chat["messages"][1]["content"], rest)
                self.assertEqual(chat["messages"][1]["tool_calls"][0]["function"]["name"], "show_visual")
        Engine.script = [as_json, "Try it."]                   # nothing said beside it, so he still has to
        self.assertEqual("".join(d["text"] for t, d in self.send("show me") if t == "text")[-7:], "Try it.")

        # The spring, word for word as the real model wrote it: the bare script among his words, with
        # nothing to mark it off, so all of it was shown as text. The words before and after are his answer.
        spring = (Path(__file__).parent / "spring.txt").read_text()
        Engine.seen = []; Engine.script = [spring, "It swings."]
        ev = self.send("show me one of your own")
        got = [d for t, d in ev if t == "result"]
        self.assertEqual([d["name"] for d in got], ["show_visual"])
        page = (self.own(ev) / got[0]["visuals"][0]).read_text()
        for line in ("const m = fred.slider('Mass', 'kg', () => 1);", "fred.drawing(260, (ctx, w, h, sec) => {", "}});"):
            self.assertIn(line, page)                          # the whole of it, from the first line of code to the last
        self.assertIn("<script>", page)                        # and wrapped, since he left the tags off
        kept = [d["text"] for t, d in ev if t == "said"][0]
        self.assertTrue(kept.startswith("Here's a live spring") and kept.endswith("pull the weight down again."), kept)
        self.assertNotIn("fred.slider", kept)                  # no script is left in what he says
        self.assertEqual(kept.count("\n\n"), 1)                # the words before it, then the words after

        for said in ("Use fred.slider('Mass', 1, 50, 10, 'kg'); it gives you a slider.",   # one line: he is explaining, not making
                     "```js\nconst m = fred.slider('Mass', 1, 50, 10, 'kg');\n```",
                     '{"title": "x", "html": "<p>for my web site</p>"}', "A <visual> tag holds a picture.", "```html\n<script>alert(1)</script>\n```", "```\n[1, \"two\", [3]]\n```", "```\n5\n```", "```json\n{}\n```", "```", "```\n", "{\"title\": [1], \"html\": 3}", "<fred_visual title=", "<fred_visual>", "a < b > c visual", '{"a": {"b": ', "<visual "):
            with self.subTest(said=said):                      # code that was asked for stays what it is
                Engine.script = [said]
                ev = self.send("write it")
                self.assertEqual([t for t, d in ev if t in ("tool", "said")], [])

    def test_he_thinks_first_when_he_is_about_to_show_something(self):
        """Told to answer right away, the real model got the bending of a beam wrong every time, and right once it thought first."""
        def go(script, **kw):
            Engine.seen, Engine.script = [], script
            ev = self.send("show me", **kw)
            return ev, [(r["reasoning_effort"], r["thinking_budget"]) for r in Engine.seen] if Engine.own else Engine.seen
        one = ["Here it is.", ("show_visual", {"title": "x", "html": "<script>fred.slider('a', 0, 1)</script>"})]
        Engine.own = True
        ev, asked = go([one, one, "Try it."])
        self.assertEqual(asked, [("off", 1000), ("high", 600), ("off", 1000)])
        # a thought that is cut short leads to the page, and nothing follows the page: it is tried out first
        self.assertEqual([r.get("thinking_end") for r in Engine.seen], [None, "That is enough thinking. Now I call show_visual, with the whole page in html.", None])
        self.assertEqual([r["last_call"] for r in Engine.seen], [["show_visual"]] * 3)
        kinds = [t for t, d in ev]
        self.assertEqual((kinds.count("tool"), kinds.count("writing")), (1, 1))
        self.assertEqual([d["text"] for t, d in ev if t in ("text", "said")][:3], ["Here it is.", "", "Here it is."]) # the first is taken back
        chat = self.req("GET", "/api/chat", id=dict(ev)["chat"]["id"])[1]["messages"]
        self.assertEqual([(m["role"], m["content"][:11]) for m in chat[1:]], [("assistant", "Here it is."), ("tool", "It is in th"), ("assistant", "Try it.")])
        self.assertEqual(go([one, one, "Try it."], think="short")[1], [("low", 1000), ("high", 600), ("low", 1000)]) # he may, and did not
        self.assertEqual(go([{"think": "Down is +y.", "then": one}, "Try it."], think="short")[1], [("low", 1000)] * 2) # he did
        self.assertEqual(go([[("list_files", {})], "Nothing."])[1], [("off", 1000)] * 2) # and this needs none
        ev, asked = go(["Look:\n```html\n<script>\nconst a = fred.slider('a', 0, 1);\n</script>\n```", one, "Try it."]) # he began it in his answer
        self.assertEqual(asked, [("off", 1000), ("high", 600), ("off", 1000)])
        chat = self.req("GET", "/api/chat", id=dict(ev)["chat"]["id"])[1]["messages"]
        self.assertEqual([m["content"][:11] for m in chat[1:]], ["Here it is.", "It is in th", "Try it."]) # and that is taken back
        Engine.own = False
        self.assertEqual(len(go([one, "Try it."])[1]), 2) # another engine would have to read everything again
        self.assertFalse([k for r in Engine.seen for k in ("thinking_end", "last_call") if k in r]) # nor does it know these

    def test_he_thinks_cooler_where_it_ends_in_code(self):
        """Of 24 visuals, 12 worked at the first try with the heat that Qwen advises for reasoning, and 20 with this one."""
        page, heat = [("show_visual", {"title": "x", "html": "<script>fred.slider('a', 0, 1)</script>"})], lambda: [r["temperature"] for r in Engine.seen]
        for own in (True, False):
            Engine.own = own
            for text, script, want, kw in (("Is 91 a prime?", ["No."], [1.0], {"think": "long"}), ("Show me how a gyroscope works", ["Look."], [.7], {"think": "short"}), ("Fix it", ["Done."], [.7], {"think": "short", "mode": "code"}),
                                           ("go", [page, page, "Done."] if own else [page, "Done."], [.7] * (3 if own else 2), {})):
                with self.subTest(own=own, text=text):
                    Engine.seen, Engine.script = [], script
                    self.send(text, **kw); self.assertEqual(heat()[:len(want)], want)

    def test_a_long_title_is_cut_between_two_letters(self):
        """With half a dash at the end of its name the page could not be fetched: "The file of this one is gone." """
        for n in range(40, 50):
            title = "x" * n + "\u2014\u00e9\U0001d11e and more"
            Engine.script = [[("show_visual", {"title": title, "html": "<script>fred.slider('a', 0, 1)</script>"})], "Done."]
            ev = self.send("show me"); name, = [v for t, d in ev if t == "result" for v in d.get("visuals", [])]
            self.assertTrue((self.own(ev) / name).exists(), name); self.assertLessEqual(len(os.fsencode(name)), len("visuals/.html") + 48)

    def test_a_visual_is_tried_before_it_is_shown(self):
        """Nothing here can run a page but the browser, so that says whether it works."""
        bad, good = "<script>fred.number('a', 'N', () => b)</script>", "<script>fred.number('a', 'N', () => 1)</script>"
        def go(says, script):
            Engine.seen = []; Engine.script = script
            ev = self.send("show me", wrong=says)
            told = [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"]
            return [self.own(ev) / d["path"] for t, d in ev if t == "try"], [self.own(ev) / v for t, d in ev if t == "result" for v in d.get("visuals", [])], told
        one, two = [("show_visual", {"title": "x", "html": bad})], [("show_visual", {"title": "x", "html": good})]
        tried, shown, told = go(["ReferenceError: b is not defined.", ""], [one, two, "Done."])
        self.assertEqual(shown, tried[1:])
        self.assertIn("ReferenceError: b is not defined. The user has not seen it.", told[0])
        self.assertEqual(os.listdir(shown[0].parent), [shown[0].name]) # only what is shown is kept
        self.assertIn("It is in the chat now", told[1])
        tried, shown, told = go(["No."] * 3, [one, two, [("show_visual", {"title": "y", "html": bad})], "Done."])
        self.assertEqual((len(tried), len(shown)), (3, 1))     # the third time it is shown all the same, and he is to say so
        self.assertIn("One thing still does not work: No. Tell the user so", told[2])
        change = lambda old, new: [("show_visual", {"title": "x", "old_text": old, "new_text": new})]
        tried, shown, told = go(["No.", "No.", ""], [one, change("=> b)", "=> c)"), change("=> c)", "=> 1)"), "Done."])
        self.assertEqual((len(tried), shown), (3, tried[2:]))  # a change is soon made, so he gets more of those
        self.assertIn(good, shown[0].read_text())
        self.assertEqual(len(go(["No."] * 9, [one, *[change(f"'{a}'", f"'{b}'") for a, b in ("ac", "cd", "de")], "Done."])[0]), 4)
        # then it is the best one he had: a number that is none is better than a script that broke off
        tried, shown, told = go(["At the start, Mass is not a number.", *["SyntaxError: no."] * 3], [two, change("=> 1)", "=> (1)"), change("=> (1)", "=> ((1)"), change("=> ((1)", "=> (((1)"), "Done."])
        self.assertEqual(shown, tried[3:])
        self.assertIn(good, shown[0].read_text())
        self.assertIn("One thing still does not work: At the start, Mass is not a number. Tell", told[3])

    def test_what_he_cannot_mend_is_shown_all_the_same(self):
        """He sent the same lines back twice, gave up, and wrote about a red line and a green circle that nobody saw."""
        page = "<script>\nfred.slider('Mass', 1, 9, 5);\nfred.number('a', 'N', () => 1);\n</script>"; flaw = "At the start, a is not a number."
        first = [("show_visual", {"title": "Gyroscope", "html": page})]; same = [("show_visual", {"title": "Gyroscope", "old_text": "=> 1)", "new_text": "=> 1)"})]
        def go(says, script, **kw):
            Engine.seen, Engine.script = [], script; ev = self.send("show me a loom", wrong=says, **kw); own = self.own(ev)
            return [own / v for t, d in ev if t == "result" for v in d.get("visuals", [])], [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], sum(t == "try" for t, d in ev), [d["titles"] for t, d in ev if t == "result" and d.get("titles")], ev
        for says, script, tries in (([flaw] * 2, [first, same, "The mass does nothing here."], 2),             # a change that changes nothing
                                    ([flaw] * 2, [first, first, "The mass does nothing here."], 2),             # the same page once more
                                    ([flaw] * 2, [first, "Look at the red line.", "The mass does nothing here."], 2)): # words, as if it were there
            with self.subTest(script=script[1]):
                shown, told, tried, titles, ev = go(says, [*script])
                self.assertEqual((len(shown), tried, titles), (1, tries, [["Gyroscope"]])); self.assertIn("fred.slider('Mass'", shown[0].read_text())
                self.assertIn(f"{flaw} The user has not seen it.", told[0]); self.assertIn("It is in the chat now", told[1]); self.assertIn(f"One thing still does not work: {flaw} Tell the user so", told[1]); self.assertNotIn("you have only said it", told[1])
                self.assertEqual([d["text"] for t, d in ev if t == "text"][-1].split()[-1], "here.")
        self.assertEqual(go([flaw] * 2, [first, "Look at the red line.", "Done."], mode="code")[2], 2)
        # a script that broke off is no use to anyone. He is told that his change changes nothing, and it is not tried again
        shown, told, tried, _, _ = go(["ReferenceError: b is not defined. Error: no."] * 2, [first, same, "I could not make it."])
        self.assertEqual((shown, tried), ([], 1)); self.assertIn("Error: nothing has changed, because new_text says what is there already.", told[1])
        # and what works stays as it is
        shown, told, tried, _, _ = go([""], [first, same, "There."]); self.assertEqual((len(shown), tried), (1, 1)); self.assertIn("The user has it as it was, and it stays so. Say now", told[1]); self.assertTrue(shown[0].exists())
        # "Let me fix that line." is no answer when there is nothing left to do
        Engine.own = True; _, told, tried, _, ev = go([""], [first, first, same, "Let me fix that line.", "There."])   # the first time he is stopped, to think about it
        self.assertEqual((len(told), tried, [d.get("tool_choice") for d in Engine.seen]), (2, 1, [None, None, None, "none", "none"]))
        last = max(i for i, (t, d) in enumerate(ev) if t == "said" and not d["text"]); self.assertEqual("".join(d["text"] for t, d in ev[last:] if t == "text"), "There.")
        self.assertEqual([m["content"] for m in self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"] if m["role"] == "assistant"][-1], "There.")

    def test_a_slider_that_does_nothing_is_left_out(self):
        """In a gyroscope the mass cancels out. He was sent back for that, half a minute each time, and broke a page that was right."""
        page = "<!doctype html><html><body><script>\nfred.slider('Mass', 1, 9, 5);\nfred.number('a', 'N', () => 1);\n</script></body></html>"; flaw = "Moving Mass changes nothing."; without = '<script>fred.without("Mass")</script>\n'
        first = [("show_visual", {"title": "Gyroscope", "html": page})]; other = [("show_visual", {"title": "Gyroscope", "old_text": "=> 1)", "new_text": "=> 2)"})]
        def go(says, script):
            Engine.seen, Engine.script = [], script; ev = self.send("show me a loom", wrong=says); own = self.own(ev)
            return [own / v for t, d in ev if t == "result" for v in d.get("visuals", [])], [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], sum(t == "try" for t, d in ev)
        shown, told, tried = go([flaw, ""], [first, "Spin it."]); text = shown[0].read_text()
        self.assertEqual((len(shown), len(told), tried, text.count(without)), (1, 1, 2, 1)); self.assertTrue(text.startswith("<!doctype html>")); self.assertLess(text.index(without), text.index("fred.slider('Mass'"))
        self.assertIn("It is in the chat now", told[0]); self.assertIn(f"{flaw} Such a slider is left out, so do not tell the user to move it.", told[0]); self.assertNotIn("does not work", told[0])
        shown, told, tried = go([f'{flaw} Moving The "other" one changes nothing.', ""], [first, "Spin it."]); self.assertEqual((len(shown), tried), (1, 2)); self.assertIn(without + '<script>fred.without("The \\"other\\" one")</script>\n', shown[0].read_text())
        shown, told, tried = go([flaw, flaw, ""], [first, other, "Done."]); self.assertEqual((len(shown), tried), (1, 3))    # it is a slider of his own, and that did not help
        self.assertIn(f"{flaw} Use it in a formula or in the drawing, or leave it out. The user has not seen it.", told[0]); self.assertNotIn("fred.without", shown[0].read_text())
        shown, told, tried = go([f"At the start, a is not a number. {flaw}", ""], [first, other, "Done."]); self.assertEqual((len(shown), tried), (1, 2)); self.assertIn("does not work yet: At the start", told[0]) # something else is wrong as well
        shown, told, tried = go([flaw, "", ""], [first, other, "Done."]); self.assertEqual(tried, 3); self.assertNotIn("fred.without", shown[-1].read_text()); self.assertIn("=> 2)", shown[-1].read_text()) # after a change it counts again

    def test_the_script_stands_above_what_it_fills(self):
        """He puts the table below the script that fills it, and there the browser has not read it yet. Six rounds later it was worse."""
        page = "<html><body><h1>It's money</h1>\n<script>\nconst t = document.querySelector('table');\n</script>\n<table></table>\n<script>t.innerHTML = '<tr><td>1</td></tr>';</script></body></html>"
        def go(page, *wrong):
            Engine.seen, Engine.script = [], [[("show_visual", {"title": "Money", "html": page})], "Done."]; ev = self.send("show me a loom", wrong=wrong)
            return [(self.own(ev) / v).read_text() for t, d in ev if t == "result" for v in d.get("visuals", [])], [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], sum(t == "try" for t, d in ev)
        for no in ("TypeError: can't access property \"innerHTML\", document.querySelector(...) is null", "TypeError: Cannot set properties of null (setting 'innerHTML')"):
            shown, told, tried = go(page, no + " In this line: x.", ""); self.assertEqual((len(shown), len(told), tried), (1, 1, 2)); self.assertIn("It is in the chat now", told[0])
            self.assertTrue(shown[0].endswith("""<h1>It's money</h1>\n<div class="here"></div>\n\n<table></table>\n<script>\nconst t = document.querySelector('table');\n</script>\n<script>t.innerHTML = '<tr><td>1</td></tr>';</script>\n</body></html>"""), shown[0])
        shown, told, tried = go("<script>document.body.append('x')</script>", "TypeError: can't access property \"append\", document.body is null In this line: x.", "")
        self.assertTrue(shown[0].endswith('<div class="here"></div>\n<script>document.body.append(\'x\')</script>\n'), shown[0])       # with something above it there is a body
        shown, told, tried = go(page, *["TypeError: document.querySelector(...) is null In this line: x."] * 2); self.assertEqual((shown, tried), ([], 2)); self.assertIn("does not work yet", told[0]) # there is no such thing at all

    def test_a_name_that_is_made_twice(self):
        """He changed one line into six that were there already: "redeclaration of const rows", four times over."""
        page = """<script>
const s = fred.slider('Years', 1, 30, 10);
  const rows = [];
const f = () => {
  const rows = 3;
  return rows; };
const s = fred.slider('Years', 1, 30, 10);
const rows = s.value > 3
  ? [1] : [2];
fred.number('n', '', () => rows.length);
</script>"""
        def go(page, *wrong):
            Engine.seen, Engine.script = [], [[("show_visual", {"title": "Rows", "html": page})], "Done."]; ev = self.send("show me a loom", wrong=wrong)
            return [(self.own(ev) / v).read_text() for t, d in ev if t == "result" for v in d.get("visuals", [])], sum(t == "try" for t, d in ev)
        want = page.replace("  const rows = [];", "  let rows = [];").replace("const s = fred.slider('Years', 1, 30, 10);\nconst rows = s", "rows = s")
        shown, tried = go(page, "SyntaxError: redeclaration of const s In this line: const s = fred.slider('Years', 1, 30, 10);. s is made more than once, in these lines: x", "SyntaxError: Identifier 'rows' has already been declared In this line: const rows = s.value > 3.", "")
        self.assertEqual((len(shown), tried), (1, 3)); self.assertTrue(shown[0].endswith(want), shown[0])
        self.assertEqual(go(page, "SyntaxError: redeclaration of formal parameter q In this line: const q = 1;."), ([], 1))          # not that simple

    def test_an_empty_box_is_not_shown(self):
        """His script broke off at its first line, four times over. The user got an empty box, and "a small working thing" under it."""
        bad = lambda n: [("show_visual", {"title": "Gyroscope", "html": f"<script>\nconst a{n} = ;\n</script>"})]; no = "SyntaxError: expected expression. In this line: const a = ;. There is nothing to see."
        def go(says, script, **kw):
            Engine.seen, Engine.script = [], script; ev = self.send("show me a loom", wrong=says, **kw); own = self.own(ev)
            return [own / v for t, d in ev if t == "result" for v in d.get("visuals", [])], [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], [own / d["path"] for t, d in ev if t == "try"], ev
        words = "I could not get it to work. Move the slider in your head: a wheel that spins keeps its axis."
        shown, told, tried, ev = go([no] * 9, [bad(1), [("show_visual", {"title": "Gyroscope", "old_text": "const a1 = ;", "new_text": "const b = ;"})], bad(2), bad(3), bad(4), words])
        self.assertEqual((shown, len(tried), [p for p in tried if p.exists()]), ([], 4, []))
        self.assertIn("Call show_visual again with old_text", told[0]); self.assertIn("Call show_visual again with old_text", told[1]); self.assertIn("Write the whole page once more, in html, shorter", told[2])
        self.assertIn("it is not tried again. Say in a few words that it did not work out.", told[3]); self.assertEqual(told[4], "Not run: it did not work out. Answer the user now, in words.")
        self.assertTrue("".join(d["text"] for t, d in ev if t == "text").endswith(words))         # and that is the end of it: he need not make good on "the slider"
        shown, told, tried, ev = go([no, no, ""], [bad(1), bad(2), [("show_visual", {"title": "Gyroscope", "html": "<script>fred.number('a', 'N', () => 1)</script>"})], "Done."])
        self.assertEqual((shown, len(told)), (tried[2:], 3)); self.assertIn("It is in the chat now", told[2])   # the last try counts
        shown, told, tried, ev = go(["At the start, Mass is not a number.", no, no, no], [bad(1), bad(2), bad(3), "Done."])
        self.assertEqual(len(shown), 1); self.assertIn("const a1 = ;", shown[0].read_text())                    # there was a better one before

    def test_only_the_order_is_wrong(self):
        """First the formulas, then the sliders they need: the browser stops there. He was sent back for one line after the other, and made the sliders twice."""
        page = """<h2>It's a top</h2>
<script>
const I = m => m * r * r / 2; // it isn't needed yet
const L = I * w;              // the spin, isn't it
  const torque = m * 9.81;

// the controls
const m = fred.slider('Mass', 1, 9, 2, 'kg');
const r = 3, w = fred.slider('Spin', 1, 9, 2,
  '/s');
fred.number('L', '', () => L);
</script>"""
        say = lambda name, line: f"ReferenceError: can't access lexical declaration '{name}' before initialization In this line: {line}. {name} is only made further down, in the line: x"
        def go(page, *wrong):
            Engine.seen, Engine.script = [], [[("show_visual", {"title": "Top", "html": page})], "Done."]; ev = self.send("show me a top", wrong=wrong)
            return [(self.own(ev) / v).read_text() for t, d in ev if t == "result" for v in d.get("visuals", [])], [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], [d["path"] for t, d in ev if t == "try"]
        shown, told, tried = go(page, say("w", "const L = I * w;              // the spin, isn't it"), "ReferenceError: Cannot access 'm' before initialization In this line: const torque = m * 9.81;.")
        self.assertEqual((len(shown), tried, len(told)), (1, ["visuals/top.html"] * 3, 1)); self.assertIn("It is in the chat now", told[0]); self.assertNotIn("does not work", told[0])
        self.assertEqual(shown[0].split("<script>\n")[1], """const I = m => m * r * r / 2; // it isn't needed yet

// the controls
const m = fred.slider('Mass', 1, 9, 2, 'kg');
  const torque = m * 9.81;
const r = 3, w = fred.slider('Spin', 1, 9, 2,
  '/s');
const L = I * w;              // the spin, isn't it
fred.number('L', '', () => L);
</script>""")
        for page, name, line in (("<script>\nfunction f() {\n  return w * 2;\n}\nf();\nconst w = 1;\n</script>", "w", "return w * 2;"),      # in a function
                                 ("<script>\nconst a = w * 2\n  + 1;\nconst w = 1;\n</script>", "w", "const a = w * 2"),                  # it goes on in the next line
                                 ("<script>\nconst a = w * 2;\nif (a) {\n  const w = 1;\n}\n</script>", "w", "const a = w * 2;"),         # another one of that name
                                 ("<script>\nconst w = w * 2;\nconst w = 1;\n</script>", "w", "const w = w * 2;"),                       # out of itself
                                 ("<script>\nconst a = w * 2;\nconst wide = 1, x = w;\n</script>", "w", "const a = w * 2;")):              # nowhere
            with self.subTest(page=page):
                shown, told, tried = go(page, say(name, line), ""); self.assertEqual((shown, len(tried)), ([], 1)); self.assertIn("The user has not seen it. Call show_visual again with old_text", told[0])
        shown, told, tried = go("<script>\nconst a = b;\nconst b = a;\n</script>", *[say("b", "const a = b;"), say("a", "const b = a;")] * 9); self.assertEqual((shown, len(tried)), ([], 9)) # it never ends

    def test_a_loop_that_never_ends(self):
        """for (let t = 0; t <= T; t += T / 100), and the slider behind T at 0: all of Fred stood still in the browser."""
        page = """<p>for (a; b; c) isn't code</p>
<script>
// while (true) it isn't
const s = 'for (;;)', u = `while (1) ${s}`, re = /for (;;)["'/]/, o = { for: 1 }, half = o.for / 2 / 1;
for (;;) break;
for (let i = 0, a = [';']; i < 3; i++) { while (i > 2) break; }
for
  (let i = 0; /* ever; and ever */ ; i++) do { break; } while (i < 3);
for (const x of [1, 2]) forest(x); function forest(n) { return n; }
</script><script type="x-shader/x-fragment">for (int i = 0; i < 3; i++) {}</script>"""
        want = page
        for a, b in (("for (;;) break", "for (;fred.on();) break"), ("[';']; i < 3", "[';'];fred.on(), i < 3"), ("while (i > 2)", "while (fred.on(),i > 2)"), ("= 0; /* ever", "= 0;fred.on() /* ever"), ("while (i < 3)", "while (fred.on(),i < 3)")):
            self.assertEqual(want.count(a), 1); want = want.replace(a, b)
        Engine.script = [[("show_visual", {"title": "x", "html": page})], "Done."]; ev = self.send("show me"); name = [v for t, d in ev if t == "result" for v in d["visuals"]][0]
        get = lambda name: self.req("GET", "/api/visual", raw=True, chat=ev[0][1]["id"], path=name)[1].decode()
        self.assertTrue(get(name).endswith(want), get(name)[-900:]); self.assertIn(page, (self.own(ev) / name).read_text()) # the file stays as he wrote it
        ready = self.req("POST", "/api/ready", {"chat": ev[0][1]["id"], "name": "pendulum"})[1]["path"]; self.assertNotIn("fred.on(),", get(ready)) # those that came with him have been tried

    @unittest.skipUnless(shutil.which("node"), "node is not here")
    def test_when_a_loop_is_stopped(self):
        """Not one that is only long: what counts is how long the page has stood still."""
        kit = (ROOT / "ui/visual.html").read_text(); on = kit[kit.index("  let rounds = 0"):kit.index("  const place = ")]; self.assertIn("> 3000", on)
        run = "const out = [], late = (ms, f) => new Promise(r => setTimeout(() => r(f()), ms)), forever = () => { try { for (;on();); } catch (e) { return e.message; } };" + on.replace("3000", "60") + """
            (async () => { let n = 0; for (let i = 0; on(), i < 5000; i++) n++; out.push(n);
              for (let k = 0; k < 8; k++) await late(15, () => { for (let i = 0; on(), i < 5000; i++) n++; }); out.push(n); // each of them is short
              out.push(forever()); try { on(); out.push("goes on"); } catch { out.push("stays stopped"); } // and all that his script does after it
              hung = false; await late(5, () => 0); out.push(on()); console.log(JSON.stringify(out)); })();"""
        out = json.loads(subprocess.run(["node", "-e", run], capture_output=True, text=True, check=True).stdout)
        self.assertEqual(out, [5000, 45000, "this loop has not ended after 3 seconds. Count its steps instead, as in for (let i = 0; i <= 100; i++).", "stays stopped", True])

    @unittest.skipUnless(shutil.which("node"), "node is not here")
    def test_what_he_is_told_of_a_mistake(self):
        """It was one line of two that did not go together, or, after a slider had moved, a line that had nothing to do with it."""
        page = ["<script>", "const L = I * w;", "const w = 1;", "  const w = 1;", "const y = pos.value, h = h.value * 2;", "for (let t = 0;fred.on(), t <= T; t += T / 100) {", "fred.write(out);", "</script>"]
        ask = [("SyntaxError: redeclaration of const w", 4, ""), ("SyntaxError: Identifier 'w' has already been declared", 4, ""), ("ReferenceError: can't access lexical declaration 'w' before initialization", 2, ""),
               ("ReferenceError: Cannot access 'h' before initialization", 5, ""), ("With Angle at 0: Error: this loop has not ended.", 6, ""), ("TypeError: fred.write is not a function", 0, "  fred.write(out);"), ("Moving Mass changes nothing.", 0, "")]
        js = (Path(FRED).parent / "ui/app.js").read_text(); f = js[js.index("async function whatIsWrong("):]; f = f[:f.index("\n}\n") + 2]
        run = f"const api = async () => ({{ text: async () => {json.dumps(chr(10).join(page))} }});\n{f}\n(async () => {{ const out = []; for (const [fault, line, at] of {json.dumps(ask)}) out.push(await whatIsWrong({{ fault, line, at }}, '')); console.log(JSON.stringify(out)); }})();"
        twice, other, early, itself, loop, far, plain = json.loads(subprocess.run(["node", "-e", run], capture_output=True, text=True, check=True).stdout)
        for s in (twice, other): self.assertIn("In this line: const w = 1;. w is made more than once, in these lines: const w = 1; and const w = 1; Only one of them can stay. They read the same, so give one in old_text together with the line after it.", s)
        self.assertIn("In this line: const L = I * w;. w is only made further down, in the line: const w = 1;", early)
        self.assertIn("This line makes a new h and uses it at the same time.", itself)
        self.assertEqual(loop, "With Angle at 0: Error: this loop has not ended. In this line: for (let t = 0; t <= T; t += T / 100) {.")
        self.assertTrue(far.startswith("TypeError: fred.write is not a function In this line: fred.write(out);. There is no fred.write, only slider"), far); self.assertEqual(plain, "Moving Mass changes nothing.")

    def test_an_argument_he_did_not_end(self):
        """The title went on with the whole page, so there seemed to be none, and he wrote all of it three times."""
        Engine.script = [[("show_visual", {"title": "Gyroscope — spin keeps “it’s” axis\n<parameter=html>\n<script>\nfred.number('a', 'N', () => 1);\n</script>", "about": "x"})], "Done."]
        ev = self.send("show me a loom"); got = [d for t, d in ev if t == "result"][0]
        self.assertEqual((got["visuals"], got["titles"]), (["visuals/gyroscope-spin-keeps-its-axis.html"], ["Gyroscope — spin keeps “it’s” axis"]))
        self.assertIn("<script>\nfred.number('a', 'N', () => 1);\n</script>", (self.own(ev) / got["visuals"][0]).read_text())
        text = "How a call looks:\n<parameter=path>\nx\n<parameter=colour>\ny\n"                                     # a file may say such a thing
        Engine.script = [[("write_file", {"path": "call.txt", "content": text})], "Done."]; ev = self.send("write call.txt"); self.assertEqual((self.own(ev) / "call.txt").read_text(), text)

    def test_a_page_he_did_not_end(self):
        """He went on talking inside the page, so the call could not be read, and he wrote all of it once more."""
        raw = json.dumps({"title": "Ball", "html": "<script>fred.number('a', 'N', () => 1)</script>\n\nMove it."})[:-2]
        Engine.script = [[("show_visual", raw)], "Try it."]
        ev = self.send("show me"); r = [d for t, d in ev if t == "result"][0]
        self.assertEqual((r["titles"], json.loads(r["arguments"])["title"]), (["Ball"], "Ball"))
        self.assertTrue((self.own(ev) / r["visuals"][0]).read_text().endswith("=> 1)</script>"))
        Engine.script = [[("show_visual", raw.split("</script>")[0])], "Oh."] # this one has no end to go by
        self.assertIn("not valid JSON", [d for t, d in self.send("show me") if t == "result"][0]["result"])

    def test_he_checks_the_numbers_on_a_visual(self):
        """He cannot see it. The real model mixed up kN and N, and praised a beam that sagged by 0.0 mm."""
        page = lambda f: [("show_visual", {"title": "x", "html": f"<script>fred.number('Sag', 'mm', () => {f})</script>"})]
        change = lambda old, new: [("show_visual", {"title": "x", "old_text": old, "new_text": new})]
        def go(says, script, **kw):
            Engine.seen, Engine.script = [], script
            ev = self.send("show me", says=says, **kw)
            shown = [(v, d.get("instead")) for t, d in ev if t == "result" for v in d.get("visuals", [])]
            self.visuals = self.own(ev)
            chat = self.req("GET", "/api/chat", id=dict(ev)["chat"]["id"])[1]["messages"]
            return shown, [v for m in chat for v in m.get("visuals", [])], [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], [(r.get("reasoning_effort"), r.get("thinking_budget")) for r in Engine.seen]
        Engine.own = True
        off, on = {"think": "Down is +y.", "then": page("P / 9")}, change("P / 9", "P * 1000 / 9")
        shown, kept, told, asked = go(["It says: Sag 0.0 mm.", "It says: Sag 1.7 mm."], [off, on, "Try the load."])
        self.assertIn("It says: Sag 0.0 mm. Work out roughly what that should be.", told[0])
        self.assertIn("It says: Sag 1.7 mm. If one of these still cannot be right, tell the user plainly", told[1]) # asked once, then he is to be honest about it
        self.assertEqual(asked, [("off", 1000), ("high", 300), ("off", 1000)])
        self.assertIn("If a number is wrong I correct that line now", Engine.seen[1]["thinking_end"])
        self.assertEqual((shown[0][1], shown[1][1], kept), (None, shown[0][0], [shown[1][0]])) # the second takes the place of the first
        self.assertEqual([(self.visuals / v).exists() for v, _ in shown], [False, True])
        self.assertIn("P * 1000 / 9", (self.visuals / shown[1][0]).read_text())
        # another page is another page, and where there are no numbers he is asked nothing
        self.assertEqual(len(go(["It says: 1.", "It says: 2."], [off, page("2"), "Done."])[1]), 2)
        shown, kept, told, asked = go([], [off, "Done."])
        self.assertEqual(("Work out" in told[0], asked), (False, [("off", 1000)] * 2))
        Engine.own = False # another engine is told as well, but would have to read everything again to think
        self.assertIn("Work out roughly", go(["It says: 1."], [page("1"), "Done."])[2][0])

    def test_a_visual_is_changed_without_writing_it_again(self):
        change = lambda old, new: [("show_visual", {"title": "x", "old_text": old, "new_text": new})]
        def go(*script, **kw):
            Engine.seen, Engine.script = [], [*script, "Done."]
            ev = self.send("go on", **kw)
            return dict(ev)["chat"]["id"], [(self.own(ev) / v).read_text() for t, d in ev if t == "result" for v in d.get("visuals", [])], Engine.seen[-1]["messages"][-1]["content"]
        self.assertIn("Error: there is none to change yet", go(change("a", "b"))[2])
        page = "<html><head><title>x</title></head><body>\n<script>\n  const a = 5;\n  f(a); g(a);\n</script></body></html>"
        chat, pages, _ = go([("show_visual", {"title": "x", "html": page})])
        pages = go(change("(a)", "(a + 1)"), chat=chat)[1]     # in a later turn, everywhere it stands
        self.assertEqual(pages[0].count("Content-Security-Policy"), 1)
        self.assertIn("f(a + 1); g(a + 1);", pages[0])
        pages = go(change("const a = 5;\nf(a + 1); g(a + 1);", "const a = 6;\nf(a + 2); g(a + 1);"), chat=chat)[1] # set in otherwise
        self.assertIn("  const a = 6;\n  f(a + 2); g(a + 1);", pages[0])
        self.assertIn("Error: old_text is not in that page.", go(change("const b = 7;", ""), chat=chat)[2])
        self.assertNotIn("g(a", go(change(" g(a + 1);", ""), chat=chat)[1][0]) # taken out
        Engine.own = True                                      # he thinks before a page, but not before this
        go(change("const a = 6;", "const a = 7;"), chat=chat)
        self.assertEqual([r["reasoning_effort"] for r in Engine.seen], ["off", "off"])
        self.assertEqual(self.req("POST", "/api/tried", {"id": "0" * 32, "wrong": "x"})[0], 200)

    def test_a_file_that_stands_only_in_his_answer_is_saved(self): # "I've put it in planets.csv", and there was no such file
        def go(text, said, **kw):
            Engine.seen, Engine.script = [], [said]
            ev = self.send(text, **kw)
            return ev, [p for t, d in ev if t == "made" for p in d["made"]]
        block = lambda lang, text="a,b\n1,2\n": f"```{lang}\n{text}```"
        for text, said, name in (
            ("Make me a CSV file of the planets.", "Here it is.\n\n" + block("csv") + "\n\nI've put it in the file `planets.csv` in the folder.", "planets.csv"),
            ("Write a script that renames photos, and save it as rename.py", "Here's the script:\n\n" + block("python") + "\n\nRun it with `python3 rename_photos.py`.", "rename.py"),
            ("Make a shopping list as a text file", block("") + "\n\nI've written it to `pancake_list.txt`. Change the amounts.", "pancake_list.txt"),
            ("How do I say hello in C?", "Save this as `hello.c`:\n\n" + block("c") + "\n\nThen:\n\n" + block("bash", "cc hello.c\n"), "hello.c"),
            ("Write a letter to my landlord, as a file I can print", "Here's your letter:\n\n" + block(""), "text.txt"),                                  # nobody gave it a name
            ("Write a letter as a file", "I saved it as `letter.txt`.\n\n" + block("markdown"), "letter.txt"),
            ("Create an HTML page with a clock", "Here's the page:\n\n" + block("html"), "page.html"),
            ("Make a README as a file", "I saved it as README.md.\n````markdown\n# A\n```\nb\n```\n````", "README.md"),
            ("Make a README as a file", "I saved it as README.md.\n```markdown\n# A\n```sh\nb\n```\n```", "README.md")):
            with self.subTest(text=text):
                ev, made = go(text, said)
                self.assertEqual(made, [name]); self.assertEqual((self.own(ev) / name).read_text(), "# A\n```\nb\n```\n" if "````" in said else "# A\n```sh\nb\n```\n" if "README" in text else "a,b\n1,2\n")
                id = ev[0][1]["id"]
                self.assertEqual(self.req("GET", "/api/chat", id=id)[1]["messages"][-1]["made"], [name]); self.assertEqual(self.req("GET", "/api/chat", id=id)[1]["messages"][-1]["content"], said)
                go("Thanks.", "Sure.", chat=id)                                                                                                     # he is told, and the user sees nothing of that
                self.assertIn(f"is saved in this chat as {name}.", Engine.seen[0]["messages"][-1]["content"]); self.assertEqual(self.req("GET", "/api/chat", id=id)[1]["messages"][-2]["display"], "Thanks.")
                go("And?", "No.", chat=id); self.assertNotIn("is saved in this chat", Engine.seen[0]["messages"][-1]["content"])
        for text, said in (
            ("How do I read a CSV file in Python?", "Like this:\n\n" + block("python") + "\n\nIt opens `data.csv` in the same folder."),
            ("Write a test for main.py", "Here is a test for main.py:\n\n" + block("python")),
            ("Write a function that adds two numbers", "Here:\n\n" + block("python") + "\n\nRun it with `python3 add.py`."),
            ("Save this as todo.md: milk", "I can't do that."),
            ("Make a file", "Saved as x.csv:\n\n```csv\na,b\n"),                                                                                        # the block has no end
            ("What is in it?", "I saved it in `/etc/x.csv`:\n\n" + block("csv"))):
            with self.subTest(text=text): ev, made = go(text, said); self.assertEqual(made, []); self.assertEqual([p for p in self.own(ev).rglob("*") if p.is_file()], [])
        id = self.chat({"x.csv": "mine"})
        self.assertEqual(go("Make a CSV file", "I saved it as x.csv.\n" + block("csv"), chat=id)[1], []); self.assertEqual((self.own(id) / "x.csv").read_text(), "mine") # what is there stays
        self.assertEqual(go("Make a CSV file", "I saved it as y.csv.\n" + block("csv"), mode="code")[1], [])                                                     # a project is not written to like this
        Engine.seen, Engine.script = [], [[("write_file", {"path": "a.csv", "content": "1"})], "It is in a.csv. Or save this as b.csv:\n" + block("csv")]
        ev = self.send("Make a CSV file"); self.assertEqual([t for t, d in ev if t == "made"], [])                                                              # he has made one himself
    def test_what_he_only_speaks_of_is_asked_for_once(self): # "I'll put it in a file", and that was all
        def go(text, *script, **kw):
            Engine.seen, Engine.script = [], list(script)
            ev = self.send(text, **kw)
            return ev, [(d["name"], json.loads(d["arguments"]), d["result"]) for t, d in ev if t == "result"]
        said = "So far you have only said it, and the user has nothing. Make it now."
        letter = [("write_file", {"path": "letter.txt", "content": "Dear"})]
        ev, did = go("Write a letter to my landlord, as a file I can print", "I'll put it in a file. I'll leave your name out.", letter, "It is in letter.txt.")
        self.assertEqual([(n, a) for n, a, r in did], [("write_file", {}), ("write_file", {"path": "letter.txt", "content": "Dear"})])
        self.assertTrue(did[0][2].startswith("Error: path is missing.") and did[0][2].endswith(said), did[0][2]); self.assertNotIn(said, did[1][2])
        self.assertEqual((self.own(ev) / "letter.txt").read_text(), "Dear"); self.assertTrue("".join(d["text"] for t, d in ev if t == "text").endswith("It is in letter.txt."))
        ev, did = go("Write a letter as a file", "I've saved it as a file called `to_landlord.txt`.\n\n---\nDear landlord,", "I can't.")
        self.assertEqual([(n, a) for n, a, r in did], [("write_file", {"path": "to_landlord.txt"})]); self.assertTrue(did[0][2].startswith("Error: content is missing."))
        ev, did = go("Make a shopping list for pancakes as a text file", "- Flour\n- Eggs\n\nWould you like me to save this as a text file?", [("write_file", {"path": "list.txt", "content": "Flour"})], "It is in list.txt.") # that was the question
        self.assertEqual([(n, a) for n, a, r in did], [("write_file", {}), ("write_file", {"path": "list.txt", "content": "Flour"})]); self.assertTrue((self.own(ev) / "list.txt").exists())
        ev, did = go("Save this as todo.md: milk", "I'll write it to the file.", "I'll write it to the file.")                                                   # once, and then it is over
        self.assertEqual([(n, a) for n, a, r in did], [("write_file", {"path": "todo.md"})]); self.assertEqual([d for t, d in ev if t == "error"], [])
        page = [("show_visual", {"title": "A sewing machine", "html": "<html><body><script>const a = 1;</script></body></html>"})]
        ev, did = go("Show me how a sewing machine works", "Let me build a little demo. What to try: move the slider.", page, "Move the slider.")
        self.assertEqual([(n, sorted(a)) for n, a, r in did], [("show_visual", []), ("show_visual", ["html", "title"])]); self.assertTrue(did[0][2].startswith("Error: html is missing.") and did[0][2].endswith(said))
        self.assertEqual([d["visuals"] for t, d in ev if t == "result" and d.get("visuals")], [["visuals/a-sewing-machine.html"]])
        for text, says, kw in (("Give me a summary of the file", "The file tells how to save data. It is written for beginners.", {}), ("Make me a CSV of the planets, as a file", "Which ones do you want in it?", {}), ("Give me a list of fruit", "- Apple\n\nWould you like me to save this as a text file?", {}), ("How do I save a file?", "I save a file with Ctrl+S.", {}),
                               ("Show me how a sewing machine works", "The needle takes the thread down, and a hook takes it from there.", {}), ("How does it work?", "I made a demo: move the slider.", {}), ("Write a letter as a file", "I'll put it in a file.", {"mode": "code"})):
            with self.subTest(text=text): self.assertEqual(go(text, says, **kw)[1], [])
    def test_a_visual_that_works_is_not_changed_for_ever(self): # a small model went on for fifteen rounds, and never came to its answer
        page = lambda a, title="x": [("show_visual", {"title": title, "html": f"<html><body><script>const a = {a};</script></body></html>"})]
        change = lambda a: [("show_visual", {"title": "x", "old_text": f"const a = {a};", "new_text": f"const a = {a + 1};"})]
        def go(*script, text="how far is it?"):
            Engine.seen, Engine.script = [], list(script)
            ev = self.send(text)
            return ev, [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"], [r.get("tool_choice") for r in Engine.seen]
        Engine.own = True
        try:
            ev, told, choice = go({"think": "Hm.", "then": page(1)}, change(1), change(2), change(3), "Three.")
            self.assertEqual([("That was the last change" in t, "It is in the chat now" in t) for t in told], [(False, True)] * 3 + [(True, True)])
            self.assertEqual(choice, [None] * (len(choice) - 1) + ["none"])                       # so he has to say something, and nothing is read again for it
            self.assertEqual("".join(d["text"] for t, d in ev if t == "text"), "Three."); self.assertEqual([d for t, d in ev if t == "error"], [])
            self.assertEqual(go({"think": "Hm.", "then": page(1, "a")}, page(1, "b"), page(1, "c"), page(1, "d"), page(1, "e"), "Five.")[2][-1], None) # several that were asked for
            (self.home / "n.txt").write_text("7")
            again = [("read_file", {"path": "n.txt"})]
            ev, told, choice = go(again, again, again, "Seven.")                                  # he has it, and asks for it again and again
            self.assertEqual(["Not run" in t for t in told], [False, True, True]); self.assertEqual(choice, [None, None, None, "none"])
            self.assertEqual("".join(d["text"] for t, d in ev if t == "text"), "Seven.")
        finally: Engine.own = False
        ev, told, choice = go(page(1), change(1), change(2), change(3), change(4), "Four.")       # another engine would read everything again, so it is only told
        self.assertIn("Not run: the user has it, and it stays as it is.", told[-1]); self.assertEqual(set(choice), {None})
    def test_a_visual_has_the_parts_he_is_told_about(self):
        body = self.made("<script>fred.slider('Mass', 1, 50, 10, 'kg')</script>")[1]
        told = next(t["function"]["description"] for t in Engine.seen[-1]["tools"] if t["function"]["name"] == "show_visual")
        parts = set(re.findall(r"fred\.(\w+)\(", told))
        self.assertEqual(parts, {"slider", "choice", "button", "number", "graph", "drawing", "fit"})
        self.assertLess(parts, set(re.search(r"window\.fred = \{ (.*?) \};", body).group(1).split(", "))) # the rest is for those in visuals/
        self.assertLess(body.index("window.fred"), body.index("fred.slider('Mass'"))
        bare = "const m = fred.slider('100% of it', 1, 50, 10); if (1 < 2) m.value = 3;"  # the script without its tags is no reason to write it again
        self.assertIn(f"<script>\n{bare}\n</script>", self.made(bare)[1])

    def test_a_visual_with_colors_of_its_own_is_told_apart(self):
        """Dark text of its own cannot be read on a dark page, so such a page is drawn as it was
        meant, and turned over by the chat. One that only names Fred's colors needs none of that."""
        page = "<!DOCTYPE html><html><head></head><body><script>c.strokeStyle = '%s'</script><p style='white-space: nowrap'>&#8901;</p></body></html>"
        for color, own in (("var(--ink)", False), ("#e53935", False), ("rgb(59, 130, 246)", False), ("hsl(210, 60%, 50%)", False), ("#ffeb3b", False),
                           ("#333", True), ("#2c3e50", True), ("#f0f4f8", True), ("white", True), ("black", True), ("rgba(0,0,0,.2)", True), ("hsl(0, 0%, 10%)", True)):
            with self.subTest(color=color):
                body = self.req("GET", "/api/visual", raw=True, chat=self.chat({"visuals/color.html": page % color}), path="visuals/color.html")[1].decode()
                self.assertEqual('<meta name="fred"' in body, own)

    def test_a_visual_says_how_tall_it_is(self):
        """It is walled off, so the chat cannot measure it. The body is measured, not the
        document, which is never shorter than the frame and would creep bigger every time."""
        body = self.made("<!DOCTYPE html><html><body>hi</body></html>")[1]
        self.assertIn("postMessage", body)
        self.assertIn("document.body", body)
        self.assertNotIn("documentElement.scrollHeight", body)

    def test_a_visual_that_is_gone(self):
        """The chat still has its box, so what comes up in it is a page and not an error in code."""
        code, body, r = self.req("GET", "/api/visual", raw=True, chat=self.chat(), path="visuals/gone.html")
        self.assertEqual((code, r.getheader("Content-Type")), (404, "text/html; charset=utf-8"))
        self.assertIn(b"The file of this one is gone.", body)
        self.assertIn(b"--ink", body)

    def test_what_he_made_to_show_something_is_not_one_of_your_files(self):
        """Pages he made used to be quoted to him as the user's files, whole passages of script."""
        chat = self.made("<!DOCTYPE html><html><body>zebra stripes in the savanna</body></html>")[0].parts[-3]
        Engine.seen = []; Engine.script = ["Yes."]
        ev = self.send("tell me about zebra stripes in the savanna", chat=chat)
        self.assertEqual([d for t, d in ev if t == "sources"], [])
        self.assertNotIn("zebra stripes in the savanna</body>", Engine.seen[0]["messages"][-1]["content"])
        self.req("PUT", "/api/file", "zebra stripes in the savanna, feeding at nine", chat=chat, path="zoo.txt")
        Engine.script = ["Yes."]
        ev = self.send("tell me about zebra stripes in the savanna", chat=chat)
        self.assertEqual([d["files"] for t, d in ev if t == "sources"], [["zoo.txt:1"]])

    def test_showing_what_is_not_a_picture(self):
        self.put("notes.txt", b"hello"); self.put("broken.png", b"not a picture")
        for path, why in (("notes.txt", "that is not a picture, and show_picture is only for those. The user has the file already"), ("broken.png", "cannot open"),
                          ("gone.png", "cannot open"), ("../../etc/passwd", "outside the folder")):
            Engine.seen = []; Engine.script = [[("show_picture", {"path": path})], "ok"]
            ev = self.send("show me " + path, mode="code")
            got = [d["result"] for t, d in ev if t == "result"][0]
            self.assertTrue(got.startswith("Error"), f"{path}: {got}")
            self.assertIn(why, got)
            self.assertNotIn("pictures", [k for d in [d for t, d in ev if t == "result"] for k in d])
    def test_a_web_picture_needs_online(self):
        Engine.script = [[("show_picture", {"path": "https://example.com/flag.png"})], "ok"]
        ev = self.send("show me the flag", mode="code")
        self.assertIn("offline", [d["result"] for t, d in ev if t == "result"][0])
    def test_attached_picture_reaches_the_engine_and_is_remembered(self):
        for n in range(4): # every length of padding
            data = PNG + b"x" * n
            ev = self.send("What is this?", pictures=["pictures/a.png"], chat=self.chat({"pictures/a.png": data}))
            url = seen_pictures(Engine.seen[-1])[0]; self.assertTrue(url.startswith("data:image/png;base64,")); self.assertEqual(base64.b64decode(url.split(",")[1], validate=True), data)
        self.send("And now?", chat=ev[0][1]["id"])
        self.assertEqual(len(seen_pictures(Engine.seen[-1])), 1); self.assertIn("What is this?", json.dumps(Engine.seen[-1]))
        saved = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]; self.assertEqual(saved["messages"][0]["images"], ["pictures/a.png"]); self.assertNotIn("base64", json.dumps(saved))
        (self.own(ev) / "pictures/a.png").unlink(); self.send("Still there?", chat=ev[0][1]["id"])
        self.assertFalse(seen_pictures(Engine.seen[-1])); self.assertIn("its file is gone", json.dumps(Engine.seen[-1]))
    def test_only_the_newest_four_are_sent(self):
        chat = self.chat({f"p{i}.png": PNG + bytes([i]) for i in range(6)})
        for i in range(6): self.send(f"look {i}", pictures=[f"p{i}.png"], chat=chat)
        got = [base64.b64decode(u.split(",")[1])[-1] for u in seen_pictures(Engine.seen[-1])]; self.assertEqual(got, [2, 3, 4, 5]); self.assertIn("shown earlier", json.dumps(Engine.seen[-1]))
        self.assertIn("limit", self.errors(self.send("all", pictures=[f"p{i}.png" for i in range(5)], chat=chat))[0])
    def test_fred_opens_pictures_himself(self):
        board = b"\xff\xd8\xff\xe0" + b"j" * 50; self.put("board.jpg", board); chat = self.chat({"board.jpg": board})
        for where in {"chat": chat}, {"mode": "code"}: # the chat's own, and the project's
            Engine.script, Engine.seen = [[("read_file", {"path": "board.jpg"})], "ok"], []
            self.send("check it", **where)
            tool = [m for m in Engine.seen[1]["messages"] if m["role"] == "tool"][0]; self.assertEqual(tool["content"][0]["type"], "image_url"); self.assertIn("tool_call_id", tool)
        Engine.seen = []; self.send("What is in board.jpg?", chat=self.chat({"board.jpg": board})); self.assertEqual(len(seen_pictures(Engine.seen[0])), 1)
    def test_bad_pictures(self):
        chat = self.chat({"fake.png": b"not a picture", "big.png": PNG + bytes(12 << 20)})
        for path, why in (("fake.png", "not a PNG"), ("big.png", "12 MB"), ("none.png", "no such file"), ("../../../etc/passwd", "outside"), (7, "outside")):
            self.assertIn(why, self.errors(self.send("look", pictures=[path], chat=chat))[0], path)
        self.assertFalse(Engine.seen)
        Engine.script = [[("read_file", {"path": "fake.png"})], "ok"]; self.send("x", chat=chat); self.assertIn("Error", json.dumps(Engine.seen[-1]))
    def test_picture_the_engine_refuses_does_not_spoil_the_chat(self):
        Engine.script = ["REFUSE", "fine"]
        ev = self.send("look", pictures=["odd.png"], chat=self.chat({"odd.png": PNG})); self.assertIn("stbi", self.errors(ev)[0])
        ev = self.send("never mind", chat=ev[0][1]["id"]); self.assertFalse(self.errors(ev)); self.assertFalse(seen_pictures(Engine.seen[-1]))
    def test_without_vision(self):
        chat = self.chat({"a.png": PNG}); self.send("look", pictures=["a.png"], chat=chat); self.assertTrue(self.req("GET", "/api/status")[1]["vision"])
        Engine.vision = False; self.assertFalse(self.req("GET", "/api/status")[1]["vision"])
        self.assertIn("without vision", self.errors(self.send("look", pictures=["a.png"], chat=chat))[0])
        self.send("go on", chat=chat); self.assertFalse(seen_pictures(Engine.seen[-1]))
        Engine.script = [[("read_file", {"path": "a.png"})], "ok"]; self.send("x", chat=chat); self.assertIn("set up without vision", json.dumps(Engine.seen[-1]))
    def test_every_kind_he_keeps_can_be_asked_for_again(self):
        """show_picture kept a WebP and a BMP that the page was then refused, and the chat said they were
        gone. Whatever he keeps can be asked for again, and what cannot says why."""
        for name, data, type in (("a.png", PNG, "image/png"), ("a.jpg", b"\xff\xd8\xff\xe0" + bytes(300), "image/jpeg"),
                                 ("a.gif", b"GIF89a" + bytes(40), "image/gif"), ("a.webp", b"RIFF\x28\0\0\0WEBPVP8 " + bytes(28), "image/webp"),
                                 ("a.bmp", b"BM" + struct.pack("<IHHI", 300, 7, 9, 54) + bytes(300), "image/bmp")):  # a writer that filled in the two spare fields
            chat = self.chat({name: data})
            st, b, r = self.req("GET", "/api/file", raw=True, chat=chat, path=name)
            self.assertEqual((st, b, r.getheader("Content-Type")), (200, data, type), name)
            Engine.seen = []; Engine.script = [[("show_picture", {"path": name})], "ok"]
            told = [d["result"] for t, d in self.send("show me " + name, chat=chat) if t == "result"][0]
            self.assertTrue(told.startswith(f"Shown in the chat as {name}."), told)
            # the chat shows all five; the engine reads four, and he is told which this is
            sent = seen_pictures(Engine.seen[-1])
            if name == "a.webp":
                self.assertIn("You cannot look at this one yourself, because it is a WebP", told)
                self.assertFalse([u for u in sent if "webp" in u[:24]])
            else:
                self.assertIn("It is above for you to look at.", told)
                self.assertTrue([u for u in sent if u.startswith(f"data:{type};base64,")], name)
        self.put("b.png", bytes(range(48)))                        # named as one, and not one: say so, not "no such file"
        st, b = self.req("GET", "/api/file", project="Home", path="b.png")
        self.assertEqual((st, b["error"]), (415, "That is not a PNG, JPEG, GIF, BMP or WebP picture."))
        self.assertEqual(self.req("GET", "/api/file", project="Home", path="gone.png")[1]["error"], "no such file")

    def test_pictures_can_be_viewed(self):
        self.put("a.png"); st, b, r = self.req("GET", "/api/file", raw=True, project="Home", path="a.png"); self.assertEqual((st, b, r.getheader("Content-Type")), (200, PNG, "image/png"))
        self.put("evil.png", b"<html><script>1</script>"); self.assertTrue(self.req("GET", "/api/file", raw=True, project="Home", path="evil.png")[2].getheader("Content-Type").startswith("text/plain"))

class TestSafety(Server):
    def test_other_sites_are_refused(self):
        self.assertEqual(self.req("GET", "/api/chats", headers={"Host": "evil.example"})[0], 403)
        self.assertEqual(self.req("POST", "/api/stop", "{}", headers={})[0], 403)
        self.assertEqual(self.req("GET", "/", raw=True)[0], 200)
    def test_paths_and_names(self):
        for p in ("../x", "/etc/passwd", "a/../../x", "", "."): self.assertEqual(self.req("PUT", "/api/file", "x", project="Home", path=p)[0], 400, p)
        self.assertEqual(self.req("GET", "/api/files", project="../..")[0], 404)
        self.assertEqual(self.req("POST", "/api/projects", {"name": "../up"})[0], 400)
        self.assertEqual(self.req("POST", "/api/projects", {"name": "My app"})[0], 200)
        self.assertEqual(self.req("POST", "/api/projects", {"name": "My app"})[0], 409)
        self.assertEqual(self.req("GET", "/api/chat", id="../../../../etc/passwd")[0], 404)
    def test_odd_requests(self):
        for raw in (b"GARBAGE\r\n\r\n", b"POST /api/send HTTP/1.1\r\nHost: localhost\r\nX-Fred: 1\r\nContent-Length: -5\r\n\r\n", b"GET / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 999999999999\r\n\r\n",
                    b"POST /api/send HTTP/1.1\r\nHost: localhost\r\nX-Fred: 1\r\nContent-Length: 9\r\n\r\n[[[[[[[[["):
            with socket.create_connection(("127.0.0.1", self.port), 5) as s: s.sendall(raw); self.assertRegex(s.recv(100), rb"HTTP/1.1 4\d\d")
        self.assertEqual(self.req("POST", "/api/send", "[" * 100000)[0], 400)
        self.assertEqual(self.req("GET", "/api/status")[1], {"engine": True, "vision": True, "model": "test-model", "context": 32768, "context_most": 32768, "compact_at": 27172})
    def test_speak(self):
        s, b, r = self.req("POST", "/api/speak", {"text": "# Hi\n```\nsecret code\n```\nDone."}, raw=True)
        w = wave.open(io.BytesIO(b)); self.assertEqual((s, w.getframerate(), w.getnchannels()), (200, 22050, 1)); self.assertLess(w.getnframes() / 22050, 2.5)

class TestNetwork(Server):
    extra = ["--host", "0.0.0.0"]
    def test_key_is_required(self):
        self.assertIn("?key=" + "k" * 20, self.banner)
        self.assertEqual(self.req("GET", "/api/chats")[0], 401); self.assertEqual(self.req("GET", "/", key="wrong")[0], 401)
        s, _, r = self.req("GET", "/", raw=True, key="k" * 20)
        self.assertEqual(s, 302)
        self.assertEqual(self.req("GET", "/api/chats", headers={"Cookie": r.getheader("Set-Cookie").split(";")[0]})[0], 200)

class TestVoice(unittest.TestCase):
    def ph(self, t, *a): return " ".join(subprocess.run([SAY, "-P", *a, "--", t], stdin=subprocess.DEVNULL, capture_output=True, text=True, check=True).stdout.split())
    def wav(self, *a):
        w = wave.open(io.BytesIO(subprocess.run([SAY, "-o", "-", *a], stdin=subprocess.DEVNULL, capture_output=True, check=True).stdout)); n = w.getnframes()
        return struct.unpack(f"<{n}h", w.readframes(n))
    def test_reads_text_properly(self):
        plain = lambda p: "".join(c for c in p.lower() if not c.isdigit())
        for a, b in {"1,234": "one thousand two hundred thirty four", "$5.20": "five dollars and twenty cents", "1984": "nineteen eighty four", "3rd": "third", "7:05": "seven o five", "v 2.4": "v two point four",
                     "main.c": "main dot c", "a == b": "a equals equals b", "Dr. Smith": "doctor smith", "50%": "fifty percent", "“it’s”": "it's", "-5": "minus five"}.items(): self.assertEqual(plain(self.ph(a)), plain(self.ph(b)), a)
        self.assertEqual(plain(self.ph("parseUserID")), plain(self.ph("parse user I D"))); self.assertIn("F R EH1 D", self.ph("Fred"))
    def test_sound(self):
        s = self.wav("Hello, I am Fred.")
        self.assertTrue(1 < len(s) / 22050 < 3, len(s)); self.assertTrue(12000 < max(map(abs, s)) < 32767); self.assertLess(abs(sum(s) / len(s)), 200)
        self.assertEqual(s, self.wav("Hello, I am Fred.")); self.assertLess(len(self.wav("-r", "300", "Hello, I am Fred.")), len(s) * 0.75)
    def test_any_input_is_safe(self):
        for t in ("", " ", "...", "\xff\xfe", "é" * 50, "x" * 5000, "🙂🙂", "```\nunclosed", "9" * 400, "'''", "a'", "$", "1.", "--", "-", "B" * 200): self.wav("-m", "--", t); self.wav("--", t)


class TestDataFolder(unittest.TestCase):
    """Fred's chats live beside the program, in one folder you can move or copy whole."""
    def run_fred(self, home, where):
        env = {**os.environ, "HOME": str(home), "FRED_KEY": "k" * 20, "FRED_ENGINE_PORT": "1"}
        env.pop("FRED_DATA", None)
        p = subprocess.Popen([str(where / "fred"), "--port", str(port())], env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=str(home))
        try:
            time.sleep(1.2)
            p.terminate(); out = p.communicate(timeout=10)[0]
        finally:
            if p.poll() is None: p.kill(); p.wait()
        return out
    def test_data_sits_next_to_the_program(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); home, where = d / "home", d / "opt"
            home.mkdir(); where.mkdir(); shutil.copy(FRED, where / "fred")
            self.run_fred(home, where)
            self.assertTrue((where / "data/chats").is_dir(), "data should be beside the program")
            self.assertFalse((home / "fred-data").exists(), "nothing should be left in the home folder")
    def test_an_old_fred_data_folder_is_brought_along(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); home, where = d / "home", d / "opt"
            (home / "fred-data/chats").mkdir(parents=True); where.mkdir(); shutil.copy(FRED, where / "fred")
            (home / "fred-data/chats/old0000old00001.json").write_text('{"id":"old0000old00001","project":"Home","title":"Before the move","messages":[]}')
            out = self.run_fred(home, where)
            self.assertIn("Moved your chats", out)
            self.assertTrue((where / "data/chats/old0000old00001.json").is_file(), "the old chat should have come along")
            self.assertFalse((home / "fred-data").exists(), "the old folder should be gone")
    def test_chats_from_before_get_their_own_files(self):
        """Everything used to lie in one project, whichever chat it was for. At the first start each chat is given what it
        had: what Fred had put there for it is moved, and the user's own files stay where they are and are copied."""
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); home, where = d / "home", d / "opt"; home.mkdir(); where.mkdir(); shutil.copy(FRED, where / "fred")
            root, chats = where / "data/projects/Home", where / "data/chats"; chats.mkdir(parents=True)
            put = {"visuals/made-1-0.html": b"<p>beam", "visuals/made-2-0.html": b"<p>never shown", "pictures/web-0a1b2c3d-1.jpg": b"\xff\xd8\xff1", "pictures/shed-mjx4k2p90.png": PNG, "sent/mjx4k2p90-report.pdf": b"%PDF", "sent/mjx4k2p91-both.txt": b"both", "notes.txt": b"mine", "main.py": b"x = 1\n", "shots/run.png": PNG}
            for name, data in put.items(): f = root / name; f.parent.mkdir(parents=True, exist_ok=True); f.write_bytes(data)
            (d / "secret.txt").write_text("s3cret")
            tool = lambda name: [{"id": "1", "type": "function", "function": {"name": name, "arguments": "{}"}}]
            def chat(id, *messages, **kw): (chats / f"{id}.json").write_text(json.dumps({"id": id, "project": "Home", "title": "T", "updated": "1700000000", "messages": list(messages), **kw}, separators=(",", ":")))
            talk, code, shared, done, none = ("%016x" % i for i in range(1, 6))
            chat(talk, {"role": "user", "content": "hi", "images": ["pictures/shed-mjx4k2p90.png"], "sources": ["sent/mjx4k2p90-report.pdf", "sent/mjx4k2p91-both.txt", "notes.txt:12", "../../../secret.txt"]},
                 {"role": "assistant", "content": "", "tool_calls": tool("show_visual")}, {"role": "tool", "tool_call_id": "1", "content": "ok", "visuals": ["visuals/made-1-0.html"], "titles": ["Beam"]},
                 {"role": "tool", "content": "ok", "shown": True, "images": ["pictures/web-0a1b2c3d-1.jpg"]}, {"role": "tool", "content": "ok", "shown": True, "images": ["pictures/web-0a1b2c3d-9.jpg"]})
            chat(code, {"role": "user", "content": "run it", "sources": ["main.py:1"]}, {"role": "assistant", "content": "", "tool_calls": tool("run_command")}, {"role": "tool", "content": "ok", "shown": True, "images": ["shots/run.png"]})
            chat(shared, {"role": "user", "content": "and \"mode\":\"x\"", "sources": ["sent/mjx4k2p91-both.txt"]})
            chat(done, {"role": "user", "content": "hi", "sources": ["notes.txt"]}, mode="code")
            chat(none, {"role": "user", "content": "hi"}, project="Gone")
            (where / "data/runs.jsonl").write_text(json.dumps({"chat": shared, "project": "Home", "kind": "code"}) + "\n")
            out = self.run_fred(home, where)
            self.assertIn("Every chat now keeps its own files. 5 moved out of the projects.", out)
            tree = lambda p: sorted(str(f.relative_to(p)) for f in p.rglob("*") if f.is_file())
            get = lambda id: json.loads((chats / f"{id}.json").read_text())
            self.assertEqual(tree(chats / talk), ["notes.txt", "pictures/shed-mjx4k2p90.png", "pictures/web-0a1b2c3d-1.jpg", "sent/mjx4k2p90-report.pdf", "sent/mjx4k2p91-both.txt", "visuals/made-1-0.html"])
            self.assertEqual([(chats / talk / n).read_bytes() for n in ("notes.txt", "pictures/shed-mjx4k2p90.png")], [b"mine", PNG])
            self.assertEqual((tree(chats / code), tree(chats / shared)), (["shots/run.png"], ["sent/mjx4k2p91-both.txt"]))   # two chats had that one, so both have it now
            self.assertEqual(tree(root), ["main.py", "notes.txt", "shots/run.png", "visuals/made-2-0.html"])                   # what nobody mentions is not thrown away
            self.assertEqual([(get(i)["mode"], get(i).get("project"), get(i)["updated"]) for i in (talk, code, shared, none)], [("chat", None, "1700000000"), ("code", "Home", "1700000000"), ("code", "Home", "1700000000"), ("chat", None, "1700000000")])
            self.assertEqual((tree(chats / done) if (chats / done).exists() else [], (d / "secret.txt").read_text()), ([], "s3cret"))
            before = {f: f.stat().st_mtime_ns for f in chats.glob("*.json")}
            self.assertNotIn("Every chat now", self.run_fred(home, where)); self.assertEqual({f: f.stat().st_mtime_ns for f in chats.glob("*.json")}, before) # once is enough
    def test_a_deletion_that_was_cut_short_is_finished(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); home, where = d / "home", d / "opt"; home.mkdir(); where.mkdir(); shutil.copy(FRED, where / "fred")
            p = where / "data/projects"; (p / ".gone-Ab3dEf/src").mkdir(parents=True); (p / ".gone-Ab3dEf/src/a.c").write_text("x"); (p / "Racer").mkdir(); (p / ".mine").mkdir()
            self.run_fred(home, where); self.assertEqual(sorted(x.name for x in p.iterdir()), [".mine", "Racer"]) # and no Home, as there is another
    def test_an_explicit_folder_still_wins(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); home, where, mine = d / "home", d / "opt", d / "mine"
            home.mkdir(); where.mkdir(); shutil.copy(FRED, where / "fred")
            env = {**os.environ, "HOME": str(home), "FRED_KEY": "k" * 20, "FRED_ENGINE_PORT": "1", "FRED_DATA": str(mine)}
            p = subprocess.Popen([str(where / "fred"), "--port", str(port())], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                time.sleep(1.2); p.terminate(); p.communicate(timeout=10)
            finally:
                if p.poll() is None: p.kill(); p.wait()
            self.assertTrue((mine / "chats").is_dir()); self.assertFalse((where / "data").exists())


class TestPage(unittest.TestCase):
    """The page and its script have to agree. A $("id") for an element the page does not have
    returns null, and the next line throws: one stale line took the whole Settings page down."""
    @unittest.skipUnless(shutil.which("node"), "needs node")
    def test_the_scripts_can_be_read(self):
        """One name used twice is enough to stop a whole script, and nothing else here would say so."""
        for f in sorted((ROOT / "ui").glob("*.js")) + [ROOT / "ui/visual.html"]:
            for js in re.findall(r"<script>(.*?)</script>", f.read_text(), re.S) if f.suffix == ".html" else [f.read_text()]:
                r = subprocess.run(["node", "--check", "-"], input=js, capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, f"{f.name}: {r.stderr[:600]}")

    def test_opening_settings_moves_the_panel_and_not_the_window(self):
        """Focusing an element scrolls it into view, and scrollIntoView walks every scrolling
        parent, so wherever the page can scroll at all, both carry it along."""
        js = (ROOT / "ui/app.js").read_text()
        body = re.search(r"function openSettings\(.*?\n\}", js, re.S).group(0)
        code = re.sub(r"/\*.*?\*/|//[^\n]*", "", body, flags=re.S)   # the reason why is in a comment
        self.assertIn("preventScroll: true", code)
        self.assertNotIn("scrollIntoView", code)
        # every focus() in the script either prevents scrolling or is on the message box,
        # which is at the bottom of a pane that is meant to follow it
        for call in re.findall(r'(\$\("([^"]+)"\)[^;\n]*?|\b\w+)\.focus\(([^)]*)\)', js):
            target, name, args = call
            if "preventScroll" in args or name in ("text", "saver-message", "viewer-text"):
                continue
            self.assertNotIn("settings", target, f"{target}.focus() would scroll the page")

    def test_hidden_labels_stay_inside_the_panel_that_scrolls(self):
        """The labels only a screen reader meets are placed by hand. In a panel that is not
        placed itself they belong to the page, and one far down Settings made the page taller
        than the window: the wheel then carried the whole app out of frame."""
        css = (ROOT / "ui/style.css").read_text()
        self.assertRegex(css, r"(?m)^\.hide \{ position: absolute;")
        placed = ", ".join(re.findall(r"(?m)^([^{}\n]+) \{ position: relative; \}$", css)).split(", ")
        panels = re.findall(r"(?m)^(#[\w-]+|\.page|aside ul) \{[^}]*overflow: (?:hidden )?auto", css)
        self.assertIn(".page", panels)
        self.assertRegex((ROOT / "ui/index.html").read_text(), r'<div id="settings-page" class="page"')
        self.assertEqual([p for p in panels if p not in placed], [])
        # and a section is then counted from the panel, with only a little air above it
        body = re.search(r"function openSettings\(.*?\n\}", (ROOT / "ui/app.js").read_text(), re.S).group(0)
        self.assertIn('scrollTop = $(section).closest(".set").offsetTop - 12;', body)

    def test_a_picture_he_showed_sits_on_his_side_and_one_you_added_on_yours(self):
        """They used to share a style, so a picture Fred showed was pushed to the right as if
        the user had sent it, away from the answer it belongs to."""
        css = (ROOT / "ui/style.css").read_text()
        his = re.search(r"^\.shot \{([^}]*)\}", css, re.M).group(1)
        mine = re.search(r"^\.shot\.mine \{([^}]*)\}", css, re.M).group(1)
        self.assertIn("margin: 0 auto 12px 0", his)            # left, with his answer
        self.assertIn("margin: 0 0 12px auto", mine)           # right, with the user's message
        self.assertLess(int(re.search(r"max-width: min\(100%, (\d+)px\)", his).group(1)),
                        int(re.search(r"max-width: min\(100%, (\d+)px\)", mine).group(1)))
        js = (ROOT / "ui/app.js").read_text()
        # the two places a picture is the user's own ask for it; the two where it is his do not
        self.assertEqual(len(re.findall(r"shot\([^)]*,\s*true\)", js)), 2)

    def test_every_element_the_script_asks_for_is_on_the_page(self):
        ids = set(re.findall(r'id="([^"]+)"', (ROOT / "ui/index.html").read_text()))
        self.assertIn("set-context", ids)
        for js in ("app.js", "arch.js", "import.js"):
            for name in sorted(set(re.findall(r'\$\("([^"]+)"\)', (ROOT / "ui" / js).read_text()))):
                self.assertIn(name, ids, f"{js} asks for #{name}, which the page does not have")

if __name__ == "__main__": unittest.main()
