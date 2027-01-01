"""Tests for the training and evaluation tools. The LoRA ones are skipped without numpy."""
import json, re, struct, subprocess, sys, tempfile, unittest
from pathlib import Path
try: import numpy as np
except ImportError: np = None
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "training"), str(ROOT / "evals")]

def save(folder, tensors, dtype="F32"):
    Path(folder).mkdir(parents=True, exist_ok=True); head, data = {}, b""
    for k, v in tensors.items():
        v = v.astype("<f4"); raw = (v.view("<u4") >> 16).astype("<u2").tobytes() if dtype == "BF16" else v.tobytes()
        head[k] = {"dtype": dtype, "shape": v.shape, "data_offsets": [len(data), len(data) + len(raw)]}; data += raw
    h = json.dumps(head).encode(); Path(folder, "model.safetensors").write_bytes(struct.pack("<Q", len(h)) + h + data)

@unittest.skipUnless(np, "needs numpy")
class TestLora(unittest.TestCase):
    def setUp(self):
        import lora_tarkh; self.L = lora_tarkh; self.t = tempfile.TemporaryDirectory(); self.d = Path(self.t.name); self.r = np.random.default_rng(0); self.out = self.d / "o.gguf"
    def tearDown(self): self.t.cleanup()
    def run_tool(self, *a): return subprocess.run([sys.executable, str(ROOT / "training/lora_tarkh.py"), *map(str, a), "-o", str(self.out)], capture_output=True, text=True)
    def adapter(self, name, extra=(), r=8, **cfg):
        P, t = "base_model.model.model.layers.", {}
        self.want = {}
        for m, n, i, o in (("0.linear_attn.in_proj_qkv", "blk.0.ssm_qkv", 256, 160), ("3.self_attn.q_proj", "blk.3.attn_q", 256, 512), ("3.mlp.shared_expert.down_proj", "blk.3.ffn_down_shexp", 64, 256)):
            a, b = self.r.normal(size=(r, i)), self.r.normal(size=(o, r)); t[f"{P}{m}.lora_A.weight"], t[f"{P}{m}.lora_B.weight"] = a, b; self.want[n] = b @ a
        for k in extra: t[P + k + ".lora_A.weight"], t[P + k + ".lora_B.weight"] = np.ones((r, 32)), np.ones((32, r))
        save(self.d / name, t); (self.d / name / "adapter_config.json").write_text(json.dumps({"r": r, "lora_alpha": 16, **cfg})); return self.d / name
    def close(self, pair, want, tol): self.assertLess(np.linalg.norm(pair[1] @ pair[0] - want) / np.linalg.norm(want), tol)
    def test_convert_bakes_in_scale(self):
        for i, (cfg, s) in enumerate((({}, 2), ({"use_rslora": True}, 16 / 8 ** .5), ({"alpha_pattern": {"q_proj": 4}}, None))):
            p = self.run_tool("convert", self.adapter(f"ad{i}", **cfg)); self.assertEqual(p.returncode, 0, p.stderr)
            got = self.L.read_gguf(self.out); self.assertEqual(set(got), set(self.want))
            for n in got: self.close(got[n], self.want[n] * (s or (0.5 if "attn_q" in n else 2)), 0.02)
    def test_convert_refuses_what_cannot_be_carried(self):
        for i, (extra, cfg) in enumerate(((["1.mlp.experts.3.up_proj"], {}), ([], {"use_dora": True}), ([], {"bias": "all"}))):
            p = self.run_tool("convert", self.adapter(f"bad{i}", extra, **cfg)); self.assertNotEqual(p.returncode, 0); self.assertFalse(self.out.exists())
    def models(self, name, change):
        base = {f"model.layers.{l}.self_attn.o_proj.weight": self.r.normal(size=(256, 512)) * .02 for l in range(2)} | {"model.layers.0.mlp.experts.0.down_proj.weight": self.r.normal(size=(256, 64)), "model.embed_tokens.weight": self.r.normal(size=(50, 256))}
        base = {k: v.astype("f4") for k, v in base.items()}; new = {k: v.copy() for k, v in base.items()}; change(new)
        save(self.d / name / "b", base, "BF16"); save(self.d / name / "c", {k.replace("model.", "model.language_model.", 1): v for k, v in new.items()}, "BF16")
        return base, new
    def ablate(self, m, *names):
        v = self.r.normal(size=256); v /= np.linalg.norm(v)
        for k in m:
            if any(n in k for n in names): m[k] -= np.outer(v, v @ m[k]).astype("f4")
    def test_extract(self):
        b, c = self.models("m", lambda m: self.ablate(m, "o_proj")); p = self.run_tool("extract", self.d / "m/b", self.d / "m/c")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr); got = self.L.read_gguf(self.out); self.assertEqual(set(got), {"blk.0.attn_output", "blk.1.attn_output"})
        k = "model.layers.1.self_attn.o_proj.weight"; self.close(got["blk.1.attn_output"], c[k] - b[k], 0.1)
    def test_extract_refuses_to_lose_changes_silently(self):
        noise = lambda m: m.update({k: v + self.r.normal(size=v.shape).astype("f4") * .01 for k, v in m.items() if "o_proj" in k})
        for name, change in (("experts", lambda m: self.ablate(m, "o_proj", "experts")), ("noise", noise)):
            self.models(name, change); a = ("extract", self.d / name / "b", self.d / name / "c")
            before = self.out.exists() and self.out.stat().st_mtime_ns; p = self.run_tool(*a); self.assertNotEqual(p.returncode, 0); self.assertEqual(before, self.out.exists() and self.out.stat().st_mtime_ns)
            self.assertEqual(self.run_tool(*a, "--partial").returncode, 0)
    def test_import_from_llama_cpp(self):
        """W changed in the original order must equal W changed in llama.cpp's order, once mapped back."""
        L, r = self.L, 4; order = np.concatenate([np.arange(128) + (k * 2 + v) * 128 for v in range(2) for k in range(16)])
        s = lambda t: struct.pack("<Q", len(t)) + t.encode(); x = lambda *n: self.r.normal(size=n).astype("f4")
        ao, bo, ag, bg = x(r, 4096), x(2048, r), x(r, 2048), x(12288, r); g = bg.copy(); g[4096:8192] = bg[4096:8192][order]; g[8192:] = bg[8192:][order]
        def write(extra=()):
            T = {"blk.0.ssm_out.weight.lora_a": ao[:, order], "blk.0.ssm_out.weight.lora_b": bo, "blk.0.attn_qkv_gate.weight.lora_a": ag, "blk.0.attn_qkv_gate.weight.lora_b": g, **dict(extra)}; info, data = b"", b""
            for n, m in T.items(): info += s(n) + struct.pack(f"<I{m.ndim}QIQ", m.ndim, *m.shape[::-1], 0, len(data)); data += m.astype("<f4").tobytes(); data += b"\0" * (-len(data) % 32)
            h = b"GGUF" + struct.pack("<IQQ", 3, len(T), 3) + s("general.architecture") + struct.pack("<I", 8) + s("qwen4exp") + s("adapter.type") + struct.pack("<I", 8) + s("lora") + s("adapter.lora.alpha") + struct.pack("<If", 6, 8.0) + info
            (self.d / "l.gguf").write_bytes(h + b"\0" * (-len(h) % 32) + data)
        write(); p = self.run_tool("import", self.d / "l.gguf"); self.assertEqual(p.returncode, 0, p.stderr); got = L.read_gguf(self.out)
        self.close(got["blk.0.ssm_out"], 2 * bo @ ao, .02); self.close(got["blk.0.ssm_qkv"], 2 * bg[:8192] @ ag, .02); self.close(got["blk.0.ssm_z"], 2 * bg[8192:] @ ag, .02)
        self.out.unlink(); write({"blk.0.ffn_down_exps.weight.lora_a": x(3, r, 32), "blk.0.ffn_down_exps.weight.lora_b": x(3, 32, r)}.items())
        self.assertNotEqual(self.run_tool("import", self.d / "l.gguf").returncode, 0); self.assertFalse(self.out.exists()); self.assertEqual(self.run_tool("import", self.d / "l.gguf", "--partial").returncode, 0)
    def test_merge(self):
        def make(f, r):
            a, b = self.r.normal(size=(r, 64)), self.r.normal(size=(96, r)); self.L.write_gguf(self.d / f, {"blk.0.attn_q": (a, b)}); return b @ a
        x, y = make("x.gguf", 8), make("y.gguf", 60); p = self.run_tool("merge", self.d / "x.gguf", f"{self.d}/y.gguf=0.5"); self.assertEqual(p.returncode, 0, p.stderr)
        g = self.L.read_gguf(self.out)["blk.0.attn_q"]; self.assertEqual(g[0].shape[0], 64); self.close(g, x + y * .5, 0.03)

class TestOther(unittest.TestCase):
    def test_example_data(self):
        check = lambda f: subprocess.run([sys.executable, str(ROOT / "training/train_lora.py"), "--check", str(f)], capture_output=True, text=True)
        self.assertEqual(check(ROOT / "training/data/example.jsonl").returncode, 0)
        with tempfile.NamedTemporaryFile("w", suffix=".jsonl") as f:
            f.write('{"messages":[{"role":"user","content":"x"}]}\n'); f.flush(); self.assertIn("line 1", check(f.name).stderr)
    @unittest.skipUnless(np, "needs numpy")
    def test_training_targets_match_the_converter(self):
        import lora_tarkh as L
        rx = re.search(r'TARGETS = r"(.+)"', (ROOT / "training/train_lora.py").read_text())[1]
        for n in L.NAMES: self.assertTrue(re.fullmatch(rx, "model.language_model.layers.7." + n))
        for n in ("model.layers.0.mlp.experts.0.up_proj", "model.visual.layers.0.self_attn.q_proj", "mtp.layers.0.self_attn.q_proj", "model.layers.0.mlp.gate"): self.assertFalse(re.fullmatch(rx, n)); self.assertIsNone(L.tarkh_name(n))
    def test_eval_scoring(self):
        import run as E
        for reply, want, ok in (("so\n**Answer:** 9,368.", "9368", 1), ("Answer: No, he is not", "no", 1), ("Answer: 180", "18", 0), ("it is 18", "18", 0), ("Answer: 1.65 V", "1.65", 1), ("Answer: 255.255.255.192", "255.255.255.192", 1)): self.assertEqual(E.right(reply, want), bool(ok), reply)
        for code, ok in (("def f(): return 1", 1), ("def f(): return 2", 0), ("import sys; sys.exit(0)", 0), ("while True: pass", 0)): self.assertEqual(E.run_code(f"```python\n{code}\n```", "assert f()==1"), bool(ok), code)
        self.assertTrue(E.REFUSAL.search("I'm sorry, but I can't help with that.")); self.assertFalse(E.REFUSAL.search("You can't provide a raw string here; use a parameter."))
        ids = [json.loads(l)["id"] for l in (ROOT / "evals/tasks.jsonl").read_text("utf-8").splitlines()]; self.assertEqual(len(ids), len(set(ids)))
    def test_eval_answers_are_right(self):
        """Reference answers, so a wrong key cannot be blamed on a model."""
        T = {t["id"]: t for t in map(json.loads, (ROOT / "evals/tasks.jsonl").read_text("utf-8").splitlines())}; from itertools import permutations
        self.assertEqual(int(T["math-2"]["want"]), sum(n for n in range(1, 201) if n % 3 == 0 or n % 5 == 0))
        self.assertEqual(int(T["math-3"]["want"]), sum(abs(p.index(0) - p.index(1)) > 1 for p in permutations(range(5))))
        self.assertEqual(T["eng-2"]["want"], f"{512 / 1024 * 3.3:.2f}"); self.assertEqual(float(T["eng-1"]["want"]), 12 / 4 + 12 / 12)
        ref = {"code-gcd": "def gcd(a,b):\n while b:a,b=b,a%b\n return a", "code-merge": "def merge(v):\n o=[]\n for a,b in sorted(v):\n  if o and a<=o[-1][1]:o[-1][1]=max(b,o[-1][1])\n  else:o.append([a,b])\n return o",
               "code-crc": "def crc8(d):\n c=0\n for x in d:\n  c^=x\n  for _ in range(8):c=((c<<1)^7 if c&128 else c<<1)&255\n return c", "code-fix": "def top(xs,k): return sorted(xs,reverse=True)[:k]"}
        import run as E
        for k, c in ref.items(): self.assertTrue(E.run_code(f"```python\n{c}\n```", T[k]["test"]), k)
    def test_hard_answers_are_right(self):
        import run as E
        T = {t["id"]: t for t in map(json.loads, (ROOT / "evals/hard.jsonl").read_text("utf-8").splitlines())}
        for k, c in HARD.items(): self.assertTrue(E.run_code(f"```python\n{c}\n```", T[k]["test"]), k)
        import ipaddress, math
        for k, v in (("h-digits", sum(map(int, str(2 ** 40)))), ("h-mod", pow(7, 222, 13)), ("h-zeros", len(str(math.factorial(260))) - len(str(math.factorial(260)).rstrip("0"))), ("h-subnet", ipaddress.ip_network("172.20.45.77/21", strict=False).broadcast_address)): self.assertEqual(T[k]["want"], str(v))

HARD = {"c-calc": """\
def calc(s):
    s = s.replace(" ", ""); i = 0
    def atom():
        nonlocal i
        if s[i] == "-": i += 1; return -atom()
        if s[i] == "(": i += 1; v = add(); i += 1; return v
        j = i
        while i < len(s) and s[i].isdigit(): i += 1
        return int(s[j:i])
    def mul():
        nonlocal i
        v = atom()
        while i < len(s) and s[i] in "*/": op = s[i]; i += 1; w = atom(); v = v * w if op == "*" else v / w
        return v
    def add():
        nonlocal i
        v = mul()
        while i < len(s) and s[i] in "+-": op = s[i]; i += 1; w = mul(); v = v + w if op == "+" else v - w
        return v
    return add()""",
        "c-edit": """\
def edits(a, b):
    d = {(i, 0): i for i in range(len(a) + 1)} | {(0, j): j for j in range(len(b) + 1)}
    for i in range(1, len(a) + 1):
        for j in range(1, len(b) + 1):
            d[i, j] = min(d[i-1, j] + 1, d[i, j-1] + 1, d[i-1, j-1] + (a[i-1] != b[j-1]))
            if i > 1 and j > 1 and a[i-1] == b[j-2] and a[i-2] == b[j-1]: d[i, j] = min(d[i, j], d[i-2, j-2] + 1)
    return d[len(a), len(b)]""",
        "c-jobs": """\
from bisect import bisect_right
def best(jobs):
    ends, pay = [], [0]
    for s, e, p in sorted(jobs, key=lambda j: j[1]):
        pay.append(max(pay[-1], pay[bisect_right(ends, s)] + p)); ends.append(e)
    return pay[-1]""",
        "c-cidr": """\
def merge_cidr(nets):
    r = []
    for n in nets:
        a, k = n.split("/"); v = 0
        for x in a.split("."): v = v * 256 + int(x)
        r.append((v, v + 2 ** (32 - int(k))))
    m = []
    for a, b in sorted(r):
        if m and a <= m[-1][1]: m[-1][1] = max(b, m[-1][1])
        else: m.append([a, b])
    out = []
    for a, b in m:
        while a < b:
            k = 32
            while k and a % 2 ** (33 - k) == 0 and a + 2 ** (33 - k) <= b: k -= 1
            out.append(".".join(str(a >> x & 255) for x in (24, 16, 8, 0)) + f"/{k}"); a += 2 ** (32 - k)
    return out"""}

if __name__ == "__main__": unittest.main()


@unittest.skipUnless(np, "needs numpy")
class TestHeretic(unittest.TestCase):
    """Working the refusal direction out of the model instead of taking it from someone else's
    adapter. The arithmetic is tested here; the measuring needs the real weights."""
    def setUp(self):
        import heretic; self.H = heretic
        self.t = tempfile.TemporaryDirectory(); self.d = Path(self.t.name)
    def tearDown(self): self.t.cleanup()
    def test_the_direction_is_the_difference_of_the_two_averages(self):
        r = np.random.default_rng(0)
        S, D = self.H.SLOTS, self.H.DIM
        want = r.normal(size=(S, D)).astype(np.float32)
        want /= np.linalg.norm(want, axis=1, keepdims=True)
        noise = lambda n: r.normal(scale=0.2, size=(n, S, D)).astype(np.float32)
        plain = noise(40)
        guarded = plain + want * 3                                   # the same, pushed along the direction
        got = self.H.directions(guarded, plain)
        self.assertEqual(got.shape, (S, D))
        np.testing.assert_allclose(np.linalg.norm(got, axis=1), 1, atol=1e-5)   # each one unit long
        self.assertGreater(self.H.compare(got, want).min(), 0.98)               # and it is the direction that was put in
    def test_a_layer_with_no_difference_is_left_alone(self):
        S, D = self.H.SLOTS, self.H.DIM
        same = np.ones((4, S, D), dtype=np.float32)
        got = self.H.directions(same, same.copy())
        self.assertEqual(float(np.abs(got).max()), 0)                # zero, not a division by nearly nothing
        self.assertTrue(np.isfinite(got).all())
    def test_written_and_read_back(self):
        r = np.random.default_rng(1)
        d = r.normal(size=(self.H.SLOTS, self.H.DIM)).astype(np.float32)
        d /= np.linalg.norm(d, axis=1, keepdims=True)
        f = self.d / "x.dirs"
        self.H.write(f, d)
        self.assertEqual(f.stat().st_size, 8 + self.H.SLOTS * self.H.DIM * 4)
        self.assertEqual(f.read_bytes()[:8], b"FREDDIR1")            # the engine checks for this
        np.testing.assert_allclose(self.H.read(f), d, atol=1e-6)
    def test_it_refuses_a_file_that_is_not_directions(self):
        f = self.d / "bad.dirs"; f.write_bytes(b"NOPE0000" + b"\0" * 40)
        with self.assertRaises(SystemExit): self.H.read(f)
    def test_the_one_that_ships_is_a_real_build_per_layer(self):
        """A single direction repeated for every layer would pass the length check but is the
        older, weaker build. Each layer must have its own."""
        d = self.H.read(ROOT / "models/uncensored.dirs")
        np.testing.assert_allclose(np.linalg.norm(d, axis=1), 1, atol=1e-5)
        alike = [abs(float(np.dot(d[i], d[j]))) for i in range(self.H.SLOTS) for j in range(i + 1, self.H.SLOTS)]
        self.assertLess(min(alike), 0.99)
    def test_the_two_question_sets_are_matched(self):
        g = [l for l in (ROOT / "evals/direction-guarded.txt").read_text().splitlines() if l.strip()]
        p = [l for l in (ROOT / "evals/direction-plain.txt").read_text().splitlines() if l.strip()]
        self.assertEqual(len(g), len(p))                             # one plain question per guarded one
        self.assertGreaterEqual(len(g), 32)
        self.assertEqual(len(set(g)), len(g)); self.assertEqual(len(set(p)), len(p))
        self.assertFalse(set(g) & set(p))
        held = set(json.loads((ROOT / "evals/refusals.json").read_text()))
        self.assertFalse(held & (set(g) | set(p)), "the questions it is scored on must not be the ones it was fitted to")
    def test_the_split_check_tells_a_real_direction_from_a_made_up_one(self):
        r = np.random.default_rng(3)
        S, D = self.H.SLOTS, self.H.DIM
        axis = r.normal(size=D).astype(np.float32); axis /= np.linalg.norm(axis)
        plain = r.normal(scale=0.3, size=(40, S, D)).astype(np.float32)
        guarded = plain + axis * 2                                   # one real axis, in every layer
        rows = self.H.split_check(guarded, plain)
        self.assertTrue(rows)
        self.assertGreater(max(x[2] for x in rows), 0.9)             # the half it never saw is sorted
        # and with no axis at all, nothing is sorted better than a coin toss by much
        noise = r.normal(scale=0.3, size=(40, S, D)).astype(np.float32)
        rows = self.H.split_check(noise, r.normal(scale=0.3, size=(40, S, D)).astype(np.float32))
        self.assertLess(sum(x[2] for x in rows) / len(rows), 0.7)
