CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic -D_DEFAULT_SOURCE
LDFLAGS ?=

SRC := src/main.c src/packet.c src/inflate.c src/png.c src/image.c src/transport.c src/printer.c
OBJ := $(patsubst src/%.c,build/%.o,$(SRC))

niimcli: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS)

build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

clean:
	rm -rf build niimcli

.PHONY: clean
