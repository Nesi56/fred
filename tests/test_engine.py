"""Fred's own engine, with the real model.

These need the weights, so they are skipped where the model is not installed:
    FRED_MODEL=~/.local/share/fred/Qwen4-35B-A3B-Tarkh-v2-L.tarkh python3 -m unittest tests.test_engine
Together they take a few minutes and about 7 GB of memory.
"""
import json, os, socket, subprocess, tempfile, threading, time, unittest, urllib.error, urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
SHARE = Path(os.environ.get("FRED_SHARE", Path.home() / ".local/share/fred"))
MODEL = Path(os.environ.get("FRED_MODEL", "")) if os.environ.get("FRED_MODEL") else next(iter(sorted(SHARE.glob("*-L.tarkh")) + sorted(SHARE.glob("*.tarkh"))), Path("none"))
PAIRS = Path(os.environ.get("FRED_PAIRS", MODEL.parent / "qwen4_ple.tarkh"))
HAVE = MODEL.is_file() and PAIRS.is_file() and (HERE / "fred-engine").is_file()

def port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p

@unittest.skipUnless(HAVE, f"the model is not installed ({MODEL})")
class Engine(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(); cls.port = port()
        cls.log = open(cls.dir + "/engine.log", "w+")
        cls.proc = subprocess.Popen([str(HERE / "fred-engine"), "--model", str(MODEL), "--pairs", str(PAIRS), "--port", str(cls.port),
                                     "--context", "8192", "--chats", cls.dir + "/chats", "--keep", "2", "--memory", "6"], stdout=cls.log, stderr=cls.log)
        for _ in range(300):
            time.sleep(1)
            try: cls.get("/v1/models"); return
            except Exception: pass
            if cls.proc.poll() is not None: break
        cls.log.seek(0); raise AssertionError("the engine did not start:\n" + cls.log.read())

    @classmethod
    def tearDownClass(cls):
        cls.proc.terminate(); cls.proc.wait(30); cls.log.close()

    @classmethod
    def get(cls, path):
        with urllib.request.urlopen(f"http://127.0.0.1:{cls.port}{path}", timeout=30) as f: return json.load(f)

    def ask(self, messages, **more):
        body = {"model": "fred", "messages": messages, "max_tokens": 40, "temperature": 0, "seed": 1,
                "chat_template_kwargs": {"enable_thinking": False}, **more}
        r = urllib.request.Request(f"http://127.0.0.1:{self.port}/v1/chat/completions", json.dumps(body).encode(), {"Content-Type": "application/json"})
        with urllib.request.urlopen(r, timeout=900) as f: return json.load(f)

    def test_it_says_what_it_is(self):
        d = self.get("/v1/models")["data"][0]
        self.assertEqual(d["max_ctx"], 8192)
        self.assertTrue(d["id"])

    def test_it_thinks_when_it_is_asked_to(self):
        a = self.ask([{"role": "system", "content": "Reasoning effort is set to high."}, {"role": "user", "content": "Is 91 a prime?"}],
                     max_tokens=200, chat_template_kwargs={"enable_thinking": True})
        self.assertTrue(a["choices"][0]["message"].get("reasoning_content"), a["choices"][0]["message"])

    def test_it_answers_and_counts_the_time(self):
        a = self.ask([{"role": "user", "content": "Finish this and stop: the capital of France is"}], max_tokens=24)
        self.assertIn("Paris", a["choices"][0]["message"]["content"])
        t = a["timings"]
        for k in ("prompt_n", "cache_n", "prompt_ms", "prompt_per_second", "predicted_n", "predicted_ms", "predicted_per_second"): self.assertIn(k, t)
        self.assertGreater(t["predicted_per_second"], 1)
        self.assertEqual(a["usage"]["prompt_tokens"] > 0, True)

    def test_it_keeps_what_it_has_read(self):
        first = [{"role": "user", "content": "My name is Nesi. Say only: hello Nesi."}]
        a = self.ask(first)
        again = first + [a["choices"][0]["message"], {"role": "user", "content": "What is my name? One word."}]
        b = self.ask(again)
        self.assertGreater(b["timings"]["cache_n"], 10) # it did not read the first message again
        self.assertIn("Nesi", b["choices"][0]["message"]["content"])

    def test_two_chats_at_once(self):
        out = {}
        def one(i): out[i] = self.ask([{"role": "user", "content": f"Count from {i} to {i + 3}, numbers only."}], max_tokens=20)
        ts = [threading.Thread(target=one, args=(i,)) for i in (1, 50)]
        for t in ts: t.start()
        for t in ts: t.join(900)
        self.assertEqual(sorted(out), [1, 50])
        for i, a in out.items(): self.assertIn(str(i), a["choices"][0]["message"]["content"])

    def test_it_streams(self):
        body = {"model": "fred", "messages": [{"role": "user", "content": "Reply with one word: ready"}], "max_tokens": 24, "stream": True,
                "chat_template_kwargs": {"enable_thinking": False}, "return_progress": True, "stream_options": {"include_usage": True}}
        r = urllib.request.Request(f"http://127.0.0.1:{self.port}/v1/chat/completions", json.dumps(body).encode(), {"Content-Type": "application/json"})
        kinds, text = set(), ""
        with urllib.request.urlopen(r, timeout=900) as f:
            for line in f:
                if not line.startswith(b"data: ") or line[6:].strip() == b"[DONE]": continue
                d = json.loads(line[6:])
                if d.get("prompt_progress"): kinds.add("progress")
                if d.get("usage"): kinds.add("usage")
                if d.get("timings"): kinds.add("timings")
                for c in d.get("choices", []): text += c["delta"].get("content", "")
        self.assertEqual(kinds, {"usage", "timings"} | ({"progress"} if "progress" in kinds else set()))
        self.assertIn("ready", text.lower())

    def test_it_calls_a_tool_with_the_right_kinds(self):
        tools = [{"type": "function", "function": {"name": "set_alarm", "parameters": {"type": "object", "properties": {
            "minutes": {"type": "integer"}, "loud": {"type": "boolean"}, "name": {"type": "string"}}, "required": ["minutes"]}}}]
        a = self.ask([{"role": "user", "content": "Set a loud alarm called Tea in 7 minutes. Use the tool."}], tools=tools, max_tokens=120)
        calls = a["choices"][0]["message"].get("tool_calls")
        self.assertTrue(calls, a["choices"][0]["message"])
        args = json.loads(calls[0]["function"]["arguments"])
        self.assertEqual(args["minutes"], 7)
        self.assertIsInstance(args["minutes"], int)
        if "loud" in args: self.assertIsInstance(args["loud"], bool)

    def test_it_says_how_it_is_doing(self):
        s = self.get("/state")
        self.assertEqual(s["engine"], "Fred")
        for k in ("threads", "context", "experts_bytes", "experts_all", "memory_free", "chats_bytes"): self.assertIn(k, s)
        self.assertGreater(s["experts_all"], 1e9)
        e = self.get("/experts")
        self.assertEqual([e["layers"], e["active"]], [40, 8])
        self.assertEqual(len(e["uses"]), e["layers"] * e["experts"])

    def test_a_prompt_that_is_too_long_is_refused_clearly(self):
        with self.assertRaises(urllib.error.HTTPError) as it:
            self.ask([{"role": "user", "content": "word " * 9000}])
        self.assertEqual(it.exception.code, 400)
        self.assertIn("context", json.loads(it.exception.read())["error"]["message"])

if __name__ == "__main__": unittest.main()
