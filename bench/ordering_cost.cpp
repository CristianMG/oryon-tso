// ordering_cost: single-thread cost of AArch64 memory-ordering instructions.
//
// Question it answers: are acquire/release loads/stores and barriers unusually
// cheap on a given core? A "hardware accommodation for x86's memory model" that
// is NOT a TSO mode would show up here as LDAPR/STLR/DMB costing close to plain
// LDR/STR, which is what a translator like Prism emits on every memory access.
//
// Each kernel executes 8 instructions per loop iteration on L1-resident data.
// Numbers are throughput (ns per instruction), not latency. Compare ratios
// across cores (e.g. Oryon vs Apple M-series vs Neoverse), not absolute ns.
//
// Build: see Makefile (needs -march=armv8.3-a or later for LDAPR / FEAT_LRCPC).
// Usage: ordering_cost [iterations_millions=50] [cpu]   (cpu pinning: Linux/Windows)

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#if !defined(__aarch64__)
#error "ordering_cost is AArch64-only"
#endif

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#elif defined(__APPLE__)
#include <pthread.h>
#endif

alignas(256) static uint64_t g_buf[32];

#define REP8(x) x x x x x x x x

// Loads go to distinct registers (no false dependency); all hit L1.
#define K(name, body, clobbers...)                                       \
    __attribute__((noinline)) static void name(uint64_t *p, long n) {   \
        for (long i = 0; i < n; ++i) {                                   \
            __asm__ volatile(body : : "r"(p) : "memory", ##clobbers);    \
        }                                                                \
    }

K(k_nop, REP8("nop\n"))
K(k_ldr,
  "ldr x9,[%0,#0]\n ldr x10,[%0,#8]\n ldr x11,[%0,#16]\n ldr x12,[%0,#24]\n"
  "ldr x13,[%0,#32]\n ldr x14,[%0,#40]\n ldr x15,[%0,#48]\n ldr x16,[%0,#56]\n",
  "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16")
K(k_ldapr,
  "ldapr x9,[%0]\n ldapr x10,[%0]\n ldapr x11,[%0]\n ldapr x12,[%0]\n"
  "ldapr x13,[%0]\n ldapr x14,[%0]\n ldapr x15,[%0]\n ldapr x16,[%0]\n",
  "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16")
K(k_ldar,
  "ldar x9,[%0]\n ldar x10,[%0]\n ldar x11,[%0]\n ldar x12,[%0]\n"
  "ldar x13,[%0]\n ldar x14,[%0]\n ldar x15,[%0]\n ldar x16,[%0]\n",
  "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16")
K(k_str,
  "str xzr,[%0,#0]\n str xzr,[%0,#8]\n str xzr,[%0,#16]\n str xzr,[%0,#24]\n"
  "str xzr,[%0,#32]\n str xzr,[%0,#40]\n str xzr,[%0,#48]\n str xzr,[%0,#56]\n")
K(k_stlr, REP8("stlr xzr,[%0]\n"))
K(k_dmb_ishld, REP8("dmb ishld\n"))
K(k_dmb_ish, REP8("dmb ish\n"))
// Store followed by a full barrier: the barrier must wait for the store to drain.
K(k_str_dmb_ish,
  "str xzr,[%0,#0]\n dmb ish\n str xzr,[%0,#8]\n dmb ish\n"
  "str xzr,[%0,#16]\n dmb ish\n str xzr,[%0,#24]\n dmb ish\n")
// x86-like basic block, weak ARM translation: 4 loads + 4 stores, no ordering.
K(k_block_plain,
  "ldr x9,[%0,#0]\n ldr x10,[%0,#8]\n ldr x11,[%0,#16]\n ldr x12,[%0,#24]\n"
  "str x9,[%0,#64]\n str x10,[%0,#72]\n str x11,[%0,#80]\n str x12,[%0,#88]\n",
  "x9", "x10", "x11", "x12")
// Same block, TSO-preserving translation in the style reported for Prism:
// a leading dmb ishld, acquire-PC loads, release stores.
K(k_block_tso,
  "dmb ishld\n add x17,%0,#64\n"
  "ldapr x9,[%0]\n ldapr x10,[%0]\n ldapr x11,[%0]\n ldapr x12,[%0]\n"
  "stlr x9,[x17]\n stlr x10,[x17]\n stlr x11,[x17]\n stlr x12,[x17]\n",
  "x9", "x10", "x11", "x12", "x17")

struct Test {
    const char *name;
    void (*fn)(uint64_t *, long);
    int ops;  // instructions counted per iteration
};

static const Test kTests[] = {
    {"nop", k_nop, 8},
    {"ldr", k_ldr, 8},
    {"ldapr", k_ldapr, 8},
    {"ldar", k_ldar, 8},
    {"str", k_str, 8},
    {"stlr", k_stlr, 8},
    {"dmb ishld", k_dmb_ishld, 8},
    {"dmb ish", k_dmb_ish, 8},
    {"str+dmb ish", k_str_dmb_ish, 4},
    {"block plain (4 ldr+4 str)", k_block_plain, 1},
    {"block tso (dmb ishld+4 ldapr+4 stlr)", k_block_tso, 1},
};

static void pin(int cpu) {
    if (cpu < 0) return;
#if defined(_WIN32)
    if (!SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu)) {
        fprintf(stderr, "pinning to cpu %d failed\n", cpu);
        exit(2);
    }
#elif defined(__linux__)
    cpu_set_t s;
    CPU_ZERO(&s);
    CPU_SET(cpu, &s);
    if (pthread_setaffinity_np(pthread_self(), sizeof(s), &s) != 0) {
        fprintf(stderr, "pinning to cpu %d failed\n", cpu);
        exit(2);
    }
#elif defined(__APPLE__)
    (void)cpu;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);  // prefer P-cores
#endif
}

static double ns_per_iter(const Test &t, long n) {
    double best = 1e30;
    for (int rep = 0; rep < 5; ++rep) {
        auto a = std::chrono::steady_clock::now();
        t.fn(g_buf, n);
        auto b = std::chrono::steady_clock::now();
        best = std::min(best, std::chrono::duration<double, std::nano>(b - a).count() / n);
    }
    return best;
}

int main(int argc, char **argv) {
    const long n = (argc > 1 ? atol(argv[1]) : 50) * 1000000L / 8;
    const int cpu = argc > 2 ? atoi(argv[2]) : -1;
    pin(cpu);

    for (const Test &t : kTests) t.fn(g_buf, n / 10);  // warm up, ramp clocks

    const double nop = ns_per_iter(kTests[0], n) / 8;
    printf("ordering_cost  iters=%ld  cpu=%d  (ns are wall-clock; compare ratios)\n", n, cpu);
    printf("%-38s %10s %12s\n", "kernel", "ns/op*", "x nop");
    double plain = 0, tso = 0;
    for (const Test &t : kTests) {
        double v = ns_per_iter(t, n) / t.ops;
        if (t.fn == k_block_plain) plain = v;
        if (t.fn == k_block_tso) tso = v;
        printf("%-38s %10.3f %12.2f\n", t.name, v, v / nop);
    }
    printf("* block rows: ns per whole block (8 instructions)\n\nTSO-style block / plain block = %.2fx\n", tso / plain);
    return 0;
}
