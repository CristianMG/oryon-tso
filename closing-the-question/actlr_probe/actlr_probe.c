// SPDX-License-Identifier: GPL-2.0
/*
 * actlr_probe: read (and, only if explicitly allowed, write) ACTLR_EL1 per CPU
 * on arm64, to look for an implementation-defined TSO ("x86 memory model") bit.
 *
 * debugfs interface (/sys/kernel/debug/actlr_probe/):
 *   regs     read:  one line per online CPU with MIDR, REVIDR, AIDR, ACTLR (EL1)
 *   actlr    write: "CPU VALUE" (hex or decimal) -> writes ACTLR_EL1 on CPU,
 *                   reads it back. Needs module parameter allow_write=1.
 *            read:  result of the last write ("cpu= wrote= readback=")
 *   restore  write: anything -> restores every CPU's ACTLR_EL1 to the value
 *                   saved before the first write on that CPU
 *
 * All original values are also restored on module unload.
 *
 * WARNING: writing undocumented ACTLR bits can hang the machine or corrupt
 * caches. Nothing is written unless allow_write=1. Run from a throwaway
 * install with no important filesystems mounted read-write.
 */
#include <linux/cpu.h>
#include <linux/cpumask.h>
#include <linux/debugfs.h>
#include <linux/kstrtox.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/percpu.h>
#include <linux/seq_file.h>
#include <linux/smp.h>
#include <linux/uaccess.h>
#include <asm/cputype.h>
#include <asm/sysreg.h>
#include <asm/virt.h>

static bool allow_write;
module_param(allow_write, bool, 0444);
MODULE_PARM_DESC(allow_write, "Allow writes to ACTLR_EL1 (default: read-only)");

/* Raw encodings, so this builds regardless of which names the kernel defines. */
#define PROBE_ACTLR_EL1  sys_reg(3, 0, 1, 0, 1)
#define PROBE_REVIDR_EL1 sys_reg(3, 0, 0, 0, 6)
#define PROBE_AIDR_EL1   sys_reg(3, 1, 0, 0, 7)

struct probe_regs {
	u64 midr, revidr, aidr, actlr;
};

struct probe_write {
	u64 val;
	u64 readback;
};

static DEFINE_PER_CPU(u64, orig_actlr);
static DEFINE_PER_CPU(bool, orig_saved);
static DEFINE_MUTEX(probe_lock);
static struct dentry *probe_dir;
static int last_cpu = -1;
static struct probe_write last_write;

static void do_read(void *arg)
{
	struct probe_regs *r = arg;

	r->midr = read_cpuid_id();
	r->revidr = read_sysreg_s(PROBE_REVIDR_EL1);
	r->aidr = read_sysreg_s(PROBE_AIDR_EL1);
	r->actlr = read_sysreg_s(PROBE_ACTLR_EL1);
}

static void do_write(void *arg)
{
	struct probe_write *w = arg;

	if (!this_cpu_read(orig_saved)) {
		this_cpu_write(orig_actlr, read_sysreg_s(PROBE_ACTLR_EL1));
		this_cpu_write(orig_saved, true);
	}
	write_sysreg_s(w->val, PROBE_ACTLR_EL1);
	isb();
	w->readback = read_sysreg_s(PROBE_ACTLR_EL1);
}

static void do_restore(void *unused)
{
	if (this_cpu_read(orig_saved)) {
		write_sysreg_s(this_cpu_read(orig_actlr), PROBE_ACTLR_EL1);
		isb();
		this_cpu_write(orig_saved, false);
	}
}

static int regs_show(struct seq_file *m, void *v)
{
	struct probe_regs r;
	int cpu;

	seq_printf(m, "# kernel_at_el2=%d allow_write=%d\n",
		   is_kernel_in_hyp_mode(), allow_write);
	cpus_read_lock();
	for_each_online_cpu(cpu) {
		if (smp_call_function_single(cpu, do_read, &r, 1))
			continue;
		seq_printf(m,
			   "cpu%d midr=0x%016llx revidr=0x%016llx aidr=0x%016llx actlr=0x%016llx\n",
			   cpu, r.midr, r.revidr, r.aidr, r.actlr);
	}
	cpus_read_unlock();
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(regs);

static ssize_t actlr_write(struct file *f, const char __user *ubuf,
			   size_t len, loff_t *off)
{
	char buf[64], *p, *tok;
	unsigned int cpu;
	struct probe_write w = {};
	int ret;

	if (!allow_write)
		return -EPERM;
	if (is_kernel_in_hyp_mode()) {
		/* With VHE, EL1 register names may be redirected to EL2. Not handled. */
		pr_warn("actlr_probe: kernel runs at EL2 (VHE); writes refused\n");
		return -EOPNOTSUPP;
	}
	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	p = strim(buf);
	tok = strsep(&p, " \t");
	if (!tok || !p || kstrtouint(tok, 0, &cpu))
		return -EINVAL;
	if (kstrtou64(strim(p), 0, &w.val))
		return -EINVAL;
	if (cpu >= nr_cpu_ids || !cpu_online(cpu))
		return -ENODEV;

	mutex_lock(&probe_lock);
	ret = smp_call_function_single(cpu, do_write, &w, 1);
	if (!ret) {
		last_cpu = cpu;
		last_write = w;
		pr_info("actlr_probe: cpu%u ACTLR_EL1 <- 0x%016llx, readback 0x%016llx\n",
			cpu, w.val, w.readback);
	}
	mutex_unlock(&probe_lock);
	return ret ? ret : len;
}

static ssize_t actlr_read(struct file *f, char __user *ubuf, size_t len,
			  loff_t *off)
{
	char buf[96];
	int n;

	mutex_lock(&probe_lock);
	n = scnprintf(buf, sizeof(buf), "cpu=%d wrote=0x%016llx readback=0x%016llx\n",
		      last_cpu, last_write.val, last_write.readback);
	mutex_unlock(&probe_lock);
	return simple_read_from_buffer(ubuf, len, off, buf, n);
}

static const struct file_operations actlr_fops = {
	.owner = THIS_MODULE,
	.read = actlr_read,
	.write = actlr_write,
	.llseek = default_llseek,
};

static void restore_all(void)
{
	cpus_read_lock();
	on_each_cpu(do_restore, NULL, 1);
	cpus_read_unlock();
}

static ssize_t restore_write(struct file *f, const char __user *ubuf,
			     size_t len, loff_t *off)
{
	mutex_lock(&probe_lock);
	restore_all();
	mutex_unlock(&probe_lock);
	pr_info("actlr_probe: ACTLR_EL1 restored on all CPUs\n");
	return len;
}

static const struct file_operations restore_fops = {
	.owner = THIS_MODULE,
	.write = restore_write,
	.llseek = noop_llseek,
};

static int __init probe_init(void)
{
	probe_dir = debugfs_create_dir("actlr_probe", NULL);
	debugfs_create_file("regs", 0444, probe_dir, NULL, &regs_fops);
	debugfs_create_file("actlr", 0600, probe_dir, NULL, &actlr_fops);
	debugfs_create_file("restore", 0200, probe_dir, NULL, &restore_fops);
	pr_info("actlr_probe: loaded (allow_write=%d, kernel_at_el2=%d)\n",
		allow_write, is_kernel_in_hyp_mode());
	return 0;
}

static void __exit probe_exit(void)
{
	debugfs_remove_recursive(probe_dir);
	restore_all();
	pr_info("actlr_probe: unloaded, ACTLR_EL1 restored\n");
}

module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Per-CPU ACTLR_EL1 probe for memory-model mode bits");
