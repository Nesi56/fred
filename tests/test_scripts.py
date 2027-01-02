"""The scripts that start Fred.

run-on-pc.sh is run for real, with a stand-in engine in place of the 12 GB model, so that a
mistake in it shows up here and not the first time somebody tries to start Fred.
"""
import json, os, re, shutil, signal, socket, subprocess, sys, tempfile, time, unittest, urllib.error, urllib.request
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

    def start(self, end, free=40, power="performance"):
        """Starts Fred, waits for his page, calls end(script, engine) and gives back all that was said.
        The computer says that it has this much memory free, in GB, and that it is set to this power."""
        with tempfile.TemporaryDirectory() as tmp:
            share = Path(tmp) / ".local/share/fred"
            share.mkdir(parents=True)
            for name in ("Qwen4-35B-A3B-Tarkh-v2-L.tarkh", "qwen4_ple.tarkh", "mmproj-Qwen4-35B-A3B-Q8_0.gguf"):
                (share / name).write_bytes(b"stand-in")
            engine = Path(tmp) / "stand-in-engine"
            engine.write_text(STAND_IN)
            engine.chmod(0o755)
            tools = Path(tmp) / "bin"; tools.mkdir()
            for name, does in {"awk": f"""case "$*" in *MemAvailable*) printf {free};; *) exec {shutil.which("awk")} "$@";; esac""",
                               "powerprofilesctl": f"""case $1 in get) echo {power};; list) printf '%s\\n' '  performance:' '* balanced:' '  power-saver:';; esac"""}.items():
                (tools / name).write_text(f"#!/bin/sh\n{does}\n"); (tools / name).chmod(0o755)
            port, engine_port = free_port(), free_port()
            env = {**os.environ, "HOME": tmp, "PATH": f"{tools}:{os.environ['PATH']}", "FRED_PORT": str(port), "FRED_ENGINE_PORT": str(engine_port),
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
        self.assertNotIn("of memory is free", out)       # there is enough of it, and the processor is not held back
        self.assertNotIn("powerprofilesctl", out)

    def test_it_says_so_when_memory_runs_out(self):
        code, out = self.start(lambda script, engine: os.kill(engine, signal.SIGKILL), free=5, power="balanced")  # what Linux does then
        for said in ("Only 5 GB of memory is free. This model wants about 12 GB", "MODEL=M ./scripts/run-on-pc.sh", 'set to "balanced"', "powerprofilesctl set performance", "memory ran out"):
            self.assertIn(said, out, out[-3000:])
        self.assertNotEqual(code, 0)

    def test_it_says_so_when_the_engine_crashes(self):
        code, out = self.start(lambda script, engine: os.kill(engine, signal.SIGSEGV))
        self.assertIn("Fred stopped by himself", out, out[-2000:])
        self.assertIn("engine.log", out, out[-2000:])
        self.assertNotEqual(code, 0)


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


if __name__ == "__main__": unittest.main()
