#!/usr/bin/env python3
"""Measure how fast the running engine writes, in about a minute.

  python3 evals/speed.py            run it twice: the difference between runs is the noise
"""
import argparse, json, sys, urllib.error, urllib.request

BUGGY = 'void h(int s){char b[64];char c[128];int n=recv(s,b,256,0);b[n]=0;sprintf(c,"echo %s",b);system(c);}'
OLD = "def report(data):\n" + "".join(f"    {n} = [r['{n}'] for r in data if r.get('{n}') is not None]\n    if {n}: print('{n}', min({n}), max({n}), sum({n}) / len({n}), len(data))\n" for n in ("speed", "tokens", "seconds"))
ASK = {
    "chat": "Explain what a reverse proxy does and when a small company should use one.",
    "write": "Write a Python class for a thread-safe bounded queue with put, get, a timeout and close. Code only.",
    "edit": f"Rename the variable `data` to `runs` everywhere and return the full code only:\n```python\n{OLD}```",
    "cyber": f"Review this C for security bugs and show the fixed version:\n{BUGGY}",
}

def ask(url, text, n):
    try: return try_ask(url, text, n)
    except (urllib.error.URLError, ConnectionError, TimeoutError) as e:
        why = getattr(e, "reason", e)
        sys.exit(f"Fred's engine does not answer at {url} ({why}).\n"
                 "Start Fred first, in another terminal:\n"
                 "    ./scripts/run-on-pc.sh\n"
                 "and wait until it says he is ready. If he runs on another port, pass it:\n"
                 f"    python3 evals/speed.py --url http://127.0.0.1:8485")

def try_ask(url, text, n):
    body = {"model": "fred", "messages": [{"role": "user", "content": text}], "max_tokens": n, "temperature": 0.6, "seed": 1, "chat_template_kwargs": {"enable_thinking": False}}
    r = urllib.request.Request(url + "/v1/chat/completions", json.dumps(body).encode(), {"Content-Type": "application/json"})
    with urllib.request.urlopen(r, timeout=1800) as f: return json.load(f)["timings"]

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--url", default="http://127.0.0.1:8485"); p.add_argument("--tokens", type=int, default=230); a = p.parse_args()
    ask(a.url, "Say hi.", 4) # wakes the engine up; not counted
    got = {k: ask(a.url, q, a.tokens) for k, q in ASK.items()}
    for k, t in got.items(): print(f"{k:8}{t['predicted_per_second']:6.1f} tokens per second")
    rate = lambda n, ms: 1000 * sum(t[n] for t in got.values()) / max(1, sum(t[ms] for t in got.values()))
    print(f"{'all':8}{rate('predicted_n', 'predicted_ms'):6.1f} tokens per second, and {rate('prompt_n', 'prompt_ms'):.0f} per second reading prompts")

if __name__ == "__main__": main()
