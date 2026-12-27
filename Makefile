CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= $(HOME)/.local

goodzfetch-native: src/goodzfetch.c
	$(CC) $(CFLAGS) -std=c11 $< -o $@

install: goodzfetch-native
	install -Dm755 $< $(DESTDIR)$(PREFIX)/bin/goodzfetch

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/goodzfetch

clean:
	rm -f goodzfetch-native
