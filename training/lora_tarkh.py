#!/usr/bin/env python3
"""Turn weight changes into a LoRA file that Tarkh can add to Qwen4-35B-A3B with --lora.

  lora_tarkh.py convert ADAPTER_DIR -o fred-lora.gguf
      a trained PEFT/Unsloth adapter
  lora_tarkh.py import LLAMA_CPP_LORA.gguf -o free-lora.gguf
      a LoRA published for llama.cpp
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

# ---- low-rank algebra: a change is B @ A, with A (rank, in) and B (out, rank) ----
def low_rank(delta, rank, energy, seed=0):
    """Best approximation of delta, and the share of its energy that is kept."""
    d = delta.astype(np.float32); total = float((d.astype(np.float64) ** 2).sum())
    k = min(rank + 16, *d.shape); rng = np.random.default_rng(seed)
    q = np.linalg.qr(d @ rng.standard_normal((d.shape[1], k), np.float32))[0]
    for _ in range(3): q = np.linalg.qr(d @ np.linalg.qr(d.T @ q)[0])[0]
    u, s, vt = np.linalg.svd(q.T @ d, full_matrices=False)
    kept = np.cumsum(s.astype(np.float64) ** 2) / total
    r = min(rank, int(np.searchsorted(kept, energy)) + 1, len(s)); root = np.sqrt(s[:r])
    return (root[:, None] * vt[:r]), (q @ u[:, :r]) * root, float(kept[r - 1])

def squeeze(a, b, rank):
    """Shrink an exact B @ A to at most rank."""
    if a.shape[0] <= rank: return a, b, 1.0
    qa, ra = np.linalg.qr(a.T.astype(np.float64)); qb, rb = np.linalg.qr(b.astype(np.float64))
    u, s, vt = np.linalg.svd(rb @ ra.T); root = np.sqrt(s[:rank])
    return (root[:, None] * (vt[:rank] @ qa.T)).astype(np.float32), ((qb @ u[:, :rank]) * root).astype(np.float32), float((s[:rank] ** 2).sum() / max((s ** 2).sum(), 1e-300))

# ---- GGUF ----
def q8(x):
    """Rows of float32 to Q8_0 blocks: a half-float scale and 32 bytes."""
    b = x.reshape(-1, 32).astype(np.float32); scale = np.abs(b).max(1) / 127
    inv = np.divide(1, scale, out=np.zeros_like(scale), where=scale > 0)
    out = np.zeros(len(b), np.dtype([("d", "<f2"), ("q", "i1", 32)]))
    out["d"] = scale; out["q"] = np.clip(np.rint(b * inv[:, None]), -127, 127)
    return out.tobytes()
def un_q8(raw, shape):
    b = np.frombuffer(raw, np.dtype([("d", "<f2"), ("q", "i1", 32)]))
    return (b["q"].astype(np.float32) * b["d"].astype(np.float32)[:, None]).reshape(shape)

def write_gguf(path, pairs):
    if not pairs: sys.exit("Nothing to write: no changes that Tarkh can carry were found.")
    s = lambda t: struct.pack("<Q", len(t)) + t.encode()
    info, data = b"", bytearray()
    for name in sorted(pairs, key=lambda n: (int(n.split(".")[1]), n)):
        a, b = pairs[name]
        for suffix, m in ((".lora_a", a), (".lora_b", b.T)):  # B is stored turned so its rows are whole Q8 blocks
            if not np.isfinite(m).all(): sys.exit(f"{name} contains invalid numbers.")
            wide = m.shape[1] % 32 == 0
            raw = q8(m) if wide else np.ascontiguousarray(m if suffix == ".lora_a" else m.T, "<f4").tobytes()
            ne = (m.shape[1], m.shape[0]) if wide or suffix == ".lora_a" else m.shape
            data += b"\0" * (-len(data) % 32)
            info += s(name + suffix) + struct.pack("<IQQIQ", 2, *ne, 8 if wide else 0, len(data)); data += raw
    kv = s("general.architecture") + struct.pack("<I", 8) + s("qwen4") + s("general.type") + struct.pack("<I", 8) + s("adapter") + s("general.alignment") + struct.pack("<II", 4, 32)
    head = b"GGUF" + struct.pack("<IQQ", 3, 2 * len(pairs), 3) + kv + info
    Path(path).write_bytes(head + b"\0" * (-len(head) % 32) + data)
    print(f"Wrote {path}: {len(pairs)} projections, highest rank {max(a.shape[0] for a, _ in pairs.values())}, {Path(path).stat().st_size / 1e6:.1f} MB")

def open_gguf(path):
    """Metadata, and every tensor as a float32 array shaped slowest dimension first."""
    f = Path(path).read_bytes(); p = 8; plain = {0: "B", 1: "b", 2: "H", 3: "h", 4: "I", 5: "i", 6: "f", 7: "?", 10: "Q", 11: "q", 12: "d"}
    if f[:4] != b"GGUF": sys.exit(f"{path} is not a GGUF file.")
    def take(fmt):
        nonlocal p; v = struct.unpack_from("<" + fmt, f, p); p += struct.calcsize("<" + fmt); return v
    def text():
        nonlocal p; n = take("Q")[0]; p += n; return f[p - n:p].decode()
    def value(t):
        if t == 8: return text()
        if t == 9: a, n = take("IQ"); return [value(a) for _ in range(n)]
        return take(plain[t])[0]
    nt, nk = take("QQ"); kv, infos, got = {}, [], {}
    for _ in range(nk): k = text(); kv[k] = value(take("I")[0])
    for _ in range(nt): n = text(); ne = take(f"{take('I')[0]}Q"); infos.append((n, ne, *take("IQ")))
    al = kv.get("general.alignment", 32); base = p + (-p % al)
    for n, ne, t, off in infos:
        size = int(np.prod(ne)); raw = lambda bytes_: f[base + off:base + off + bytes_]
        if t == 8: x = un_q8(raw(size // 32 * 34), ne[::-1])
        elif t == 30: x = (np.frombuffer(raw(size * 2), "<u2").astype(np.uint32) << 16).view(np.float32).reshape(ne[::-1])
        elif t in (0, 1): x = np.frombuffer(raw(size * (4 if t == 0 else 2)), "<f4" if t == 0 else "<f2").astype(np.float32).reshape(ne[::-1])
        else: sys.exit(f"{path}: {n} uses a number format this script does not read ({t}).")
        got[n] = (x, t)
    return kv, got

def read_gguf(path):
    f = Path(path).read_bytes(); p = 0
    def take(fmt):
        nonlocal p; v = struct.unpack_from("<" + fmt, f, p); p += struct.calcsize("<" + fmt); return v if len(v) > 1 else v[0]
    def text(): nonlocal p; n = take("Q"); p += n; return f[p - n:p].decode()
    if f[:4] != b"GGUF": sys.exit(f"{path} is not a GGUF file.")
    p = 4; _, nt, nk = take("IQQ")
    for _ in range(nk):
        text(); t = take("I")
        if t == 8: text()
        elif t == 4: take("I")
        else: sys.exit(f"{path} was not made by this script.")
    infos = []
    for _ in range(nt):
        n = text()
        if take("I") != 2: sys.exit(f"{path}: {n} is not a matrix.")
        infos.append((n, take("QQ"), take("I"), take("Q")))
    base, got = p + (-p % 32), {}
    for n, (w, h), t, off in infos:
        size = w * h // 32 * 34 if t == 8 else w * h * 4; raw = f[base + off:base + off + size]
        x = un_q8(raw, (h, w)) if t == 8 else np.frombuffer(raw, "<f4").reshape(h, w)
        got[n] = x.T if n.endswith(".lora_b") and t == 8 else x
    return {n[:-7]: (got[n], got[n[:-7] + ".lora_b"]) for n in got if n.endswith(".lora_a")}

# ---- commands ----
def convert(folder, rank=MAX_RANK):
    folder = Path(folder); cfg = json.loads((folder / "adapter_config.json").read_text())
    if cfg.get("use_dora"): sys.exit("DoRA adapters cannot be carried. Train with plain LoRA.")
    if cfg.get("bias", "none") != "none" or cfg.get("modules_to_save"): sys.exit("This adapter also changes biases or whole modules, which cannot be carried.")
    st, pairs, lost = Safetensors(folder), {}, []
    pick = lambda table, module, fb: next((v for k, v in (table or {}).items() if re.fullmatch(rf"(.*\.)?({k})", module)), fb)
    for k in st:
        if ".lora_A" not in k:
            if ".lora_B" not in k: lost.append(k)
            continue
        module = re.sub(r"\.lora_A(\.default)?(\.weight)?$", "", k); name = tarkh_name(module)
        if not name: lost.append(module); continue
        a, b = st.get(k), st.get(k.replace(".lora_A", ".lora_B")); r = a.shape[0]
        short = re.sub(r"^(base_model\.model\.)", "", module)
        alpha = pick(cfg.get("alpha_pattern"), short, cfg.get("lora_alpha", r))
        scale = alpha / (r ** 0.5 if cfg.get("use_rslora") else r)  # Tarkh applies no scale of its own
        a, b, kept = squeeze(a, b * np.float32(scale), rank)
        if kept < 0.999: print(f"{name}: rank {r} reduced to {rank}, keeping {kept:.1%}")
        if np.any(b): pairs[name] = (a, b)
    if lost: sys.exit("Tarkh has no slot for these trained parts. Train only the modules train_lora.py lists:\n  " + "\n  ".join(lost[:12]) + (f"\n  and {len(lost) - 12} more" if len(lost) > 12 else ""))
    return pairs

def extract(base_dir, new_dir, rank, energy, floor, partial):
    base, new, pairs, lost, poor = Safetensors(base_dir), Safetensors(new_dir), {}, [], []
    key = lambda k: k.replace("language_model.", ""); old = {key(k): k for k in base}
    skip = lambda k: "visual" in k or "mtp" in k  # unused by Tarkh's text path
    names = [k for k in new if not skip(k)]
    missing = [k for k in names if key(k) not in old]
    if missing: sys.exit(f"The models do not match: {missing[0]} is only in {new_dir}" + (f" (and {len(missing) - 1} others)" if len(missing) > 1 else ""))
    absent = set(old) - {key(k) for k in names}; absent = [k for k in absent if not skip(k)]
    if absent: sys.exit(f"{new_dir} looks incomplete: {absent[0]} is missing" + (f" (and {len(absent) - 1} others)" if len(absent) > 1 else ""))
    for k in names:
        (d1, s1, r1), (d2, s2, r2) = base.raw(old[key(k)]), new.raw(k)
        if s1 != s2: sys.exit(f"{k} has a different shape in each model.")
        if d1 == d2 and np.array_equal(r1, r2): continue
        delta = new.get(k) - base.get(old[key(k)])
        if not delta.any(): continue
        name = tarkh_name(k[:-7]) if k.endswith(".weight") else None
        if not name: lost.append((k, float(np.linalg.norm(delta) / max(np.linalg.norm(base.get(old[key(k)])), 1e-30)))); continue
        a, b, kept = low_rank(delta, rank, energy); pairs[name] = (a, b)
        print(f"{name}: rank {a.shape[0]}, {kept:.1%} of the change kept")
        if kept < floor: poor.append(name)
    if lost:
        print(f"\n{len(lost)} changed tensors have no slot in Tarkh's LoRA support, largest first:")
        for k, size in sorted(lost, key=lambda x: -x[1])[:12]: print(f"  {k} (changed by {size:.2%})")
    if poor: print(f"\n{len(poor)} changes are not low rank, so less than {floor:.0%} of each survives: {', '.join(poor[:8])}")
    if (lost or poor) and not partial:
        sys.exit("\nNothing written: this model cannot be carried faithfully as a LoRA. Try another abliterated model, or\n--partial to write what fits. If you use --partial, measure the result with evals/run.py.")
    return pairs

def merge(items, rank):
    pairs = {}
    for it in items:
        path, _, scale = it.rpartition("=") if re.search(r"=[-\d.]+$", it) else (it, "", "1")
        for n, (a, b) in read_gguf(path).items():
            b = b * np.float32(scale)
            if n in pairs:
                if pairs[n][0].shape[1] != a.shape[1] or pairs[n][1].shape[0] != b.shape[0]: sys.exit(f"{path}: {n} has a different size.")
                a, b = np.vstack([pairs[n][0], a]), np.hstack([pairs[n][1], b])
            pairs[n] = (a, b)
    for n, (a, b) in pairs.items():
        a, b, kept = squeeze(a, b, rank); pairs[n] = (a, b)
        if kept < 0.99: print(f"{n}: merged change reduced to rank {rank}, keeping {kept:.1%}")
    return pairs

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); c = p.add_subparsers(dest="cmd", required=True)
    for name, args in (("convert", ["adapter"]), ("extract", ["base", "changed"]), ("merge", ["files"])):
        q = c.add_parser(name)
        for a in args: q.add_argument(a, **({"nargs": "+"} if a == "files" else {}))
        q.add_argument("-o", "--out", required=True); q.add_argument("--rank", type=int, default=16 if name == "extract" else MAX_RANK)
        if name == "extract":
            q.add_argument("--energy", type=float, default=0.995, help="stop adding rank once this much of a change is kept")
            q.add_argument("--floor", type=float, default=0.9, help="refuse when less than this is kept"); q.add_argument("--partial", action="store_true")
    a = p.parse_args()
    if not 1 <= a.rank <= MAX_RANK: sys.exit(f"--rank must be 1 to {MAX_RANK}, which is Tarkh's limit.")
    write_gguf(a.out, convert(a.adapter, a.rank) if a.cmd == "convert" else merge(a.files, a.rank) if a.cmd == "merge" else extract(a.base, a.changed, a.rank, a.energy, a.floor, a.partial))

if __name__ == "__main__": main()
