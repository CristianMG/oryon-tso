// Message-passing (MP) litmus test.
//
//   T0 (writer):  data = 1;  flag = 1;
//   T1 (reader):  r0 = flag; r1 = data;
//
// Forbidden under TSO / acquire-release: r0 == 1 && r1 == 0.
// Allowed under the weak ARM model with relaxed accesses.
//
// Build variants (see Makefile):
//   -DORDER_RELAXED  plain relaxed atomics (no hardware barriers expected)
//   -DORDER_ACQREL   store-release on flag, load-acquire on flag
//
// Compiler reordering is blocked with atomic_signal_fence (compiler-only,
// emits no instruction). Inspect asm to confirm no dmb inside the window.
//
// Usage: mp ROUNDS [MAX_SKEW] [CPUS] [tso]
//   CPUS  "W,R" = pin writer to CPU W, reader to CPU R (Linux, Windows; "-" = no pinning)
//   tso   Linux only: prctl(PR_SET_MEM_MODEL, TSO) before starting (Asahi-style kernels).
//         Positive control where supported; fails cleanly elsewhere.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <random>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <mach/mach.h>
#include <mach/thread_policy.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/prctl.h>
#include <unistd.h>
#ifndef PR_SET_MEM_MODEL
#define PR_SET_MEM_MODEL 0x4d4d444c
#define PR_GET_MEM_MODEL 0x6d4d444c
#define PR_SET_MEM_MODEL_DEFAULT 0
#define PR_SET_MEM_MODEL_TSO 1
#endif
#endif

#if defined(ORDER_ACQREL)
static constexpr std::memory_order ST_FLAG = std::memory_order_release;
static constexpr std::memory_order LD_FLAG = std::memory_order_acquire;
static const char *ORDER_NAME = "acq_rel";
#else
static constexpr std::memory_order ST_FLAG = std::memory_order_relaxed;
static constexpr std::memory_order LD_FLAG = std::memory_order_relaxed;
static const char *ORDER_NAME = "relaxed";
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
static const char *ARCH_NAME = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
static const char *ARCH_NAME = "x86_64";
#else
static const char *ARCH_NAME = "unknown";
#endif

// Apple Silicon L2 line = 128 bytes. Each variable on its own line.
struct alignas(128) Cell {
    std::atomic<int> v{0};
    char pad[128 - sizeof(std::atomic<int>)];
};

static constexpr size_t SLOTS = 1024;

static Cell g_data[SLOTS];
static Cell g_flag[SLOTS];
static int g_r0[SLOTS];
static int g_r1[SLOTS];
static uint32_t g_perm[SLOTS];  // slot permutation, shared per round
static int g_delay[2];          // per-thread random start skew

// ---- sense-reversing barrier ----
struct alignas(128) Barrier {
    std::atomic<int> count{0};
    std::atomic<int> sense{0};
    int n;
    explicit Barrier(int n_) : n(n_) {}
    void wait(int &local_sense) {
        local_sense = !local_sense;
        if (count.fetch_add(1, std::memory_order_acq_rel) == n - 1) {
            count.store(0, std::memory_order_relaxed);
            sense.store(local_sense, std::memory_order_release);
        } else {
            while (sense.load(std::memory_order_acquire) != local_sense) {
            }
        }
    }
};

static Barrier g_bar(2);
static long g_rounds = 0;

// ---- affinity / placement ----
static int g_pin[2] = {-1, -1};  // [0]=writer, [1]=reader; -1 = no pinning

#if defined(_WIN32)
static void pin_thread(int role) {
    int cpu = g_pin[role];
    if (cpu < 0) return;
    if (cpu >= 64) {
        fprintf(stderr, "error: cpu %d >= 64 not supported\n", cpu);
        exit(2);
    }
    if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu) == 0) {
        fprintf(stderr, "error: SetThreadAffinityMask(cpu %d) failed: %lu\n", cpu, GetLastError());
        exit(2);
    }
}

static int current_cpu() { return (int)GetCurrentProcessorNumber(); }

#elif defined(__APPLE__)
static void pin_thread(int role) {
    // Apple Silicon: no hard pinning. Prefer P-cores, give distinct affinity tags.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    thread_affinity_policy_data_t pol = {role + 1};
    kern_return_t kr = thread_policy_set(mach_thread_self(), THREAD_AFFINITY_POLICY,
                                         (thread_policy_t)&pol, THREAD_AFFINITY_POLICY_COUNT);
    if (kr != KERN_SUCCESS) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true))
            fprintf(stderr, "note: THREAD_AFFINITY_POLICY rejected (kr=%d: %s); relying on QoS\n",
                    kr, mach_error_string(kr));
    }
}

static int current_cpu() {
    size_t cpu = (size_t)-1;
    if (pthread_cpu_number_np(&cpu) != 0) return -1;
    return (int)cpu;
}

#elif defined(__linux__)
static void pin_thread(int role) {
    int cpu = g_pin[role];
    if (cpu < 0) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    int rc = pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
    if (rc != 0) {
        fprintf(stderr, "error: pthread_setaffinity_np(cpu %d) failed: %s\n", cpu, strerror(rc));
        exit(2);
    }
}

static int current_cpu() { return sched_getcpu(); }

static void print_midr(int cpu) {
    char path[128], buf[64] = {0};
    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/regs/identification/midr_el1", cpu);
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("  cpu%d MIDR_EL1: unavailable\n", cpu);
        return;
    }
    if (fgets(buf, sizeof(buf), f)) {
        unsigned long long m = strtoull(buf, nullptr, 16);
        printf("  cpu%d MIDR_EL1=0x%08llx implementer=0x%02llx part=0x%03llx var=%llu rev=%llu\n", cpu, m,
               (m >> 24) & 0xff, (m >> 4) & 0xfff, (m >> 20) & 0xf, m & 0xf);
    }
    fclose(f);
}

#else
static void pin_thread(int) {}
static int current_cpu() { return -1; }
#endif

struct CpuStats {
    long same = 0, diff = 0, unknown = 0;
};
static int g_cpu[2];
static CpuStats g_cpustats;

static inline void spin(int n) {
    for (int i = 0; i < n; ++i) {
        __asm__ volatile("" ::: "memory");
    }
}

// Outlined so the window is easy to find in asm.
__attribute__((noinline)) static void writer_window() {
    for (size_t k = 0; k < SLOTS; ++k) {
        uint32_t i = g_perm[k];
        g_data[i].v.store(1, std::memory_order_relaxed);
        std::atomic_signal_fence(std::memory_order_seq_cst);
        g_flag[i].v.store(1, ST_FLAG);
    }
}

__attribute__((noinline)) static void reader_window() {
    for (size_t k = 0; k < SLOTS; ++k) {
        uint32_t i = g_perm[k];
        int r0 = g_flag[i].v.load(LD_FLAG);
        std::atomic_signal_fence(std::memory_order_seq_cst);
        int r1 = g_data[i].v.load(std::memory_order_relaxed);
        g_r0[i] = r0;
        g_r1[i] = r1;
    }
}

static void writer_thread() {
    pin_thread(0);
    int sense = 0;
    for (long r = 0; r < g_rounds; ++r) {
        g_bar.wait(sense);  // round start
        spin(g_delay[0]);
        writer_window();
        g_cpu[0] = current_cpu();
        g_bar.wait(sense);  // window done
        g_bar.wait(sense);  // reset done
    }
}

int main(int argc, char **argv) {
    g_rounds = argc > 1 ? atol(argv[1]) : 20000;
    const int max_skew = argc > 2 ? atoi(argv[2]) : 2000;
    if (argc > 3 && strcmp(argv[3], "-") != 0) {
        if (sscanf(argv[3], "%d,%d", &g_pin[0], &g_pin[1]) != 2 || g_pin[0] == g_pin[1]) {
            fprintf(stderr, "error: CPUS must be W,R with W != R\n");
            return 2;
        }
#if !defined(__linux__) && !defined(_WIN32)
        fprintf(stderr, "note: CPU pinning only supported on Linux/Windows; ignored\n");
#endif
    }
    const bool want_tso = argc > 4 && strcmp(argv[4], "tso") == 0;
    const char *memmodel = "default";
    if (want_tso) {
#if defined(__linux__)
        // Per-thread and inherited by threads created afterwards, so set it before spawning the writer.
        if (prctl(PR_SET_MEM_MODEL, PR_SET_MEM_MODEL_TSO, 0, 0, 0) != 0) {
            fprintf(stderr, "error: prctl(PR_SET_MEM_MODEL, TSO) failed: %s (kernel lacks support)\n",
                    strerror(errno));
            return 3;
        }
        memmodel = "tso(prctl)";
#else
        fprintf(stderr, "error: tso option only supported on Linux\n");
        return 3;
#endif
    }

    std::mt19937 rng(12345);
    for (size_t i = 0; i < SLOTS; ++i) g_perm[i] = (uint32_t)i;

    long hist[2][2] = {{0, 0}, {0, 0}};

    std::thread w(writer_thread);
    pin_thread(1);
    int sense = 0;

    for (long r = 0; r < g_rounds; ++r) {
        // Reader thread owns setup while writer waits at the round-start barrier.
        std::shuffle(g_perm, g_perm + SLOTS, rng);
        g_delay[0] = (int)(rng() % (unsigned)(max_skew + 1));
        g_delay[1] = (int)(rng() % (unsigned)(max_skew + 1));

        g_bar.wait(sense);  // round start
        spin(g_delay[1]);
        reader_window();
        g_cpu[1] = current_cpu();
        g_bar.wait(sense);  // window done

        for (size_t i = 0; i < SLOTS; ++i) {
            hist[g_r0[i]][g_r1[i]]++;
            g_data[i].v.store(0, std::memory_order_relaxed);
            g_flag[i].v.store(0, std::memory_order_relaxed);
        }
        if (g_cpu[0] < 0 || g_cpu[1] < 0)
            g_cpustats.unknown++;
        else if (g_cpu[0] == g_cpu[1])
            g_cpustats.same++;
        else
            g_cpustats.diff++;
        g_bar.wait(sense);  // reset done
    }
    w.join();

    const long total = g_rounds * (long)SLOTS;
    printf("MP  arch=%s order=%s memmodel=%s rounds=%ld slots=%zu total=%ld skew<=%d pin=%d,%d\n",
           ARCH_NAME, ORDER_NAME, memmodel, g_rounds, SLOTS, total, max_skew, g_pin[0], g_pin[1]);
#if defined(__linux__)
    if (g_pin[0] >= 0) {
        print_midr(g_pin[0]);
        print_midr(g_pin[1]);
    }
#endif
    printf("  r0=0 r1=0 : %ld\n", hist[0][0]);
    printf("  r0=0 r1=1 : %ld\n", hist[0][1]);
    printf("  r0=1 r1=1 : %ld\n", hist[1][1]);
    printf("  r0=1 r1=0 : %ld   <-- FORBIDDEN under TSO%s\n", hist[1][0],
           hist[1][0] ? "  ** OBSERVED **" : "");
    printf("  cpu placement per round: diff=%ld same=%ld unknown=%ld\n", g_cpustats.diff,
           g_cpustats.same, g_cpustats.unknown);
    // Interleaving sanity: both mixed outcomes should appear, else threads never overlapped.
    if (hist[0][1] == 0 && hist[1][0] == 0)
        printf("  WARNING: no interleaving observed (threads did not overlap)\n");
    return 0;
}
