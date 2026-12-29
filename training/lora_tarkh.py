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

