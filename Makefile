CC      ?= gcc
CFLAGS  ?= -std=c99 -Wall -Wextra -Wpedantic -O2
TARGET  := flashcards
SRC     := src/flashcards.c

.PHONY: all run test memcheck clean

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $<

run: $(TARGET)
	./$(TARGET)

test: $(TARGET)
	bash tests/run_tests.sh ./$(TARGET)

# Builds with AddressSanitizer + UndefinedBehaviorSanitizer and reruns the tests.
memcheck:
	$(CC) -std=c99 -g -fsanitize=address,undefined -fno-omit-frame-pointer -o $(TARGET)-asan $(SRC)
	bash tests/run_tests.sh ./$(TARGET)-asan

clean:
	rm -f $(TARGET) $(TARGET)-asan $(TARGET).exe
