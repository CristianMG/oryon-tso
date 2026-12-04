# ordering_cost

Single-thread **throughput cost of AArch64 ordering instructions** compared with plain loads and stores, on
L1-resident data.

Why: if Qualcomm's "hardware accommodations for x86's memory store architecture" are not a TSO mode, the most
likely alternative is that the instructions a translator emits for x86 ordering (`LDAPR`, `STLR`, `DMB ISHLD`) are
unusually cheap on Oryon. This benchmark measures that directly, including a translated-block pattern in the style
reported for Prism.

```sh
make && ./ordering_cost [iterations_in_millions=50] [cpu]
make win MINGW=/path/to/llvm-mingw/bin     # → ../windows/bin/ordering_cost_arm64.exe
```

Requires `FEAT_LRCPC` (`LDAPR`), built with `-march=armv8.4-a`. Pinning works on Linux and Windows; on macOS
the benchmark asks for P-cores via QoS.

## Kernels

| Row | What |
|---|---|
| `ldr`, `str` | 8 independent plain loads / stores |
| `ldapr`, `ldar`, `stlr` | 8 acquire-PC loads / acquire loads / release stores |
| `dmb ishld`, `dmb ish` | 8 barriers, nothing to wait for |
| `str+dmb ish` | store followed by full barrier (barrier waits for the store to drain), ×4 |
| `block plain` | x86-like block translated *without* ordering: 4 `ldr` + 4 `str` |
| `block tso` | same block translated *with* ordering: `dmb ishld` + 4 `ldapr` + 4 `stlr` |

The key number is the last line: **TSO-style block / plain block**. The lower it is, the cheaper software TSO is
on that core.

## Reference: Apple M3 Pro (P-core, macOS)

```
ldr            0.086 ns/op     ldapr  0.229     ldar 0.227
str            0.123           stlr   0.247
dmb ishld      0.371           dmb ish 0.370
block plain    0.495 ns/block  block tso 1.290  → 2.6x
```

Full output: [`results/macos_m3pro.txt`](results/macos_m3pro.txt). Apple runs Rosetta with its hardware TSO
mode, so it has little reason to make these instructions especially cheap. **An Oryon ratio well below about 2.6×
would support the "cheap instructions" hypothesis.**

Caveats: this measures throughput in a tight loop, not latency under contention. Absolute ns depend on clock
speed, so compare ratios. Run it a few times, pinned to a performance core.
