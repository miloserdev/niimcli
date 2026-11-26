CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic -D_DEFAULT_SOURCE
LDFLAGS ?=

SRC := src/main.c src/packet.c src/inflate.c src/png.c src/image.c src/transport.c src/printer.c
OBJ := $(SRC:.c=.o)

niimprint: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) niimprint

.PHONY: clean
