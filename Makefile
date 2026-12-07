# The port's make verbs; `make` lists them. BOF3_DECOMP_DIR is a configured, built decomp
# checkout; without one, build and check cover the port's layers and tests only.
CROSS ?= cross/i686-linux.ini
CCACHE = $(if $(shell command -v ccache),$(if $(filter cross/i686-linux.ini,$(CROSS)),cross/i686-linux-ccache.ini))
BUILD_DIR ?= build/meson
BOF3_DECOMP_DIR ?= $(abspath ../bof3/decomp)
JOBS ?=

CPP_SOURCES = $(shell git ls-files 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h')
MESON_SOURCES = $(shell git ls-files '*meson.build' meson.options)
PY_SOURCES = tools
MD_SOURCES = README.md CONTRIBUTING.md CHANGELOG.md docs/*.md
CLANG_FORMAT = uvx --quiet clang-format@20.1.8
RUFF = uvx --quiet ruff@0.8.6
MDFORMAT = uvx --quiet --with mdformat-gfm==0.4.1 mdformat@0.7.21

.DEFAULT_GOAL := help
.PHONY: update-decomp help setup build debug release run test check slice format lint missing shims hacks survey soak diff decomp-bump doctor clean

help: ## List the verbs.
	@grep -E '^[a-z-]+:.*## ' $(MAKEFILE_LIST) | awk -F ':.*## ' '{printf "  %-8s %s\n", $$1, $$2}'
	@echo "Variables: DISC=<.cue or extracted folder> BOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) CHECK=1 (format: verify only)"

setup: ## Fetch PsyZ, SDL3, toml++ and minicoro at their pinned commits.
	tools/bootstrap.sh

$(BUILD_DIR)/build.ninja:
	meson setup $(BUILD_DIR) $(SETUP_ARGS) $(foreach f,$(CROSS) $(CCACHE),--cross-file $(f)) -Ddecomp_dir=$(BOF3_DECOMP_DIR)

build: $(BUILD_DIR)/build.ninja ## Build the port (and the game when the decomp is built).
	ninja -C $(BUILD_DIR) $(if $(JOBS),-j $(JOBS))

debug: ## Build build/debug: optimised with debug info, for gdb and addr2line.
	$(MAKE) build BUILD_DIR=build/debug

release: ## Build build/release: -O3, stripped, symbols in bof3.debug, libstdc++ and libgcc linked in.
	$(MAKE) build BUILD_DIR=build/release SETUP_ARGS="--buildtype=release -Ddebug=true"
	cd build/release/src/app && objcopy --only-keep-debug bof3 bof3.debug && strip --strip-unneeded bof3 && objcopy --add-gnu-debuglink=bof3.debug bof3

run: build ## Run the game: DISC=<.cue or extracted folder> (else beside bof3, the folder, bof3.toml).
	$(BUILD_DIR)/src/app/bof3 $(if $(DISC),--disc "$(DISC)")

test: build ## Run the tests that need no game data.
	meson test -C $(BUILD_DIR) --print-errorlogs $(if $(JOBS),--num-processes $(JOBS))

check: ## The gate: format, build, lint, tests, and the slice when BOF3_DISC is set.
	$(MAKE) format CHECK=1
	$(MAKE) build
	$(MAKE) lint
	$(MAKE) test
	@if [ -n "$$BOF3_DISC" ] && [ -x $(BUILD_DIR)/src/app/bof3 ]; then $(MAKE) slice; \
	else echo "check: slice skipped (needs a built game and BOF3_DISC=<your .cue>)"; fi

slice: build ## Boot to the title on your disc (BOF3_DISC=.cue, BOF3_TREE=folder) and compare it.
	BUILD_DIR=$(BUILD_DIR) tools/slice.sh

format: ## Format C++, Meson, Python and Markdown; CHECK=1 verifies and lints instead.
ifeq ($(CHECK),1)
	$(CLANG_FORMAT) --dry-run --Werror $(CPP_SOURCES)
	meson format --check-only $(MESON_SOURCES)
	$(RUFF) format --check $(PY_SOURCES)
	$(RUFF) check $(PY_SOURCES)
	$(MDFORMAT) --check --wrap 100 $(MD_SOURCES)
else
	$(CLANG_FORMAT) -i $(CPP_SOURCES)
	meson format --inplace $(MESON_SOURCES)
	$(RUFF) format $(PY_SOURCES)
	$(RUFF) check --fix $(PY_SOURCES)
	$(MDFORMAT) --wrap 100 $(MD_SOURCES)
endif

lint: $(BUILD_DIR)/build.ninja ## Run clang-tidy over the port's sources (needs a configured build).
	python3 tools/gen.py lint --build $(BUILD_DIR) $(if $(JOBS),--jobs $(JOBS))

missing: build ## List the game functions with no native body yet (needs DISC or a found disc).
	$(BUILD_DIR)/src/app/bof3 --list-missing $(if $(DISC),--disc "$(DISC)")

shims: build ## Rewrite src/game/unit_fixes.toml from the compiler's errors; CHECK=1 fails if stale.
	python3 tools/gen.py shims --build $(BUILD_DIR) $(if $(filter 1,$(CHECK)),--check)

hacks: build ## Rewrite the hack table in docs/status.md from the build and the last slice log.
	python3 tools/gen.py hacks --build $(BUILD_DIR) --log $(BUILD_DIR)/cue.log --write docs/status.md

survey: build ## Write build/survey/DECOMP-FIXES.md: what only the decomp can change.
	python3 tools/gen.py survey fixes --build $(BUILD_DIR) --out build/survey/DECOMP-FIXES.md

soak: build ## Run seeds of random input headless until stopped; failures in build/observe/soak.
	tools/soak.sh "$(DISC)" $(or $(SEED),1) $(or $(FRAMES),6000)

diff: build ## Differential test: FUNC=Name [N=call] [SEED=s]; native vs retail MIPS from one state.
	cargo build -q --release --manifest-path tools/reference/Cargo.toml --target-dir build/reference
	$(BUILD_DIR)/src/app/bof3 --disc "$(DISC)" --headless --out build/observe/diff-$(FUNC) \
		--diff $(FUNC):$(or $(N),1) $(if $(SEED),--seed $(SEED)) --frames $(or $(FRAMES),6000); \
	build/reference/release/difftest build/observe/diff-$(FUNC)/diff-before.bin \
		$$(ls build/observe/diff-$(FUNC)/diff-after.bin 2>/dev/null)

update-decomp: ## Follow the decomp's public main: pin, rebuild, check, soak, then PR (needs BOF3_DISC).
	tools/decomp_bump.sh $(BOF3_DECOMP_DIR)

decomp-bump: update-decomp ## Alias of update-decomp, kept for a week.

doctor: ## Report the host tools, the decomp and the disc.
	@tools/doctor.sh "$(BOF3_DECOMP_DIR)"

clean: ## Remove the build folder.
	rm -rf build
