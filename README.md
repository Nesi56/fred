# Fred
Fred is an open-source AI project focused on logic, reasoning, and domain-specific intelligence.
Built from the ground up, Fred is starting with a custom-trained GPT model fine-tuned on problem-solving tasks in hacking, engineering, and abstract reasoning.
The long-term goal: match and eventually surpass models such as Qwen 3.8 27b and optimize to run on embedded hardware such as the Raspberry Pi 5(16gb of RAM) — through efficient training, RLHF, and automation.
This is a work in progress.
Fred doesn’t aim to be everything. Just the smartest in the room.

Start Date: July 27th 2025

## What works now

Fred runs offline on a Raspberry Pi 5 (16 GB) and has three parts:

- **The assistant**, in C: a web page for chat and coding. You can add files or folders (code, text, PDF, Word, PowerPoint) and show it pictures. In Code mode it can search, edit and run things in the project folder.
- **The voice**, in C: a speech synthesizer written from scratch in the style of the classic Macintosh "Fred" voice. No samples, no downloads, no services. It is an original imitation and does not sound identical to Apple's.
- **The model**: Qwen4-35B-A3B, run by the [Tarkh](https://github.com/RubenTorney/tarkh) engine v2.4.3, made uncensored by a small LoRA file, which you can swap for your own training.

## Try it on a Linux PC

You need 16 GB of memory, about 21 GB of free space, and an Intel or AMD processor with AVX2 (most since about 2015).

```bash
git clone -b fred-dev https://github.com/Nesi56/fred.git
cd fred
./scripts/run-on-pc.sh
```

The first run downloads the model and builds everything. Then Fred opens in your browser. Ctrl+C stops him, and the same command starts him again, without the internet. Nothing starts at boot.

If your PC becomes slow, close other programs or use the smaller model with `MODEL=M ./scripts/run-on-pc.sh`. To update, run `git pull` first. While Fred is running, `python3 evals/speed.py --url http://127.0.0.1:8485` measures his speed.

## Long chats

Fred can use a context of 1,048,576 tokens, the most this model was made for. The button at the top right shows how much the open chat uses. Press it to choose a shorter context, from 8,192 tokens up, at any time. At about nine tenths, he writes a summary of the older part and goes on from that and the newest messages. The whole chat stays on your screen and on disk, and you can open the summary in it.

- **Disk:** the open chat takes about 13 KB a token, so a million needs about 20 GB free. With less, Fred uses the largest context that fits.
- **Memory:** up to 1 GB more at a million tokens.
- **Speed:** the longer the chat, the slower. On a four-core cloud machine, without the drafter, Fred wrote 7.3 tokens a second at 16,000 tokens, 5.7 at 262,000 and 4.0 at a million. He read new text at about 50 a second, so 300,000 tokens took 1 hour 46 minutes. He only has to read them once.
- **Reading again:** Fred normally reads only what is new, also after a restart or another chat. He reads a chat from the start when you change mode or "Think first", after he has summed it up, and when its saved copy had to go. Copies are kept while there is disk space, for chats of up to 390,000 tokens.

To limit how much disk space Fred plans for, start him with `FRED_CTX=131072 ./scripts/run-on-pc.sh`, or set it in `~/.config/fred/env` on the Pi. You can then choose anything up to that.

## Several chats at once

Fred works in the background. While he is busy in one chat you can read others, start a new one or close the page, and he goes on as long as he is running. The list of chats shows where he is working, waiting, or needs your answer, and a line above the open chat tells you when another one is done. Stop only stops the open chat.

The model writes one reply at a time, so more chats at once do not make more work in the same time:

- A question in Chat mode goes before the next step of a Code task. The step under way is finished first.
- Code tasks run one after the other. One that waits for your approval lets the others go on.
- A Code task in a chat of more than 50,000 tokens keeps the model until it is done, because coming back to it could mean reading it all again.

If Fred himself is stopped, a task ends there. The steps he had finished are saved in the chat, so you can tell him to continue.

## Chats from other assistants

Press Import above the list of chats and choose an export: the zip, or the files in it. Then pick the chats you want. Nothing leaves your computer, and adding the same export again skips the chats you already have.

Fred reads the exports of ChatGPT, Gemini (Google Takeout, My Activity), Grok, DeepSeek, Google AI Studio, Open WebUI and LM Studio, most other JSON lists of messages, and text or Markdown in which turns start with a name such as "You:" and "Assistant:". "Where to get one" in the window says where to find them.

- Text, code and reasoning come along. Pictures and most attached files do not: you see a note where they were.
- Where a chat has several versions, you get the one that was shown last.
- Gemini's export does not always say which questions belong together. Fred then groups those less than half an hour apart.
- You can go on with an imported chat. Fred reads all of it first, which takes a while for a long one.

## Uncensored

Fred uses an abliterated model: `models/uncensored-lora.gguf` removes most of the original model's refusals. He can still refuse now and then, and he can still be wrong. Its source and licence are in [models/README.md](models/README.md).

To use the original model on a PC, start him with `FRED_LORA= ./scripts/run-on-pc.sh`. On the Pi, empty `FRED_LORA` in `~/.config/fred/env` and run `systemctl --user restart fred-engine`.

He still asks before he runs a command or changes a file. Read each one first: this model is less likely to object to a harmful one.

## Install on the Pi

You need 64-bit Raspberry Pi OS, about 21 GB of free space, and the internet for this step only.

```bash
./scripts/install-pi.sh
```

This installs the L build of the model (12 GB). `MODEL=M ./scripts/install-pi.sh` installs a smaller one (8.5 GB) that leaves more memory free. In our test of 17 coding, maths and engineering questions, L got 17 right and M got 10.

Then open <http://localhost:8484>. Settings are in `~/.config/fred/env`. Projects and chats are in `~/fred-data`.

To use Fred from another device, set `FRED_HOST=0.0.0.0` and restart. `journalctl --user -u fred` then shows an address with a key in it. The connection is not encrypted, so use it only on a network you trust.

### Speed and thinking

"Think first" is off to begin with, which is quickest and fine for chat and everyday code. Thinking takes about two to four times as long. In our small tests on hard questions, "Briefly" did best on maths, logic and networking (8 of 8, against 5 of 8 without thinking), and "At length" did best on code (7 of 8, against 3 of 8).

Check the speed on your own Pi with `python3 evals/speed.py`. The active cooler matters, because a hot Pi slows down. This holds the processor at full speed until the next restart:

```bash
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
```

`FRED_DRAFT_CONF` in `~/.config/fred/env` sets how sure the drafter must be before it guesses ahead (0.5 unless you set it). It changes the speed, not the answers. Restart the engine after a change and measure again.

### Pictures

Click "Add picture", or paste or drop one on the message box. Fred can also open pictures in the project (PNG, JPEG, GIF, BMP): name the file in your question. Pictures you add are saved in the project's `pictures` folder.

- A picture takes much longer to read than text. Follow-up questions about it are quick.
- **Fred can misread small print**, including addresses and port numbers. In our tests with a terminal screenshot, cropping to the table got it right most often. When numbers matter, paste the text instead.
- For full screenshots, `FRED_PICTURE_PIXELS=1048576` in `~/.config/fred/env` reads small print better, but takes about twice as long. `FRED_VISION=0` turns pictures off.

This uses 0.6 GB of disk. `VISION=0 ./scripts/install-pi.sh` leaves it out. The installer makes a small change to Tarkh, `scripts/tarkh-pictures.patch`, so that it does not work through the same picture again for every reply. That patch is under Tarkh's licence, AGPL-3.0.

### What Fred may do

Chat mode can only read the current project. In Code mode every file change is shown to you first, unless you tick "Edit files without asking". Commands always need your approval. File tools stay inside the project folder, but **an approved command can do anything your user account can**, so read it first.

## The voice alone

```bash
make fred-say
./fred-say "Hello, I am Fred."
./fred-say -r 240 -p 90 -o hello.wav "Faster and lower."
```

`./fred-say -h` lists the settings. To correct a word, add it to `voice/extra.txt` and rebuild the word list with `voice/make_lexicon.py`.

## Train it

Training needs a computer with an NVIDIA GPU. The Pi only runs the result.

1. Write examples in the format of `training/data/example.jsonl`. A few hundred good ones beat thousands of poor ones. Files in `training/data` stay out of git, because they may be private. Check yours on any computer with `python3 training/train_lora.py mine.jsonl --check`.
2. Train on a Linux machine with an NVIDIA GPU, rented or your own. It installs what it needs, downloads the 4-bit model (45 GB), trains and converts the result:

   ```bash
   ./training/train-on-gpu.sh mine.jsonl
   ```

   Choose a machine with about 48 GB of GPU memory, 64 GB of ordinary memory and 100 GB of disk. With less GPU memory, part of the model stays in ordinary memory and training is slower.

3. Copy `fred-lora.gguf` to `~/.local/share/fred/` on the Pi, set `FRED_LORA=fred-lora.gguf` in `~/.config/fred/env`, and run `systemctl --user restart fred-engine`.

Tarkh can apply LoRA to attention, DeltaNet and shared-expert layers. The routed experts stay as they are, so this changes behaviour and skills more than it adds knowledge.

### Try another abliterated variant

Fred comes with one. There are three ways to get another, and each ends in a small `.gguf` file that you use like `fred-lora.gguf` above.

**Use a published LoRA.** The quickest way, with a small download and no GPU. Many are made for llama.cpp, which stores part of this model in a different order, so always import them:

```bash
python training/lora_tarkh.py import some-uncensored-lora-F16.gguf -o free-lora.gguf
```

**Extract it from a full abliterated model.** Both models are needed in full precision, about 114 GB each. Weight files with the same SHA-256 on both download pages can be left out of both folders:

```bash
python training/lora_tarkh.py extract Qwen4-35B-A3B Qwen4-35B-A3B-abliterated -o free-lora.gguf
```

**Make your own** with [Heretic](https://github.com/p-e-w/heretic) on an NVIDIA GPU. Choose to save the LoRA adapter instead of the merged model, then:

```bash
python training/lora_tarkh.py convert heretic-output -o free-lora.gguf
```

Each command stops and says why if the change touches parts that Tarkh cannot load. To use training and abliteration together:

```bash
python training/lora_tarkh.py merge fred-lora.gguf models/uncensored-lora.gguf -o both.gguf
```

### Compare them

```bash
python3 evals/run.py --name base
python3 evals/run.py --name free
python3 evals/run.py --compare base free
```

Restart the engine with a different `FRED_LORA` between runs. Add `--think --tokens 3000` to let the model reason briefly first, or `--think long` for longer. `--tasks evals/hard.jsonl` asks harder questions. The set is small, so a difference of one or two answers means little; add your own questions to `evals/tasks.jsonl`. Check the speed as well: drafting was tuned for the original model and may help less after training.

## Develop

`make` builds, `make test` tests. The training tests need `numpy`, and the tests of the chat import need `node`.
