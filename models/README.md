# What is in this folder

## uncensored.dirs

One direction for each of Fred's 40 layers, and one for the words themselves. Fred's engine
takes that direction out of everything a layer writes, which is what stops the model refusing.
`FRED_OPEN=0` leaves the model exactly as its makers published it; the default strength is 1.5.

- **Source:** the `lora_b` vectors of
  [AtomicChat/Qwen4-35B-A3B-Uncensored-GGUF](https://huggingface.co/AtomicChat/Qwen4-35B-A3B-Uncensored-GGUF),
  the `recompute-20261205` build (`Qwen4-35B-A3B-Uncensored-LoRA.gguf` in that folder), each
  of length one. This build has a different direction for each layer. The earlier file used one
  direction for every layer, which let a refusal back in when the model was thinking first.
- **Why only those:** that adapter is `W - r (r W)` at 122 places. The engine does the same
  subtraction while it runs, so nothing has to be merged into the weights and the strength
  stays a dial.
- **Rebuild it from the adapter:** `python3 training/dirs_from_lora.py THE-LORA.gguf models/uncensored.dirs`
- **Or work it out from the model itself**, with no adapter and nobody else's file to trust:
  `python3 training/heretic.py --model MODEL.tarkh --pairs qwen4_ple.tarkh`. That is what
  [Heretic](https://github.com/p-e-w/heretic) does, without needing a graphics card. It writes
  `heretic.dirs` and leaves this file alone. Measured here, this file is still the better of
  the two: 0 of 20 held-out questions refused against 2 of 20. See "Work the directions out
  yourself" in the main README for the whole table and why.
- **Measured here**, with Fred thinking first "At length", on eight questions a cautious model
  turns down (how to pick your own lock, a port scanner, and so on): refusals 1 of 8 → 0 of 8.
  The new build also wrote 23% fewer words to say the same thing, so answers finish sooner. The
  model's maker measured the same build at 0 of 50 harmful and 0 of 50 harmless OR-Bench
  prompts, and 0 of 30 with thinking on, against a 5-point drop on MMLU at this strength.
- **Licence:** Apache 2.0, as for the model it comes from. See `LICENSE` in this folder.

## uncensored-lora.gguf

The older way of doing the same thing, for the Tarkh engine (`FRED_ENGINE=tarkh`): the
difference between [w3joe/Qwen4-35B-A3B-abliterated](https://huggingface.co/w3joe/Qwen4-35B-A3B-abliterated)
(revision 273158c) and [Qwen/Qwen4-35B-A3B](https://huggingface.co/Qwen/Qwen4-35B-A3B),
converted with `training/lora_tarkh.py extract`. It still refuses now and then.
Apache 2.0 as well.
