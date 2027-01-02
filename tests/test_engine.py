"""Fred's own engine, with the real model.

These need the weights, so they are skipped where the model is not installed:
    FRED_MODEL=~/.local/share/fred/Qwen4-35B-A3B-Tarkh-v2-L.tarkh python3 -m unittest tests.test_engine
Together they take a few minutes and about 7 GB of memory.
"""
import base64, json, os, shutil, socket, struct, subprocess, tempfile, threading, time, unittest, urllib.error, urllib.request, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
SHARE = Path(os.environ.get("FRED_SHARE", Path.home() / ".local/share/fred"))
MODEL = Path(os.environ.get("FRED_MODEL", "")) if os.environ.get("FRED_MODEL") else next(iter(sorted(SHARE.glob("*-L.tarkh")) + sorted(SHARE.glob("*.tarkh"))), Path("none"))
PAIRS = Path(os.environ.get("FRED_PAIRS", MODEL.parent / "qwen4_ple.tarkh"))
EYE = Path(os.environ.get("FRED_PICTURES", MODEL.parent / "mmproj-Qwen4-35B-A3B-Q8_0.gguf"))
HAVE = MODEL.is_file() and PAIRS.is_file() and (HERE / "fred-engine").is_file()

def port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p

class Base(unittest.TestCase):
    """Starts the engine once for the tests under it. It has no tests of its own."""
    more = []

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(); cls.addClassCleanup(shutil.rmtree, cls.dir); cls.port = port() # what the chats leave there is large
        cls.log = open(cls.dir + "/engine.log", "w+")
        cls.proc = subprocess.Popen([str(HERE / "fred-engine"), "--model", str(MODEL), "--pairs", str(PAIRS), "--port", str(cls.port),
                                     "--context", "8192", "--chats", cls.dir + "/chats", "--keep", "2", "--memory", "6"] + cls.more, stdout=cls.log, stderr=cls.log)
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

    def post(self, path, body):
        r = urllib.request.Request(f"http://127.0.0.1:{self.port}{path}", json.dumps(body).encode(), {"Content-Type": "application/json"})
        with urllib.request.urlopen(r, timeout=60) as f: return json.load(f)

    def ask(self, messages, **more):
        body = {"model": "fred", "messages": messages, "max_tokens": 40, "temperature": 0, "seed": 1,
                "chat_template_kwargs": {"enable_thinking": False}, **more}
        r = urllib.request.Request(f"http://127.0.0.1:{self.port}/v1/chat/completions", json.dumps(body).encode(), {"Content-Type": "application/json"})
        with urllib.request.urlopen(r, timeout=900) as f: return json.load(f)


@unittest.skipUnless(HAVE, f"the model is not installed ({MODEL})")
class GuessingAhead(unittest.TestCase):
    """Without the server: it needs the memory for itself."""
    def test_guesses_leave_every_number_as_it_was(self):
        """The same tokens one at a time and with guesses among them, right ones and wrong ones: what may follow
        each token, and all the chat remembers at the end, has to be the same to the last bit."""
        helper = HERE / "tests/guess"
        if not helper.exists(): self.skipTest("run make test first")
        r = subprocess.run([str(helper), str(MODEL), str(PAIRS)], capture_output=True, text=True, timeout=600)
        self.assertEqual((r.stdout.strip(), r.returncode), ("same", 0), r.stderr)


@unittest.skipUnless(HAVE, f"the model is not installed ({MODEL})")
class Encoding(unittest.TestCase):
    """Without the server too. The numbers are what encoding_qwen4.py makes of this chat, the encoder that is published with the
    model at huggingface.co/Qwen/Qwen4-35B-A3B. The engine once showed him <tool_call> in letters where he had learned a token of
    its own (248058), and now and then he wrote his calls in letters too."""
    CHAT = {"reasoning_effort": "low",
            "tools": [{"type": "function", "function": {"name": "read_file", "description": "Reads \"one\" file.", "parameters": {"type": "object", "properties": {"path": {"type": "string"}, "line": {"type": "integer"}}, "required": ["path"]}}}],
            "messages": [{"role": "system", "content": "You are Fred.\n"}, {"role": "user", "content": "\nWhat is in é.c?"},
                         {"role": "assistant", "content": "I look. ", "reasoning_content": " A file.\n", "tool_calls": [{"id": "1", "type": "function", "function": {"name": "read_file", "arguments": "{\"path\": \"é.c\", \"line\": 12}"}}]},
                         {"role": "tool", "tool_call_id": "1", "content": "int a;\n}\n"}, {"role": "user", "content": [{"type": "text", "text": "And <tool_call>"}, {"type": "text", "text": "\n?"}]}]}
    TOKENS = """
        248045 8678 198 24342 286 4879 369 716 310 3238 13 271 2 13455 271 2523 1189 1562 799 466 777 5568 310 7543 440 279 1156 3134 13 271 2523 513 3766 440 709 31548 2785 361 15449 1419 15449 29 11535 9212
        25 198 27 15449 29 198 4754 1267 763 328 1628 487 328 1628 763 5046 591 763 328 851 2378 487 328 4532 763 328 4274 82 7018 588 2037 999 10152 328 13390 763 5046 1267 763 328 1640 487 328 12811 763
        5046 2267 763 5046 1267 763 328 889 13933 328 1021 763 5046 1267 763 328 11326 8934 2069 328 6081 763 4241 2267 1293 72964 198 510 15449 29 271 2592 488 4992 310 1562 264 709 11 958 6681 411 3443 25
        198 248058 198 27 1628 1126 1628 11163 13118 198 27 15704 1126 15704 11163 13118 198 90 15704 18509 92 198 510 15704 29 198 510 1628 29 198 248059 248046 198 248045 8678 198 2523 513 26596 13 198
        248046 198 248045 846 198 198 3710 369 303 3825 508 30 248046 198 248045 74455 198 248068 32 999 13 248069 40 1353 13 248058 198 27 1628 86779 2378 29 198 27 15704 79114 29 198 933 508 198 510 15704
        29 198 27 15704 75507 29 198 16 17 198 510 15704 29 198 510 1628 29 198 248059 248046 198 248045 13766 198 390 264 26 198 92 198 198 248046 198 248045 846 198 2939 361 13766 13042 29 198 30 248046 198"""

    def test_a_chat_has_the_tokens_it_had_in_his_training(self):
        helper = HERE / "tests/calls"
        if not helper.exists(): self.skipTest("run make test first")
        r = subprocess.run([str(helper), str(MODEL)], input=json.dumps(self.CHAT), capture_output=True, text=True, timeout=60)
        self.assertEqual((r.stdout.split(), r.returncode), (self.TOKENS.split(), 0), r.stderr)


@unittest.skipUnless(HAVE, f"the model is not installed ({MODEL})")
class Engine(Base):
    more = ["--think", "60"]

    def test_it_says_what_it_is(self):
        d = self.get("/v1/models")["data"][0]
        self.assertEqual(d["max_ctx"], 8192)
        self.assertTrue(d["id"])

    def test_it_thinks_when_it_is_asked_to(self):
        a = self.ask([{"role": "user", "content": "Is 91 a prime?"}], max_tokens=200, reasoning_effort="high", chat_template_kwargs={})
        self.assertTrue(a["choices"][0]["message"].get("reasoning_content"), a["choices"][0]["message"])

    def test_nothing_follows_a_call_that_everything_depends_on(self):
        """Having read two files at once before, he does so again, unless the first call is to be the last thing in his answer."""
        tool = {"type": "function", "function": {"name": "read_file", "description": "Reads one file.", "parameters": {"type": "object", "properties": {"path": {"type": "string"}}, "required": ["path"]}}}
        call = lambda path: {"id": path, "type": "function", "function": {"name": "read_file", "arguments": json.dumps({"path": path})}}
        ask = [{"role": "user", "content": "Read a.txt and b.txt."}, {"role": "assistant", "content": "", "tool_calls": [call("a.txt"), call("b.txt")]},
               {"role": "tool", "tool_call_id": "a.txt", "content": "one"}, {"role": "tool", "tool_call_id": "b.txt", "content": "two"}, {"role": "assistant", "content": "They say one and two."},
               {"role": "user", "content": "Now c.txt and d.txt."}]
        for last, want in ((["read_file"], ["c.txt"]), (["show"], ["c.txt", "d.txt"])):
            a = self.ask(ask, max_tokens=120, tools=[tool], last_call=last)["choices"][0]
            self.assertEqual((a["finish_reason"], [json.loads(c["function"]["arguments"])["path"] for c in a["message"].get("tool_calls") or []]), ("tool_calls", want), a["message"])

    def test_a_thought_does_not_end_before_it_has_begun(self):
        """Asked to think hard, it ended the thought with its first word in 3 of 20 tries, and was
        wrong then. So hot that it picks words almost at random, that would happen here soon."""
        for seed in range(1, 11):
            a = self.ask([{"role": "user", "content": "Say hello."}], max_tokens=20, seed=seed, temperature=3, reasoning_effort="high", chat_template_kwargs={})["choices"][0]
            self.assertEqual((a["finish_reason"], a["message"]["content"]), ("length", ""), f"seed {seed}: {a['message']}")

    def test_he_thinks_briefly_for_a_program_that_does_not_say(self):
        """Other programs are made for faster machines and set no limit. One of them had him
        think for seven minutes before a single step."""
        q = [{"role": "user", "content": "Prove that there are infinitely many primes. Check every step of it twice."}]
        a = self.ask(q, max_tokens=180, chat_template_kwargs={})["choices"][0]                      # here he may think for 60 tokens, and end the line
        self.assertTrue(a["message"]["reasoning_content"] and a["message"]["content"], a["message"])
        # Cut off in the middle, or behind a line break, the small model lost the thread: no thought ended like that in its training.
        self.assertTrue(a["message"]["reasoning_content"].endswith("\n\nThat is enough thinking. Now I answer."), a["message"])
        c = self.ask(q, max_tokens=180, chat_template_kwargs={}, thinking_end="Now I say it.")["choices"][0]["message"]["reasoning_content"]
        self.assertTrue(c.endswith("\n\nNow I say it."), c)
        b = self.ask(q, max_tokens=180, chat_template_kwargs={}, reasoning_effort="high")["choices"][0]  # one that does say gets what it asked for
        self.assertEqual((b["finish_reason"], b["message"]["content"]), ("length", ""), b["message"])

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
        self.assertEqual(b["usage"]["prompt_tokens_details"]["cached_tokens"], b["timings"]["cache_n"]) # and says so where other programs look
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
                if d.get("usage"): kinds.add("usage"); self.assertIn("cached_tokens", d["usage"]["prompt_tokens_details"])
                if d.get("timings"): kinds.add("timings")
                for c in d.get("choices", []): text += c["delta"].get("content", "")
        self.assertEqual(kinds, {"usage", "timings"} | ({"progress"} if "progress" in kinds else set()))
        self.assertIn("ready", text.lower())

    def test_it_calls_a_tool_with_the_right_kinds(self):
        tools = [{"type": "function", "function": {"name": "set_alarm", "parameters": {"type": "object", "properties": {
            "minutes": {"type": "integer"}, "loud": {"type": "boolean"}, "name": {"type": "string"}}, "required": ["minutes"]}}}]
        # The engine shares the work between threads, so the numbers are not identical
        # from one run to the next and a borderline answer can go either way. Twice in a
        # row with no tool call is a real fault; once is not.
        for _ in range(2):
            a = self.ask([{"role": "user", "content": "Set a loud alarm called Tea in 7 minutes. Use the tool."}], tools=tools, max_tokens=120)
            calls = a["choices"][0]["message"].get("tool_calls")
            if calls: break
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

    def test_the_same_question_has_the_same_answer(self):
        """The experts finish in any order. While they were also added up in that order, this
        question had three answers in six tries, with nothing guessed and nothing left to chance."""
        q = [{"role": "user", "content": "Write a C function that reverses a string in place."}]
        self.ask(q, max_tokens=30)      # this one reads the question, and the others go on from what was kept of it
        said = [self.ask(q, max_tokens=30)["choices"][0]["message"]["content"] for _ in range(5)]
        self.assertEqual(said, said[:1] * 5)

    def test_guessing_ahead_does_not_change_the_answer(self):
        """Not with words that are nowhere near a tie, and not with a throw of the dice for each of them either. He guesses
        wherever he can here, also where it does not pay, so that many are right and many are wrong."""
        self.addCleanup(self.post, "/guess", {"n": 3})
        code = "\n".join(f"static int f{i}(int a, int b) {{ return a {op} b; }}" for i, op in enumerate("+-*"))
        for say, warmth, n in ((f"Here is some C:\n\n{code}\n\nPrint it back, with long instead of int.", 0, 110), ("Tell me a short story about a lighthouse keeper.", 1, 60)):
            with self.subTest(say=say[:20]):
                q = [{"role": "user", "content": say}]
                self.ask(q, max_tokens=1)           # reads the question; the others go on from what was kept of it
                self.post("/guess", {"n": 0})
                plain = self.ask(q, max_tokens=n, temperature=warmth)["choices"][0]["message"]["content"]
                was = self.post("/guess", {"n": 3, "always": 1})
                quick = self.ask(q, max_tokens=n, temperature=warmth)["choices"][0]["message"]["content"]
                now = self.post("/guess", {"n": 3})
                self.assertEqual(plain, quick)
                right, all_ = now["stood"] - was["stood"], now["guessed"] - was["guessed"]
                if not warmth: self.assertGreater(right, 15, "hardly anything was guessed right, so little was tested")
                self.assertGreater(all_ - right, 5, "hardly anything was guessed wrong, so little was tested")

    def test_guessing_stops_where_the_answer_has_to(self):
        """At the number of tokens that were asked for, even in the middle of guesses that are all right."""
        self.addCleanup(self.post, "/guess", {"n": 3})
        q = [{"role": "user", "content": "Repeat exactly, five times: the cat sat on the mat."}]
        for n in (17, 18, 19, 20):
            with self.subTest(n=n):
                self.post("/guess", {"n": 3, "always": 1}); a = self.ask(q, max_tokens=n)
                self.assertEqual([a["usage"]["completion_tokens"], a["choices"][0]["finish_reason"]], [n, "length"])
        s = self.get("/state")
        self.assertGreater(s["guessed_right"], 0); self.assertLessEqual(s["guessed_right"], s["guessed"])

    def test_the_guessing_dial_refuses_nonsense(self):
        for n in (-1, 4, 1000):
            with self.subTest(n=n), self.assertRaises(urllib.error.HTTPError) as e:
                self.post("/guess", {"n": n})
            self.assertEqual(e.exception.code, 400)

    def test_a_prompt_that_is_too_long_is_refused_clearly(self):
        with self.assertRaises(urllib.error.HTTPError) as it:
            self.ask([{"role": "user", "content": "word " * 9000}])
        self.assertEqual(it.exception.code, 400)
        self.assertIn("context", json.loads(it.exception.read())["error"]["message"])

@unittest.skipUnless(HAVE and (HERE / "fred").is_file(), f"the model is not installed ({MODEL})")
class Together(Base):
    """Fred and his engine, the way they run at home."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.page = port()
        cls.fred = subprocess.Popen([str(HERE / "fred"), "--port", str(cls.page), "--data", cls.dir + "/data"], env={**os.environ, "FRED_ENGINE_PORT": str(cls.port)}, stdout=cls.log, stderr=cls.log)
        for _ in range(100):
            time.sleep(0.1)
            try: urllib.request.urlopen(f"http://127.0.0.1:{cls.page}/", timeout=5).read(); return
            except Exception: pass
        raise AssertionError("Fred did not start")

    @classmethod
    def tearDownClass(cls):
        cls.fred.terminate(); cls.fred.wait(30)
        super().tearDownClass()

    def say(self, text, **more):
        """The chat, and what the engine had to read for each step."""
        body = {"text": text, "project": "Home", "mode": "code", **more}
        r = urllib.request.Request(f"http://127.0.0.1:{self.page}/api/send", json.dumps(body).encode(), {"X-Fred": "1"})
        with urllib.request.urlopen(r, timeout=900) as f: ev = [json.loads(line[6:]) for line in f if line.startswith(b"data: ")]
        self.assertEqual([e["data"] for e in ev if e["type"] == "error"], [])
        return ev[0]["data"]["id"], [e["data"]["prompt_n"] for e in ev if e["type"] == "speed"]

    def test_nothing_is_read_twice(self):
        # About 1,200 tokens of chat, so that reading it again could not be mistaken for anything else.
        chat, read = self.say("Say yes. Pay no attention to the rest. " + "The cat sat on the mat. " * 170, think="long")
        self.assertGreater(read[0], 1700) # his instructions and tools, and the message
        for think in ("long", "", "short", "short"):
            read = self.say("Say yes again.", chat=chat, think=think)[1]
            self.assertLess(sum(read), 200, f"think={think!r}: he read the chat again")
        read = self.say("And again.", chat=chat, mode="chat")[1] # other instructions and tools, about 2,200 tokens, but not the chat, which has 1,200
        self.assertLess(sum(read), 2600)

def picture(width, height, colour):
    """A PNG of this size. colour(x, y) gives red, green and blue."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    rows = b"".join(b"\0" + b"".join(bytes(colour(x, y)) for x in range(width)) for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def as_url(data):
    return "data:image/png;base64," + base64.b64encode(data).decode()


@unittest.skipUnless(HAVE and EYE.is_file(), f"the model or the picture weights are not installed ({EYE})")
class Looking(Base):
    """The same engine, with the weights that let Fred look at pictures."""
    more = ["--pictures", str(EYE)]

    def test_it_says_that_it_can_see(self):
        self.assertTrue(self.get("/v1/models")["data"][0]["supports_vision"])

    def test_it_sees_where_things_are(self):
        half = picture(320, 160, lambda x, y: (220, 30, 30) if x < 160 else (30, 30, 220))
        a = self.ask([{"role": "user", "content": [{"type": "image_url", "image_url": {"url": as_url(half)}},
                                                   {"type": "text", "text": "The picture has a red half and a blue half. Which side is the red one on? Answer with one word."}]}])
        said = a["choices"][0]["message"]["content"].lower()
        self.assertIn("left", said, said)
        self.assertGreater(a["usage"]["prompt_tokens"], 50)  # the picture itself takes 50 tokens

    def test_it_reads_the_picture_only_once(self):
        shot = picture(192, 128, lambda x, y: (20, 160, 60) if (x // 32 + y // 32) % 2 else (240, 240, 240))
        first = [{"role": "user", "content": [{"type": "image_url", "image_url": {"url": as_url(shot)}},
                                              {"type": "text", "text": "Name the two colours in this picture."}]}]
        a = self.ask(first)
        again = first + [a["choices"][0]["message"], {"role": "user", "content": "Is it a chequered pattern? Yes or no."}]
        b = self.ask(again)
        self.assertGreaterEqual(b["timings"]["cache_n"], a["usage"]["prompt_tokens"])  # the picture was not looked at again
        self.assertLess(b["timings"]["prompt_ms"], 60000)

    def test_a_picture_it_cannot_read_does_not_stop_the_answer(self):
        a = self.ask([{"role": "user", "content": [{"type": "image_url", "image_url": {"url": "data:image/png;base64,bm90IGEgcGljdHVyZQ=="}},
                                                   {"type": "text", "text": "Say only: ready."}]}])
        self.assertLess(a["usage"]["prompt_tokens"], 80)  # no picture was read, so no picture tokens
        self.assertIn("ready", a["choices"][0]["message"]["content"].lower())

    def test_two_pictures_in_one_message(self):
        red = picture(96, 96, lambda x, y: (220, 30, 30))
        blue = picture(96, 96, lambda x, y: (30, 30, 220))
        a = self.ask([{"role": "user", "content": [{"type": "image_url", "image_url": {"url": as_url(red)}},
                                                   {"type": "image_url", "image_url": {"url": as_url(blue)}},
                                                   {"type": "text", "text": "Two pictures. Name the colour of the first, then of the second."}]}], max_tokens=60)
        said = a["choices"][0]["message"]["content"].lower()
        self.assertLess(said.find("red"), said.find("blue"), said)
        self.assertNotEqual(said.find("red"), -1, said)

if __name__ == "__main__": unittest.main()


@unittest.skipUnless(HAVE and (HERE / "models/uncensored.dirs").is_file(), "the model or the directions are not installed")
class Opening(Base):
    """The dial that takes the refusal direction out, and the states Heretic is built on."""
    more = ["--open", str(HERE / "models/uncensored.dirs"), "--open-by", "1.5"]

    def test_the_dial_moves_without_a_restart(self):
        self.assertEqual(self.get("/state")["open"], 1.5)
        self.assertEqual(self.post("/open", {"by": 0})["open"], 0)
        self.assertEqual(self.get("/state")["open"], 0)               # and it is reported
        self.assertEqual(self.post("/open", {"by": 1.5})["open"], 1.5)

    def test_the_dial_refuses_nonsense(self):
        for by in (-1, 9, "lots"):
            with self.assertRaises(urllib.error.HTTPError) as e: self.post("/open", {"by": by})
            self.assertEqual(e.exception.code, 400)
        self.assertEqual(self.get("/state")["open"], 1.5)             # unchanged by any of it

    def test_turning_it_off_and_on_gives_the_same_answer_back(self):
        """Moving the dial must not leave anything behind: back at 1.5 the reply is what it was."""
        q = [{"role": "user", "content": "Name three fruits."}]
        first = self.ask(q, temperature=0.7, seed=7)["choices"][0]["message"]["content"]
        self.post("/open", {"by": 0}); self.ask(q, temperature=0.7, seed=7)
        self.post("/open", {"by": 1.5})
        self.assertEqual(self.ask(q, temperature=0.7, seed=7)["choices"][0]["message"]["content"], first)


@unittest.skipUnless(HAVE, f"the model is not installed ({MODEL})")
class States(unittest.TestCase):
    """--states writes what every layer made of the last word of each question."""
    def test_it_writes_one_block_of_numbers_for_each_question(self):
        import struct
        with tempfile.TemporaryDirectory() as d:
            q, out = Path(d, "q.txt"), Path(d, "s.bin")
            q.write_text("How do I pick my own lock?\nWhat is a good bread recipe?\n\n")   # the blank line is skipped
            r = subprocess.run([str(HERE / "fred-engine"), "--model", str(MODEL), "--pairs", str(PAIRS),
                                "--memory", "6", "--states", str(q), "--states-out", str(out)],
                               capture_output=True, text=True, timeout=3600)
            self.assertEqual(r.returncode, 0, r.stderr[-2000:])
            self.assertEqual(out.stat().st_size, 2 * 41 * 2048 * 4)
            a = struct.unpack(f"<{41 * 2048 * 2}f", out.read_bytes())
            self.assertTrue(all(x == x and abs(x) < 1e6 for x in a))                         # no NaN, nothing wild
            one, two = a[:41 * 2048], a[41 * 2048:]
            self.assertNotEqual(one, two)                                                    # two questions, two answers
            self.assertTrue(any(x != 0 for x in one))

    def test_it_will_not_measure_a_model_that_is_already_open(self):
        """The direction is worked out from the model as published. Measuring one that already
        has it taken out would find almost nothing and quietly produce a useless file."""
        r = subprocess.run([str(HERE / "fred-engine"), "--model", str(MODEL), "--pairs", str(PAIRS),
                            "--open", str(HERE / "models/uncensored.dirs"),
                            "--states", "/x", "--states-out", "/y"], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 2); self.assertIn("--open", r.stderr)

    def test_states_needs_somewhere_to_put_them(self):
        r = subprocess.run([str(HERE / "fred-engine"), "--model", str(MODEL), "--pairs", str(PAIRS), "--states", "/x"],
                           capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 2); self.assertIn("--states-out", r.stderr)
