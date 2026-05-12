CC ?= gcc
CFLAGS ?= -O2 -g

WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wconversion -Wsign-conversion
CFLAGS += $(WARNINGS) -std=c11

SAN ?=
ifeq ($(SAN),asan)
  CFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS += -fsanitize=address,undefined
endif

INCLUDES := -Iinclude

SRC := src/main.c src/server.c src/http.c src/util.c
OBJ := $(SRC:.c=.o)

BIN := http_server

.PHONY: all run clean fmt

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(CFLAGS) $(OBJ) -o $@ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

run: $(BIN)
	./$(BIN) 8080 www

clean:
	rm -f $(BIN) $(OBJ)

