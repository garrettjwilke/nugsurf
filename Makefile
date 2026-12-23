MAC68K_DIR ?= $(abspath ../../..)
DOCKER_IMG ?= macplus-build

APP_NAME   := NugSurf
APP_CAT    := Applications
APP_SRCS   := src/nugsurf.c src/http.c src/html.c src/bookmarks.c src/prefs.c src/cache.c src/sessions.c src/img.c src/picojpeg.c src/surf_asm.S
APP_HDRS   := src/http.h src/html.h src/bookmarks.h src/prefs.h src/cache.h src/sessions.h src/img.h src/picojpeg.h src/home_bundle.h \
              $(MAC68K_DIR)/src/sdk/include/nugapp.h $(MAC68K_DIR)/src/sdk/include/nugproto.h \
              $(MAC68K_DIR)/src/sdk/include/nugsidebar.h $(MAC68K_DIR)/src/sdk/include/nugicon.h \
              $(MAC68K_DIR)/src/sdk/include/nugsettings.h $(MAC68K_DIR)/src/sdk/include/nugtabs.h \
              $(MAC68K_DIR)/src/sdk/include/nugui.h \
              $(MAC68K_DIR)/build/sdk/include/nug_ui_icons.h
HOME_FILES := $(shell find home_page -type f 2>/dev/null)

src/home_bundle.h: $(HOME_FILES) mkhome.py
	python3 mkhome.py home_page src/home_bundle.h

OUT_68000  := $(MAC68K_DIR)/build/apps/68000/$(APP_CAT)/$(APP_NAME)
OUT_68020  := $(MAC68K_DIR)/build/apps/68020/$(APP_CAT)/$(APP_NAME)

DOCKER_RUN := docker run --rm \
  -v macplus-xtools:/home/build/x-tools \
  -v macplus-work:/home/build/work \
  -v "$(abspath $(MAC68K_DIR))":/repo \
  -e REPO=/repo \
  $(DOCKER_IMG)

.PHONY: all 68000 68020 both radius app clean testserve

all: both
radius: 68020
app: 68020

68000: $(OUT_68000)
$(OUT_68000): $(APP_SRCS) $(APP_HDRS)
	$(DOCKER_RUN) env ARCH=68000 STACK=24576 CFLAGS="-I/repo/src/apps/nugsurf/src" \
	  /repo/scripts/build-app.sh /repo/build/apps/68000/$(APP_CAT)/$(APP_NAME) \
	  $(addprefix /repo/src/apps/nugsurf/,$(APP_SRCS))

68020: $(OUT_68020)
$(OUT_68020): $(APP_SRCS) $(APP_HDRS)
	$(DOCKER_RUN) env ARCH=68020 STACK=24576 CFLAGS="-I/repo/src/apps/nugsurf/src" \
	  /repo/scripts/build-app.sh /repo/build/apps/68020/$(APP_CAT)/$(APP_NAME) \
	  $(addprefix /repo/src/apps/nugsurf/,$(APP_SRCS))

both: 68000 68020

# Serve testdata/ on the LAN (default port 8080) for the SE to open in nugsurf
testserve:
	./testdata/serve.sh $(PORT)

clean:
	rm -f $(OUT_68000) $(OUT_68020) nugsurf nugsurf-68000 nugsurf-68020 nugsurf.gdb
