CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= $(HOME)/.local

goodzfetch-native: src/goodzfetch.c
	$(CC) $(CFLAGS) -std=c11 $< -o $@

install: goodzfetch-native
	install -Dm755 $< $(DESTDIR)$(PREFIX)/bin/goodzfetch
	if [ -f logos.db ]; then install -Dm644 logos.db $(DESTDIR)$(PREFIX)/share/goodzfetch/logos.db; fi

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/goodzfetch $(DESTDIR)$(PREFIX)/share/goodzfetch/logos.db

clean:
	rm -f goodzfetch-native
