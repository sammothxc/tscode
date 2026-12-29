# tscode for ELKS, with the ia16-elf-gcc cross compiler. CC must find the ELKS libc.
CC = ia16-elf-gcc
CFLAGS = -mcmodel=small -melks-libc -mtune=i8086 -Wall -Os

tscode: tscode.c core.c core.h
	$(CC) $(CFLAGS) -maout-heap=36000 -maout-stack=3072 -o $@ tscode.c core.c

test:
	python3 tests/terminal.py
	python3 tests/server.py
	python3 tests/edit.py
	python3 tests/git_panel.py
	python3 tests/fuzz.py

clean:
	rm -f tscode

.PHONY: test clean
