CROSS ?= i686-w64-mingw32-
CFLAGS ?= -O2 -Wall -Wextra

build/StartXP.exe: src/startxp.c src/startxp.rc src/StartXP.manifest src/resource.h src/startxp.ico
	mkdir -p build
	$(CROSS)windres -I src src/startxp.rc build/startxp-res.o
	$(CROSS)gcc $(CFLAGS) -std=c99 -municode -mwindows -static -Wl,--major-os-version,5,--minor-os-version,1,--major-subsystem-version,5,--minor-subsystem-version,1 -o $@ src/startxp.c build/startxp-res.o -lcomctl32 -lshell32 -luxtheme -lgdi32 -lole32 -ladvapi32 -lnetapi32 -loleaut32 -luuid -lmsimg32

.PHONY: clean
clean:
	rm -rf build
