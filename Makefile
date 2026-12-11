CC ?= cc
CFLAGS ?= -O2 -g -Wall -Wextra -Wpedantic -std=c11
MHD_CFLAGS ?= $(shell pkg-config --cflags libmicrohttpd 2>/dev/null)
MHD_LIBS ?= $(shell pkg-config --libs libmicrohttpd 2>/dev/null || echo -lmicrohttpd)
SQLITE_CFLAGS ?= $(shell pkg-config --cflags sqlite3 2>/dev/null)
SQLITE_LIBS ?= $(shell pkg-config --libs sqlite3 2>/dev/null || echo -lsqlite3)
XML_CFLAGS ?= $(shell pkg-config --cflags libxml-2.0 2>/dev/null)
XML_LIBS ?= $(shell pkg-config --libs libxml-2.0 2>/dev/null || echo -lxml2)
ZLIB_LIBS ?= -lz

SRC = src/server.c src/db.c src/scan.c src/gamelist.c src/platforms.c src/json.c src/util.c src/zip.c src/sha256.c

PREFIX ?= /usr/local
DESTDIR ?=

VERSION := $(shell grep CROM_VERSION src/crom.h | cut -d'"' -f2)
DIST_OS ?= $(shell uname -s | tr '[:upper:]' '[:lower:]')
DIST_ARCH ?= $(shell uname -m)
DIST_NAME ?= crom-$(VERSION)-$(DIST_OS)-$(DIST_ARCH)

.PHONY: all run test emulatorjs install dist clean

all: build/crom

build/crom: $(SRC) src/crom.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(MHD_CFLAGS) $(SQLITE_CFLAGS) $(XML_CFLAGS) \
		-DCROM_WEB_ROOT='"web"' \
		-o $@ $(SRC) $(MHD_LIBS) $(SQLITE_LIBS) $(XML_LIBS) $(ZLIB_LIBS) -pthread

run: build/crom
	./build/crom --library Games=./games

test: build/crom
	sh tests/smoke.sh

emulatorjs:
	sh tools/install-emulatorjs.sh --all

install: build/crom
	install -d "$(DESTDIR)$(PREFIX)/bin"
	install -m 0755 build/crom "$(DESTDIR)$(PREFIX)/bin/crom"
	install -d "$(DESTDIR)$(PREFIX)/share/crom/web"
	cp -R web/. "$(DESTDIR)$(PREFIX)/share/crom/web/"
	@printf 'installed to %s\n' "$(DESTDIR)$(PREFIX)"

dist: build/crom
	rm -rf "build/dist/$(DIST_NAME)"
	mkdir -p "build/dist/$(DIST_NAME)"
	install -m 0755 build/crom "build/dist/$(DIST_NAME)/crom"
	cp -R web "build/dist/$(DIST_NAME)/web"
	cp README.md CHANGELOG.md CONTRIBUTING.md LICENSE THIRD_PARTY_NOTICES.md \
		"build/dist/$(DIST_NAME)/"
	mkdir -p "build/dist/$(DIST_NAME)/docs" "build/dist/$(DIST_NAME)/packaging"
	cp docs/*.md "build/dist/$(DIST_NAME)/docs/"
	cp packaging/* "build/dist/$(DIST_NAME)/packaging/"
	find "build/dist/$(DIST_NAME)" -name .DS_Store -delete
	tar -C build/dist -czf "build/$(DIST_NAME).tar.gz" "$(DIST_NAME)"
	@printf 'built %s\n' "build/$(DIST_NAME).tar.gz"

clean:
	rm -rf build
