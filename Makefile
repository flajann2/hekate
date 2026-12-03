# Hekate convenience Makefile.
#
# CMakeLists.txt is the single source of truth for the version number:
#   project(hekate VERSION x.y.z ...)
# `make sync-version` copies it into include/hekate/version.h and
# conanfile.py; the bump-* targets change it there first, then sync.
#
# Run `make` or `make help` for the list of targets.

SHELL := /bin/sh
.DEFAULT_GOAL := help

# ---------------------------------------------------------------- settings
BUILD_TYPE ?= Debug
BUILD_DIR  ?= build/$(shell echo $(BUILD_TYPE) | tr A-Z a-z)
PREFIX     ?= /usr/local
JOBS       ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
CMAKE      ?= cmake
CTEST      ?= ctest
GENERATOR  ?= $(if $(shell command -v ninja 2>/dev/null),Ninja,Unix Makefiles)
CMAKE_ARGS ?=
REMOTES    ?= $(shell git remote 2>/dev/null)
DIST_DIR   ?= dist

# --------------------------------------------------------------- versioning
VERSION_FILE := include/hekate/version.h
CONAN_FILE   := conanfile.py

VERSION := $(shell sed -n 's/^project.hekate VERSION \([0-9]*\.[0-9]*\.[0-9]*\).*/\1/p' CMakeLists.txt)
MAJOR   := $(word 1,$(subst ., ,$(VERSION)))
MINOR   := $(word 2,$(subst ., ,$(VERSION)))
PATCH   := $(word 3,$(subst ., ,$(VERSION)))
TAG     := v$(VERSION)

ifeq ($(VERSION),)
$(error Could not read the version from CMakeLists.txt (expected 'project(hekate VERSION x.y.z ...)'))
endif

# sed -i that works with both GNU and BSD sed
SED_I = sed -i.bak $(1) $(2) && rm -f $(2).bak

.PHONY: help version sync-version check-version bump-patch bump-minor bump-major \
        configure build test examples run-examples debug release-build sanitize clang \
        format format-check tidy docs install uninstall package conan \
        tag publish release clean distclean

help: ## Show this help
	@echo "Hekate $(VERSION)  (BUILD_TYPE=$(BUILD_TYPE), BUILD_DIR=$(BUILD_DIR))"
	@echo
	@grep -E '^[a-zA-Z_-]+:.*## ' $(MAKEFILE_LIST) | \
	  awk 'BEGIN {FS = ":.*## "}; {printf "  %-15s %s\n", $$1, $$2}'
	@echo
	@echo "Variables: BUILD_TYPE=Debug|Release  PREFIX=$(PREFIX)  JOBS=$(JOBS)"
	@echo "           CMAKE_ARGS='...'  REMOTES='$(REMOTES)'"

# ---------------------------------------------------------------- version

version: ## Show the version in CMakeLists.txt and in each file that copies it
	@echo "CMakeLists.txt  $(VERSION)"
	@printf "version.h       "; sed -n 's/^#define HEKATE_VERSION "\(.*\)"/\1/p' $(VERSION_FILE)
	@printf "conanfile.py    "; sed -n 's/^ *version = "\(.*\)"/\1/p' $(CONAN_FILE)

sync-version: ## Copy the CMakeLists.txt version into version.h and conanfile.py
	@$(call SED_I,\
	  -e 's/^#define HEKATE_VERSION_MAJOR .*/#define HEKATE_VERSION_MAJOR $(MAJOR)/' \
	  -e 's/^#define HEKATE_VERSION_MINOR .*/#define HEKATE_VERSION_MINOR $(MINOR)/' \
	  -e 's/^#define HEKATE_VERSION_PATCH .*/#define HEKATE_VERSION_PATCH $(PATCH)/' \
	  -e 's/^#define HEKATE_VERSION ".*"/#define HEKATE_VERSION "$(VERSION)"/',\
	  $(VERSION_FILE))
	@$(call SED_I,-e 's/^\( *version = \)".*"/\1"$(VERSION)"/',$(CONAN_FILE))
	@echo "Version set to $(VERSION) in $(VERSION_FILE) and $(CONAN_FILE)"

check-version: ## Fail if version.h or conanfile.py differ from CMakeLists.txt
	@h=$$(sed -n 's/^#define HEKATE_VERSION "\(.*\)"/\1/p' $(VERSION_FILE)); \
	 c=$$(sed -n 's/^ *version = "\(.*\)"/\1/p' $(CONAN_FILE)); \
	 if [ "$$h" != "$(VERSION)" ] || [ "$$c" != "$(VERSION)" ]; then \
	   echo "Version mismatch: CMakeLists.txt=$(VERSION) version.h=$$h conanfile.py=$$c"; \
	   echo "Run 'make sync-version'."; exit 1; \
	 fi; echo "Versions agree: $(VERSION)"

define bump
	@$(call SED_I,-e 's/^\(project.hekate VERSION \)[0-9.]*/\1$(1)/',CMakeLists.txt)
	@echo "CMakeLists.txt: $(VERSION) -> $(1)"
	@$(MAKE) --no-print-directory sync-version
endef

bump-patch: ## Increase the patch number (x.y.Z) and sync
	$(call bump,$(MAJOR).$(MINOR).$(shell echo $$(($(PATCH)+1))))

bump-minor: ## Increase the minor number (x.Y.0) and sync
	$(call bump,$(MAJOR).$(shell echo $$(($(MINOR)+1))).0)

bump-major: ## Increase the major number (X.0.0) and sync
	$(call bump,$(shell echo $$(($(MAJOR)+1))).0.0)

# ------------------------------------------------------------------ build

configure: ## Configure CMake in BUILD_DIR
	$(CMAKE) -S . -B $(BUILD_DIR) -G "$(GENERATOR)" \
	  -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) -DHEKATE_WARNINGS_AS_ERRORS=ON \
	  -DCMAKE_INSTALL_PREFIX=$(PREFIX) $(CMAKE_ARGS)

build: configure ## Build the tests and examples
	$(CMAKE) --build $(BUILD_DIR) -j $(JOBS)

test: build ## Build and run the tests
	$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure -j $(JOBS)

examples: build ## Build the examples

run-examples: build ## Build and run every example with its built-in demo
	@echo "===== simple";      $(BUILD_DIR)/examples/simple hello world
	@echo "===== subcommands"; $(BUILD_DIR)/examples/subcommands
	@echo "===== defaults";    $(BUILD_DIR)/examples/defaults

debug: ## Build and test in Debug
	@$(MAKE) --no-print-directory test BUILD_TYPE=Debug

release-build: ## Build and test in Release
	@$(MAKE) --no-print-directory test BUILD_TYPE=Release

sanitize: ## Build and test with AddressSanitizer + UBSan
	@$(MAKE) --no-print-directory test BUILD_DIR=build/sanitize \
	  CMAKE_ARGS="-DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all' $(CMAKE_ARGS)"

clang: ## Build and test with clang++ and libc++
	@$(MAKE) --no-print-directory test BUILD_DIR=build/clang \
	  CMAKE_ARGS="-DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-stdlib=libc++ $(CMAKE_ARGS)"

# ---------------------------------------------------------------- quality

SOURCES = $(shell git ls-files 'include/*' 'tests/*.cpp' 'examples/*.cpp' 'examples/*.hpp' 2>/dev/null | grep -v '\.syntastic')

format: ## Reformat sources with clang-format
	clang-format -i $(SOURCES)

format-check: ## Fail if any source is not clang-formatted
	clang-format --dry-run --Werror $(SOURCES)

tidy: configure ## Run clang-tidy over the tests and examples
	clang-tidy -p $(BUILD_DIR) $(filter %.cpp,$(SOURCES))

docs: ## Build the Doxygen API docs (needs doxygen)
	$(CMAKE) -S . -B build/docs -G "$(GENERATOR)" -DHEKATE_ENABLE_DOCS=ON \
	  -DHEKATE_ENABLE_TESTS=OFF -DHEKATE_ENABLE_EXAMPLES=OFF
	$(CMAKE) --build build/docs --target doc
	@echo "Docs in build/docs/docs/doxygen-docs/html/index.html"

# ------------------------------------------------------------- deployment

install: configure ## Install headers and CMake package files to PREFIX
	$(CMAKE) --install $(BUILD_DIR) --prefix $(PREFIX)

uninstall: ## Remove what 'make install' installed
	@if [ -f $(BUILD_DIR)/install_manifest.txt ]; then \
	  xargs rm -fv < $(BUILD_DIR)/install_manifest.txt; \
	else echo "No install manifest in $(BUILD_DIR); nothing to do."; fi

package: check-version configure ## Make dist/hekate-VERSION.tar.gz (installed tree)
	@rm -rf $(DIST_DIR)/stage
	$(CMAKE) --install $(BUILD_DIR) --prefix $(DIST_DIR)/stage/hekate-$(VERSION)
	tar -C $(DIST_DIR)/stage -czf $(DIST_DIR)/hekate-$(VERSION).tar.gz hekate-$(VERSION)
	git archive --format=tar.gz --prefix=hekate-$(VERSION)/ \
	  -o $(DIST_DIR)/hekate-$(VERSION)-src.tar.gz HEAD
	@rm -rf $(DIST_DIR)/stage
	@echo "Built $(DIST_DIR)/hekate-$(VERSION).tar.gz and -src.tar.gz"

conan: check-version ## Create the Conan package in the local cache
	conan create . --build=missing

tag: check-version ## Create git tag vVERSION (working tree must be clean)
	@if [ -n "$$(git status --porcelain)" ]; then \
	  echo "Working tree not clean; commit first."; exit 1; fi
	@if git rev-parse -q --verify "refs/tags/$(TAG)" >/dev/null; then \
	  echo "Tag $(TAG) already exists."; exit 1; fi
	git tag -a $(TAG) -m "Hekate $(VERSION)"
	@echo "Tagged $(TAG)"

publish: ## Push the current branch and tag vVERSION to every remote (REMOTES)
	@for r in $(REMOTES); do \
	  echo "===== $$r"; \
	  git push $$r HEAD && git push $$r $(TAG) || exit 1; \
	done

release: check-version test tag ## Run the tests, then tag vVERSION
	@echo "Release $(TAG) is ready. Run 'make publish' to push it."

# ---------------------------------------------------------------- cleanup

clean: ## Remove the build directory for BUILD_TYPE
	rm -rf $(BUILD_DIR)

distclean: ## Remove all build output and dist/
	rm -rf build $(DIST_DIR)
