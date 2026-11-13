# Owner: Gio

CFLAGS ?= -std=c11 -Wall -Wextra

.PHONY: all clean

all: sender receiver

sender: sender.o garbler.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

receiver: receiver.o garbler.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

sender.o receiver.o: protocol.h
garbler.o: garbler.h

clean:
	$(RM) sender receiver sender.o receiver.o garbler.o
