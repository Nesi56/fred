# make            build fred, fred-say and the engine
# make test       run the tests
# make install    copy fred and fred-say to ~/.local/bin
CC     ?= cc
CFLAGS ?= -O2
FLAGS   = -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -pthread
PREFIX ?= $(HOME)/.local
VOICE   = src/voice_synth.c src/voice_text.c
ENGINE  = engine/main.c engine/matrix.c engine/team.c engine/weights.c engine/model.c engine/rooms.c engine/words.c engine/picture.c engine/decode.c src/util.c
# The engine is all arithmetic, so it is built for this computer, as fast as the compiler can.
FAST    = -O3 -fno-math-errno $(shell sh scripts/cpu-flags.sh)
HEAD    = $(wildcard src/*.h) src/assets.S voice/lexicon.txt

all: fred fred-say fred-engine

# Everything in visuals/ in one piece, each behind a byte 1 and its name (src/ready.c takes it apart).
visuals.pack: $(sort $(wildcard visuals/*.html))
	for f in $^; do printf '\001%s\n' "$${f##*/}"; cat "$$f"; done > $@

fred: src/main.c src/agent.c src/experts.c src/files.c src/github.c src/page.c src/ready.c src/seen.c src/syntax.c src/util.c src/web.c $(VOICE) $(HEAD) $(wildcard ui/* experts/*) visuals.pack
	$(CC) $(FLAGS) $(CFLAGS) -DLEXICON -DUI $(filter %.c,$^) src/assets.S -lm -o $@

fred-say: src/fred-say.c $(VOICE) $(HEAD)
	$(CC) $(FLAGS) $(CFLAGS) -DLEXICON $(filter %.c,$^) src/assets.S -lm -o $@

fred-engine: $(ENGINE) $(wildcard engine/*.h) src/util.h
	$(CC) $(FLAGS) $(FAST) $(filter %.c,$^) -lm -o $@

tests/pictures: tests/pictures.c engine/decode.c engine/picture.c engine/team.c src/util.c $(wildcard engine/*.h)
	$(CC) $(FLAGS) $(FAST) $(filter %.c,$^) -lm -o $@

tests/guess: tests/guess.c engine/model.c engine/matrix.c engine/team.c engine/weights.c src/util.c $(wildcard engine/*.h)
	$(CC) $(FLAGS) $(FAST) $(filter %.c,$^) -lm -o $@

tests/matrix: tests/matrix.c engine/matrix.c $(wildcard engine/*.h)
	$(CC) $(FLAGS) $(FAST) $(filter %.c,$^) -lm -o $@

tests/calls: tests/calls.c $(ENGINE) $(wildcard engine/*.h)
	$(CC) $(FLAGS) -Wno-unused-function $(FAST) $(filter-out engine/main.c,$(filter %.c,$^)) -lm -o $@

test: all tests/pictures tests/guess tests/matrix tests/calls
	python3 -m unittest discover -s tests

install: all
	install -d $(PREFIX)/bin
	install -m 755 fred fred-say $(PREFIX)/bin

clean:
	rm -f fred fred-say fred-engine visuals.pack

.PHONY: all test install clean
