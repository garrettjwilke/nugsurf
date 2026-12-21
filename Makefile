NUGGET_DIR  ?= ../nugget-linux
SRC_VOL     := $(shell [ -d "$(NUGGET_DIR)/src/linux" ] && echo "$(abspath $(NUGGET_DIR))/src" || echo macplus-src)
PY          := $(if $(wildcard $(NUGGET_DIR)/.venv/bin/python3),$(abspath $(NUGGET_DIR))/.venv/bin/python3,python3)
HDA_OUT     := $(abspath $(NUGGET_DIR))/floppy/HD00_nugget_linux_radius.hda

APP_SRCS := src/nugsurf.c src/http.c src/html.c src/bookmarks.c src/prefs.c src/img.c src/picojpeg.c
APP_HDRS := src/http.h src/html.h src/bookmarks.h src/prefs.h src/img.h src/picojpeg.h \
            $(NUGGET_DIR)/userland/nugapp/nugapp.c $(NUGGET_DIR)/userland/nugapp/nugapp.h $(NUGGET_DIR)/userland/nugapp/nugproto.h

.PHONY: all radius app 68000 68020 both hda clean testserve

all: hda

radius: nugsurf
app: nugsurf

nugsurf: $(APP_SRCS) $(APP_HDRS)
	docker run --rm -v macplus-xtools:/home/build/x-tools -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/userland":/userland:ro \
	  -v "$(SRC_VOL)":/src:ro \
	  -v "$(abspath $(NUGGET_DIR))/desktop":/desktop:ro \
	  -v "$(CURDIR)":/app -w /app \
	  -e STACK=8192 -e RADIUS=1 -e CFLAGS="-I/tmp/inc -I/app/src" -e KEEP_SYMS=1 \
	  macplus-build bash -c '\
	    set -e; \
	    mkdir -p /tmp/inc && /userland/nugdesk-fonts.sh /tmp/inc; \
	    /userland/nugapp/build-app.sh /app/nugsurf $(addprefix /app/,$(APP_SRCS))'
	ls -l nugsurf

hda: nugsurf
	mkdir -p "$(abspath $(NUGGET_DIR))/floppy/build/apps/Applications"
	cp nugsurf "$(abspath $(NUGGET_DIR))/floppy/build/apps/Applications/nugsurf"
	docker run --rm -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/floppy":/floppy \
	  -v "$(CURDIR)":/app:ro \
	  macplus-build bash -c '\
	    set -e; \
	    D=/home/build/work/rootfs-desktop-radius; \
	    mkdir -p "$$D/usr/bin" "$$D/usr/share/nugsurf-test/img"; \
	    cp /app/nugsurf "$$D/usr/bin/nugsurf"; \
	    chmod 0755 "$$D/usr/bin/nugsurf"; \
	    cp /app/testdata/*.html "$$D/usr/share/nugsurf-test/"; \
	    cp /app/testdata/img/*.jpg "$$D/usr/share/nugsurf-test/img/"; \
	    genromfs -f /floppy/build/romfs.bin -d "$$D" -V macplus; \
	    ls -l "$$D/usr/bin/nugsurf" "$$D/usr/share/nugsurf-test" /floppy/build/romfs.bin'
	cd "$(abspath $(NUGGET_DIR))/floppy" && \
	  WP=""; [ -d build/wallpapers ] && WP="--wallpapers build/wallpapers"; \
	  "$(PY)" -I mkfloppy.py --header bootblock-header.bin --boot boot.bin --stage2 build/stage2.bin \
	    --stream hd,DESKTOP,build/stream-hd.bin --root build/romfs.bin \
	    --size $$((5 * 1024 * 1024)) --volname "Nugget HD" --apps build/apps $$WP \
	    --out nugget-68k-radius-hd.dsk && \
	  python3 -I mkhda.py nugget-68k-radius-hd.dsk build/scsidrvr.bin HD00_nugget_linux_radius.hda
	ls -lh "$(HDA_OUT)"

68000: nugsurf-68000

nugsurf-68000: $(APP_SRCS) $(APP_HDRS)
	docker run --rm -v macplus-xtools:/home/build/x-tools -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/userland":/userland:ro \
	  -v "$(SRC_VOL)":/src:ro \
	  -v "$(abspath $(NUGGET_DIR))/desktop":/desktop:ro \
	  -v "$(CURDIR)":/app -w /app \
	  -e STACK=8192 -e CFLAGS="-I/tmp/inc -I/app/src" -e KEEP_SYMS=1 \
	  macplus-build bash -c '\
	    set -e; \
	    mkdir -p /tmp/inc && /userland/nugdesk-fonts.sh /tmp/inc; \
	    /userland/nugapp/build-app.sh /app/nugsurf-68000 $(addprefix /app/,$(APP_SRCS))'
	ls -l nugsurf-68000

68020: nugsurf
	cp -f nugsurf nugsurf-68020

both: 68000 68020

# Serve testdata/ on the LAN (default port 8080) for the SE to open in nugsurf
testserve:
	./testdata/serve.sh $(PORT)

clean:
	rm -f nugsurf nugsurf.gdb
