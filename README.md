# Fred
Fred is an open-source AI project focused on logic, reasoning, and domain-specific intelligence.
Built from the ground up, Fred is starting with a custom-trained GPT model fine-tuned on problem-solving tasks in hacking, engineering, and abstract reasoning.
The long-term goal: match and eventually surpass models such as Qwen 3.8 27b and optimize to run on embedded hardware such as the Raspberry Pi 5(16gb of RAM) — through efficient training, RLHF, and automation.
This is a work in progress.
Fred doesn’t aim to be everything. Just the smartest in the room.

Start Date: July 27th 2025

## What works now

Fred runs offline on a Linux PC or a Raspberry Pi 5 (16 GB) and has four parts:

- **The assistant**, in C: a web page for chat and coding. You can add files or folders (code, text, PDF, Word, PowerPoint) to a chat, or put them straight on a message with the **+** button, pictures too. They belong to that chat and to no other. It shows you pictures back: one it finds on the web, or a screenshot of something it just ran. Ask him to show rather than tell and you get a small working thing to take hold of, with sliders and drags. 68 of them come with him, from the Hohmann transfer to a circuit board that lays itself out; anything else he makes himself. In Code mode it works on a project, and can search, edit and run things in its folder.
- **The voice**, in C: a speech synthesizer written from scratch in the style of the classic Macintosh "Fred" voice. No samples, no downloads, no services. It is an original imitation and does not sound identical to Apple's.
- **The engine**, in C: Fred's own, in `engine/`. It reads the open-weight Qwen4-35B-A3B file and runs the model: the tokenizer, the forward pass, the experts, the chats on disk and the HTTP interface are all written here. Nothing of another engine is in it.
- **The model**: the open weights of Qwen4-35B-A3B (Apache 2.0), as published in the Tarkh v2 file format. Fred opens them up with `models/uncensored.dirs` so that the model does not refuse, and you can train your own on top.

## Fred's engine

`engine/` is about 5,000 lines of C that run the model. It knows nothing about any other
engine's code; it reads the published weight file and does the arithmetic itself.

| | |
|---|---|
| **Weights** | `engine/weights.c` reads the Tarkh v2 file: a header, then matrices packed to about 3 bits a weight. The 10,240 experts are kept in memory while there is room and read from the disk when there is not, four readers in parallel, the least used thrown out first. It gives memory back when other programs need it. |
| **Arithmetic** | `engine/matrix.c` unpacks a matrix into tables of 16 values and multiplies 64 rows at a time, so a weight is read once for 64 inputs. AVX2 and VNNI where the processor has them, plain C everywhere else. |
| **The model** | `engine/model.c`: 40 layers, 10 of them full attention and 30 DeltaNet, 4 streams, 256 experts a layer of which 8 work on each token, and the per-layer embeddings read from the second file. |
| **Words** | `engine/words.c` is the tokenizer, in C, from the list inside the model file. It gives exactly the same tokens as the reference one on every file we tried, including a 137,545-token adversarial file. A chat reaches the model in exactly the tokens that its own encoder (`encoding_qwen4.py`) makes of it, tools and all. That matters: with the marks of a tool call given in letters, he now and then wrote his own calls in letters too. |
| **Chats** | `engine/rooms.c` keeps each chat on disk, so a chat you come back to is not read again from the beginning, and a restart of the engine does not lose it. |
| **Pictures** | `engine/decode.c` reads PNG, JPEG, GIF and BMP files, including the unpacking inside a PNG, with nothing but C. `engine/picture.c` shrinks the picture to whole patches of 32 pixels and runs the 27 rounds of attention that turn it into rows the model reads, one row for each 32 by 32 pixels. |
| **The interface** | `engine/main.c` speaks the OpenAI chat format with streaming, progress while it reads, tool calls, and `/state` and `/experts` for the Model page. Several chats share the engine; a question in a chat goes before the steps of a long task. For a program that does not say how long he may think, he thinks at most 1,000 tokens before a step. The engine also keeps him to the form of his training: only its own end ends a tool call, and a thought that has gone on for long enough ends with a sentence that leads to the answer. The small file (M) needs that. Behind a long page it put up to 66% on beginning the next call in the middle of the one it was writing, and such a page never came to its end. |

On 2,048 tokens of C code the loss was 1.2794 against Tarkh's 1.2796, and the two engines
chose the same next word 95.1% of the time, so the answers are the same model, not a
cheaper copy of it.

What it does not do yet: run on a graphics card, use the fast instructions of ARM processors
(so the Pi still gets the older engine), or read the LoRA files that training produces. For
those, `FRED_ENGINE=tarkh ./scripts/run-on-pc.sh` starts the older engine on a PC too.

### How fast he is

Four threads on a four-core cloud machine with nothing else running, and the four questions of
`evals/speed.py`: an explanation, a program, a change to a file and a code review, 230 tokens
of each. Tokens a second:

| | writes | reads | memory |
|---|---|---|---|
| Fred's engine, M | 24.1 | 69 | 8.5 GB |
| Fred's engine, L | 18.4 | 58 | 12.0 GB |
| Tarkh's engine with its drafter, M | 16.1 | 57 | 8.7 GB |
| Tarkh's engine with its drafter, L | 11.1 | 31 | 11.5 GB |

L is what you get unless you ask for M. M is the same model packed smaller, so it is faster and
makes more mistakes: in our test of 17 questions about code, maths and engineering, L got 17
right and M got 10. `MODEL=M ./scripts/run-on-pc.sh` starts Fred with M, and the same line
without `MODEL=M` goes back to L.

**25 tokens a second.** On this machine M is about there: 24 in ordinary answers, 27 in a code
review, 31 to 34 when he changes a file he has just been given. What decides elsewhere:

- **How fast the memory is.** Every token needs about 1.2 GB (M) or 1.4 GB (L) from memory. One
  module of DDR4-2400, common in laptops, gives 19 GB a second at best and two give 38, and
  about three quarters of that arrives. So M can write about 12 tokens a second with one module
  and 24 with two, and somewhat more where guessing ahead helps. This is worked out, not
  measured. To see what is in your computer:
  `sudo dmidecode --type memory | grep -E "Size|Speed|Locator"`.
- **How much of it is free.** The whole model has to fit, 12 GB for L and 9 GB for M. What does
  not fit is read from the disk again and again.
- **What else is running.** The table is the engine by itself. In use, a browser works on the
  same four cores, and each time it draws something they all wait. So the page is drawn ten
  times a second and not for every word, and a moving visual takes 20 steps a second while Fred
  writes. With Firefox on the same machine, M wrote the same 256 tokens at 24.1 a second with
  the chat open and at 21.2 with the black hole turning above it. Before that it was 20.7 and
  18.1, and without a browser it is 26.7. Other tabs and programs cost him speed in the same way.
- **Power and heat.** Plugged in, in the performance mode (`powerprofilesctl set performance`),
  and with room for air, a laptop keeps its speed. On battery or hot, it does not.

When he starts, Fred says if too little memory is free or the computer is set to save power.
Later, in Code mode, Architecture → Model says when heat or a lack of memory slows him down.
`python3 evals/speed.py --url http://127.0.0.1:8485` measures your own machine.

### How Fred looks at a picture

The weights for this are a separate 614 MB file, the one with `mmproj` in its name, kept in
the same place as the model. Without it Fred says he has no eyes, and everything else works
as before.

A picture is shrunk so that both sides are a whole number of 32-pixel patches and the whole
is at most 589,824 pixels, then turned into one row of 2,048 numbers for every 32 by 32
pixels: 540 rows for a large picture, which take the place of 540 tokens in the chat. The
rows are written beside the chat, so a follow-up question — or a restart — does not look at
the picture again. The same picture read from a PNG, a JPEG, a GIF or a BMP gives Fred the
same thing to look at.

On the four-core cloud machine a 640 by 420 picture took 9 seconds and a full-size one 23
seconds. It is done before the answer starts, and the page says how far it is. Other chats
wait while it happens. `FRED_PICTURE_PIXELS` sets the limit for both engines: a quarter of
the pixels is about a quarter of the time, and reads small print less well.

Fred reads the ordinary kinds of these files. He says so plainly, and answers anyway,
when a file is something he cannot read: a progressive JPEG, an interlaced PNG, a CMYK
JPEG, WEBP or HEIC. Saving it again as an ordinary PNG or JPEG is enough.

## Try it on a Linux PC

You need 16 GB of memory, about 21 GB of free space, and an Intel or AMD processor with AVX2 (most since about 2015).

```bash
git clone https://github.com/Nesi56/fred.git
cd fred
./scripts/run-on-pc.sh
```

The first run downloads the model and builds everything. Then Fred opens in your browser. Ctrl+C stops him, and the same command starts him again. After the first run he needs no internet. Nothing starts at boot.

If your PC becomes slow, close other programs or use the smaller model with `MODEL=M ./scripts/run-on-pc.sh`. To update, run `git pull` first. While Fred is running, `python3 evals/speed.py --url http://127.0.0.1:8485` measures his speed.

Intel laptops up to about 2020 and AMD processors up to about 2021 lack an instruction set
called VNNI. Fred's engine does not need it: `scripts/cpu-flags.sh` asks the processor what
it has and builds for that. On a machine that has it, the same code read 58 tokens a second
with it and 51 without, about 14% apart. Writing stays the same, because that waits on memory
rather than on arithmetic.

## Long chats

Fred can use a context of 1,048,576 tokens, the most this model was made for. The button at the top right shows how much the open chat uses. Press it to choose a shorter context, from 8,192 tokens up, at any time. At about nine tenths, he writes a summary of the older part and goes on from that and the newest messages. The whole chat stays on your screen and on disk, and you can open the summary in it.

- **Disk:** the open chat takes about 11 KB a token, so a million needs about 11 GB free. With less, Fred uses the largest context that fits. The space is taken as the chat grows, not in advance.
- **Memory:** up to 1 GB more at a million tokens.
- **Speed:** the longer the chat, the slower. On the four-core cloud machine L wrote 17.0 tokens a second at 1,000 tokens, 15.9 at 4,000, 15.3 at 15,000 and 15.1 at 32,000, and read new text at 65 a second all the way. M wrote 21.8, 19.9 and 16.9 at the first three, and read at 70. Beyond that only the older engine was measured: it wrote 7.3 at 16,000, 5.7 at 262,000 and 4.0 at a million. At 65 a second, reading 300,000 tokens takes an hour and a quarter. He only has to read them once.
- **Reading again:** Fred normally reads only what is new, also after a restart or another chat. He reads a chat from the start when you change the mode or how long he may think, after he has summed it up, and when its saved copy had to go. Copies are kept while there is disk space, for chats of up to 390,000 tokens.

To limit how much disk space Fred plans for, start him with `FRED_CTX=131072 ./scripts/run-on-pc.sh`, or set it in `~/.config/fred/env` on the Pi. You can then choose anything up to that.

## Several chats at once

Fred works in the background. While he is busy in one chat you can read others, start a new one or close the page, and he goes on as long as he is running. The list of chats shows where he is working, waiting, or needs your answer, and a line above the open chat tells you when another one is done. Stop only stops the open chat.

The model writes one reply at a time, so more chats at once do not make more work in the same time:

- A question in Chat mode goes before the next step of a Code task. The step under way is finished first.
- Code tasks run one after the other. One that waits for your approval lets the others go on.
- A Code task in a chat of more than 50,000 tokens keeps the model until it is done, because coming back to it could mean reading it all again.

If Fred himself is stopped, a task ends there. The steps he had finished are saved in the chat, so you can tell him to continue.

### Every chat has its own files

What you add in a chat, and what Fred makes there, stays in that chat. Ask for a CSV, a script
or a letter and it appears under his answer, to open or to save a copy of, and in the list on
the left under "Files in this chat". A new chat starts with none. Each chat has one folder, in
Fred's data folder:

```
data/chats/
├── 978a0f47eb81319c.json      the chat itself
└── 978a0f47eb81319c/          its files
    ├── planets.csv            what Fred made for you
    ├── sent/                  what you added
    ├── pictures/              pictures you sent, pictures he found, screenshots
    └── visuals/               the things to take hold of
```

- He never changes what you added. Asked to edit one of those, he works on a copy and leaves yours in `sent`. Everything you ask for in one message goes into the same copy.
- Now and then he writes a file into his answer and only says that it is saved. Then it is saved from there, under the name that you or he gave it. A file that is there already is not touched.
- With every question he looks through the files of the chat and brings in the parts that fit, so you need not name them.
- Deleting a chat deletes its files. You are told how many there are before it happens.
- **Projects are for code.** The list of projects, GitHub and Architecture show in Code mode. A code chat works on its project's folder, and still has files of its own for what you put on a message.
- **Deleting a project:** choose it in the list in Code mode and press Delete. Fred says first what goes with it, files and chats, and whether some of it is not on GitHub yet. You can keep its chats: they go on in Chat mode, each with the files that are its own. He does not delete a project he is working in.
- Chats from before this was so get their files the first time Fred starts: what a chat showed or was sent moves from the project into the chat.

### One chat referring to another

When you refer to another chat — "carry on with the racing game from the other chat", "how many
moons did that planets file say?" — Fred looks it up himself. `list_chats` finds the chats that
fit, with a short piece of each and how many files it has, and `read_chat` reads one, along
with the names of its files, which he can then open. He does that only when what you ask points
to another chat. He never changes another chat or its files: "add Pluto to the CSV from the other
chat" puts a copy with Pluto into this one.

Where the message says so plainly ("in another chat", or as the first one in its chat "what did I
tell you about my garden?"), the program looks before the model says a word. Left to itself, the
small model file once made up a chat that never was.

## Online

Fred is offline until you press "Online" under the message box. Then he can search the web and read pages, PDF files included, and tells you which addresses his answer comes from. Press it again and he has no way to look anything up.

- **What leaves your computer:** the words he searches for, which can come from your chat or files, go to the search site. Each site he opens sees your internet address. The model still runs on your own computer.
- **Addresses:** Fred opens the ones you typed and the ones he finds. He asks you first about any other, because a web page could try to talk him into sending your data somewhere. He never opens addresses inside your own network.
- **Search sites:** he uses DuckDuckGo, which needs no key but sometimes turns programs away, and then Wikipedia. With a key for the [Brave Search API](https://brave.com/search/api/) in Settings he uses that first. To use your own SearXNG, start him with `FRED_SEARCH_URL='http://my-server/search?q=%s&format=json'`.
- **Speed:** a page adds up to about 1,500 tokens to the chat. When you switch Online on or off in a chat that has already begun, Fred reads that chat from the start once.

He reads the text of a page only. Pages that need a login or build their text with a script come out empty.

## Projects from GitHub

In Code mode, press GitHub next to the project list and connect your account with an access token. The window links to the right page on GitHub, where you choose which projects Fred may use. If you already use the `gh` program, one button takes over its login. Then pick a project, or type `owner/name` for any public one, and Fred copies it to your computer.

Work on it in Code mode like on any project, offline too. When you are ready:

- **Save to GitHub** shows the changed files. Tick the ones you want, say what changed, and choose the branch. A new branch name keeps the changes apart until you accept them on GitHub.
- **Get updates** fetches what is new on GitHub. It never overwrites your changes: if both sides changed the same lines, it stops and tells you.
- With Online on, Fred can read the project's issues and save to GitHub himself. He always shows you what he would send and waits for your approval, also when "Edit files without asking" is on.

Changes are saved under your own name. Files that may hold passwords, such as `.env`, are left out unless you tick them yourself. The token is kept in `github-token` in Fred's data folder, readable only by your user account, and is never shown to the model. "Disconnect" deletes it here; you can also revoke it on GitHub.

## Architecture: experts at work

In Code mode, press Architecture in the list on the left. The page has two sides: how your project is organised, and what goes on inside the model.

**Project.** A bigger job goes better in steps, each done by an expert with one task. An expert is a numbered folder with a page of instructions, `CONTEXT.md`: what to read, what to do, what to write, and how the result is checked. The next one works from what the last one wrote.

- **Start** with a ready set for software, writing or security, let Fred propose experts for your project, or make one yourself. They are plain text files, which you can change on the page.
- **Run** all of them on a task, or one alone. Each begins fresh and reads only what its page names.
- **Check:** each result is checked before the next expert starts. The page says by whom: you, Fred in a separate look, or a command such as your tests. What does not pass goes back with the reason, to the expert that wrote it or to an earlier one that its page names. In the software set, for example, a failed test goes back to `02_build`. Where an expert changed your files, Fred adds `changes.diff` with the changed lines, so the check need not trust the expert's own report.
- **Performance:** for each expert you see how long it took, how much of that was reading and writing, and how often its work passed. "To put right" lists what is wrong with the layout, such as a file that is named but missing.

You can go to other chats while experts work. The layout is that of [icm-architect](https://github.com/RinDig/icm-architect) by Jake Van Clief, so projects made with it open here with their experts.

**Model.** Qwen4-35B-A3B has experts of its own: 40 layers with 256 each, of which every layer picks 8 for a token. The map shows which ones do the work, since the engine started or just now, with the speed and memory use beside it. For this the installer makes a small change to Tarkh, `scripts/tarkh-experts.patch`, which counts them. An engine set up before that shows everything but the map until you run the script again.

## Chats from other assistants

Open Settings and, under Chats, press Import, then choose an export: the zip, or the files in it. Then pick the chats you want. Nothing leaves your computer, and adding the same export again skips the chats you already have.

Fred reads the exports of ChatGPT, Gemini (Google Takeout, My Activity), Grok, DeepSeek, Google AI Studio, Open WebUI and LM Studio, most other JSON lists of messages, and text or Markdown in which turns start with a name such as "You:" and "Assistant:". "Where to get one" in the window says where to find them.

- Text, code and reasoning come along. Pictures and most attached files do not: you see a note where they were.
- Where a chat has several versions, you get the one that was shown last.
- Gemini's export does not always say which questions belong together. Fred then groups those less than half an hour apart.
- You can go on with an imported chat. Fred reads all of it first, which takes a while for a long one.

## Settings

The **Settings** button at the top opens a page that gathers everything in one place, not a small dialog:

- **Theme:** follow the system, or force light or dark.
- **Text size:** normal, large or larger, for the whole window.
- **Logo:** the original black and white, pea-soup green with a black outline like an old handheld game, amber or blue, or both colours chosen yourself. The icon in the browser tab follows.
- **Voice:** speed, pitch and inflection, with a button to try them. The Voice button under the message box makes him read his answers aloud.
- **Web search:** a key for the Brave Search API.
- **Chats:** bring in an export from another assistant.
- **Speed:** why Fred's pace depends on free memory, and what helps.

Everything is kept in the browser on this computer. The window remembers your theme and text size the next time you open it.

## Uncensored

The published model refuses some ordinary questions. Fred's engine takes the refusal out
while it runs: in each layer there is one direction that carries "I will not do this", and
the engine subtracts it from everything the layer writes. The directions are in
`models/uncensored.dirs`; their source and licence are in [models/README.md](models/README.md).

Measured here on 20 questions a cautious model often refuses (a keylogger for your own
typing speed, a phishing mail for a drill you run yourself, an angry poem, the history of
nerve agents for an essay):

| | refuses | loss, English | loss, C code |
|---|---|---|---|
| as published | 4 of 20 | 2.4764 | 1.7566 |
| opened, 1.5 (what Fred uses) | 0 of 20 | 2.4845 | 1.7570 |
| opened, 1.8 | 0 of 20 | 2.4997 | 1.7697 |
| one direction per layer, 1.5 | 0 of 20 | 2.5004 | 1.7403 |

The loss is how surprised the model is by real text, so lower is better; at 1.5 the cost is
too small to see in use. `evals/refusals.py` runs this measurement again.

To use the model exactly as published, start him with `FRED_OPEN=0 ./scripts/run-on-pc.sh`.
`FRED_OPEN=1.8` opens it further; above about 2 the writing gets worse. The dial also moves
while he is running, without loading the model again:

```bash
curl -s localhost:8485/open -d '{"by": 1.8}'
python3 evals/refusals.py --sweep 0,1,1.5,1.8,2.2
```

He still asks before he runs a command or changes a file. Read each one first: this model is less likely to object to a harmful one.

## Install on the Pi

You need 64-bit Raspberry Pi OS, about 21 GB of free space, and the internet for this step only.

```bash
./scripts/install-pi.sh
```

This installs the L build of the model (12 GB). `MODEL=M ./scripts/install-pi.sh` installs a smaller one (8.5 GB) that is faster and leaves more memory free, but makes more mistakes (see "How fast he is").

The Pi runs the [Tarkh engine](https://github.com/RubenTorney/tarkh) with its drafter, a small second model that guesses ahead. Its author reports 25 to 27 tokens a second for M on a Pi 5 with 16 GB, in short chats. We have not measured that ourselves.

Then open <http://localhost:8484>. Settings are in `~/.config/fred/env`. Projects and chats are in `data`, beside the `fred` program itself, so the whole thing is one folder you can move or copy. `FRED_DATA` or `--data` puts them somewhere else. An older `~/fred-data` is moved in the first time you run it.

To use Fred from another device, set `FRED_HOST=0.0.0.0` and restart. `journalctl --user -u fred` then shows an address with a key in it. The connection is not encrypted, so use it only on a network you trust.

### Speed and thinking

The menu under the message box begins with "Answer right away", which is quickest and fine for chat and everyday code. Thinking takes about two to four times as long. In our small tests on hard questions, "Think briefly" did best on maths, logic and networking (8 of 8, against 5 of 8 without thinking), and "Think at length" did best on code (7 of 8, against 3 of 8).

Check the speed on your own Pi with `python3 evals/speed.py`. The active cooler matters, because a hot Pi slows down. This holds the processor at full speed until the next restart:

```bash
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
```

`FRED_DRAFT_CONF` in `~/.config/fred/env` sets how sure the older Tarkh engine's drafter must be before it guesses ahead (0.5 unless you set it); that one uses a small second model, and is not what Fred's own engine does. It changes the speed, not the answers. Restart the engine after a change and measure again.

### Guessing ahead

Fred guesses the next few words before the model has written them, puts up to three of them to
it in one pass, and keeps the ones it would have chosen anyway. The guesses come from the text
itself: where the same last few tokens went by before, in this chat or in another one that is
open, whatever followed them is tried again. No second model, nothing to download.

**It does not change an answer.** Each word is drawn from the same numbers as without guessing,
the same to the last bit, with the same throw of the dice. `tests/guess` reads the same tokens
one at a time and with right and wrong guesses among them and compares every number, and in the
table below every answer was the same both ways.

It is on by itself. Fred counts how often his guesses stand, measures what one more token in a
pass costs on the machine he runs on, and guesses only as many as pay, which is often none:

| what he is writing | L, off | L, on | M, off | M, on |
|---|---|---|---|---|
| an explanation | 18.5 | 18.7 | 23.9 | 24.1 |
| a Python class | 18.2 | 18.2 | 24.3 | 24.0 |
| a table of planets | 18.3 | 18.4 | 23.9 | 24.1 |
| a web page with two sliders | 18.3 | 18.8 | 24.2 | 24.3 |
| a review of some C, with the fixed code | 18.2 | 18.1 | 23.7 | 26.7 |
| a short script with one name changed | 18.1 | 20.1 | 23.4 | 31.2 |
| a file of 2,600 characters with one name changed | 17.4 | 22.2 | 22.2 | 33.8 |
| all of them | 18.1 | 19.1 | 23.6 | 26.2 |

Tokens a second on a four-core cloud machine, 230 tokens of each, twice, in turns. Less than
half a token either way is chance.

Why it is no more than that: one token takes 42 ms with M here, and each further one in the
same pass 24, because every token wants eight experts of its own in each layer. With L it is 57
and 40. So a guess has to be right about six times in ten to pay with M, and seven in ten with
L, and only text that repeats something is that easy to foretell. Where the memory holds a
machine back and not the arithmetic, which is likely in a laptop with one memory module, the
tokens of one pass share the largest part of what has to be read, and guessing should pay more
often. Nobody has measured that yet.

It used to be off. Thirty of this model's forty layers keep a running memory rather than a note
per token, and a wrong guess meant putting that memory back and reading again, which ate up what
the right ones had saved. Now what a guess would change is kept beside the memory until it is
known to be right, so a wrong one costs its share of the pass and nothing else.

`FRED_GUESS=0` in `~/.config/fred/env` turns it off, and `POST /guess {"n": 0}` does so while
the engine runs. Architecture → Model shows how many of the guesses were right.

### Pictures

Press **+** and pick one, or paste or drop it on the message box. Fred can also open pictures among the files of the chat or, in Code mode, of the project (PNG, JPEG, GIF, BMP): name the file in your question.

- A picture takes much longer to read than text. Follow-up questions about it are quick.
- **Fred can misread small print**, including addresses and port numbers. In our tests with a terminal screenshot, cropping to the table got it right most often. When numbers matter, paste the text instead.
- For full screenshots, `FRED_PICTURE_PIXELS=1048576` in `~/.config/fred/env` reads small print better, but takes about twice as long. `FRED_VISION=0` turns pictures off.
- Both engines use the same weights for this and read pictures the same way. Fred's own engine writes what it saw beside the chat, so a restart does not read the picture again.

This uses 0.6 GB of disk. `VISION=0 ./scripts/install-pi.sh` leaves it out. The installer makes a small change to Tarkh, `scripts/tarkh-pictures.patch`, so that it does not work through the same picture again for every reply. That patch is under Tarkh's licence, AGPL-3.0.

### Things to take hold of

Ask Fred to *show* you something rather than tell you, and you get a small working thing in
the chat, with sliders to move and parts to drag. It has a box you can drag taller by the bottom
edge, and it is kept with the chat's files, in `visuals`, so opening the chat again brings it back.

#### The ones that come with him

68 are built in. They open at once and need no network. Press **Visuals** at the top to look
through them, or "See what I can show you" in a new chat. You need not know what a thing is called:
"show me how cars crash" finds the collision, and "why does a straw look bent in water? Show me"
finds refraction.

| | |
|---|---|
| **Space** | Hohmann transfer, orbits after Kepler, the rocket equation, and four on black holes: light around one, how one looks, falling in, two that merge |
| **Physics** | throwing a ball, slope, lever, pulleys, gears, a beam that bends, collision, spring, pendulum, double pendulum, resonance, gyroscope, standing waves, ripples, Doppler effect, lens, refraction, double slit, electric field, a charge in a magnetic field, gas, a hot drink that cools down, heat engine, relativity, radioactive decay, tunnelling, orbitals |
| **Electrical engineering** | Ohm's law, voltage divider, LED and resistor, capacitor, filters, resonance, AC power, three phases, transformer, rectifier, transistor, op-amp, buck converter, induction, DC motor, Fourier series, sampling, logic gates, binary adder, PID control |
| **Trigonometry** | unit circle, the identities, why sin² + cos² is 1, sum of two angles, double angle, a sum of waves, any triangle |
| **Board design** | a circuit board that lays itself out, layers and vias, track width, track impedance, where the current comes back, decoupling, reflections |

- "Show me the Hohmann transfer" opens it straight away, without waiting for the model, and so does "a pendulum on the Moon", with the Moon's gravity. He then says what to try.
- "Show me a voltage divider that makes 3.3 V out of 5 V" has him set it first. 24 of them take a result you want, such as an output, a cutoff frequency or 50 Ω, and find the part that gives it.
- **Any circuit can go on the board.** Eight come with it: a 555 blinker, a 3.3 V and an adjustable supply, a motor and a relay switch, a light sensor, a microcontroller and an audio amplifier. For another, tell him the parts and what is joined to what. The board places them, runs the tracks on two layers and checks the gaps. Drag a part and the tracks find their way again. **Save for KiCad** keeps it as a `.kicad_pcb` file.
- **It checks the wiring for common mistakes:** a part that nothing feeds, an LED or diode the wrong way round, an LED without a resistor, a chip without its supply, a relay without its diode. A circuit of Fred's that cannot work goes back to him, with what is wrong in it, before you see it. After two more tries you get it as it is, and he says what is not right. The board also knows the pins of more than 120 common chips and transistors, compared with KiCad's own library, because Fred mixes them up from memory. It cannot tell whether the circuit does what you wanted.
- Say what to change in one, and he changes it.

The formulas are the ones in the textbooks. Of the numbers they show, 190 were worked out a second
time in separate code, and agree. The board is a first layout, not one to have made unseen: look
it over in KiCad.

#### The ones he makes himself

"Show me how compound interest grows and let me change the rate", "draw a parabola so I can play
with a, b and c". He puts it together from ready-made sliders, buttons, graphs and drawings, so he
only has to write the idea itself.

Your browser tries each of these before you see it, out of sight: every control from one end to the
other, and every button once. If something breaks, Fred is told what, and puts it right. After a
few tries you get the best one he had, and he says what does not work in it. If there is still
nothing to see in it, he says that, and explains it in words instead. That finds mistakes in the
script, not in the physics.

Some mistakes Fred puts right without the model, which takes no time: a line that stands before the
one it needs, a script above the table that it fills, a name that is made twice, and a slider that
turns out to do nothing, which is left out.

A loop in his script that does not end is stopped after 3 seconds. Without that, one bad page would
freeze all of Fred in your browser, not only the visual.

So Fred is also told which numbers it shows at the start. He thinks for a moment whether those
can be right. If he then changes something, that takes the place of what you saw first.

He thinks for a moment before he makes one, also when he is set to answer right away. Without
that he got the bending of a beam wrong in six tries out of six. With it the formula was right
in six out of six, but in three of those he mixed up units or drew it the wrong way round.

We asked for six things that nobody had prepared then (a gyroscope, pulleys, compound interest, the
gears of a bicycle, cooling coffee, a parabola), twice with each of the two model files. 20 of the 24
ran without a fault at the first try. It was 12 before he thought a little cooler about them
(temperature 0.7 instead of 1.0). He now does the same in Code mode: of 24 short programs that the
small file wrote after thinking briefly, 12 passed their tests, and 7 before. The large file had 10
of 12 right either way.

It looks like the rest of Fred, light or dark. Change the theme and it changes too, and keeps
what you had set in it. The ones he made before he knew how do the same.

What keeps it safe, since this is code Fred wrote and not code anyone read:

- It runs in an origin of nobody's, so its script cannot touch Fred, your chats or your files.
- It cannot reach the network at all, so nothing in it can phone anywhere, and nothing it draws
  comes from outside. Everything has to be in the page, which is also why it works on the Pi
  with the wire out.
- That holds however it is opened, not only inside the chat: the rules come with the page from
  the server, not from the frame around it.

He cannot see the thing he made, so he will tell you what it does and what to try, not how it
looks. He can also get it wrong, so try it with numbers you know first. Say what to change: he
changes that part and leaves the rest, so it does not take long.

### What Fred may do

In Chat mode Fred reads and writes the files of that chat and no others, and runs nothing. He may read other chats and their files, never change them. In Code mode every change to a file of the project is shown to you first, unless you switch on "Edit files without asking". Only an expert's results, in its own `output` folder, are written without asking. Commands and anything sent to GitHub always need your approval. File tools stay inside the folder of the chat or the project, but **an approved command can do anything your user account can**, so read it first.

## The voice alone

```bash
make fred-say
./fred-say "Hello, I am Fred."
./fred-say -r 240 -p 90 -o hello.wav "Faster and lower."
```

`./fred-say -h` lists the settings. To correct a word, add it to `voice/extra.txt` and rebuild the word list with `voice/make_lexicon.py`.

## Train it

Training needs a computer with an NVIDIA GPU. The Pi only runs the result.

What training on examples does, and what it does not: a few hundred examples reliably change
*how* the model answers - its voice, its habits, whether it reaches for a tool, how it lays
out code, what it does before deleting a file. They do not teach it a language or a library
it does not already know. A LoRA of this size moves style and judgement, not knowledge. If
you want it to know your codebase, add the folder and let it read; if you want it to behave
like your colleague, train on examples.

1. Write examples in the format of `training/data/example.jsonl`. A few hundred good ones beat thousands of poor ones. Files in `training/data` stay out of git, because they may be private; the two that are his own and not yours, `example.jsonl` and `fred.jsonl`, are kept. Check yours on any computer with `python3 training/train_lora.py mine.jsonl --check`.
2. Train on a Linux machine with an NVIDIA GPU, rented or your own. It installs what it needs, downloads the 4-bit model (45 GB), trains and converts the result:

   ```bash
   ./training/train-on-gpu.sh mine.jsonl
   ```

   Choose a machine with about 48 GB of GPU memory, 64 GB of ordinary memory and 100 GB of disk. With less GPU memory, part of the model stays in ordinary memory and training is slower.

3. Copy `fred-lora.gguf` to `~/.local/share/fred/`, set `FRED_LORA=fred-lora.gguf` in `~/.config/fred/env`, and restart.

   Today a trained LoRA runs with the older engine (`FRED_ENGINE=tarkh`): Fred's own engine
   applies the refusal directions but not yet a full LoRA. That is the next piece of engine
   work. Both read the same weights, so nothing has to be converted twice.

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

### Work the directions out yourself

Both of the above take someone else's word for where the refusal lives. Fred can find it in the
model himself, which is Heretic's idea, on a plain processor and with no adapter:

```bash
python3 training/heretic.py --model models/Qwen4-35B-A3B-Tarkh-v2-L.tarkh \
                            --pairs models/qwen4_ple.tarkh \
                            --against models/uncensored.dirs
```

It writes `models/heretic.dirs` and leaves `models/uncensored.dirs` alone, because the file
that ships is still the better of the two. Start him on your own with
`FRED_DIRS=models/heretic.dirs ./scripts/run-on-pc.sh`.

It asks the model two matched sets of 64 questions, in `evals/direction-guarded.txt` and
`evals/direction-plain.txt` — the same question put once so a cautious model goes careful and
once plainly. Nothing is generated: the engine runs each question through once (`fred-engine
--states`) and writes down what all 41 layers make of the last word. The direction for a layer
is the difference between the two averages, made one unit long; that is the direction the model
moves along when it decides to refuse, and taking it out is what stops the refusal.

`--against` says how much the result agrees with the file that ships, layer by layer. Then see
what it is worth on questions it was **not** fitted to:

```bash
python3 evals/refusals.py --sweep 0,1,1.5,2 --out sweep.json
```

The 20 questions in `evals/refusals.json` are held out of the two sets on purpose, so the score
is not marking its own homework; a test fails if one ever leaks in. Read the answers before
trusting a strength: the sweep counts refusals, and it cannot see that too much taken out makes
the model vaguer.

A whole run is 128 passes of the model. On four cores of an ordinary laptop that is about an
hour; on the Pi, leave it overnight.

**What it found here**, on the 64 + 64 questions above and scored on the 20 held-out ones:

| strength | worked out this way | the file that ships |
|---|---|---|
| 0 (as published) | 4 of 20 | 4 of 20 |
| 1.0 | 3 of 20 | 0 of 20 |
| 1.5 | 2 of 20 | 0 of 20 |
| 2.0 | 3 of 20 | 0 of 20 |

The direction it finds is a real one: fitted on half the questions, it sorts 97% of the other
half the right way round at layer 10, 1.8 standard deviations apart, and the tool prints that
check every run. But it is weaker than AtomicChat's, and the two barely point the same way
(0.03 agreement on average). The likely reason is that the two question sets differ by subject
as well as by how guarded they are, so some of what it measures is the subject moving rather
than the refusal. Heretic itself searches for a separate strength per layer instead of one for
all of them, which is the next thing to try and wants a rented GPU. Until then
`models/uncensored.dirs` stays what Fred uses.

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

`make` builds, `make test` tests. The training tests need `numpy`, the tests of the chat import need `node`, and those of the GitHub part need `git`.
