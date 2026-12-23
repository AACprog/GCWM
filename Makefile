CXX ?= g++
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
WLROOTS_PKG ?= wlroots-0.20

PACKAGES := $(WLROOTS_PKG) wayland-server xkbcommon
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES) 2>/dev/null)
PKG_LIBS = $(shell $(PKG_CONFIG) --libs $(PACKAGES) 2>/dev/null)

GCWM_CPPFLAGS := -DWLR_USE_UNSTABLE -Ibuild/obj $(PKG_CFLAGS)
GCWM_CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic -MMD -MP
CXXFLAGS ?= -O2 -g

BUILD_DIR := build
OBJECT_DIR := $(BUILD_DIR)/obj
TARGET := $(BUILD_DIR)/gcwm
SOURCE_DIR := src/compositor
SOURCES := $(SOURCE_DIR)/main.cpp $(SOURCE_DIR)/server.cpp $(SOURCE_DIR)/ipc.cpp $(SOURCE_DIR)/config.cpp
OBJECTS := $(patsubst $(SOURCE_DIR)/%.cpp,$(OBJECT_DIR)/%.o,$(SOURCES))
DEPS := $(OBJECTS:.o=.d)
LAYER_PROTOCOL := protocols/wlr-layer-shell-unstable-v1.xml
LAYER_PROTOCOL_HEADER := $(OBJECT_DIR)/wlr-layer-shell-unstable-v1-protocol.h

.PHONY: all check check-deps clean install uninstall
.DELETE_ON_ERROR:

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) $^ $(PKG_LIBS) $(LDLIBS) -o $@

$(OBJECT_DIR)/%.o: $(SOURCE_DIR)/%.cpp $(LAYER_PROTOCOL_HEADER) | check-deps $(OBJECT_DIR)
	$(CXX) $(CPPFLAGS) $(GCWM_CPPFLAGS) $(CXXFLAGS) $(GCWM_CXXFLAGS) -c $< -o $@

$(LAYER_PROTOCOL_HEADER): $(LAYER_PROTOCOL) | $(OBJECT_DIR)
	$(WAYLAND_SCANNER) server-header $< $@

$(OBJECT_DIR):
	mkdir -p $@

check-deps:
	@command -v $(WAYLAND_SCANNER) >/dev/null || { \
		echo "Missing build tool: $(WAYLAND_SCANNER)" >&2; \
		exit 1; \
	}
	@$(PKG_CONFIG) --exists $(PACKAGES) || { \
		echo "Missing build dependencies: $(PACKAGES)" >&2; \
		echo "Install wlroots 0.20 development files, wayland-server, and xkbcommon." >&2; \
		exit 1; \
	}

check: $(TARGET)
	@$(TARGET) --help >/dev/null
	@$(TARGET) --version
	@sh -n start-gcwm
	@echo "Basic checks passed"

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(BINDIR)/gcwm
	install -Dm755 start-gcwm $(DESTDIR)$(BINDIR)/start-gcwm

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/gcwm $(DESTDIR)$(BINDIR)/start-gcwm

clean:
	rm -rf $(OBJECT_DIR) $(TARGET)

-include $(DEPS)
