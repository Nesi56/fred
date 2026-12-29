#!/usr/bin/env python3
"""Turn weight changes into a LoRA file that Tarkh can add to Qwen4-35B-A3B with --lora.

  lora_tarkh.py convert ADAPTER_DIR -o fred-lora.gguf
      a trained PEFT/Unsloth adapter
  lora_tarkh.py extract BASE_DIR CHANGED_DIR -o free-lora.gguf
      the difference between two full models, for example an abliterated one and its original
  lora_tarkh.py merge A.gguf B.gguf[=0.8] -o both.gguf
      several of these files as one, each with an optional strength

Tarkh applies LoRA to attention, DeltaNet and shared-expert projections only, up to rank 64.
Changes anywhere else cannot be carried, and this script stops rather than drop them silently.
Needs numpy.
"""
import argparse, json, mmap, re, struct, sys
from pathlib import Path
import numpy as np

MAX_RANK = 64
NAMES = {"linear_attn.in_proj_qkv": "ssm_qkv", "linear_attn.in_proj_z": "ssm_z", "linear_attn.out_proj": "ssm_out",
         "self_attn.q_proj": "attn_q", "self_attn.k_proj": "attn_k", "self_attn.v_proj": "attn_v", "self_attn.o_proj": "attn_output",
         "mlp.shared_expert.gate_proj": "ffn_gate_shexp", "mlp.shared_expert.up_proj": "ffn_up_shexp", "mlp.shared_expert.down_proj": "ffn_down_shexp"}
LAYER = re.compile(r"(?:^|\.)layers\.(\d+)\.(.+)$")

def tarkh_name(module):
    """'...layers.3.self_attn.q_proj' -> 'blk.3.attn_q', or None if Tarkh has no slot for it."""
    m = LAYER.search(module)
    if not m or "mtp" in module or "visual" in module or m[2] not in NAMES: return None
    return f"blk.{m[1]}.{NAMES[m[2]]}"

class Safetensors:
    """Reads tensors from a model folder one at a time, so a 70 GB model does not need 70 GB of memory."""
    def __init__(self, folder):
        self.at = {}
        files = sorted(Path(folder).glob("*.safetensors"))
        if not files: sys.exit(f"No .safetensors files in {folder}")
        for f in files:
            with open(f, "rb") as h: mm = mmap.mmap(h.fileno(), 0, access=mmap.ACCESS_READ)
            n = struct.unpack("<Q", mm[:8])[0]
            for k, v in json.loads(mm[8:8 + n]).items():
                if k != "__metadata__": self.at[k] = (mm, v["dtype"], tuple(v["shape"]), 8 + n + v["data_offsets"][0], 8 + n + v["data_offsets"][1])
    def __iter__(self): return iter(self.at)
    def raw(self, k): mm, d, s, a, b = self.at[k]; return d, s, np.frombuffer(mm, np.uint8, b - a, a)
    def get(self, k):
        d, s, b = self.raw(k)
        if d == "BF16": x = (b.view("<u2").astype(np.uint32) << 16).view(np.float32)
        elif d in ("F16", "F32", "F64"): x = b.view({"F16": "<f2", "F32": "<f4", "F64": "<f8"}[d]).astype(np.float32)
        else: sys.exit(f"{k} is stored as {d}. Use the full-precision (bf16) model, not a quantized one.")
        return x.reshape(s)

