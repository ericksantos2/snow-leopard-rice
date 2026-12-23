.PHONY: all build build-cpp build-c build-rust build-wayfire-plugins package package-assets install-local clean help

DIST_DIR ?= dist

all: build

help:
	@echo "Alvos disponíveis:"
	@echo "  make build                 - Compila tudo (C++, C, Rust e plugins Wayfire) em ./dist/"
	@echo "  make build-cpp             - Compila apenas os binários C++"
	@echo "  make build-c               - Compila apenas os utilitários C"
	@echo "  make build-rust            - Compila apenas snowleopard-settings (Rust)"
	@echo "  make build-wayfire-plugins - Compila apenas os 4 plugins customizados do Wayfire"
	@echo "  make package               - Gera ./release/snowleopard-prebuilt-linux-$$(uname -m).tar.gz"
	@echo "  make package-assets        - Gera ./release/snowleopard-icons-cursors.tar.xz (para tag assets-v1)"
	@echo "  make install-local         - Instala usando os binários compilados em ./dist/"
	@echo "  make clean                 - Remove ./dist, ./release e ./src/snowleopard-settings/target"

build:
	./scripts/build-all.sh --out "$(DIST_DIR)"

build-cpp:
	./scripts/build-all.sh --out "$(DIST_DIR)" --only dock,downloads-fan,launchpad,mission-control,spotlight,wallpaper,wf-bar-tools

build-c:
	./scripts/build-all.sh --out "$(DIST_DIR)" --only tooltip-guard,wf-click

build-rust:
	./scripts/build-all.sh --out "$(DIST_DIR)" --only settings

build-wayfire-plugins:
	./scripts/build-all.sh --out "$(DIST_DIR)" --only wayfire-plugins

package:
	./scripts/package-release.sh --dist "$(DIST_DIR)"

package-assets:
	./scripts/package-release.sh --assets-only

install-local:
	./install.sh --local "$(DIST_DIR)"

clean:
	rm -rf "$(DIST_DIR)" release src/snowleopard-settings/target
