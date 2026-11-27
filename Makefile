CC      := cc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O2
LDFLAGS := -lm

TARGET  := tamagucci
SRCS    := src/main.c src/tamagucci.c src/save.c src/renderer3d.c src/ascii_world.c src/server.c
OBJS    := $(SRCS:.c=.o)

# Windows (MSYS2 UCRT64, w64devkit, ou cross-compilation avec OS=Windows_NT)
ifeq ($(OS),Windows_NT)
TARGET  := tamagucci.exe
LDFLAGS += -lws2_32
endif

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

src/%.o: src/%.c src/platform.h
	$(CC) $(CFLAGS) -c $< -o $@

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(OBJS) tamagucci tamagucci.exe
