# Port build, check and run targets driven by CMakePresets.json.
# linux-i686 is the playable default until M4B switches the default to native 64-bit.
PRESET ?= linux-i686
BUILD_DIR := build/$(PRESET)
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
JOBS ?=

CPP_SOURCES = $(shell git ls-files 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h')
PY_SOURCES = tools
MD_SOURCES = README.md CONTRIBUTING.md CHANGELOG.md docs/*.md
CLANG_FORMAT = uvx --quiet clang-format@20.1.8
RUFF = uvx --quiet ruff@0.17.6
MDFORMAT = uvx --quiet --with mdformat-gfm==0.4.1 mdformat@0.7.21

.DEFAULT_GOAL := help
.PHONY: help presets setup debug release build run test format lint check slice soak diff doctor clean

help:
	@echo "Build:"
	@echo "  setup    Fetch PsyZ, SDL3, toml++, minicoro, ImGui and bof3-decomp submodules."
	@echo "  debug    Build playable Debug (-Og -g3 -fno-omit-frame-pointer) and verify headers (default)."
	@echo "  release  Build Release (-O2 -DNDEBUG) and verify headers."
	@echo "  build    Alias for debug."
	@echo "  presets  List all OS/arch CMake presets (default PRESET=linux-i686 until M4B)."
	@echo "  clean    Remove the build folder."
	@echo ""
	@echo "Run & Test:"
	@echo "  run      Run the game: DISC=<.cue or extracted folder>."
	@echo "  test     Run the unit tests that need no game data."
	@echo "  slice    Boot to the title screen on your disc (BOF3_DISC=.cue, BOF3_TREE=folder)."
	@echo "  soak     Run random input headless (DISC=..., SEED=1, FRAMES=6000)."
	@echo ""
	@echo "Quality:"
	@echo "  format   Format C++, Python and Markdown; pass CHECK=1 to verify only."
	@echo "  lint     Run clang-tidy, cppcheck, architecture rules and ast-grep."
	@echo "  check    Run format, build, lint, tests, and slice when BOF3_DISC is set."
	@echo ""
	@echo "Tools:"
	@echo "  diff     Compare native vs retail MIPS for one function (FUNC=Name, DISC=...)."
	@echo "  doctor   Report host tools, submodules, decomp and disc status."
	@echo ""
	@echo "Variables:"
	@echo "  PRESET=$(PRESET) (playable default until M4B switches to native 64-bit)"
	@echo "  BOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR)"
	@echo "  DISC=<path>  JOBS=<n>  CHECK=1  CMAKE_ARGS=..."

presets:
	@cmake --list-presets
	@echo ""
	@echo "Default PRESET=$(PRESET) (32-bit playable default until M4B switches to native 64-bit)."

setup:
	tools/bootstrap.sh

$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)

debug:
	cmake --preset $(PRESET) -DCMAKE_BUILD_TYPE=Debug -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS))
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets $(if $(JOBS),-j $(JOBS))

release:
	cmake --preset $(PRESET) -DCMAKE_BUILD_TYPE=Release -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS))
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets $(if $(JOBS),-j $(JOBS))

build: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS))
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets $(if $(JOBS),-j $(JOBS))

run: build
	$(BUILD_DIR)/src/game/bof3 $(if $(DISC),--disc "$(DISC)")

test: build
	ctest --preset $(PRESET) --output-on-failure $(if $(JOBS),-j $(JOBS))

format:
ifeq ($(CHECK),1)
	$(CLANG_FORMAT) --dry-run --Werror $(CPP_SOURCES)
	$(RUFF) format --check $(PY_SOURCES)
	$(RUFF) check $(PY_SOURCES)
	$(MDFORMAT) --check --wrap 100 $(MD_SOURCES)
else
	$(CLANG_FORMAT) -i $(CPP_SOURCES)
	$(RUFF) format $(PY_SOURCES)
	$(RUFF) check --fix $(PY_SOURCES)
	$(MDFORMAT) --wrap 100 $(MD_SOURCES)
endif

lint: $(BUILD_DIR)/build.ninja
	python3 tools/gen.py lint --build $(BUILD_DIR) $(if $(JOBS),--jobs $(JOBS))
	@if command -v cppcheck >/dev/null 2>&1; then \
		cppcheck --project=$(BUILD_DIR)/compile_commands.json \
			--file-filter="$(CURDIR)/src/*" -i "$(CURDIR)/third_party" \
			-i "$(CURDIR)/src/psx/psyq" -i "$(CURDIR)/src/psx/snd" -i "$(CURDIR)/src/psx/shaders" \
			--enable=warning,performance,portability --std=c++20 --error-exitcode=1 \
			--suppress=missingIncludeSystem --suppress=unmatchedSuppression \
			--suppress=danglingLifetime:src/psx/snapshot.cpp \
			--suppress=CastAddressToIntegerAtReturn:src/psx/address_space.h \
			--quiet; \
	fi
	@if command -v ripwire >/dev/null 2>&1; then ripwire . --arch=arch_rules.txt; fi
	@if command -v ast-grep >/dev/null 2>&1; then \
		ast-grep test --config tools/ast-grep/sgconfig.yml --skip-snapshot-tests && \
		ast-grep scan --config tools/ast-grep/sgconfig.yml --error src/; \
	fi

check:
	$(MAKE) format CHECK=1
	$(MAKE) build
	$(MAKE) lint
	$(MAKE) test
	@if [ -n "$$BOF3_DISC" ] && [ -x $(BUILD_DIR)/src/game/bof3 ]; then $(MAKE) slice; fi

slice: build
	BUILD_DIR=$(BUILD_DIR) tools/slice.sh

soak: build
	BUILD_DIR=$(BUILD_DIR) tools/soak.sh "$(DISC)" $(or $(SEED),1) $(or $(FRAMES),6000)

diff: build
	cargo build -q --release --manifest-path tools/reference/Cargo.toml --target-dir build/reference
	$(BUILD_DIR)/src/game/bof3 --disc "$(DISC)" --headless --out build/observe/diff-$(FUNC) \
		--diff $(FUNC):$(or $(N),1) $(if $(SEED),--seed $(SEED)) --frames $(or $(FRAMES),6000); \
	build/reference/release/difftest build/observe/diff-$(FUNC)/diff-before.bin \
		$$(ls build/observe/diff-$(FUNC)/diff-after.bin 2>/dev/null)

doctor:
	@tools/doctor.sh "$(BOF3_DECOMP_DIR)"

clean:
	rm -rf build
