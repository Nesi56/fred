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
