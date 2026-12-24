.PHONY: all build build-shell build-cpp build-c build-rust build-wayfire-plugins package package-assets release install-local clean help

DIST_DIR ?= dist

all: build

help:
	@echo "Alvos disponíveis:"
	@echo "  make build                 - Compila tudo (C++, C, Rust e plugins Wayfire) em ./dist/"
	@echo "  make build-shell           - Compila apenas o daemon unificado snowleopard-shell"
	@echo "  make build-cpp             - Compila apenas os binários C++ (shell, spotlight, wf-bar-tools)"
	@echo "  make build-c               - Compila apenas os utilitários C"
	@echo "  make build-rust            - Compila apenas snowleopard-settings (Rust)"
	@echo "  make build-wayfire-plugins - Compila apenas os 4 plugins customizados do Wayfire"
	@echo "  make package               - Gera ./release/snowleopard-prebuilt-linux-$$(uname -m).tar.gz"
	@echo "  make package-assets        - Gera ./release/snowleopard-icons-cursors.tar.xz (para tag assets-v1)"
	@echo "  make release TAG=v1.1.1    - Faz push e publica Release no GitHub via gh (use BUILD=1 para recompilar)"
	@echo "  make install-local         - Instala usando os binários compilados em ./dist/"
	@echo "  make clean                 - Remove ./dist, ./release e ./src/snowleopard-settings/target"

build:
	./scripts/build-all.sh --out "$(DIST_DIR)"

build-shell:
	./scripts/build-all.sh --out "$(DIST_DIR)" --only shell

build-cpp:
	./scripts/build-all.sh --out "$(DIST_DIR)" --only shell,spotlight,wf-bar-tools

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

release:
	@test -n "$(TAG)" || (echo "Uso: make release TAG=v1.1.1 [BUILD=1]" >&2; exit 1)
	./scripts/publish-release.sh "$(TAG)" $(if $(filter 1,$(BUILD)),--build,)

install-local:
	./install.sh --local "$(DIST_DIR)"

clean:
	rm -rf "$(DIST_DIR)" release src/snowleopard-settings/target
