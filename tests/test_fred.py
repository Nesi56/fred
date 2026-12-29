"""Tests for fred and fred-say. Standard library only.
Set FRED_BIN / FRED_SAY to test other builds, for example with sanitizers."""
import http.client, http.server, io, json, os, shutil, socket, struct, subprocess, tempfile, threading, time, unittest, urllib.parse, wave, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FRED = os.environ.get("FRED_BIN", str(ROOT / "fred"))
SAY = os.environ.get("FRED_SAY", str(ROOT / "fred-say"))

def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0)); return s.getsockname()[1]

class Engine(http.server.BaseHTTPRequestHandler):
    """Replays scripted replies in the engine's streaming format."""
    script, seen, slow = [], [], False
    def log_message(self, *a): pass
    def do_GET(self):
        b = b'{"data":[{"id":"test-model"}]}'
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        Engine.seen.append(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        def ev(d): self.wfile.write(b"data: " + json.dumps(d).encode() + b"\n\n"); self.wfile.flush()
        def delta(d, fin=None): ev({"choices": [{"index": 0, "delta": d, "finish_reason": fin}]})
        try:
            delta({"role": "assistant"})
            step = Engine.script.pop(0) if Engine.script else "ok"
            if Engine.slow:
                for _ in range(200): delta({"content": "word "}); time.sleep(0.05)
            if isinstance(step, str):
                for i in range(0, len(step), 7): delta({"content": step[i:i + 7]})
                delta({}, "stop")
            else:
                for i, (name, args) in enumerate(step):
                    a = json.dumps(args) if not isinstance(args, str) else args
                    delta({"tool_calls": [{"index": i, "id": f"c{i}", "type": "function", "function": {"name": name, "arguments": ""}}]})
                    for k in range(0, len(a), 9): delta({"tool_calls": [{"index": i, "function": {"arguments": a[k:k + 9]}}]})
                delta({}, "tool_calls")
            ev({"choices": [], "timings": {"predicted_per_second": 9.5}})
            self.wfile.write(b"data: [DONE]\n\n")
        except (BrokenPipeError, ConnectionResetError): pass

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
    def setUp(self): Engine.script, Engine.seen, Engine.slow = [], [], False
    def req(self, method, url, body=None, headers=None, raw=False, **query):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        if query: url += "?" + urllib.parse.urlencode(query)
        if isinstance(body, dict): body = json.dumps(body)
        c.request(method, url, body, {"X-Fred": "1"} if headers is None else headers)
        r = c.getresponse(); b = r.read(); c.close()
        return (r.status, b, r) if raw else (r.status, json.loads(b) if r.getheader("Content-Type") == "application/json" else b)
    def send(self, text, allow=None, stop_after=None, **kw):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("POST", "/api/send", json.dumps({"text": text, "project": "Home", **kw}), {"X-Fred": "1"})
        r, out = c.getresponse(), []
        if r.status != 200: b = r.read(); c.close(); return r.status, json.loads(b)
        for line in r:
            if not line.startswith(b"data: "): continue
            e = json.loads(line[6:]); out.append((e["type"], e["data"]))
            if e["type"] == "approve": self.assertEqual(self.req("POST", "/api/approve", {"id": e["data"]["id"], "allow": bool(allow)})[0], 200)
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
        self.assertEqual([m["content"] for m in Engine.seen[1]["messages"][1:]], ["Hi Fred", "Hello **there**, naïve ☃ \U0001F600.", "More"])
        saved = self.req("GET", "/api/chat", id=chat)[1]
        self.assertEqual([len(saved["messages"]), saved["title"]], [4, "Hi Fred"])
        self.assertIn(chat, [c["id"] for c in self.req("GET", "/api/chats")[1]])
        self.assertEqual(self.req("DELETE", "/api/chat", id=chat)[0], 200)
        self.assertEqual(self.req("GET", "/api/chat", id=chat)[0], 404)
