CC     = gcc
CFLAGS = -Wall -Wextra -std=c11 -g

SRC    = src/main.c src/util.c src/lexer.c src/parser.c src/semantic.c src/codegen.c
OBJ    = $(SRC:.c=.o)
TARGET = hatoba

$(TARGET): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^

src/%.o: src/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(TARGET)

.PHONY: clean
