# Makefile for SMARboM PEI2CSV_Converter
# Supports cross-compilation for Windows x86_64 via MinGW-w64 GCC on Linux
# as well as native Linux compilation with GCC.

SRC          := SMARboM_PEI2CSV_Converter.cpp
WIN_TARGET   := SMARboM_PEI2CSV_Converter.exe
LINUX_TARGET := SMARboM_PEI2CSV_Converter

MINGW_CXX    ?= x86_64-w64-mingw32-g++
LINUX_CXX    ?= g++

CXXFLAGS     := -std=c++17 -O2 -Wall -Wextra -Wpedantic
WIN_LDFLAGS  := -static -static-libgcc -static-libstdc++

.PHONY: all windows linux clean

# Default target builds the standalone Windows executable
windows: $(WIN_TARGET)

all: $(WIN_TARGET) $(LINUX_TARGET)

linux: $(LINUX_TARGET)

$(WIN_TARGET): $(SRC)
	$(MINGW_CXX) $(CXXFLAGS) $(WIN_LDFLAGS) -o $@ $<

$(LINUX_TARGET): $(SRC)
	$(LINUX_CXX) $(CXXFLAGS) -o $@ $<

clean:
	rm -f $(WIN_TARGET) $(LINUX_TARGET)
