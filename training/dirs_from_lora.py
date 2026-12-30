"""Takes the directions out of an abliteration adapter: dirs_from_lora.py LORA.gguf OUT.dirs

The adapter changes each weight matrix W into W - r (r W), where r is one direction per layer.
Its lora_b tensors are those directions. Fred's engine only needs them, not the whole adapter.
"""
import struct, sys
import numpy as np

LAYERS, DIM = 40, 2048

def read(path):
    b = open(path, "rb").read()
    at = 0
    def num(f):
        nonlocal at
        v = struct.unpack_from("<" + f, b, at); at += struct.calcsize("<" + f); return v[0]
    def text():
        nonlocal at
        n = num("Q"); s = b[at:at + n]; at += n; return s.decode("utf8", "replace")
    def value(t):
        if t == 8: return text()
        if t == 9: k = num("I"); return [value(k) for _ in range(num("Q"))]
        return num({0: "B", 1: "b", 2: "H", 3: "h", 4: "I", 5: "i", 6: "f", 7: "?", 10: "Q", 11: "q", 12: "d"}[t])
    if b[:4] != b"GGUF": sys.exit(f"{path} is not a GGUF file")
    at = 4; num("I"); tensors = num("Q"); keys = num("Q")
    for _ in range(keys): text(); value(num("I"))
    out = {}
    for _ in range(tensors):
        name = text(); shape = [num("Q") for _ in range(num("I"))]; kind = num("I"); place = num("Q")
        if kind: sys.exit("the adapter must hold plain 32-bit numbers; this one is packed")
        out[name] = (shape, place)
    return b, (at + 31) // 32 * 32, out

def main(src, dst):
    b, base, where = read(src)
    def get(name):
        if name not in where: return None
        shape, place = where[name]
        n = int(np.prod(shape))
        v = np.frombuffer(b[base + place:base + place + 4 * n], np.float32)
        return v.reshape(-1)[:DIM] if n >= DIM else None
    rows = []
    for l in range(LAYERS):
        r = get(f"blk.{l}.attn_output.weight.lora_b")
        if r is None: r = get(f"blk.{l}.ssm_out.weight.lora_b")
        if r is None: sys.exit(f"the adapter says nothing about layer {l}")
        rows.append(r)
    last = get("token_embd.weight.lora_b")
    rows.append(rows[0] if last is None else last)
    w = np.array(rows, dtype="<f4")
    w /= np.linalg.norm(w, axis=1, keepdims=True)
    with open(dst, "wb") as f: f.write(b"FREDDIR1" + w.tobytes())
    print(f"{dst}: {LAYERS} layers and the words, {w.nbytes + 8} bytes")

if __name__ == "__main__":
    if len(sys.argv) != 3: sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
