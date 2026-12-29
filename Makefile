# tscode for ELKS, with the ia16-elf-gcc cross compiler. CC must find the ELKS libc.
CC = ia16-elf-gcc
CFLAGS = -mcmodel=small -melks-libc -mtune=i8086 -Wall -Os

tscode: tscode.c core.c core.h
	$(CC) $(CFLAGS) -maout-heap=36000 -maout-stack=3072 -o $@ tscode.c core.c

# the server as one file: a zip that Python runs, or a program that needs no Python
SERVER = tscode-server git.py highlight.py terminal.py

dist/tscode-server.pyz: $(SERVER)
	mkdir -p build/server dist
	cp git.py highlight.py terminal.py build/server/
	cp tscode-server build/server/__main__.py
	python3 -m zipapp build/server -c -p "/usr/bin/env python3" -o $@

dist/tscode-server: $(SERVER)       # needs pyinstaller
	mkdir -p build/binary dist
	cp git.py highlight.py terminal.py build/binary/
	cp tscode-server build/binary/tscode-server.py
	pyinstaller --onefile --strip --clean --noconfirm --name tscode-server --distpath dist \
	    --workpath build/pyinstaller --specpath build build/binary/tscode-server.py

# TSCODE_SERVER=dist/tscode-server tests that one instead of the script
test:
	python3 tests/terminal.py
	python3 tests/server.py
	python3 tests/edit.py
	python3 tests/git_panel.py
	python3 tests/fuzz.py

clean:
	rm -f tscode

.PHONY: test clean
