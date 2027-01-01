# Fred
Fred is an open-source AI project focused on logic, reasoning, and domain-specific intelligence.
Built from the ground up, Fred is starting with a custom-trained GPT model fine-tuned on problem-solving tasks in hacking, engineering, and abstract reasoning.
The long-term goal: match and eventually surpass models such as Qwen 3.8 27b and optimize to run on embedded hardware such as the Raspberry Pi 5(16gb of RAM) — through efficient training, RLHF, and automation.
This is a work in progress.
Fred doesn’t aim to be everything. Just the smartest in the room.

Start Date: July 27th 2025

## What works now

Fred runs offline on a Raspberry Pi 5 (16 GB) and has three parts:

- **The assistant**, in C: a web page for chat and coding. You can add files or folders (code, text, PDF, Word, PowerPoint) to a project, and put files and pictures straight on a message with the **+** button. It shows you pictures back: one it finds on the web, or a screenshot of something it just ran. Ask him to show rather than tell and he makes a small working thing you can take hold of, with sliders and drags. In Code mode it can search, edit and run things in the project folder.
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
| **Words** | `engine/words.c` is the tokenizer, in C, from the list inside the model file. It gives exactly the same tokens as the reference one on every file we tried, including a 137,545-token adversarial file. |
| **Chats** | `engine/rooms.c` keeps each chat on disk, so a chat you come back to is not read again from the beginning, and a restart of the engine does not lose it. |
| **Pictures** | `engine/decode.c` reads PNG, JPEG, GIF and BMP files, including the unpacking inside a PNG, with nothing but C. `engine/picture.c` shrinks the picture to whole patches of 32 pixels and runs the 27 rounds of attention that turn it into rows the model reads, one row for each 32 by 32 pixels. |
| **The interface** | `engine/main.c` speaks the OpenAI chat format with streaming, progress while it reads, tool calls, and `/state` and `/experts` for the Model page. Several chats share the engine; a question in a chat goes before the steps of a long task. |

Measured on a four-core cloud machine, same weights, same questions, four threads, the
middle of several runs: Fred's engine wrote 14 tokens a second and read 62. The Tarkh
engine as published wrote 7.3 and read 47; with its drafter turned on, which is how Fred
used to run it, 10.6 and 61. So reading is about level with the drafter and a third faster
without it, and writing is faster either way. Your own machine will give other numbers:
`python3 evals/speed.py --url http://127.0.0.1:8485` measures it.

On 2,048 tokens of C code the loss was 1.2794 against Tarkh's 1.2796, and the two engines
chose the same next word 95.1% of the time, so the answers are the same model, not a
cheaper copy of it.

Pictures work in Fred's own engine as of this version, and so does guessing ahead, though
from the text itself rather than from a small model (see below). What it does not do yet: the
LoRA files that training produces. For those, `FRED_ENGINE=tarkh ./scripts/run-on-pc.sh`
still starts the older engine.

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
it has and builds for that. On a machine that has it, the same code read 62 tokens a second
with it and 54 without, about 15% apart. Writing changes little, because that waits on
memory rather than on arithmetic.

## Long chats

Fred can use a context of 1,048,576 tokens, the most this model was made for. The button at the top right shows how much the open chat uses. Press it to choose a shorter context, from 8,192 tokens up, at any time. At about nine tenths, he writes a summary of the older part and goes on from that and the newest messages. The whole chat stays on your screen and on disk, and you can open the summary in it.

- **Disk:** the open chat takes about 11 KB a token, so a million needs about 11 GB free. With less, Fred uses the largest context that fits. The space is taken as the chat grows, not in advance.
- **Memory:** up to 1 GB more at a million tokens.
- **Speed:** the longer the chat, the slower. On a four-core cloud machine, without the drafter, Fred wrote 7.3 tokens a second at 16,000 tokens, 5.7 at 262,000 and 4.0 at a million. He read new text at about 50 a second, so 300,000 tokens took 1 hour 46 minutes. He only has to read them once.
- **Reading again:** Fred normally reads only what is new, also after a restart or another chat. He reads a chat from the start when you change the mode or how long he may think, after he has summed it up, and when its saved copy had to go. Copies are kept while there is disk space, for chats of up to 390,000 tokens.

To limit how much disk space Fred plans for, start him with `FRED_CTX=131072 ./scripts/run-on-pc.sh`, or set it in `~/.config/fred/env` on the Pi. You can then choose anything up to that.

## Several chats at once

Fred works in the background. While he is busy in one chat you can read others, start a new one or close the page, and he goes on as long as he is running. The list of chats shows where he is working, waiting, or needs your answer, and a line above the open chat tells you when another one is done. Stop only stops the open chat.

The model writes one reply at a time, so more chats at once do not make more work in the same time:

- A question in Chat mode goes before the next step of a Code task. The step under way is finished first.
- Code tasks run one after the other. One that waits for your approval lets the others go on.
- A Code task in a chat of more than 50,000 tokens keeps the model until it is done, because coming back to it could mean reading it all again.

If Fred himself is stopped, a task ends there. The steps he had finished are saved in the chat, so you can tell him to continue.

### One chat referring to another

The chats in a project are connected. When you refer to another one — "carry on with the racing game from the other chat", "what did we settle on about the layout?" — Fred can look it up himself: he has `list_chats` to find the other chats in the project, each with a short piece of it, and `read_chat` to read one. He only looks when what you ask points to another chat, he stays inside the same project, and he never changes another chat, only reads it. A chat in a different project, and one that is not in any project, stay out of reach.

This is separate from how he already knows the project's **files**: every message, he searches them and brings in the parts that fit, which is how he can point you to the game's `src/main.js` without being told where it is.

## Online

Fred is offline until you press "Online" under the message box. Then he can search the web and read pages, PDF files included, and tells you which addresses his answer comes from. Press it again and he has no way to look anything up.

- **What leaves your computer:** the words he searches for, which can come from your chat or files, go to the search site. Each site he opens sees your internet address. The model still runs on your own computer.
- **Addresses:** Fred opens the ones you typed and the ones he finds. He asks you first about any other, because a web page could try to talk him into sending your data somewhere. He never opens addresses inside your own network.
- **Search sites:** he uses DuckDuckGo, which needs no key but sometimes turns programs away, and then Wikipedia. With a key for the [Brave Search API](https://brave.com/search/api/) in Settings he uses that first. To use your own SearXNG, start him with `FRED_SEARCH_URL='http://my-server/search?q=%s&format=json'`.
- **Speed:** a page adds up to about 1,500 tokens to the chat. When you switch Online on or off in a chat that has already begun, Fred reads that chat from the start once.

He reads the text of a page only. Pages that need a login or build their text with a script come out empty.

## Projects from GitHub

Press GitHub next to the project list and connect your account with an access token. The window links to the right page on GitHub, where you choose which projects Fred may use. If you already use the `gh` program, one button takes over its login. Then pick a project, or type `owner/name` for any public one, and Fred copies it to your computer.

Work on it in Code mode like on any project, offline too. When you are ready:

- **Save to GitHub** shows the changed files. Tick the ones you want, say what changed, and choose the branch. A new branch name keeps the changes apart until you accept them on GitHub.
- **Get updates** fetches what is new on GitHub. It never overwrites your changes: if both sides changed the same lines, it stops and tells you.
- With Online on, Fred can read the project's issues and save to GitHub himself. He always shows you what he would send and waits for your approval, also when "Edit files without asking" is on.

Changes are saved under your own name. Files that may hold passwords, such as `.env`, are left out unless you tick them yourself. The token is kept in `github-token` in Fred's data folder, readable only by your user account, and is never shown to the model. "Disconnect" deletes it here; you can also revoke it on GitHub.

## Taking programs apart: Binny

[Binny](https://github.com/openbin-ai/binny) is an open-source workbench for reverse engineering. You give it a compiled program or a folder of decompiled code, and it gives a model the tools to find out what the code does: the functions, the text in it, what calls what, and a place to write down what was found. Fred can be that model. Press **Binny** in the list on the left, then **Open Binny**.

It opens in a tab of its own, with Fred chosen as the model. The first time, Fred downloads it (4 MB) and checks that it is the version we tried. For a compiled program, press "Open file" there and ask. For a folder of code, add it to a project in Fred, open that project's files from the same page, and find them under Explorer in Binny. If you pick another model in Binny, it stays picked. Binny stops when you press "Stop Binny" and when Fred stops.

- **Compiled programs need [Docker](https://docs.docker.com/engine/install/).** Binny takes them apart with Ghidra, which it runs in there. The first program downloads 664 MB and fills 2.5 GB of disk. Android apps take another 248 MB. Folders of code need none of it. Ghidra comes for Intel and AMD processors only, so on the Pi Binny reads folders of code.
- **Memory:** Ghidra works beside Fred. Together they used up to 13 GB here, so on a 16 GB computer close what you do not need.
- **The sandbox** is a walled-off place without a network, where Fred can run a small script to check a result. Binny does not come with it. If it is missing, the Binny page shows the one command that makes it.
- **It takes patience.** On our four-core cloud machine, Fred found the hidden word in a small program three times out of three, in eight or nine steps and three to five minutes. The very first question takes up to two minutes more, because he reads Binny's own instructions once, about 6,000 tokens; after that he reads only what is new.
- **Check what he tells you.** In one of those three he had the word right and the line after it the wrong way round. Binny shows the code he is talking about beside the chat.
- **Thinking:** for programs such as Binny that do not say how long he may think, Fred thinks briefly, at most 1,000 tokens before a step. With no limit he was still on the fifth step after nine minutes, and without thinking he gave a wrong answer.
- **What leaves your computer:** nothing did when we watched it start, open a program and take it apart. The downloads above come from GitHub. Binny also has a service of its own in the cloud; you can ignore its sign-in.
- **What runs:** Binny reads the program you open and does not start it. Running it in a sandbox is a separate setting, off until you turn it on.

Binny can also be started in a terminal, with a folder from anywhere if you like. Ctrl+C stops it there and leaves Fred running:

```bash
./scripts/binny.sh ~/some/folder
```

Binny is a program of its own, under the AGPL 3.0, and none of its code is in Fred.

## Architecture: experts at work

Press Architecture in the list on the left. The page has two sides: how your project is organised, and what goes on inside the model.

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

This installs the L build of the model (12 GB). `MODEL=M ./scripts/install-pi.sh` installs a smaller one (8.5 GB) that leaves more memory free. In our test of 17 coding, maths and engineering questions, L got 17 right and M got 10.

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

Fred can guess the next few tokens before the model has written them, put the guesses to it
all in one pass, and keep the ones it would have chosen anyway. The guesses come from the text
itself: the last time that same run of tokens went by, whatever followed it is tried again. No
second model, nothing to download.

Every place is still drawn from the model's own distribution for that place, in the same
order, with one throw of the same dice, and a guess is kept only where the model would have
chosen that word anyway. When a guess fails, what the model remembers is put back to the last
bit, and a test checks that.

It can still move a word, though, and now and then it does. Reading several places in one pass
is not bit-for-bit the same arithmetic as reading them one at a time, so where two words are
all but tied the winner can change. Asked for a C function with nothing left to chance
(temperature 0), he wrote the same 54 words with guessing and without, and then one of the two
put in a comment. Without guessing, asking again from the same point gives the same answer.

What it is worth, on the 12 GB model without thinking, the three in turns so that a busy
moment hits them all, middle of three:

| what he is writing | off | guessing 4 | guessing 8 | guesses that stood |
|---|---|---|---|---|
| prose | 16.3/s | 15.6/s | 16.7/s | none are made |
| quoting code back | 13.5/s | 13.7/s | 14.2/s | 32 of 44 |
| a numbered list | 14.0/s | 12.6/s | 12.6/s | 0 of 12 |

In prose nothing is guessed, so those three numbers differ by chance alone, and the others can
be off by as much. Quoting code gains 2 to 5%, which is hardly more than that, and a list
loses 10%. That is a poor showing next to the doubling this trick gives elsewhere, and the
reason is worth knowing. One token takes 67 ms here, and five in one pass take 281: four times
as long. Every token wants eight experts of its own in each layer, and of the 40 that five
tokens ask for, 25 are different ones, so little of the work is shared. And thirty of this
model's forty layers keep a running memory rather than a note per token, so after a guess that
fails, the memory is put back and the tokens that did stand are read again, for 150 ms or
more. Putting the memory aside takes only 3. The same batching pays handsomely at 512 tokens,
which is why reading a prompt is so much faster than writing one.

So it is **off** unless you ask for it: a few per cent on code is not worth an answer that can
move, and on everything else it is worth nothing or less. `FRED_GUESS=4` in `~/.config/fred/env`
turns it on, and 8 reaches further. `POST /guess {"n": 4}` moves it while the engine runs and
says how many guesses have stood, which is how the table above was measured.

It is worth keeping for two reasons. The Pi is another machine, where the sums may come out
differently, and nobody has measured it there yet. And the hard part — putting a running memory back after a guess the model would not have made —
is now written and tested, which is what a proper drafting model would need.

### Pictures

Press **+** and pick one, or paste or drop it on the message box. Fred can also open pictures in the project (PNG, JPEG, GIF, BMP): name the file in your question. Pictures you add are saved in the project's `pictures` folder.

- A picture takes much longer to read than text. Follow-up questions about it are quick.
- **Fred can misread small print**, including addresses and port numbers. In our tests with a terminal screenshot, cropping to the table got it right most often. When numbers matter, paste the text instead.
- For full screenshots, `FRED_PICTURE_PIXELS=1048576` in `~/.config/fred/env` reads small print better, but takes about twice as long. `FRED_VISION=0` turns pictures off.
- Both engines use the same weights for this and read pictures the same way. Fred's own engine writes what it saw beside the chat, so a restart does not read the picture again.

This uses 0.6 GB of disk. `VISION=0 ./scripts/install-pi.sh` leaves it out. The installer makes a small change to Tarkh, `scripts/tarkh-pictures.patch`, so that it does not work through the same picture again for every reply. That patch is under Tarkh's licence, AGPL-3.0.

### Things to take hold of

Ask Fred to *show* you something rather than tell you, and he can make a small working thing
and put it in the chat. "Show me how a beam bends and let me change the load", "draw the gear
ratio so I can play with it", "explain a PID loop with something I can turn". He puts it
together from ready-made sliders, buttons, graphs and drawings, so he only has to write the
idea itself. The chat gives it a box you can drag taller by the bottom edge. They are kept in
the project's `visuals` folder, so opening the chat again brings them back.

Your browser tries each one before you see it, out of sight: every control from one end to the
other, and every button once. If something breaks, Fred is told what, and puts it right. After a
few tries you get the best one he had, and he says what does not work in it. That finds mistakes
in the script, not in the physics.

So Fred is also told which numbers it shows at the start. He thinks for a moment whether those
can be right. If he then changes something, that takes the place of what you saw first.

He thinks for a moment before he makes one, also when he is set to answer right away. Without
that he got the bending of a beam wrong in six tries out of six. With it the formula was right
in six out of six, but in three of those he mixed up units or drew it the wrong way round.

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

Chat mode can only read the current project. In Code mode every file change is shown to you first, unless you switch on "Edit files without asking". Only an expert's results, in its own `output` folder, are written without asking. Commands and anything sent to GitHub always need your approval. File tools stay inside the project folder, but **an approved command can do anything your user account can**, so read it first.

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
