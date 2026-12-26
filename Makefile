CC = gcc
CFLAGS = -Wall -Wextra -O2 -pthread -Isrc -Isrc/common
TARGET = program
SRCS = src/main.c src/producer.c src/consumer.c src/deadlock.c src/common/utils.c

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) -o $(TARGET) $(SRCS)

clean:
	rm -f $(TARGET) $(TARGET).exe *.o

.PHONY: all clean