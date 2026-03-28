CC     = gcc
CFLAGS = -Wall -Wextra -std=c11 -g

SRC    = src/main.c src/util.c src/lexer.c src/parser.c src/semantic.c src/debug.c src/ir.c src/lower.c src/opt.c src/emit_nasm.c src/x86enc.c src/elf64.c src/emit_elf.c src/module.c
OBJ    = $(SRC:.c=.o)
TARGET = hatoba

$(TARGET): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^

src/%.o: src/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(TARGET)

test: $(TARGET)
	@bash tests/run_tests.sh

.PHONY: clean test
