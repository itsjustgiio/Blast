# Owner: Gio

CFLAGS ?= -std=c11 -Wall -Wextra
override CFLAGS += -pthread
override LDLIBS += -pthread

.PHONY: all test clean

all: sender receiver

sender: sender.o garbler.o tracker.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

receiver: receiver.o garbler.o tracker.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test_tracker: test_tracker.o tracker.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test: test_tracker
	./test_tracker

sender.o receiver.o garbler.o tracker.o test_tracker.o: protocol.h
sender.o receiver.o tracker.o test_tracker.o: tracker.h
sender.o receiver.o garbler.o: garbler.h

clean:
	$(RM) sender receiver test_tracker sender.o receiver.o garbler.o tracker.o test_tracker.o
