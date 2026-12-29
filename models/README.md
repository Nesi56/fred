# uncensored-lora.gguf

A small change that removes most refusals from Qwen4-35B-A3B. Fred loads it on top of the original weights.

- **Source:** the difference between [w3joe/Qwen4-35B-A3B-abliterated](https://huggingface.co/w3joe/Qwen4-35B-A3B-abliterated) (revision 273158c) and [Qwen/Qwen4-35B-A3B](https://huggingface.co/Qwen/Qwen4-35B-A3B).
- **Changed from the source:** only the difference is here, converted for the Tarkh engine with `training/lora_tarkh.py extract`.
- **Licence:** Apache 2.0, as for both models. See `LICENSE` in this folder.
