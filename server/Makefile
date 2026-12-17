all: clean aesdsocket
default: aesdsocket

ALL_CFLAGS = -g -Wall $(CFLAGS)

aesdsocket:
	$(CC) $(ALL_CFLAGS) -c -o aesdsocket.o aesdsocket.c
	$(CC) $(ALL_CFLAGS) aesdsocket.o -o aesdsocket

clean:
	rm -f *.o aesdsocket *.elf *.map
