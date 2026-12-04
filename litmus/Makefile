CXX      ?= clang++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra
UNAME    := $(shell uname -s)
.DEFAULT_GOAL := all

ifeq ($(UNAME),Darwin)
# macOS: native arm64 + x86_64 (Rosetta 2) builds.
BINS = mp_arm64_relaxed mp_x86_64_relaxed mp_arm64_acqrel mp_x86_64_acqrel

mp_arm64_relaxed: mp.cpp
	$(CXX) $(CXXFLAGS) -arch arm64  -DORDER_RELAXED -o $@ $<
mp_x86_64_relaxed: mp.cpp
	$(CXX) $(CXXFLAGS) -arch x86_64 -DORDER_RELAXED -o $@ $<
mp_arm64_acqrel: mp.cpp
	$(CXX) $(CXXFLAGS) -arch arm64  -DORDER_ACQREL  -o $@ $<
mp_x86_64_acqrel: mp.cpp
	$(CXX) $(CXXFLAGS) -arch x86_64 -DORDER_ACQREL  -o $@ $<
OBJDUMP = objdump -d --no-show-raw-insn
else
# Linux (aarch64, e.g. Oryon): native builds only. Works with g++ or clang++.
BINS = mp_relaxed mp_acqrel
LDLIBS = -pthread

mp_relaxed: mp.cpp
	$(CXX) $(CXXFLAGS) -DORDER_RELAXED -o $@ $< $(LDLIBS)
mp_acqrel: mp.cpp
	$(CXX) $(CXXFLAGS) -DORDER_ACQREL  -o $@ $< $(LDLIBS)
OBJDUMP = objdump -d --no-show-raw-insn -C
endif

all: $(BINS) asm

# Dump asm and count dmb inside writer/reader windows (must be 0 in every build).
asm: $(BINS)
	@mkdir -p asm
	@for b in $(BINS); do $(OBJDUMP) $$b > asm/$$b.s; done
	@for b in $(BINS); do \
	  n=$$(awk '/<.*(writer|reader)_window.*>:/{p=1;next} p&&/^$$/{p=0} p' asm/$$b.s | grep -c dmb); \
	  echo "$$b: dmb in windows = $$n"; done

# Windows cross-build with llvm-mingw (https://github.com/mstorsjo/llvm-mingw).
# Usage: make win MINGW=/path/to/llvm-mingw-*/bin
# Output: ../windows/bin/*.exe (static, no DLL deps) + asm check of the windows.
MINGW   ?=
WINDIR  := ../windows/bin
WINBINS := mp_arm64_relaxed mp_arm64_acqrel mp_x86_64_relaxed mp_x86_64_acqrel
WINFLAGS = -std=c++20 -O2 -Wall -Wextra -static

win: mp.cpp
	@test -n "$(MINGW)" || { echo "set MINGW=/path/to/llvm-mingw/bin"; exit 1; }
	@mkdir -p $(WINDIR) asm
	$(MINGW)/aarch64-w64-mingw32-clang++ $(WINFLAGS) -DORDER_RELAXED -o $(WINDIR)/mp_arm64_relaxed.exe  mp.cpp
	$(MINGW)/aarch64-w64-mingw32-clang++ $(WINFLAGS) -DORDER_ACQREL  -o $(WINDIR)/mp_arm64_acqrel.exe   mp.cpp
	$(MINGW)/x86_64-w64-mingw32-clang++  $(WINFLAGS) -DORDER_RELAXED -o $(WINDIR)/mp_x86_64_relaxed.exe mp.cpp
	$(MINGW)/x86_64-w64-mingw32-clang++  $(WINFLAGS) -DORDER_ACQREL  -o $(WINDIR)/mp_x86_64_acqrel.exe  mp.cpp
	@for b in $(WINBINS); do $(MINGW)/llvm-objdump -d --no-show-raw-insn -C $(WINDIR)/$$b.exe > asm/win_$$b.s; done
	@for b in $(WINBINS); do \
	  n=$$(awk '/<.*(writer|reader)_window.*>:/{p=1;next} p&&/^$$/{p=0} p' asm/win_$$b.s | grep -cE 'dmb|mfence|lock'); \
	  echo "win_$$b: barriers in windows = $$n"; done
	@cd $(WINDIR) && shasum -a 256 *.exe > SHA256SUMS && cat SHA256SUMS

# Usage: make run ROUNDS=20000 SKEW=2000 CPUS=4,5
run: all
	@for b in $(BINS); do ./$$b $(ROUNDS) $(SKEW) $(CPUS); echo; done

clean:
	rm -f $(BINS)
	rm -f $(addprefix asm/,$(addsuffix .s,$(BINS)))

.PHONY: all asm run clean win
