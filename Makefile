# PocketAmp - PSP homebrew music player
# Canonical PSPSDK Makefile (requires `make` + the pspdev toolchain on PATH).
# If you don't have `make`, use ./build.sh instead - it does the same steps.

TARGET = PocketAmp
OBJS = $(patsubst %.c,%.o,$(wildcard src/*.c))

PSPDEV_PREFIX = $(shell psp-config --psp-prefix 2>/dev/null)
INCDIR =
CFLAGS  = -G0 -O2 -Wall -Wno-format-truncation -fno-strict-aliasing -Isrc -I$(PSPDEV_PREFIX)/include/freetype2 -I$(PSPDEV_PREFIX)/include/opus
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS  = $(CFLAGS)

LIBDIR =
LDFLAGS =
# App + portlib (libFLAC/libopusfile/libjpeg/libpng/zlib) libraries first, then SDK stub libs;
# build.mak appends the base SDK libs last so psp-fixup-imports sees all stubs contiguous.
PSPDEV_LIBDIR = $(PSPDEV_PREFIX)/lib
FLAC_LIBS = -lFLAC -lopusfile -lopus -logg
LIBS = $(FLAC_LIBS) -ljpeg -lpng16 -lfreetype -lbz2 -lz -lm -lpspgu -lpspmp3 -lpspaudiocodec -lpspaudio -lpsppower

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = PocketAmp
PSP_EBOOT_ICON  = assets/ICON0.PNG
PSP_EBOOT_PIC1  = assets/PIC1.PNG

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
