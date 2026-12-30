# make            build fred and fred-say
# make test       run the tests
# make install    copy both to ~/.local/bin
CC     ?= cc
CFLAGS ?= -O2
FLAGS   = -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -pthread
PREFIX ?= $(HOME)/.local
VOICE   = src/voice_synth.c src/voice_text.c
HEAD    = $(wildcard src/*.h) src/assets.S voice/lexicon.txt

all: fred fred-say

fred: src/main.c src/agent.c src/experts.c src/files.c src/github.c src/util.c src/web.c $(VOICE) $(HEAD) $(wildcard ui/* experts/*)
	$(CC) $(FLAGS) $(CFLAGS) -DLEXICON -DUI $(filter %.c,$^) src/assets.S -lm -o $@

fred-say: src/fred-say.c $(VOICE) $(HEAD)
	$(CC) $(FLAGS) $(CFLAGS) -DLEXICON $(filter %.c,$^) src/assets.S -lm -o $@

test: all
	python3 -m unittest discover -s tests

install: all
	install -d $(PREFIX)/bin
	install -m 755 fred fred-say $(PREFIX)/bin

clean:
	rm -f fred fred-say

.PHONY: all test install clean
