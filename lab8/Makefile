CC = gcc
CFLAGS = -Wall -Wextra -O2 $(shell pkg-config --cflags fuse3 sqlite3)
LDFLAGS = $(shell pkg-config --libs fuse3 sqlite3)

TARGET = sqlitefs
SRC = src/sqlitefs.c

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET) $(LDFLAGS)

test: $(TARGET)
	python3 tests/test_sqlitefs.py

clean:
	rm -f $(TARGET) sqlitefs.db sqlitefs.db-wal sqlitefs.db-shm

.PHONY: all test clean