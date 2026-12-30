#!/usr/bin/env python3
"""Rebuild voice/lexicon.txt: common words Fred's spelling rules get wrong.

Pronunciations come from the CMU Pronouncing Dictionary; word frequency only
decides which words are worth including. Hand-written entries in extra.txt win.
Development only, never needed on the Pi:  pip install cmudict wordfreq
Usage: make_lexicon.py path/to/fred-say-built-with-an-empty-lexicon"""
import re, subprocess, sys
from pathlib import Path
import cmudict, wordfreq

here = Path(__file__).parent
cmu = cmudict.dict()
words = [w for w in wordfreq.top_n_list("en", 60000) if re.fullmatch(r"[a-z]+('[a-z]+)?", w) and w in cmu][:30000]
said = subprocess.run([sys.argv[1], "-P"], input="\n\n".join(words), capture_output=True, text=True, check=True).stdout
rules = [line.rsplit(" ", 1)[0].split() for line in said.splitlines()]
assert len(rules) == len(words), (len(rules), len(words))

def norm(phones):
    out = []
    for p in phones:
        p = {"AX": "AH", "DX": "T"}.get(p.rstrip("012"), p.rstrip("012")) + ("1" if p[-1] == "1" else "")
        out.append("T" if p == "D" else p)
    return out

lex = {w: " ".join(cmu[w][0]) for w, r in zip(words, rules) if all(norm(r) != norm(c) for c in cmu[w])}
extra = dict(l.split(" ", 1) for l in (here / "extra.txt").read_text().splitlines() if l)
wrong = len(lex)
lex.update(extra)
with open(here / "lexicon.txt", "w") as f:
    for w in sorted(lex, key=str.encode):
        f.write(f"{w} {lex[w]}\n")
print(f"{len(words)} common words, rules right on {100 - 100 * wrong / len(words):.0f}%, {len(lex)} entries")
