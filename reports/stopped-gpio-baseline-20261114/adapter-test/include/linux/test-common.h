#ifndef HG1_ADAPTER_TEST_LINUX_H
#define HG1_ADAPTER_TEST_LINUX_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <asm-generic/errno-base.h>
/* The actual kernel's MIPS ABI value, not the x86 host value. */
#define ECANCELED 158
typedef uint32_t u32;
typedef uint64_t u64;
#define __iomem
#define __init
#ifndef CONFIG_SMP
#define CONFIG_SMP 0
#endif
#define IS_ENABLED(x) (x)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define module_param(name, type, mode) _Static_assert((mode) == 0, "No sysfs parameter exposure")
#define MODULE_PARM_DESC(...)
#define MODULE_LICENSE(...)
#define MODULE_DESCRIPTION(...)
#define module_init(fn) static int (*test_entry)(void) = fn
extern unsigned test_cpus;
#define num_online_cpus() test_cpus
void *ioremap(unsigned long, unsigned long);
void iounmap(void *);
u32 readl(const void *);
void writel(u32, void *);
void udelay(unsigned);
u64 ktime_get_mono_fast_ns(void);
int of_machine_is_compatible(const char *);
unsigned long test_irq_save(void);
void test_irq_restore(unsigned long);
void test_log(const char *, ...);
#define local_irq_save(flags) ((flags) = test_irq_save())
#define local_irq_restore(flags) test_irq_restore(flags)
#define pr_info(...) test_log(__VA_ARGS__)
#define pr_err(...) test_log(__VA_ARGS__)
#endif
