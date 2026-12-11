# Port build, check and run targets driven by CMakePresets.json.
PRESET ?= linux-x64
RELEASE_PRESET ?= linux-x64-release
PACKAGE_PRESET := $(if $(findstring command line,$(origin PRESET)),$(PRESET),$(RELEASE_PRESET))
PACKAGE_DIR := build/$(PACKAGE_PRESET)
PACKAGE_DIST_DIR := $(PACKAGE_DIR)/dist
BUILD_DIR := build/$(PRESET)
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
JOBS ?=
FLAVOR ?= all

CPP_SOURCES = $(shell git ls-files 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h')
PY_SOURCES = tools
MD_SOURCES = AGENTS.md README.md CONTRIBUTING.md CHANGELOG.md docs/*.md
CLANG_FORMAT = uvx --quiet clang-format@20.1.8
RUFF = uvx --quiet ruff@0.17.6
MDFORMAT = uvx --quiet --with mdformat-gfm==0.4.1 mdformat@0.7.21
GIT_CLIFF = uvx --quiet git-cliff@2.10.1
KACL = uvx --quiet --from python-kacl==0.6.7 kacl-cli
CMAKE_VERSION = $(shell sed -n 's/^project.bof3-port VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)

.DEFAULT_GOAL := help
.PHONY: help presets setup update decomp-bump debug release build pgo package bof3-classic-psx changelog release-check release-notes release-prepare run test format lint check slice sim soak doctor clean

help:
	@echo "Build:"
	@echo "  setup        Fetch PsyZ, SDL3, toml++, minicoro and bof3-decomp submodules."
	@echo "  update       Fast-forward repo and sync submodules to their pinned commits."
	@echo "  decomp-bump  Sync and advance third_party/bof3-decomp to latest upstream branch."
	@echo "  debug    Build playable Debug (-Og -g3 -fno-omit-frame-pointer) and verify headers (default)."
	@echo "  release  Build Release (-O2 -DNDEBUG) and verify headers."
	@echo "  pgo      Train PGO on suite routes and build PGO-optimized Release binary."
	@echo "  build    Alias for debug."
	@echo "  package       Package release archives via CPack, FLAVOR=all|vanilla|chocolate (default $(RELEASE_PRESET))."
	@echo "  bof3-classic-psx Build the byte-matching PS1 binary in third_party/bof3-decomp (428-image check)."
	@echo "  presets  List all OS/arch CMake presets (default PRESET=linux-x64)."
	@echo "  clean    Remove the build folder."
	@echo ""
	@echo "Run & Test:"
	@echo "  run      Run the game: DISC=<.cue or extracted folder>."
	@echo "  test     Run the unit tests that need no game data."
	@echo "  slice    Boot to the title screen on your disc (BOF3_DISC=.cue, BOF3_TREE=folder)."
	@echo "  sim      Run the quick simulation cases (tools/simulate.py --list shows all; docs/routes.md)."
	@echo "  soak     Run random input headless (DISC=..., SEED=1, FRAMES=6000)."
	@echo ""
	@echo "Quality:"
	@echo "  format   Format C++, Python and Markdown; pass CHECK=1 to verify only."
	@echo "  lint     Run clang-tidy, cppcheck, architecture rules and ast-grep."
	@echo "  check    Run format, build, lint, tests, and slice when BOF3_DISC is set."
	@echo ""
	@echo "Release (docs/releasing.md):"
	@echo "  changelog        Draft CHANGELOG bullets from commits since the last tag (SINCE=ref)."
	@echo "  release-prepare  Cut [Unreleased] into VERSION=X.Y.Z (default: suggested) and set the CMake version."
	@echo "  release-check    Validate CHANGELOG.md, and TAG=vX.Y.Z readiness."
	@echo "  release-notes    Print the release notes for VERSION (default Unreleased)."
	@echo ""
	@echo "Tools:"
	@echo "  doctor   Report host tools, submodules, decomp and disc status."
	@echo ""
	@echo "Variables:"
	@echo "  PRESET=$(PRESET) (native 64-bit playable default)"
	@echo "  RELEASE_PRESET=$(RELEASE_PRESET) (default CPack release preset)"
	@echo "  BOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR)"
	@echo "  DISC=<path>  JOBS=<n>  CHECK=1  CMAKE_ARGS=...  FLAVOR=$(FLAVOR)"

# ------------------------------------------------------------------------------
# Build
# ------------------------------------------------------------------------------
presets:
	@cmake --list-presets
	@echo ""
	@echo "Default PRESET=$(PRESET)."

setup:
	git submodule update --init --recursive

update:
	git pull --ff-only
	git submodule sync --recursive
	git submodule update --init --recursive

decomp-bump:
	git submodule sync -- third_party/bof3-decomp
	git submodule update --init --remote third_party/bof3-decomp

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

pgo:
	rm -rf build/pgo-gen build/pgo-use
	cmake --preset $(RELEASE_PRESET) -B build/pgo-gen -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DBOF3_PGO=GENERATE -DBOF3_PGO_DIR=$(abspath build/pgo-gen/pgo-data) $(CMAKE_ARGS)
	cmake --build build/pgo-gen --target bof3-enhanced $(if $(JOBS),-j $(JOBS))
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy python3 tools/simulate.py --suite frontier,slice --binary build/pgo-gen/bof3-enhanced $(if $(DISC),--disc "$(DISC)") --out build/pgo-gen/train
	cmake --preset $(RELEASE_PRESET) -B build/pgo-use -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DBOF3_PGO=USE -DBOF3_PGO_DIR=$(abspath build/pgo-gen/pgo-data) $(CMAKE_ARGS)
	cmake --build build/pgo-use --target bof3-enhanced bof3-classic $(if $(JOBS),-j $(JOBS))

package:
	$(MAKE) build PRESET=$(PACKAGE_PRESET)
	tools/package.sh $(PACKAGE_DIR) $(FLAVOR)

bof3-classic-psx:
	$(MAKE) -C $(BOF3_DECOMP_DIR) check

# ------------------------------------------------------------------------------
# Release
# ------------------------------------------------------------------------------
changelog:
	@$(GIT_CLIFF) --unreleased --strip all $(if $(SINCE),-- $(SINCE)..HEAD)

release-check:
	$(KACL) verify
ifneq ($(TAG),)
	@v="$(patsubst v%,%,$(TAG))"; base="$${v%%-*}"; \
	if [ "$(CMAKE_VERSION)" != "$$base" ]; then \
		echo "CMakeLists.txt VERSION is $(CMAKE_VERSION); $(TAG) needs $$base (make release-prepare VERSION=$$base)" >&2; exit 1; \
	fi; \
	if [ "$$v" = "$$base" ] && ! $(KACL) get "$$base" >/dev/null 2>&1; then \
		echo "CHANGELOG.md has no [$$base] section (make release-prepare VERSION=$$base)" >&2; exit 1; \
	fi; \
	echo "$(TAG) is ready to tag"
endif

release-notes:
	@$(KACL) get $(or $(VERSION),unreleased) | tail -n +2

release-prepare:
	$(eval NEXT := $(or $(VERSION),$(patsubst v%,%,$(shell $(GIT_CLIFF) --bumped-version 2>/dev/null))))
	$(KACL) release $(NEXT) --modify --auto-link
	perl -pi -e 's/^(project\(bof3-port VERSION )[0-9.]+/$${1}$(NEXT)/' CMakeLists.txt
	$(MAKE) release-check TAG=v$(NEXT)

# ------------------------------------------------------------------------------
# Run & Test
# ------------------------------------------------------------------------------
run: build
	$(BUILD_DIR)/bof3-enhanced $(if $(DISC),--disc "$(DISC)")

test: build
	ctest --preset $(PRESET) --output-on-failure $(if $(JOBS),-j $(JOBS))

# ------------------------------------------------------------------------------
# Quality
# ------------------------------------------------------------------------------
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
	@if command -v glslangValidator >/dev/null 2>&1 && command -v xxd >/dev/null 2>&1; then \
		bash tools/build_shaders.sh --check; \
	fi
	@if command -v ast-grep >/dev/null 2>&1; then \
		ast-grep test --config tools/ast-grep/sgconfig.yml --skip-snapshot-tests && \
		ast-grep scan --config tools/ast-grep/sgconfig.yml --error src/; \
	fi
	$(RUFF) check $(PY_SOURCES)
	@if command -v ripwire >/dev/null 2>&1; then ripwire . --arch=arch_rules.txt; fi
	python3 tools/lint.py --build $(BUILD_DIR) $(if $(JOBS),--jobs $(JOBS))

check:
	$(MAKE) format CHECK=1
	$(MAKE) build
	$(MAKE) lint
	$(MAKE) test
	@if [ -n "$$BOF3_DISC" ] && [ -x $(BUILD_DIR)/bof3-enhanced ]; then $(MAKE) slice; fi

slice: build
	python3 tools/simulate.py --suite slice --binary $(BUILD_DIR)/bof3-enhanced --out $(BUILD_DIR)/observe/slice

sim: build
	python3 tools/simulate.py --suite all --tier quick --binary $(BUILD_DIR)/bof3-enhanced $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/sim

soak: build
	python3 tools/simulate.py --soak-seeds $(or $(SEED),1)..$(or $(SEED),1) --soak-frames $(or $(FRAMES),6000) --binary $(BUILD_DIR)/bof3-enhanced $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/soak

doctor:
	@tools/doctor.sh "$(BOF3_DECOMP_DIR)"

clean:
	rm -rf build
