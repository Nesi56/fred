"""The scripts that start Fred.

run-on-pc.sh is run for real, with a stand-in engine in place of the 12 GB model, so that a
mistake in it shows up here and not the first time somebody tries to start Fred.
"""
import json, os, re, signal, socket, subprocess, sys, tempfile, time, unittest, urllib.error, urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
SCRIPTS = sorted(p for p in (HERE / "scripts").iterdir() if p.is_file() and (p.suffix == ".sh" or p.name in ("fred-engine", "tarkh-engine")))

STAND_IN = r'''#!/usr/bin/env python3
"""Stands in for the engine: answers like it does, with no model."""
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
port = 8485
for i, a in enumerate(sys.argv):
    if a == "--port": port = int(sys.argv[i + 1])
print("fred-engine: ready after 0.0 seconds, 1 thread, http://127.0.0.1:%d" % port, flush=True)
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, o):
        b = json.dumps(o).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        if self.path == "/v1/models": self.send({"data": [{"id": "Fred", "supports_vision": True, "max_ctx": 8192}]})
        elif self.path == "/state": self.send({"engine": "Fred", "threads": 1, "context": 8192})
        else: self.send({})
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        self.send({"choices": [{"message": {"role": "assistant", "content": "hello."}, "finish_reason": "stop"}],
                   "usage": {"prompt_tokens": 9, "completion_tokens": 2},
                   "timings": {"prompt_n": 9, "cache_n": 0, "prompt_ms": 1, "prompt_per_second": 9,
                               "predicted_n": 2, "predicted_ms": 1, "predicted_per_second": 2}})
HTTPServer(("127.0.0.1", port), H).serve_forever()
'''


def hear_ctrl_c():
    """A shell tells what it starts in the background to ignore Ctrl+C. Tests that run there would pass that on."""
    signal.signal(signal.SIGINT, signal.SIG_DFL)


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


class Shell(unittest.TestCase):
    def test_every_script_is_valid_shell(self):
        for p in SCRIPTS:
            with self.subTest(script=p.name):
                self.assertEqual(subprocess.run(["bash", "-n", str(p)], capture_output=True, text=True).returncode, 0)

    @unittest.skipUnless(subprocess.run(["sh", "-c", "command -v shellcheck"], capture_output=True).returncode == 0, "shellcheck is not installed")
    def test_shellcheck_is_happy(self):
        out = subprocess.run(["shellcheck", "-x", "-e", "SC1091", *[str(p) for p in SCRIPTS]], capture_output=True, text=True, cwd=HERE)
        self.assertEqual(out.returncode, 0, out.stdout)

    def test_no_variable_is_used_before_it_is_set(self):
        """set -u turns a misspelt name into a crash at the worst moment, so look for the ones we can."""
        for p in SCRIPTS:
            text = p.read_text()
            if "set -u" not in text and "set -euo" not in text: continue
            set_here = set(re.findall(r"^\s*(?:export\s+)?([A-Za-z_][A-Za-z0-9_]*)=", text, re.M))
            set_here |= set(re.findall(r"export ([A-Za-z_][A-Za-z0-9_]*)=", text))
            set_here |= set(re.findall(r"for ([A-Za-z_][A-Za-z0-9_]*) in", text)) | {"PWD", "HOME", "PATH", "IFS", "BASH_SOURCE", "DISPLAY", "SHARE", "WEIGHTS", "PLE", "EYE", "UNCENSORED", "DRAFT", "TARKH_TAG", "TARKH_COMMIT", "HF", "EYE_HF"}
            for name in re.findall(r'"\$\{?([A-Z][A-Z0-9_]{2,})\}?"', text):
                if name in set_here or re.search(r"\$\{%s[:\-+]" % name, text): continue
                with self.subTest(script=p.name, name=name):
                    self.fail(f"{p.name} uses ${name} but never sets it, and the script stops on an unset name")


@unittest.skipIf(os.geteuid() == 0, "run-on-pc.sh refuses to run as root, as it should")
@unittest.skipUnless(sys.platform.startswith("linux"), "the start script is for Linux")
class Starting(unittest.TestCase):
    """Really runs ./scripts/run-on-pc.sh, with a stand-in engine."""

    def start(self, end):
        """Starts Fred, waits for his page, calls end(script, engine) and gives back all that was said."""
        with tempfile.TemporaryDirectory() as tmp:
            share = Path(tmp) / ".local/share/fred"
            share.mkdir(parents=True)
            for name in ("Qwen4-35B-A3B-Tarkh-v2-L.tarkh", "qwen4_ple.tarkh", "mmproj-Qwen4-35B-A3B-Q8_0.gguf"):
                (share / name).write_bytes(b"stand-in")
            engine = Path(tmp) / "stand-in-engine"
            engine.write_text(STAND_IN)
            engine.chmod(0o755)
            port, engine_port = free_port(), free_port()
            env = {**os.environ, "HOME": tmp, "FRED_PORT": str(port), "FRED_ENGINE_PORT": str(engine_port),
                   "FRED_ENGINE_BIN": str(engine), "FRED_CTX": "8192", "FRED_DATA": tmp + "/fred-data",
                   "FRED_CACHE": tmp + "/.cache/fred", "DISPLAY": "", "WAYLAND_DISPLAY": ""}
            run = subprocess.Popen(["bash", "scripts/run-on-pc.sh"], cwd=HERE, env=env, start_new_session=True, preexec_fn=hear_ctrl_c,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            try:
                page = None
                for _ in range(240):
                    time.sleep(1)
                    if run.poll() is not None: break
                    try:
                        with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/status", timeout=5) as f: page = json.load(f)
                        break
                    except Exception: pass
                if page is None and run.poll() is not None: self.fail("the script ended early:\n" + run.communicate()[0][-2000:])
                self.assertIsNotNone(page, "the page never answered")
                with urllib.request.urlopen(f"http://127.0.0.1:{engine_port}/v1/models", timeout=5) as f:
                    self.assertEqual(json.load(f)["data"][0]["id"], "Fred")
                time.sleep(2)                            # the script looks once more before it settles down to wait
                pid = int(subprocess.run(["pgrep", "-f", str(engine)], capture_output=True, text=True).stdout.split()[0])
                end(run.pid, pid)
                out = run.communicate(timeout=60)[0]
            finally:
                if run.poll() is None:
                    os.killpg(run.pid, signal.SIGKILL); run.wait(30)
            self.assertIn("Fred has stopped", out, out[-2000:])
            self.assertNotIn("unbound variable", out, out[-2000:])
            return run.returncode, out

    def test_ctrl_c_is_not_a_fault(self):
        code, out = self.start(lambda script, engine: os.killpg(script, signal.SIGINT))
        self.assertNotIn("stopped by himself", out, out[-2000:])
        self.assertIn(code, (0, 130))

    def test_it_says_so_when_memory_runs_out(self):
        code, out = self.start(lambda script, engine: os.kill(engine, signal.SIGKILL))  # what Linux does then
        self.assertIn("memory ran out", out, out[-2000:])
        self.assertNotEqual(code, 0)

    def test_it_says_so_when_the_engine_crashes(self):
        code, out = self.start(lambda script, engine: os.kill(engine, signal.SIGSEGV))
        self.assertIn("Fred stopped by himself", out, out[-2000:])
        self.assertIn("engine.log", out, out[-2000:])
        self.assertNotEqual(code, 0)

if __name__ == "__main__": unittest.main()


BINNY = r'''#!/usr/bin/env python3
"""Stands in for Binny: keeps its settings in a file, and takes a new model the way Binny does."""
import json, os, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
at = sys.argv[sys.argv.index("--serve-addr") + 1].split(":")
mine = os.path.expanduser("~/binny.json")
def read():
    try: return json.load(open(mine))
    except OSError: return {"providers": [{"id": "other", "kind": "openai", "baseURL": "https://example.com/v1", "models": ["big"]}], "default": "other"}
def keep(d): json.dump(d, open(mine, "w"))
d = read(); d["args"] = sys.argv[1:]; keep(d)
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, o):
        b = json.dumps(o, separators=(",", ":")).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self): self.send({"/api/version": {"version": "stand-in"}, "/api/config": {"providers": read()["providers"]}}.get(self.path, {}))
    def do_POST(self):
        x = json.loads(self.rfile.read(int(self.headers["Content-Length"]))); d = read()
        if self.path == "/api/provider": d["providers"] = [q for q in d["providers"] if q["id"] != x["id"]] + [x]
        if self.path == "/api/prefs": d["default"] = x["providerId"]
        keep(d); self.send({"ok": True})
HTTPServer((at[0], int(at[1])), H).serve_forever()
'''


@unittest.skipUnless(sys.platform.startswith("linux"), "the script is for Linux")
class WithBinny(unittest.TestCase):
    """Stand-ins for Binny and for the engine."""

    def setUp(self):
        t = tempfile.TemporaryDirectory(); self.addCleanup(t.cleanup)
        self.home = Path(t.name)
        for name, text in (("binny", BINNY), ("engine", STAND_IN)):
            (self.home / name).write_text(text); (self.home / name).chmod(0o755)
        self.engine, self.port = free_port(), free_port()
        self.think(self.engine)

    def think(self, port): self.runs(f"http://127.0.0.1:{port}/v1/models", "engine", "--port", str(port))

    def runs(self, answers, name, *args):
        p = subprocess.Popen([str(self.home / name), *args], stdout=subprocess.DEVNULL, env=self.env())
        self.addCleanup(lambda: (p.kill(), p.wait()))
        for _ in range(100):
            try: urllib.request.urlopen(answers, timeout=5).read(); return
            except OSError: time.sleep(0.05)
        self.fail(f"the stand-in {name} did not start")

    def env(self, **more):
        return {**os.environ, "HOME": str(self.home), "FRED_ENGINE_PORT": str(self.engine), "BINNY_PORT": str(self.port),
                "BINNY_BIN": str(self.home / "binny"), "DISPLAY": "", "WAYLAND_DISPLAY": "", **more}

    def fred(self, kept):
        return [p for p in kept["providers"] if p["id"] == "fred"]


class Binny(WithBinny):
    """Really runs ./scripts/binny.sh."""

    def once(self, *args, **more):
        """Starts it, waits until it is ready, presses Ctrl+C. Gives back what Binny kept and what was said."""
        r = subprocess.Popen(["bash", str(HERE / "scripts/binny.sh"), *args], cwd=self.home, env=self.env(**more), start_new_session=True,
                             preexec_fn=hear_ctrl_c, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.addCleanup(lambda: r.poll() is None and os.killpg(r.pid, signal.SIGKILL))
        said = ""
        for line in r.stdout:
            said += line
            if "Press Ctrl+C" in line: os.killpg(r.pid, signal.SIGINT); break
        said += r.communicate(timeout=60)[0]
        self.assertIn("Fred is still running", said, said[-2000:])
        self.assertIn(r.returncode, (0, 130), said[-2000:])
        return json.loads((self.home / "binny.json").read_text()), said

    def fails(self, *args, **more):
        r = subprocess.run(["bash", str(HERE / "scripts/binny.sh"), *args], cwd=self.home, env=self.env(**more), capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        return r.stderr

    def test_fred_is_added_beside_what_is_there_and_chosen_once(self):
        kept, _ = self.once()
        self.assertEqual([p["baseURL"] for p in self.fred(kept)], [f"http://127.0.0.1:{self.engine}/v1"])
        self.assertIn("other", [p["id"] for p in kept["providers"]])
        self.assertEqual(kept["default"], "fred")
        (self.home / "binny.json").write_text(json.dumps({**kept, "default": "other"}))  # somebody picks another model there
        kept, said = self.once()
        self.assertEqual(kept["default"], "other")
        self.assertNotIn("now thinks with Fred", said)

    def test_it_follows_fred_to_another_port(self):
        kept, _ = self.once()
        (self.home / "binny.json").write_text(json.dumps({**kept, "default": "other"}))
        self.engine = free_port(); self.think(self.engine)
        kept, _ = self.once()
        self.assertEqual([p["baseURL"] for p in self.fred(kept)], [f"http://127.0.0.1:{self.engine}/v1"])
        self.assertEqual(kept["default"], "other")

    def test_a_folder_is_opened_from_where_you_are(self):
        (self.home / "some code").mkdir()
        kept, _ = self.once("some code")
        self.assertEqual(kept["args"][-2:], ["--serve-dir", str((self.home / "some code").resolve())])
        self.assertIn("is not a folder", self.fails("binny"))

    def test_a_folder_is_not_forgotten_when_binny_runs_already(self):
        """Binny takes a folder only when it starts, so the script must not open the page and say nothing."""
        (self.home / "code").mkdir()
        self.runs(f"http://127.0.0.1:{self.port}/api/version", "binny", "--serve-addr", f"127.0.0.1:{self.port}")
        self.assertIn("already running", self.fails("code"))
        r = subprocess.run(["bash", str(HERE / "scripts/binny.sh")], cwd=self.home, env=self.env(), capture_output=True, text=True, timeout=60)
        self.assertEqual((r.returncode, "already running" in r.stdout), (0, True), r.stdout + r.stderr)

    def test_it_says_when_fred_is_not_running(self):
        self.assertIn("run-on-pc.sh", self.fails(FRED_ENGINE_PORT=str(free_port())))
        self.assertFalse((self.home / "binny.json").exists())

    def test_a_download_that_is_not_the_one_checked_is_not_kept(self):
        for kind in ("linux-amd64", "linux-arm64"): (self.home / f"binny-{kind}.tar.gz").write_bytes(b"something else")
        said = self.fails(BINNY_BIN="", BINNY_FROM=self.home.as_uri())
        self.assertIn("is not the Binny that was checked", said)
        self.assertEqual(list((self.home / ".local/share/fred").iterdir()), [])


@unittest.skipUnless(sys.platform.startswith("linux"), "Binny is for Linux")
class BinnyPage(WithBinny):
    """The same from Fred's page, which runs the script it was built with."""

    def setUp(self):
        super().setUp()
        self.at = free_port()
        (self.home / "stand here").mkdir()
        self.begin()
        self.addCleanup(lambda: self.end(signal.SIGTERM))

    def begin(self):
        self.proc = subprocess.Popen([str(HERE / "fred"), "--port", str(self.at), "--data", "data"], cwd=self.home / "stand here", env=self.env(), stdout=subprocess.PIPE, text=True)
        self.proc.stdout.readline()

    def end(self, how): self.proc.send_signal(how); self.proc.wait(); self.proc.stdout.close()

    def ask(self, code=200, **body):
        r = urllib.request.Request(f"http://127.0.0.1:{self.at}/api/binny", json.dumps(body).encode() if body else None, {"X-Fred": "1"})
        try:
            with urllib.request.urlopen(r, timeout=30) as f: got, said = f.status, json.load(f)
        except urllib.error.HTTPError as e:
            with e: got, said = e.code, json.load(e)
        self.assertEqual(got, code, said)
        return said

    def until(self, *states):
        for _ in range(200):
            now = self.ask()
            if now["state"] in states: return now
            time.sleep(0.05)
        self.fail(f"still {now}")

    def gone(self):
        """Nothing answers where Binny was."""
        for _ in range(100):
            with socket.socket() as s:
                if s.connect_ex(("127.0.0.1", self.port)): return True
            time.sleep(0.1)
        return False

    def kept(self): return json.loads((self.home / "binny.json").read_text())

    def test_it_is_started_and_stopped(self):
        self.assertEqual(self.ask()["state"], "off")
        self.assertIn(self.ask(do="start")["state"], ("starting", "on"))
        now = self.until("on", "off")
        self.assertEqual((now["state"], now["ours"], now["url"], now["project"]), ("on", True, f"http://127.0.0.1:{self.port}", ""), now)
        self.assertEqual([p["baseURL"] for p in self.fred(self.kept())], [f"http://127.0.0.1:{self.engine}/v1"])  # he is there before the tab opens
        self.assertNotIn("Ctrl+C", now["said"])
        self.assertEqual(self.ask(do="stop")["state"], "off")
        self.assertTrue(self.gone())
        self.assertFalse(self.ask()["failed"])

    def test_it_opens_the_files_of_a_project(self):
        home = self.home / "stand here/data/projects/Home"
        self.ask(do="start"); self.until("on")
        self.assertNotIn("--serve-dir", self.kept()["args"])
        self.ask(do="start", project="Home")                    # it only takes them when it starts, so it starts anew
        self.assertEqual(self.until("on")["project"], "Home")
        self.assertEqual(self.kept()["args"][-2:], ["--serve-dir", str(home.resolve())])
        before = self.pids()
        self.assertTrue(before)
        self.ask(do="start", project="Home"); self.ask(do="start")
        self.assertEqual(self.pids(), before)                   # nothing to do
        self.ask(400, do="start", project="../Home"); self.ask(400, do="start", project="Nope"); self.ask(400, do="dance")
        self.assertEqual(self.pids(), before)

    def pids(self): return subprocess.run(["pgrep", "-f", "--", f"--serve-addr 127.0.0.1:{self.port}"], capture_output=True, text=True).stdout.split()

    def test_it_ends_with_fred(self):
        for how in (signal.SIGTERM, signal.SIGKILL):
            with self.subTest(how=how):
                self.ask(do="start"); self.until("on")
                self.assertTrue(self.pids())
                self.end(how)
                self.assertTrue(self.gone(), "Binny went on without Fred")
                self.begin()

    def test_one_from_a_terminal_is_used_and_left_alone(self):
        self.runs(f"http://127.0.0.1:{self.port}/api/version", "binny", "--serve-addr", f"127.0.0.1:{self.port}")
        now = self.ask(do="start")
        self.assertEqual((now["state"], now["ours"]), ("on", False))
        self.assertIn("terminal", self.ask(400, do="start", project="Home")["error"])
        self.assertEqual(self.ask(do="stop")["state"], "on")

    def test_what_goes_wrong_is_said(self):
        (self.home / "binny").write_text("#!/bin/sh\necho no luck today >&2\nexit 3\n")
        self.ask(do="start")
        now = self.until("off")
        self.assertTrue(now["failed"])
        self.assertIn("no luck today", now["said"])
        self.assertTrue(now["said"].rstrip().endswith("Binny did not start."), now["said"])
        self.end(signal.SIGTERM); self.engine = free_port(); self.begin()   # and with no engine to think with
        self.ask(do="start")
        now = self.until("off")
        self.assertTrue(now["failed"])
        self.assertIn("line at the top", now["said"])
        self.assertNotIn("./scripts", now["said"])              # he has Fred open already

    def test_a_slow_start_can_be_stopped(self):
        (self.home / "binny").write_text("#!/bin/sh\nsleep 60\n")
        self.ask(do="start")
        t = time.time()
        self.assertEqual(self.ask(do="stop")["state"], "off")
        self.assertLess(time.time() - t, 4)


class Directions(unittest.TestCase):
    """Which set of refusal directions the engine is started with. A build of your own
    (training/heretic.py) is no use if there is no way to try it."""

    def launch(self, **env):
        with tempfile.TemporaryDirectory() as tmp:
            echo = Path(tmp) / "echo-args"
            echo.write_text('#!/bin/sh\nfor a; do echo "$a"; done\n'); echo.chmod(0o755)
            r = subprocess.run(["bash", "scripts/fred-engine"], cwd=HERE, capture_output=True, text=True, timeout=60,
                               env={**os.environ, "HOME": tmp, "FRED_CACHE": tmp + "/cache",
                                    "FRED_ENGINE_BIN": str(echo), "FRED_VISION": "0", **env})
            return r

    def args(self, r):
        self.assertEqual(r.returncode, 0, r.stderr[-1000:])
        a = r.stdout.split("\n")
        return dict(zip(a, a[1:]))

    def test_the_file_that_ships_is_the_default(self):
        a = self.args(self.launch())
        self.assertEqual(a.get("--open"), str(HERE / "models/uncensored.dirs"))
        self.assertEqual(a.get("--open-by"), "1.5")

    def test_another_set_can_be_used_instead(self):
        with tempfile.NamedTemporaryFile(suffix=".dirs") as f:
            a = self.args(self.launch(FRED_DIRS=f.name, FRED_OPEN="1.8"))
            self.assertEqual(a.get("--open"), f.name)
            self.assertEqual(a.get("--open-by"), "1.8")

    def test_a_set_that_is_not_there_is_said_plainly(self):
        r = self.launch(FRED_DIRS="/no/such/file.dirs")
        self.assertEqual(r.returncode, 1)
        self.assertIn("/no/such/file.dirs", r.stderr)

    def test_zero_leaves_the_model_as_published(self):
        a = self.args(self.launch(FRED_OPEN="0"))
        self.assertNotIn("--open", a)
