TOOLS := $(CURDIR)/.build/tools/bin
VENDOR := .build/vendor
STAGED := $(VENDOR)/.stamp
CORE ?= $(CURDIR)/.build/pio
export PLATFORMIO_CORE_DIR := $(CORE)
export PLATFORMIO_SETTING_ENABLE_TELEMETRY := no
export UV_CACHE_DIR := $(CURDIR)/.build/uv
export PIP_CACHE_DIR := $(CURDIR)/.build/pip
export PYTHONDONTWRITEBYTECODE := 1
export RUFF_CACHE_DIR := $(CURDIR)/.build/ruff

.DEFAULT_GOAL := firmware
.PHONY: firmware deps
deps: $(STAGED) .build/tools/.stamp

$(STAGED): tools/stage.py vendor/SHA256SUMS $(wildcard vendor/*.tar.gz)
	sha256sum -c vendor/SHA256SUMS
	mkdir -p $(VENDOR)
	for archive in vendor/*.tar.gz; do tar -xzf "$$archive" -C $(VENDOR) || exit 1; done
	python3 tools/stage.py
	touch $@

.build/tools/.stamp: tools/requirements.txt
	uv venv --allow-existing --python "$$(command -v python3)" .build/tools
	uv pip install --python $(TOOLS)/python -r $<
	touch $@

firmware: deps
	PATH="$(TOOLS):$$PATH" $(TOOLS)/pio run -e x3 -j4
	$(TOOLS)/python tools/package.py

# CrossPoint 2.1.0 for the X4 Pro with the AstroInk screen. Builds only.
.PHONY: reader
reader: .build/tools/.stamp
	PATH="$(TOOLS):$$PATH" $(TOOLS)/python tools/build_reader.py

INC := -Isrc -isystem $(VENDOR)/ArduinoJson/src -isystem $(VENDOR)/crosspoint/lib/EpdFont -isystem $(VENDOR)/crosspoint/lib/miniz/src
COMMON := src/Feed.cpp src/Display.cpp src/Decode.cpp
HOST := -std=c++17 -Wall -Wextra -Wpedantic -Werror -O2 -g $(INC)
OUT ?= .build/native

$(OUT):
	mkdir -p $@

$(OUT)/inflater.o: src/Inflater.c $(STAGED) | $(OUT)
	$(CC) -O2 -std=c11 $(INC) $(EXTRA) -c $< -o $@

$(OUT)/preview: tests/Preview.cpp $(COMMON) src/Astro.h $(OUT)/inflater.o
	$(CXX) $(HOST) $(EXTRA) $(COMMON) $< $(OUT)/inflater.o -o $@

.PHONY: preview
preview: $(OUT)/preview
	for view in stats photo negative menu error; do $< .build/samples/live.json .build/samples/live.png $$view .build/$$view.pgm || exit 1; done

$(OUT)/session: tests/Session.cpp $(COMMON) src/Monitor.cpp src/Monitor.h src/Astro.h $(OUT)/inflater.o
	$(CXX) $(HOST) $(EXTRA) $(COMMON) src/Monitor.cpp $< $(OUT)/inflater.o -o $@

.PHONY: live
live: $(OUT)/session
	python3 tools/live.py --session $<

$(OUT)/unit: tests/Unit.cpp $(COMMON) src/Monitor.cpp src/Monitor.h src/Astro.h $(OUT)/inflater.o
	$(CXX) $(HOST) $(EXTRA) $(COMMON) src/Monitor.cpp $< $(OUT)/inflater.o -o $@

.PHONY: test panel sanitize lint
panel: $(OUT)/unit $(OUT)/session $(OUT)/preview
	$(OUT)/unit
	python3 tests/test_session.py $(OUT)/session

# The second pass repeats the panel checks at the X4 Pro's size.
PRO := -DASTRO_X4PRO
test: panel
	$(MAKE) panel OUT=$(OUT)/x4pro EXTRA="$(EXTRA) $(PRO)"
	python3 tests/test_slots.py
	python3 tests/test_camera.py
	python3 tests/test_reader.py

CONTAINER := astroink-test:trixie
RUN := docker run --rm --network none --user "$$(id -u):$$(id -g)" -v "$(CURDIR):/work" $(CONTAINER)
.PHONY: container check
container:
	docker build -f tests/Dockerfile -t $(CONTAINER) .
	$(RUN) make -sj3 test OUT=.build/container
	$(RUN) make -sj3 sanitize SANOUT=.build/container-san

check: lint container firmware

SANOUT ?= .build/sanitize
sanitize:
	$(MAKE) test OUT=$(SANOUT) EXTRA="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie -fno-pie -O1"

lint: deps
	$(TOOLS)/ruff format --check tests tools
	$(TOOLS)/ruff check tests tools
	$(TOOLS)/mypy --strict --cache-dir=.build/mypy tests tools
	$(TOOLS)/clang-format --dry-run --Werror src/*.h src/*.cpp src/*.c tests/*.cpp reader/*.h reader/*.cpp
	$(CXX) $(HOST) -fsyntax-only $(COMMON) src/Monitor.cpp tests/*.cpp
	$(CXX) $(HOST) $(PRO) -DASTRO_HEAP_WORKSPACE -fsyntax-only $(COMMON) src/Monitor.cpp tests/Unit.cpp
	$(CC) -std=c11 -Wall -Wextra -Werror $(INC) -fsyntax-only src/Inflater.c

.PHONY: preview-x4pro
preview-x4pro:
	$(MAKE) $(OUT)/x4pro/preview OUT=$(OUT)/x4pro EXTRA="$(EXTRA) $(PRO)"
	for view in stats photo negative touch error; do $(OUT)/x4pro/preview .build/samples/live.json .build/samples/live.png $$view .build/x4pro-$$view.pgm || exit 1; done

.PHONY: previews
previews: preview
	mkdir -p dist/previews
	for view in stats photo negative menu; do test "$$(identify -format '%wx%h' .build/$$view.pgm)" = 792x528 || exit 1; convert .build/$$view.pgm -strip dist/previews/$$view.png || exit 1; done
