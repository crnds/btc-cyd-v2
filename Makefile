SKETCH := firmware/btc_ticker
FQBN   := esp32:esp32:esp32:PartitionScheme=huge_app,UploadSpeed=115200
PORT   := /dev/cu.usbserial-110
BAUD   := 115200

.PHONY: build flash monitor clean

build:
	arduino-cli compile --fqbn $(FQBN) $(SKETCH)

flash:
	arduino-cli compile --fqbn $(FQBN) --upload -p $(PORT) $(SKETCH)

monitor:
	arduino-cli monitor -p $(PORT) -c baudrate=$(BAUD)

# arduino-cli does not build inside the sketch directory: it uses a cache keyed
# by sketch path under ~/Library/Caches/arduino/sketches/<HASH>, and it reuses
# the generated .ino.cpp from there whenever the sketch is unchanged. A build
# that failed in prototype generation therefore keeps failing identically until
# that directory is removed, so ask arduino-cli where it actually built rather
# than guessing a path.
clean:
	@BUILD_PATH="$$(arduino-cli compile --fqbn $(FQBN) --show-properties $(SKETCH) 2>/dev/null | sed -n 's/^build\.path=//p')"; \
	case "$$BUILD_PATH" in \
	  */arduino/sketches/*) rm -rf "$$BUILD_PATH" && echo "removed $$BUILD_PATH" ;; \
	  "") echo "clean: could not read build.path from arduino-cli; nothing removed" >&2; exit 1 ;; \
	  *) echo "clean: refusing to remove unexpected build.path '$$BUILD_PATH'" >&2; exit 1 ;; \
	esac
