# Closing the question: is there a TSO bit in Oryon silicon?

Windows does not enable one (see the [static analysis](../docs/windows-static-analysis.md)). The question left is
whether the hardware *has* one. Answering it needs a **Snapdragon X laptop running Linux**, root, and the willingness
to hang the machine a few times.

Apple's design is the model: a bit in `ACTLR_EL1` (bit 1 on M-series) switches the core to TSO. It is a per-core
register, and Linux does not save or restore unknown `ACTLR` bits on context switch. So a bit set from a kernel
module stays on that core while the litmus runs there. That is bad for production and perfect for a test.

## Requirements

- Snapdragon X Elite / X Plus / X2 laptop with upstream Linux support (device tree for X1E: e.g. ThinkPad T14s
  Gen 6, Yoga Slim 7x, Dell XPS 13 9345, ASUS Vivobook S15). Boot from USB or a spare partition.
- Kernel headers for the running kernel, `gcc`, `make`.
- **Use a throwaway install.** Keep no important filesystem mounted read-write while sweeping bits.

## Step 0: where does Linux run?

On these laptops Linux probably runs at **EL1 under Qualcomm's hypervisor** (Gunyah/QHEE), just as Windows runs
under Hyper-V. A hypervisor can trap `ACTLR_EL1` writes and drop them. The tools below detect this: every write is
read back, and the value is re-read after the litmus run. If writes never stick, the result is **inconclusive** and
the next step is getting Linux to EL2 (e.g. via `slbounce`), which is out of scope here.

## Step 1: baseline (no writes)

```sh
cd ../litmus && make
./mp_relaxed 20000 2000 4,5     # must show forbidden > 0  (negative control)
./mp_acqrel  20000 2000 4,5     # must show 0
```

Try pairs in the same cluster and across clusters (`lscpu -e`). If relaxed shows 0 forbidden with many interleavings
**before touching anything**, the core is already TSO: report it!

## Step 2: read the registers

```sh
cd actlr_probe && make
sudo insmod actlr_probe.ko               # read-only by default
sudo cat /sys/kernel/debug/actlr_probe/regs
```

```
# kernel_at_el2=0 allow_write=0
cpu0 midr=0x... revidr=0x... aidr=0x... actlr=0x...
...
```

Record `ACTLR_EL1` and `AIDR_EL1` per CPU. On Apple Silicon, an `AIDR_EL1` bit advertises TSO support. A
non-zero `AIDR_EL1` on Oryon is worth reporting by itself.

## Step 3: the sweep

```sh
sudo rmmod actlr_probe && sudo insmod actlr_probe.ko allow_write=1
sudo ./sweep.sh 4 5 0 1 2 3          # try a few bits first
sudo ./sweep.sh 4 5                  # then all 64
```

For each bit, `sweep.sh`:

1. flips the bit (from the boot value) on the writer and reader CPU only, and checks the read-back;
2. runs `mp_relaxed` and `mp_acqrel` pinned to those CPUs;
3. re-reads `ACTLR_EL1` to check that the value persisted (deep idle states are disabled on both CPUs during the
   sweep, because power collapse may reset the register);
4. restores the original value.

Each step is logged to `sweep_<date>.log` and synced **before** the write, so after a hang the last line names
the culprit bit. Reboot, then skip that bit.

Illustrative log (made-up numbers):

```
# bit  value_W             readback_ok  persisted  relaxed(int forb)  acq_rel(int forb)
0    0x0000000000000001  yes          yes        5000 1200          9000 0
1    0x0000000000000002  yes          yes        5000 0             9000 0      <-- this would be it
```

## Interpreting

| Result | Conclusion |
|---|---|
| A bit gives `readback_ok=yes`, `persisted=yes`, relaxed forbidden **0** with interleavings comparable to baseline, acq_rel 0 | **TSO mode found.** Repeat it (A/B/A), try other core pairs, then report. |
| All bits stick and none changes the result | Strong evidence of **no TSO bit in `ACTLR_EL1`**. The mode could still live in an implementation-defined register (`S3_x_C15_x_x`), but probing those blindly is much riskier: unknown encodings trap. |
| Writes do not stick (`readback_ok=no` or `persisted=no`) | **Inconclusive**: the hypervisor owns `ACTLR_EL1`. Linux needs to run at EL2. |
| A bit hangs the machine | Note it, skip it, carry on. A hang does not mean TSO. |

## Please report

Open a GitHub issue with: laptop model, `regs` output, kernel version and EL (`kernel_at_el2`), baseline litmus
output, and the sweep log, even if nothing was found. A clean negative result closes the question.
