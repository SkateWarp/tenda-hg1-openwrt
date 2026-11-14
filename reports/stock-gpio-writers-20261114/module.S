/* SPDX-License-Identifier: MIT
 * The pinned kernel's 264-byte module descriptor. The stock module supplies
 * independent evidence of the name and init offsets during the build check.
 * There is no exit callback: this observer must remain resident until reboot.
 */
.section .gnu.linkonce.this_module,"aw",@progbits
.balign 4
.globl __this_module
.type __this_module,@object
__this_module:
.zero 12
.asciz "hg1_gpio_watch"
.zero 188-(.-__this_module)
.word hg1_mapper_module_init
.zero 264-(.-__this_module)
.size __this_module,.-__this_module

.section .modinfo,"a",@progbits
.asciz "license=Dual MIT/GPL"
.asciz "description=Bounded observation of the pinned original GPIO mapper"
.asciz "depends="
.asciz "vermagic=2.6.30.9 mod_unload RLX 32BIT "

.section __ksymtab_strings,"a",@progbits
arm_name: .asciz "hg1_gpio_arm"
close_name: .asciz "hg1_gpio_close"
.section __ksymtab,"a",@progbits
.balign 4
.word hg1_gpio_arm,arm_name
.word hg1_gpio_close,close_name
