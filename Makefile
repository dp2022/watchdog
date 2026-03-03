# Makefile for Watchdog Daemon
# Supports both x86_64 and ARM architectures (Raspberry Pi)

# Compiler and flags
CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=gnu99
LDFLAGS = 
LIBS = -lglib-2.0 -lgio-2.0 -ldbus-1

# Program name
TARGET = watchdog

# Source files
SOURCES = watchdog.c
OBJECTS = $(SOURCES:.c=.o)

# Installation directories
PREFIX = /usr/local
BINDIR = $(PREFIX)/bin
SYSCONFDIR = /etc
SYSTEMD_DIR = /etc/systemd/system

# Detect architecture
ARCH := $(shell uname -m)

# GLib/GIO flags (using pkg-config)
GLIB_CFLAGS := $(shell pkg-config --cflags glib-2.0 gio-2.0)
GLIB_LIBS := $(shell pkg-config --libs glib-2.0 gio-2.0)

# Architecture-specific optimizations
ifeq ($(ARCH),x86_64)
    CFLAGS += -march=native
else ifeq ($(ARCH),aarch64)
    # ARM 64-bit (Raspberry Pi 4/5)
    CFLAGS += -march=armv8-a
else ifeq ($(ARCH),armv7l)
    # ARM 32-bit (Raspberry Pi 3 and older)
    CFLAGS += -march=armv7-a -mfpu=neon-vfpv4
endif

# Add GLib flags
CFLAGS += $(GLIB_CFLAGS)
LIBS = $(GLIB_LIBS)

# Build modes
.PHONY: all clean install uninstall debug release service

# Default target
all: release

# Release build
release: CFLAGS += -DNDEBUG
release: LDFLAGS += -s 
release: $(TARGET)

# Debug build
debug: CFLAGS += -g -DDEBUG
debug: $(TARGET)

# Main target
$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)
	@echo "Build complete for $(ARCH) architecture"

# Object files
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

# Clean build files
clean:
	rm -f $(OBJECTS) $(TARGET)
	@echo "Clean complete"

# Install program
install: $(TARGET)
	@echo "Installing $(TARGET)..."
	install -D -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	@echo "Creating log directory..."
	mkdir -p /var/log
	@echo "Installation complete"

# Install systemd service
service: install
	@echo "Installing systemd service..."
	@echo "[Unit]" > $(SYSTEMD_DIR)/watchdog.service
	@echo "Description=Watchdog Daemon" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "After=bluetooth.target" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "[Service]" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "Type=forking" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "PIDFile=/run/watchdog.pid" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "ExecStart=$(BINDIR)/$(TARGET) --daemon" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "ExecStop=/bin/kill -TERM \$$MAINPID" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "Restart=on-failure" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "RestartSec=10" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "[Install]" >> $(SYSTEMD_DIR)/watchdog.service
	@echo "WantedBy=multi-user.target" >> $(SYSTEMD_DIR)/watchdog.service
	systemctl daemon-reload
	@echo "Service installed. Use 'systemctl start watchdog' to start"

# Uninstall program
uninstall:
	@echo "Stopping service if running..."
	-systemctl stop watchdog 2>/dev/null || true
	@echo "Removing files..."
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
	rm -f $(SYSTEMD_DIR)/watchdog.service
	rm -f /run/watchdog.pid
	-systemctl daemon-reload 2>/dev/null || true
	@echo "Uninstallation complete"

# Check dependencies
check-deps:
	@echo "Checking dependencies..."
	@command -v pkg-config >/dev/null 2>&1 || { echo "pkg-config is required but not installed."; exit 1; }
	@pkg-config --exists glib-2.0 || { echo "glib-2.0 is required but not installed."; exit 1; }
	@pkg-config --exists gio-2.0 || { echo "gio-2.0 is required but not installed."; exit 1; }
	@pkg-config --exists libdbus-1 || { echo "libdbus-1 is required but not installed."; exit 1; }
	@echo "All dependencies are installed"

# Help target
help:
	@echo "Available targets:"
	@echo "  make              - Build release version"
	@echo "  make debug        - Build debug version"
	@echo "  make clean        - Remove build files"
	@echo "  make install      - Install the program"
	@echo "  make service      - Install as systemd service"
	@echo "  make uninstall    - Remove the program"
	@echo "  make check-deps   - Check for required dependencies"
	@echo "  make help         - Show this help message"
