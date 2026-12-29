#!/usr/bin/env python3
"""Fine-tune Qwen4-35B-A3B on your own examples. Runs on a computer with an NVIDIA GPU, not on the Pi.

  pip install unsloth
  python train_lora.py data/mine.jsonl --out out/fred
  python lora_tarkh.py convert out/fred -o fred-lora.gguf

Each line of the data is one conversation:
  {"messages": [{"role": "user", "content": "..."}, {"role": "assistant", "content": "..."}]}
"tools" may be added beside "messages", and "tool_calls" inside them, to teach tool use.
Only the parts that Tarkh can apply on the Pi are trained.
"""
import argparse, json, random, sys

TARGETS = r"(?!.*(visual|mtp)).*layers\.\d+\.(linear_attn\.(in_proj_qkv|in_proj_z|out_proj)|self_attn\.(q|k|v|o)_proj|mlp\.shared_expert\.(gate|up|down)_proj)"

def load(paths):
    rows = []
    for path in paths:
        for i, line in enumerate(open(path, encoding="utf-8"), 1):
            if not line.strip(): continue
            where = f"{path} line {i}"
            try: r = json.loads(line)
            except ValueError as e: sys.exit(f"{where}: not valid JSON ({e})")
            m = r.get("messages") if isinstance(r, dict) else None
            if not m or not all(isinstance(x, dict) and x.get("role") in ("system", "user", "assistant", "tool") for x in m): sys.exit(f"{where}: needs a list of messages, each with a role")
            if m[-1]["role"] != "assistant" or not (m[-1].get("content") or m[-1].get("tool_calls")): sys.exit(f"{where}: must end with what Fred should say")
            rows.append(r)
    return rows

