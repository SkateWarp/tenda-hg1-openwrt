
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

80270378 <gpon_ploam_key_uncertain>:
80270378:	9083001e 	lbu	v1,30(a0)
8027037c:	240200ff 	li	v0,255
80270380:	10620006 	beq	v1,v0,8027039c <gpon_ploam_key_uncertain+0x24>
80270384:	00000000 	nop
80270388:	9082028a 	lbu	v0,650(a0)
8027038c:	10400003 	beqz	v0,8027039c <gpon_ploam_key_uncertain+0x24>
80270390:	24020001 	li	v0,1
80270394:	a082028b 	sb	v0,651(a0)
80270398:	a0800288 	sb	zero,648(a0)
8027039c:	03e00008 	jr	ra
802703a0:	00000000 	nop

Disassembly of section .init.text:
