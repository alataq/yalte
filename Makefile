CC ?= cc
CFLAGS ?= -std=c23 -Wall -Wextra -O2
CPPFLAGS ?= -Isrc
LDFLAGS ?=
LDLIBS ?= -ldl

LAUNCHER := yalte
TUI_BIN := yalte-tui
GUI_BIN := yalte-gui
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
BUILD_DIR := build

REQUIRED_PC_PKGS ?= gtk+-3.0
HAVE_GUI_LIBS := $(shell pkg-config --exists gtk+-3.0 2>/dev/null && echo 1 || echo 0)
GUI_CFLAGS := $(shell pkg-config --cflags gtk+-3.0 2>/dev/null)
GUI_LIBS := $(shell pkg-config --libs gtk+-3.0 2>/dev/null)

SRC := $(filter-out src/gui_gtk.c src/gui_x11.c src/gui_wayland.c src/gui_main.c src/xdg-shell-protocol.c src/xdg-decoration-protocol.c src/launcher.c,$(wildcard src/*.c))
OBJ := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SRC))
DEP := $(OBJ:.o=.d)
UNIT_BIN := $(BUILD_DIR)/test_unit
LIB_OBJ := $(filter-out $(BUILD_DIR)/main.o,$(OBJ))

.PHONY: all clean test native lto install uninstall check-install-deps

ifeq ($(HAVE_GUI_LIBS),1)
ALL_TARGETS := $(LAUNCHER) $(TUI_BIN) $(GUI_BIN)
else
ALL_TARGETS := $(LAUNCHER) $(TUI_BIN)
endif

all: $(ALL_TARGETS)
ifeq ($(HAVE_GUI_LIBS),0)
	@echo "GTK 3 development files not found: building TUI only; yalte will run yalte-tui"
endif

$(LAUNCHER): $(BUILD_DIR)/launcher.o
	$(CC) $(LDFLAGS) -o $@ $< $(LDLIBS)

$(TUI_BIN): $(LIB_OBJ) $(BUILD_DIR)/main.o
	$(CC) $(LDFLAGS) -o $@ $(LIB_OBJ) $(BUILD_DIR)/main.o $(LDLIBS)

GUI_OBJ := $(BUILD_DIR)/gui_main.o $(BUILD_DIR)/gui_gtk.o $(BUILD_DIR)/shellterm.o $(BUILD_DIR)/config.o $(BUILD_DIR)/paths.o

$(GUI_BIN): $(GUI_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(GUI_OBJ) $(GUI_LIBS) $(LDLIBS)

$(BUILD_DIR)/gui_main.o: src/gui_main.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/gui_gtk.o: src/gui_gtk.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GUI_CFLAGS) -MMD -MP -c $< -o $@

$(UNIT_BIN): tests/test_unit.c $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/test_unit.c $(LIB_OBJ) $(LDFLAGS) $(LDLIBS)

test: $(LAUNCHER) $(TUI_BIN) $(UNIT_BIN)
	./$(UNIT_BIN)
	python3 tests/test_pty.py

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

native:
	$(MAKE) clean
	$(MAKE) CFLAGS="-std=c23 -Wall -Wextra -O3 -march=native -flto" LDFLAGS="-flto" all

lto:
	$(MAKE) clean
	$(MAKE) CFLAGS="-std=c23 -Wall -Wextra -O3 -flto" LDFLAGS="-flto" all

check-install-deps:
	@if ! command -v pkg-config >/dev/null 2>&1; then \
		echo "ERROR: pkg-config is required to verify and install YALTE dependencies" >&2; exit 1; \
	fi; \
	missing=""; \
	for pkg in $(REQUIRED_PC_PKGS); do \
		if ! pkg-config --exists "$$pkg"; then missing="$$missing $$pkg"; fi; \
	done; \
	if [ -n "$$missing" ]; then \
		echo "ERROR: missing required packages:$$missing" >&2; \
		echo "Install the GTK 3 development package and retry:" >&2; \
		echo "  Debian/Ubuntu: sudo apt install libgtk-3-dev pkg-config" >&2; \
		echo "  Fedora/RHEL:   sudo dnf install gtk3-devel pkg-config" >&2; \
		echo "  Arch:          sudo pacman -S gtk3 pkgconf" >&2; \
		echo "  openSUSE:      sudo zypper install gtk3-devel pkg-config" >&2; \
		echo "  Alpine:        sudo apk add gtk+3.0-dev pkgconf" >&2; \
		exit 1; \
	fi

install: check-install-deps all
	@test -x "$(GUI_BIN)" || { echo "ERROR: $(GUI_BIN) was not built" >&2; exit 1; }
	@install -d "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(DATADIR)/applications" "$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps"
	@install -m 0755 $(LAUNCHER) "$(DESTDIR)$(BINDIR)/$(LAUNCHER)"
	@install -m 0755 $(TUI_BIN) "$(DESTDIR)$(BINDIR)/$(TUI_BIN)"
	@install -m 0755 $(GUI_BIN) "$(DESTDIR)$(BINDIR)/$(GUI_BIN)"
	@sed 's|@BINDIR@|$(BINDIR)|g' yalte.desktop.in > "$(DESTDIR)$(DATADIR)/applications/yalte.desktop"
	@chmod 0644 "$(DESTDIR)$(DATADIR)/applications/yalte.desktop"
	@install -m 0644 yalte.svg "$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/yalte.svg"
	@DE="$${XDG_CURRENT_DESKTOP:-$${XDG_SESSION_DESKTOP:-$${DESKTOP_SESSION:-unknown}}}"; \
	DE_LC=$$(printf '%s' "$$DE" | tr '[:upper:]' '[:lower:]'); \
	echo "Installed YALTE for desktop environment: $$DE"; \
	if command -v update-desktop-database >/dev/null 2>&1; then update-desktop-database "$(DESTDIR)$(DATADIR)/applications" >/dev/null 2>&1 || true; fi; \
	if command -v gtk-update-icon-cache >/dev/null 2>&1; then gtk-update-icon-cache -q -t -f "$(DESTDIR)$(DATADIR)/icons/hicolor" >/dev/null 2>&1 || true; fi; \
	if command -v gtk4-update-icon-cache >/dev/null 2>&1; then gtk4-update-icon-cache -q -t -f "$(DESTDIR)$(DATADIR)/icons/hicolor" >/dev/null 2>&1 || true; fi; \
	if command -v update-icon-caches >/dev/null 2>&1; then update-icon-caches "$(DESTDIR)$(DATADIR)/icons/hicolor" >/dev/null 2>&1 || true; fi; \
	case "$$DE_LC" in \
		*kde*|*plasma*|*lxqt*) \
			if command -v kbuildsycoca6 >/dev/null 2>&1; then kbuildsycoca6 >/dev/null 2>&1 || true; \
			elif command -v kbuildsycoca5 >/dev/null 2>&1; then kbuildsycoca5 >/dev/null 2>&1 || true; fi;; \
		*lxde*) \
			if command -v lxpanelctl >/dev/null 2>&1; then lxpanelctl restart >/dev/null 2>&1 || true; fi;; \
	esac; \
	if command -v xdg-desktop-menu >/dev/null 2>&1; then xdg-desktop-menu forceupdate >/dev/null 2>&1 || true; fi; \
	echo "Refreshed desktop menu/icon caches (GNOME, KDE, XFCE, MATE, Cinnamon, LXDE, LXQt, Budgie, Pantheon, etc.)"

uninstall:
	@rm -f "$(DESTDIR)$(BINDIR)/$(LAUNCHER)" "$(DESTDIR)$(BINDIR)/$(TUI_BIN)" "$(DESTDIR)$(BINDIR)/$(GUI_BIN)"
	@rm -f "$(DESTDIR)$(DATADIR)/applications/yalte.desktop"
	@rm -f "$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/yalte.svg"
	@echo "Uninstalled YALTE"

clean:
	rm -rf $(BUILD_DIR) $(LAUNCHER) $(TUI_BIN) $(GUI_BIN)

-include $(DEP)
