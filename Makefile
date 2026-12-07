# The port's make verbs; `make` lists them. BOF3_DECOMP_DIR is a configured, built decomp
# checkout; without one, build and check cover the port's layers and tests only.
PRESET ?= linux-x86
BUILD_DIR ?= build/i686
BOF3_DECOMP_DIR ?= $(abspath ../bof3/decomp)
JOBS ?= 6

CPP_SOURCES = $(shell git ls-files 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' 'cmake/*.h' | grep -v '^src/sdk/psyq37/')
CMAKE_SOURCES = CMakeLists.txt cmake/game.cmake
PY_SOURCES = tools
MD_SOURCES = README.md CONTRIBUTING.md CHANGELOG.md docs/*.md docs/dev/*.md
CLANG_FORMAT = uvx --quiet clang-format@20.1.8
GERSEMI = uvx --quiet gersemi@0.17.1 --definitions cmake/game.cmake
RUFF = uvx --quiet ruff@0.8.6
MDFORMAT = uvx --quiet --with mdformat-gfm==0.4.1 mdformat@0.7.21

.DEFAULT_GOAL := help
.PHONY: help setup build run test check slice format lint missing shims hacks survey soak diff doctor clean

help: ## List the verbs.
	@grep -E '^[a-z-]+:.*## ' $(MAKEFILE_LIST) | awk -F ':.*## ' '{printf "  %-8s %s\n", $$1, $$2}'
	@echo "Variables: DISC=<.cue or extracted folder> BOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) CHECK=1 (format: verify only)"

setup: ## Fetch PsyZ, SDL3, toml++ and minicoro at their pinned commits.
	tools/bootstrap.sh

$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR)

build: $(BUILD_DIR)/build.ninja ## Build the port (and the game when the decomp is built).
	cmake --build $(BUILD_DIR) -j $(JOBS)

run: build ## Run the game: DISC=<.cue or extracted folder> (else beside bof3, the folder, bof3.toml).
	$(BUILD_DIR)/bof3 $(if $(DISC),--disc "$(DISC)")

test: build ## Run the tests that need no game data.
	ctest --test-dir $(BUILD_DIR) --output-on-failure

check: ## The gate: format, build, lint, tests, and the slice when BOF3_DISC is set.
	$(MAKE) format CHECK=1
	$(MAKE) build
	$(MAKE) lint
	$(MAKE) test
	@if [ -f $(BUILD_DIR)/gen/probe.json ]; then $(MAKE) shims CHECK=1; fi
	@if [ -n "$$BOF3_DISC" ] && [ -x $(BUILD_DIR)/bof3 ]; then $(MAKE) slice; \
	else echo "check: slice skipped (needs a built game and BOF3_DISC=<your .cue>)"; fi

slice: build ## Boot to the title on your disc (BOF3_DISC=.cue, BOF3_TREE=folder) and compare it.
	BUILD_DIR=$(BUILD_DIR) tools/slice.sh

format: ## Format C++, CMake, Python and Markdown; CHECK=1 verifies and lints instead.
ifeq ($(CHECK),1)
	$(CLANG_FORMAT) --dry-run --Werror $(CPP_SOURCES)
	$(GERSEMI) --check $(CMAKE_SOURCES)
	$(RUFF) format --check $(PY_SOURCES)
	$(RUFF) check $(PY_SOURCES)
	$(MDFORMAT) --check --wrap 100 $(MD_SOURCES)
else
	$(CLANG_FORMAT) -i $(CPP_SOURCES)
	$(GERSEMI) -i $(CMAKE_SOURCES)
	$(RUFF) format $(PY_SOURCES)
	$(RUFF) check --fix $(PY_SOURCES)
	$(MDFORMAT) --wrap 100 $(MD_SOURCES)
endif

lint: $(BUILD_DIR)/build.ninja ## Run clang-tidy over the port's sources (needs a configured build).
	python3 tools/lint.py --build $(BUILD_DIR) --jobs $(JOBS)

missing: build ## List the game functions with no native body yet (needs DISC or a found disc).
	$(BUILD_DIR)/bof3 --list-missing $(if $(DISC),--disc "$(DISC)")

shims: build ## Rewrite cmake/unit_fixes.toml from the compiler's errors; CHECK=1 fails if stale.
	python3 tools/shim_units.py --build $(BUILD_DIR) $(if $(filter 1,$(CHECK)),--check)

hacks: build ## Rewrite the hack table in docs/status.md from the build and the last slice log.
	python3 tools/hacks.py --build $(BUILD_DIR) --log $(BUILD_DIR)/cue.log --write docs/status.md

survey: build ## Write build/survey/DECOMP-FIXES.md: what only the decomp can change.
	python3 tools/survey.py fixes --build $(BUILD_DIR) --out build/survey/DECOMP-FIXES.md

soak: build ## Run seeds of random input headless until stopped; failures in build/observe/soak.
	tools/soak.sh "$(DISC)" $(or $(SEED),1) $(or $(FRAMES),6000)

diff: build ## Differential test: FUNC=Name [N=call] [SEED=s]; native vs retail MIPS from one state.
	cargo build -q --release --manifest-path tools/reference/Cargo.toml --target-dir build/reference
	$(BUILD_DIR)/bof3 --disc "$(DISC)" --headless --out build/observe/diff-$(FUNC) \
		--diff $(FUNC):$(or $(N),1) $(if $(SEED),--seed $(SEED)) --frames $(or $(FRAMES),6000); \
	build/reference/release/difftest build/observe/diff-$(FUNC)/diff-before.bin \
		$$(ls build/observe/diff-$(FUNC)/diff-after.bin 2>/dev/null)

doctor: ## Report the host tools, the decomp and the disc.
	@tools/doctor.sh "$(BOF3_DECOMP_DIR)"

clean: ## Remove the build folder.
	rm -rf build
