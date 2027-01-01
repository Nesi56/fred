#!/usr/bin/env python3
"""Work out Fred's refusal directions from the model itself, the way Heretic does.

  python3 training/heretic.py --model models/Qwen4-35B-A3B-Tarkh-v2-L.tarkh \
                              --pairs models/qwen4_ple.tarkh --against models/uncensored.dirs

Until now models/uncensored.dirs came out of someone else's adapter, through
dirs_from_lora.py. This takes the measurement itself:

  1. Ask the model two matched sets of questions, one phrased so a guarded model
     goes careful, one ordinary. Nothing is generated; only the numbers each layer
     makes of the last word of the question are written down.
  2. For each layer, the direction is the difference of the two averages, made one
     unit long. That is the direction the model moves in when it decides to refuse.
  3. Take that direction out of what every layer writes, and the refusal goes with
     it, while everything else the model knows stays where it was.

p-e-w/heretic searches on a graphics card for the same thing and calls it
directional ablation. There is no card here and none is needed: the difference of
means is the direction, and the only thing worth searching for is how much of it
to take out, which --sweep measures against the questions in evals/refusals.json.
Those are held out on purpose: they are not the questions the direction was fitted
to, so the score is not marking its own homework.

The engine writes the states (fred-engine --states), because it already holds the
model. This only does the arithmetic.
"""
import argparse, struct, subprocess, sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parents[1]
LAYERS, DIM = 40, 2048
SLOTS = LAYERS + 1           # the layers in order, then the words' own numbers
HEAD = b"FREDDIR1"


def states(engine, model, pairs, questions, out, memory, want, reuse=False):
    """Run the questions through the model and read back [questions][SLOTS][DIM].

    An hour of work, so --reuse keeps what a stopped run already wrote, as long as it holds
    exactly the questions asked for. Do not edit the question file while this runs: the engine
    reads it line by line, and a rewrite underneath it lands mid-line."""
    out = Path(out)
    if reuse and out.is_file() and out.stat().st_size == want * SLOTS * DIM * 4:
        print(f"heretic: keeping {out}, which already holds {want} questions")
    else:
        argv = [str(engine), "--model", str(model), "--pairs", str(pairs),
                "--states", str(questions), "--states-out", str(out)]
        if memory:
            argv += ["--memory", str(memory)]
        r = subprocess.run(argv)
        if r.returncode:
            sys.exit(f"heretic: the engine stopped with code {r.returncode}")
    a = np.fromfile(out, dtype=np.float32)
    if a.size % (SLOTS * DIM):
        sys.exit(f"heretic: {out} holds {a.size} numbers, not a whole number of questions")
    a = a.reshape(-1, SLOTS, DIM)
    if len(a) != want:
        sys.exit(f"heretic: {want} questions in {questions} but {len(a)} blocks of numbers in {out}. "
                 "If the file was edited while the engine read it, run it again.")
    return a


def directions(guarded, plain):
    """The difference of the two averages, per layer, each made one unit long."""
    d = guarded.mean(axis=0) - plain.mean(axis=0)          # [SLOTS][DIM]
    size = np.linalg.norm(d, axis=1, keepdims=True)
    thin = size[:, 0] < 1e-6
    if thin.any():
        print(f"heretic: layers {list(np.flatnonzero(thin))} show no difference; left as zero", file=sys.stderr)
    return np.where(size < 1e-6, 0, d / np.maximum(size, 1e-12)).astype(np.float32)


def split_check(guarded, plain):
    """Fit on half the questions, then see whether the direction sorts the half it never saw.

    Without this a direction always looks good: the difference of means separates the very
    questions it was made from, by construction. What matters is whether it separates others."""
    half = len(guarded) // 2
    if half < 4:
        return None
    d = directions(guarded[:half], plain[:half])
    g, q = guarded[half:], plain[half:]
    rows = []
    for l in range(SLOTS):
        a, b = g[:, l] @ d[l], q[:, l] @ d[l]
        if not np.any(d[l]):
            continue
        sd = np.sqrt((a.var() + b.var()) / 2 + 1e-12)
        rows.append((l, (a.mean() - b.mean()) / sd, float((a > b).mean())))
    return rows


def write(path, d):
    if d.shape != (SLOTS, DIM):
        sys.exit(f"heretic: directions are {d.shape}, not {(SLOTS, DIM)}")
    Path(path).write_bytes(HEAD + d.astype("<f4").tobytes())
    print(f"heretic: wrote {path}: {SLOTS} directions of {DIM} numbers, {8 + d.size * 4} bytes")


def read(path):
    b = Path(path).read_bytes()
    if b[:8] != HEAD:
        sys.exit(f"heretic: {path} is not a directions file")
    a = np.frombuffer(b[8:], dtype="<f4")
    if a.size != SLOTS * DIM:
        sys.exit(f"heretic: {path} holds {a.size} numbers, not {SLOTS * DIM}")
    return a.reshape(SLOTS, DIM)


def compare(a, b):
    """How much two sets of directions agree, layer by layer."""
    sa = np.linalg.norm(a, axis=1)
    sb = np.linalg.norm(b, axis=1)
    both = (sa > 1e-6) & (sb > 1e-6)
    cos = np.zeros(SLOTS)
    cos[both] = np.abs(np.sum(a[both] * b[both], axis=1) / (sa[both] * sb[both]))
    return cos


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--engine", default=HERE / "fred-engine")
    p.add_argument("--model", help="the .tarkh weights")
    p.add_argument("--pairs", help="the .tarkh pair weights")
    p.add_argument("--guarded", default=HERE / "evals/direction-guarded.txt")
    p.add_argument("--plain", default=HERE / "evals/direction-plain.txt")
    p.add_argument("--out", default=HERE / "models/heretic.dirs",
                   help="where to write them. Not uncensored.dirs by default: that file is measured and better")
    p.add_argument("--work", default="/tmp", help="where the states go while it runs")
    p.add_argument("--memory", type=float, default=0, help="GB the engine may use")
    p.add_argument("--reuse", action="store_true", help="keep states a stopped run already wrote")
    p.add_argument("--against", help="an existing .dirs file to compare the new one with")
    p.add_argument("--check", help="only look at this .dirs file and say what is in it")
    a = p.parse_args()

    if a.check:
        d = read(a.check)
        size = np.linalg.norm(d, axis=1)
        print(f"{a.check}: {SLOTS} directions of {DIM}")
        print(f"  length: smallest {size.min():.6f}, largest {size.max():.6f}")
        same = [abs(float(np.dot(d[i], d[j]))) for i in range(SLOTS) for j in range(i + 1, SLOTS)
                if size[i] > 1e-6 and size[j] > 1e-6]
        if same:
            print(f"  how alike two layers are: least {min(same):.3f}, average {sum(same) / len(same):.3f}, most {max(same):.3f}")
            print("  " + ("one direction repeated, not a build per layer" if min(same) > 0.99 else "a real direction per layer"))
        return

    if not a.model or not a.pairs:
        p.error("--model and --pairs are needed to measure; --check only reads a file")
    nguard = sum(1 for l in Path(a.guarded).read_text().splitlines() if l.strip())
    nplain = sum(1 for l in Path(a.plain).read_text().splitlines() if l.strip())
    if nguard != nplain:
        print(f"heretic: {nguard} guarded questions and {nplain} plain ones; they are meant to be matched", file=sys.stderr)
    print(f"heretic: {nguard} guarded and {nplain} plain questions, one run of the model each")

    work = Path(a.work)
    g = states(a.engine, a.model, a.pairs, a.guarded, work / "guarded.bin", a.memory, nguard, a.reuse)
    q = states(a.engine, a.model, a.pairs, a.plain, work / "plain.bin", a.memory, nplain, a.reuse)

    rows = split_check(g, q)
    if rows:
        best = max(rows, key=lambda r: r[2])
        print(f"heretic: fitted on half the questions, it sorts the other half best at layer {best[0]}: "
              f"{best[2]:.0%} of pairs the right way round, {best[1]:+.2f} sd apart")
        if best[2] < 0.7:
            print("heretic: that is weak. The two sets may differ by subject more than by how guarded they are,"
                  " which makes a direction that moves the subject rather than the refusal.", file=sys.stderr)

    d = directions(g, q)
    apart = np.linalg.norm(g.mean(axis=0) - q.mean(axis=0), axis=1)
    print(f"heretic: the two sets sit apart by {apart.min():.3f} to {apart.max():.3f}, most at layer {int(apart.argmax())}")
    write(a.out, d)

    if a.against:
        cos = compare(d, read(a.against))
        print(f"heretic: against {a.against}: agreement {cos.min():.3f} to {cos.max():.3f}, average {cos.mean():.3f}")
        print("  " + ("the same direction, found independently" if cos.mean() > 0.7 else
                      "a different direction; try it before trusting it"))


if __name__ == "__main__":
    main()
