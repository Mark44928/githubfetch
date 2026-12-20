.PHONY: all check install clean

CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
PREFIX ?= /usr/local
DESTDIR ?=

all: ghfetch

ghfetch: src/ghfetch.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ src/ghfetch.c $(LDFLAGS)

check: ghfetch
	bash tests/smoke.sh

install: ghfetch
	mkdir -p "$(DESTDIR)$(PREFIX)/bin"
	cp ghfetch "$(DESTDIR)$(PREFIX)/bin/ghfetch"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/ghfetch"

clean:
	rm -f ghfetch
