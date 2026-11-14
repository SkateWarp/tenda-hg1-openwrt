/* SPDX-License-Identifier: MIT */
/* Module descriptors for the pinned original kernel. */
#ifdef HG1_WATCH_REPORT
#define INITIALIZER hg1_startup_report_init
#define MODULE_NAME "hg1_start_report"
#else
#define INITIALIZER hg1_startup_watch_init
#define MODULE_NAME "hg1_start_watch"
#endif

.section .gnu.linkonce.this_module,"aw",@progbits
.balign 4
.globl __this_module
.type __this_module,@object
__this_module:
.zero 12
.asciz MODULE_NAME
.zero 188-(.-__this_module)
.word INITIALIZER
.zero 264-(.-__this_module)
.size __this_module,.-__this_module

.section .modinfo,"a",@progbits
.asciz "license=Dual MIT/GPL"
.asciz "vermagic=2.6.30.9 mod_unload RLX 32BIT "
#ifdef HG1_WATCH_REPORT
.asciz "depends=hg1_start_watch"
#else
.asciz "depends="
.section __ksymtab_strings,"a",@progbits
close_name: .asciz "hg1_startup_watch_close"
.section __ksymtab,"a",@progbits
.balign 4
.word hg1_startup_watch_close,close_name
#endif
