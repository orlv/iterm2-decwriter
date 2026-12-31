SHELL := /bin/bash
export TMPDIR := $(CURDIR)/dist/tmp
CXX := clang++
CXXFLAGS ?= -O2 -Wall -Wextra
APPEARANCE ?= system
CLANG_FORMAT ?= clang-format
SOURCES := $(wildcard src/*.cpp src/*.h tools/*.cc)
FORMAT := "$(CLANG_FORMAT)" --style=file:./.clang-format

.DELETE_ON_ERROR:
.PHONY: all build clean format check-format
all: build dist/format

build: dist/Pinfeed dist/PinfeedCJK-Regular.ttf dist/AutoLaunch.scpt
	./dist/Pinfeed --print "$$PWD/dist/Greenbar-60.png" "$$PWD/dist/Graphite-60.png"
	osascript -l JavaScript tools/profile.js "$$PWD/theme/DECwriter.json" \
	    "$$HOME/Library/Application Support/iTerm2/DECwriter" "$(APPEARANCE)" > dist/DECwriter.json
	plutil -extract Profiles.0.Guid raw dist/DECwriter.json >/dev/null

dist/tmp:
	mkdir -p $@

dist/Pinfeed: src/feed.cpp src/iterm.h src/sheet.h src/grid.h Makefile | dist/tmp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 $< -o $@ $(LDFLAGS) \
	    -framework CoreFoundation -framework CoreGraphics -framework CoreText -framework ImageIO -lcurl

dist/font: tools/font.cc Makefile | dist/tmp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 $< -o $@ $(LDFLAGS) \
	    -framework CoreText -framework CoreGraphics -framework CoreFoundation

dist/PinfeedCJK-Regular.ttf: theme/cjk/glyphs.hex.gz theme/cjk/OFL.txt theme/PinfeedMono-Regular.ttf LICENSE dist/font
	set -o pipefail; gzip -dc $< | ./dist/font

dist/AutoLaunch.scpt: src/AutoLaunch.applescript | dist/tmp
	osacompile -o $@ $<

dist/format: tools/format.cc Makefile | dist/tmp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++23 -Werror $< -o $@ $(LDFLAGS)

clean:
	$(RM) dist/Pinfeed dist/font dist/format dist/PinfeedCJK-Regular.ttf \
	    dist/Greenbar-60.png dist/Graphite-60.png dist/AutoLaunch.scpt dist/DECwriter.json

# Normalize control statements first, then align any newly braced empty bodies.
format: dist/format
	$(FORMAT) -i $(SOURCES)
	$< $(SOURCES)
	$(FORMAT) -i $(SOURCES)

check-format: dist/format
	$(FORMAT) --dry-run --Werror $(SOURCES)
	$< --check $(SOURCES)
