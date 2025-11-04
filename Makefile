# Makefile for Battery Bar with System Tray Support
# Based on gBar's SNI implementation

CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -march=x86-64-v2 -mtune=generic
LDFLAGS=-Wl,-z,x86-64-v2 -Wl,--no-as-needed
LIBS = `pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0 gio-2.0 dbusmenu-gtk3-0.4 json-c` -lm

# Source files
SOURCES = battery-bar.c tray-apps.c wifi-module.c temp-module.c volume-module.c brightness-module.c bluetooth-module.c window-module.c
TARGET = elysiaos-bar

# Default target
all: $(TARGET)

# Build the battery bar
$(TARGET): $(SOURCES)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $(TARGET) $(SOURCES) $(LIBS)
	@echo "Fixing x86-64 ISA level requirements..."
	@objcopy --remove-section=.note.gnu.property $@
	@echo "Binary is now compatible with x86-64-v2 CPUs"

# Clean build files
clean:
	rm -f $(TARGET)

# Install (optional)
install: $(TARGET)
	cp $(TARGET) /usr/local/bin/

# Uninstall
uninstall:
	rm -f /usr/local/bin/$(TARGET)

# Debug build
debug: CFLAGS += -g -DDEBUG
debug: $(TARGET)

.PHONY: all clean install uninstall debug
