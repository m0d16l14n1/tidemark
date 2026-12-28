# SPDX-License-Identifier: GPL-2.0-or-later
# Build with LLVM-MinGW (or any mingw-w64 for ARM64):  make -C windows
WIN_CC ?= aarch64-w64-mingw32-gcc
WIN_RC ?= $(WIN_CC:gcc=windres)
CFLAGS := -std=c11 -Wall -Wextra -O2 -D_WIN32_WINNT=0x0A00 -static -s $(if $(filter 1,$(WERROR)),-Werror)
LIBS   := -lsetupapi -ladvapi32 -lshell32 -luser32 -lwevtapi
CORE   := tidemark.c client.c esp.c smc.c
HDRS   := esp.h record.h resource.h settings.h smc.h tidemark.h version.h

.PHONY: all test-programs icons clean

all: tidemark.exe tidemark-tray.exe

tidemark.res tidemark-tray.res: tidemark.rc resource.h version.h tidemark.manifest app.ico white.ico black.ico
	$(WIN_RC) $(if $(findstring tray,$@),-DTRAY) -O coff -o $@ $<

tidemark.exe: $(CORE) $(HDRS) tidemark.res
	$(WIN_CC) $(CFLAGS) -o $@ $(CORE) tidemark.res $(LIBS)

# -mwindows: a windowed program, so Windows never opens a terminal for it.
tidemark-tray.exe: tray.c client.c $(HDRS) tidemark-tray.res
	$(WIN_CC) $(CFLAGS) -mwindows -o $@ tray.c client.c tidemark-tray.res $(LIBS)

# The same programs with a battery made of files instead of the driver, and tests/test_windows.c that checks them
# in Windows or Wine: set TIDEMARK_TEST=<empty folder> and run test-windows.exe next to the other two.
test-programs: test/tidemark.exe test/tidemark-tray.exe test/test-windows.exe

test/tidemark.exe: $(CORE) $(HDRS) tidemark.res
	mkdir -p test
	$(WIN_CC) $(CFLAGS) -DTIDEMARK_TEST -o $@ $(CORE) tidemark.res $(LIBS)

test/tidemark-tray.exe: tray.c client.c $(HDRS) tidemark-tray.res
	mkdir -p test
	$(WIN_CC) $(CFLAGS) -DTIDEMARK_TEST -mwindows -o $@ tray.c client.c tidemark-tray.res $(LIBS)

test/test-windows.exe: ../tests/test_windows.c client.c $(HDRS)
	mkdir -p test
	$(WIN_CC) $(CFLAGS) -DTIDEMARK_TEST -I. -o $@ ../tests/test_windows.c client.c $(LIBS)

icons:
	python3 make-icons.py

clean:
	rm -rf *.exe *.res test
