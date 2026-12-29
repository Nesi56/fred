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
    def test_merge(self):
        def make(f, r):
            a, b = self.r.normal(size=(r, 64)), self.r.normal(size=(96, r)); self.L.write_gguf(self.d / f, {"blk.0.attn_q": (a, b)}); return b @ a
        x, y = make("x.gguf", 8), make("y.gguf", 60); p = self.run_tool("merge", self.d / "x.gguf", f"{self.d}/y.gguf=0.5"); self.assertEqual(p.returncode, 0, p.stderr)
        g = self.L.read_gguf(self.out)["blk.0.attn_q"]; self.assertEqual(g[0].shape[0], 64); self.close(g, x + y * .5, 0.03)

class TestOther(unittest.TestCase):
