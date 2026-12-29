# Fred
Fred is an open-source AI project focused on logic, reasoning, and domain-specific intelligence.
Built from the ground up, Fred is starting with a custom-trained GPT model fine-tuned on problem-solving tasks in hacking, engineering, and abstract reasoning.
The long-term goal: match and eventually surpass models such as Qwen 3.8 27b and optimize to run on embedded hardware such as the Raspberry Pi 5(16gb of RAM) — through efficient training, RLHF, and automation.
This is a work in progress.
Fred doesn’t aim to be everything. Just the smartest in the room.

Start Date: July 27th 2025

## What works now

Fred runs offline on a Raspberry Pi 5 (16 GB) and has three parts:

- **The assistant**, in C: a web page for chat and coding. You can add files or folders (code, text, PDF, Word, PowerPoint). In Code mode it can search, edit and run things in the project folder.
- **The voice**, in C: a speech synthesizer written from scratch in the style of the classic Macintosh "Fred" voice. No samples, no downloads, no services. It is an original imitation and does not sound identical to Apple's.
- **The model**: Qwen4-35B-A3B, run by the [Tarkh](https://github.com/RubenTorney/tarkh) engine v2.4.3, with your own training or an abliterated variant added as a small LoRA file.

## Install on the Pi

You need 64-bit Raspberry Pi OS, about 16 GB of free space, and the internet for this step only.

```bash
./scripts/install-pi.sh
```

Then open <http://localhost:8484>. Settings are in `~/.config/fred/env`. Projects and chats are in `~/fred-data`.

To use Fred from another device, set `FRED_HOST=0.0.0.0` and restart. `journalctl --user -u fred` then shows an address with a key in it. The connection is not encrypted, so use it only on a network you trust.

### What Fred may do

Chat mode can only read the current project. In Code mode every file change is shown to you first, unless you tick "Edit files without asking". Commands always need your approval. File tools stay inside the project folder, but **an approved command can do anything your user account can**, so read it first.

## The voice alone

```bash
make fred-say
./fred-say "Hello, I am Fred."
./fred-say -r 240 -p 90 -o hello.wav "Faster and lower."
```

