CXX      ?= clang++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -march=armv8.4-a
UNAME    := $(shell uname -s)
ifeq ($(UNAME),Darwin)
CXXFLAGS += -arch arm64
endif
LDLIBS   := $(if $(filter Linux,$(UNAME)),-pthread,)

ordering_cost: ordering_cost.cpp
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDLIBS)

# Windows on ARM: make win MINGW=/path/to/llvm-mingw/bin
MINGW ?=
win: ordering_cost.cpp
	@test -n "$(MINGW)" || { echo "set MINGW=/path/to/llvm-mingw/bin"; exit 1; }
	@mkdir -p ../windows/bin
	$(MINGW)/aarch64-w64-mingw32-clang++ -std=c++20 -O2 -Wall -Wextra -march=armv8.4-a -static \
	  -o ../windows/bin/ordering_cost_arm64.exe $<

clean:
	rm -f ordering_cost
.PHONY: win clean
