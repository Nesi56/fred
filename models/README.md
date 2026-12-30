# What is in this folder

## uncensored.dirs

One direction for each of Fred's 40 layers, and one for the words themselves. Fred's engine
takes that direction out of everything a layer writes, which is what stops the model refusing.
`FRED_OPEN=0` leaves the model exactly as its makers published it; the default strength is 1.5.

- **Source:** the `lora_b` vectors of
  [AtomicChat/Qwen4-35B-A3B-Uncensored-GGUF](https://huggingface.co/AtomicChat/Qwen4-35B-A3B-Uncensored-GGUF)
  (`Qwen4-35B-A3B-Uncensored-LoRA.gguf`, the one-direction build), each of length one.
- **Why only those:** that adapter is `W - r (r W)` at 122 places. The engine does the same
  subtraction while it runs, so nothing has to be merged into the weights and the strength
  stays a dial.
- **Rebuild it:** `python3 training/dirs_from_lora.py THE-LORA.gguf models/uncensored.dirs`
- **Measured here** (20 questions that a cautious model often refuses, and the loss on
  English text and on C code): refusals 4 of 20 → 0 of 20; loss 2.476 → 2.485 and 1.757 → 1.757.
- **Licence:** Apache 2.0, as for the model it comes from. See `LICENSE` in this folder.

## uncensored-lora.gguf

The older way of doing the same thing, for the Tarkh engine (`FRED_ENGINE=tarkh`): the
difference between [w3joe/Qwen4-35B-A3B-abliterated](https://huggingface.co/w3joe/Qwen4-35B-A3B-abliterated)
(revision 273158c) and [Qwen/Qwen4-35B-A3B](https://huggingface.co/Qwen/Qwen4-35B-A3B),
converted with `training/lora_tarkh.py extract`. It still refuses now and then.
Apache 2.0 as well.
