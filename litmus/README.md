# MP litmus harness

```
writer (T0):  data = 1;  flag = 1;
reader (T1):  r0 = flag; r1 = data;
```

`r0=1, r1=0` is **forbidden** under TSO and under acquire/release, and **allowed** on weakly ordered Arm with
relaxed accesses. Use MP (or LB), not SB: the SB "relaxed" outcome is allowed under TSO too, so it cannot
tell the two models apart.

## Design

- 1024 independent MP instances per round (randomly permuted each round), 20 000 rounds by default → about 20 M tests.
- Every variable on its own 128-byte line (Apple's L2 line size; safe on 64-byte-line cores).
- A sense-reversing barrier starts both threads together, plus a random start skew (`MAX_SKEW` spin iterations)
  so that the windows actually overlap.
- `std::atomic` with `memory_order_relaxed` (or release/acquire on `flag` in the `acqrel` build). Compiler
  reordering is blocked with `atomic_signal_fence`, which emits no instruction.
- `make` disassembles every binary and counts barriers inside `writer_window`/`reader_window`. **It must be 0.**
  Otherwise the test is measuring the barrier, not the hardware.
- Per-round CPU placement check (`same` must be 0).

## Build

```sh
make                                  # macOS: arm64 + x86_64 (Rosetta). Linux: native mp_relaxed / mp_acqrel
make win MINGW=/path/to/llvm-mingw/bin   # Windows on Arm: arm64 + x64 .exe into ../windows/bin/
```

The Windows target needs [llvm-mingw](https://github.com/mstorsjo/llvm-mingw). The `.exe` files are static
and only depend on `KERNEL32` and the UCRT, which ships with Windows 10/11.

## Run

```
mp_<variant> ROUNDS [MAX_SKEW] [CPUS] [tso]
  ROUNDS    rounds of 1024 instances (default 20000)
  MAX_SKEW  max random start delay, spin iterations (default 2000)
  CPUS      "W,R": pin writer to CPU W, reader to CPU R (Linux, Windows). "-" = no pinning.
  tso       Linux only: prctl(PR_SET_MEM_MODEL, TSO) first (Asahi kernels). Positive control where available.
```

Examples:

```sh
./mp_arm64_relaxed 20000 2000          # macOS (no hard pinning on Apple Silicon; QoS keeps it on P-cores)
./mp_relaxed 20000 2000 4,5            # Linux: writer on cpu4, reader on cpu5
mp_arm64_relaxed.exe 20000 2000 1,5    # Windows
```

On Linux the MIDR of both CPUs is printed (from sysfs). Qualcomm = implementer `0x51`.

## Reading the output

```
  r0=0 r1=0 : ...      reader before writer
  r0=0 r1=1 : ...      "interleaved": threads overlapped
  r0=1 r1=1 : ...      reader after writer
  r0=1 r1=0 : ...   <-- FORBIDDEN under TSO
```

| Build | Weak core | TSO active |
|---|---|---|
| relaxed | forbidden > 0 | 0 |
| acq_rel | 0 | 0 |

- **A 0 only counts if "interleaved" is large** (thousands). If threads never overlapped, raise `MAX_SKEW` or rounds.
- If `acq_rel` ever shows forbidden > 0, the harness is broken. Stop.
- Choosing cores: test pairs in the **same cluster** and **across clusters** (`lscpu -e`,
  `/sys/devices/system/cpu/cpu*/topology/cluster_id`). Avoid cpu0.

## Reference results

| Platform | Build | interleaved | forbidden |
|---|---|---|---|
| Apple M3 Pro, macOS | arm64 relaxed | 11 187 | **4 968** |
| | arm64 acq_rel | 7 393 | 0 |
| | x86-64 relaxed (Rosetta 2) | 8 746 | 0 |
| | x86-64 acq_rel (Rosetta 2) | 8 717 | 0 |
| Docker Linux VM on M3, Rosetta OFF | arm64 relaxed | 5 287 | **185** |
| Docker Linux VM on M3, Rosetta ON | arm64 relaxed | 9 818 | 0 (see [docs/docker-rosetta.md](../docs/docker-rosetta.md)) |

Raw output: [`results/`](results/).
