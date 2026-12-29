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

def encode(tok, r, length):
    """Learn only from what the assistant says, found by rendering the chat up to and including each reply."""
    ids, labels = [], []
    for i, m in enumerate(r["messages"]):
        if m["role"] != "assistant": continue
        kw = dict(tools=r.get("tools"), tokenize=False, enable_thinking=False)
        before = tok.apply_chat_template(r["messages"][:i], add_generation_prompt=True, **kw); upto = tok.apply_chat_template(r["messages"][:i + 1], **kw)
        if not upto.startswith(before): return None
        pre = tok(before, add_special_tokens=False)["input_ids"]; new = tok(upto[len(before):], add_special_tokens=False)["input_ids"]
        if pre[:len(ids)] != ids: ids, labels = [], []  # the template rewrote earlier turns: keep the latest view
        labels += [-100] * (len(pre) - len(ids)) + new; ids = pre + new
    return {"input_ids": ids, "labels": labels} if ids and len(ids) <= length else None

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("data", nargs="+"); p.add_argument("--out", default="out/fred"); p.add_argument("--model", default="unsloth/Qwen4-35B-A3B")
    p.add_argument("--rank", type=int, default=16); p.add_argument("--epochs", type=float, default=2); p.add_argument("--rate", type=float, default=1e-4)
    p.add_argument("--length", type=int, default=4096); p.add_argument("--batch", type=int, default=1); p.add_argument("--check", action="store_true", help="only check the data")
    a = p.parse_args(); rows = load(a.data); print(f"{len(rows)} conversations look fine.")
    if a.check: return
    if not 1 <= a.rank <= 64: sys.exit("--rank must be 1 to 64, which is Tarkh's limit.")
    if len(rows) < 20: sys.exit("That is too few to learn from. Aim for a few hundred good ones.")

    from unsloth import FastLanguageModel  # must come before the others
    from datasets import Dataset
    from trl import SFTConfig, SFTTrainer
    model, tok = FastLanguageModel.from_pretrained(a.model, max_seq_length=a.length, load_in_4bit=True)
    tok = getattr(tok, "tokenizer", tok)
    model = FastLanguageModel.get_peft_model(model, r=a.rank, lora_alpha=a.rank, target_modules=TARGETS, use_gradient_checkpointing="unsloth", random_state=1)

    def encode(r):
        """Learn only from what the assistant says, found by rendering the chat up to and including each reply."""
        ids, labels = [], []
        for i, m in enumerate(r["messages"]):
            if m["role"] != "assistant": continue
            kw = dict(tools=r.get("tools"), tokenize=False, enable_thinking=False)
            before = tok.apply_chat_template(r["messages"][:i], add_generation_prompt=True, **kw); upto = tok.apply_chat_template(r["messages"][:i + 1], **kw)
            if not upto.startswith(before): return None
            pre = tok(before, add_special_tokens=False)["input_ids"]; new = tok(upto[len(before):], add_special_tokens=False)["input_ids"]
            if pre[:len(ids)] != ids: ids, labels = [], []  # the template rewrote earlier turns: keep the latest view
            labels += [-100] * (len(pre) - len(ids)) + new; ids = pre + new
        return {"input_ids": ids, "labels": labels} if ids and len(ids) <= a.length else None
    done = [e for e in map(encode, rows) if e]
    if len(done) < len(rows): print(f"{len(rows) - len(done)} conversations were skipped: too long, or the chat template could not split them.")
    if len(done) < 20: sys.exit("Too few conversations are left to train on.")
    random.Random(1).shuffle(done); held = max(1, len(done) // 20)
    SFTTrainer(model=model, processing_class=tok, train_dataset=Dataset.from_list(done[held:]), eval_dataset=Dataset.from_list(done[:held]),
               args=SFTConfig(output_dir=a.out + "-steps", num_train_epochs=a.epochs, learning_rate=a.rate, per_device_train_batch_size=a.batch, per_device_eval_batch_size=1,
                              gradient_accumulation_steps=max(1, 8 // a.batch), warmup_ratio=0.05, logging_steps=5, eval_strategy="epoch", save_strategy="epoch", save_total_limit=2,
                              max_length=a.length, dataset_kwargs={"skip_prepare_dataset": True}, report_to="none", seed=1)).train()
    model.save_pretrained(a.out); tok.save_pretrained(a.out)
    print(f"Saved. Next: python lora_tarkh.py convert {a.out} -o fred-lora.gguf")

if __name__ == "__main__": main()
