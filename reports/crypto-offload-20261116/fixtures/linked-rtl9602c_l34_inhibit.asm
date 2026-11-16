
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

8023b328 <rtl9602c_l34_inhibit>:
8023b328:	27bdffd0 	addiu	sp,sp,-48
8023b32c:	afbf002c 	sw	ra,44(sp)
8023b330:	afb50028 	sw	s5,40(sp)
8023b334:	afb40024 	sw	s4,36(sp)
8023b338:	afb30020 	sw	s3,32(sp)
8023b33c:	afb2001c 	sw	s2,28(sp)
8023b340:	afb10018 	sw	s1,24(sp)
8023b344:	afb00014 	sw	s0,20(sp)
8023b348:	0c0e93fb 	jal	803a4fec <arch_local_irq_save>
8023b34c:	00808025 	move	s0,a0
8023b350:	00408825 	move	s1,v0
8023b354:	92020014 	lbu	v0,20(s0)
8023b358:	24030001 	li	v1,1
8023b35c:	1440000e 	bnez	v0,8023b398 <rtl9602c_l34_inhibit+0x70>
8023b360:	a2030000 	sb	v1,0(s0)
8023b364:	00008025 	move	s0,zero
8023b368:	0c0e9406 	jal	803a5018 <arch_local_irq_restore>
8023b36c:	02202025 	move	a0,s1
8023b370:	02001025 	move	v0,s0
8023b374:	8fbf002c 	lw	ra,44(sp)
8023b378:	8fb50028 	lw	s5,40(sp)
8023b37c:	8fb40024 	lw	s4,36(sp)
8023b380:	8fb30020 	lw	s3,32(sp)
8023b384:	8fb2001c 	lw	s2,28(sp)
8023b388:	8fb10018 	lw	s1,24(sp)
8023b38c:	8fb00014 	lw	s0,20(sp)
8023b390:	03e00008 	jr	ra
8023b394:	27bd0030 	addiu	sp,sp,48
8023b398:	8e120004 	lw	s2,4(s0)
8023b39c:	0000000f 	sync
8023b3a0:	3c148044 	lui	s4,0x8044
8023b3a4:	8e82aaf4 	lw	v0,-21772(s4)
8023b3a8:	0040f809 	jalr	v0
8023b3ac:	3c130001 	lui	s3,0x1
8023b3b0:	02539021 	addu	s2,s2,s3
8023b3b4:	8e55106c 	lw	s5,4204(s2)
8023b3b8:	0000000f 	sync
8023b3bc:	2402fffe 	li	v0,-2
8023b3c0:	02a2a824 	and	s5,s5,v0
8023b3c4:	8e120004 	lw	s2,4(s0)
8023b3c8:	0000000f 	sync
8023b3cc:	8e82aaf4 	lw	v0,-21772(s4)
8023b3d0:	0040f809 	jalr	v0
8023b3d4:	02539021 	addu	s2,s2,s3
8023b3d8:	ae55106c 	sw	s5,4204(s2)
8023b3dc:	8e120004 	lw	s2,4(s0)
8023b3e0:	0000000f 	sync
8023b3e4:	8e82aaf4 	lw	v0,-21772(s4)
8023b3e8:	0040f809 	jalr	v0
8023b3ec:	02539021 	addu	s2,s2,s3
8023b3f0:	8e42106c 	lw	v0,4204(s2)
8023b3f4:	0000000f 	sync
8023b3f8:	30430001 	andi	v1,v0,0x1
8023b3fc:	a2030015 	sb	v1,21(s0)
8023b400:	1060ffd8 	beqz	v1,8023b364 <rtl9602c_l34_inhibit+0x3c>
8023b404:	2410fffb 	li	s0,-5
8023b408:	1000ffd7 	b	8023b368 <rtl9602c_l34_inhibit+0x40>
8023b40c:	00000000 	nop

Disassembly of section .init.text:
