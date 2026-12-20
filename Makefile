CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Werror -pedantic
TARGET = sparse_copy
SRC = sparse_copy.c

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET)

clean:
	rm -f $(TARGET) *.o
