
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

8023b6a4 <rtl9602c_offload_block_atomic>:
8023b6a4:	27bdffd8 	addiu	sp,sp,-40
8023b6a8:	afbf0024 	sw	ra,36(sp)
8023b6ac:	afb30020 	sw	s3,32(sp)
8023b6b0:	afb2001c 	sw	s2,28(sp)
8023b6b4:	afb10018 	sw	s1,24(sp)
8023b6b8:	afb00014 	sw	s0,20(sp)
8023b6bc:	3c100001 	lui	s0,0x1
8023b6c0:	00908021 	addu	s0,a0,s0
8023b6c4:	9203a3bc 	lbu	v1,-23620(s0)
8023b6c8:	14600009 	bnez	v1,8023b6f0 <rtl9602c_offload_block_atomic+0x4c>
8023b6cc:	00009025 	move	s2,zero
8023b6d0:	02401025 	move	v0,s2
8023b6d4:	8fbf0024 	lw	ra,36(sp)
8023b6d8:	8fb30020 	lw	s3,32(sp)
8023b6dc:	8fb2001c 	lw	s2,28(sp)
8023b6e0:	8fb10018 	lw	s1,24(sp)
8023b6e4:	8fb00014 	lw	s0,20(sp)
8023b6e8:	03e00008 	jr	ra
8023b6ec:	27bd0028 	addiu	sp,sp,40
8023b6f0:	0c0e93fb 	jal	803a4fec <arch_local_irq_save>
8023b6f4:	00808825 	move	s1,a0
8023b6f8:	00409825 	move	s3,v0
8023b6fc:	9202a3be 	lbu	v0,-23618(s0)
8023b700:	1040000b 	beqz	v0,8023b730 <rtl9602c_offload_block_atomic+0x8c>
8023b704:	2412ffed 	li	s2,-19
8023b708:	0c0e9406 	jal	803a5018 <arch_local_irq_restore>
8023b70c:	02602025 	move	a0,s3
8023b710:	02401025 	move	v0,s2
8023b714:	8fbf0024 	lw	ra,36(sp)
8023b718:	8fb30020 	lw	s3,32(sp)
8023b71c:	8fb2001c 	lw	s2,28(sp)
8023b720:	8fb10018 	lw	s1,24(sp)
8023b724:	8fb00014 	lw	s0,20(sp)
8023b728:	03e00008 	jr	ra
8023b72c:	27bd0028 	addiu	sp,sp,40
8023b730:	92028c8c 	lbu	v0,-29556(s0)
8023b734:	304200ff 	andi	v0,v0,0xff
8023b738:	14400004 	bnez	v0,8023b74c <rtl9602c_offload_block_atomic+0xa8>
8023b73c:	00000000 	nop
8023b740:	a200a3bd 	sb	zero,-23619(s0)
8023b744:	2402fff5 	li	v0,-11
8023b748:	ae02a3c0 	sw	v0,-23616(s0)
8023b74c:	34048c8c 	li	a0,0x8c8c
8023b750:	0c08ecca 	jal	8023b328 <rtl9602c_l34_inhibit>
8023b754:	02242021 	addu	a0,s1,a0
8023b758:	00409025 	move	s2,v0
8023b75c:	3c020001 	lui	v0,0x1
8023b760:	1240000c 	beqz	s2,8023b794 <rtl9602c_offload_block_atomic+0xf0>
8023b764:	02221021 	addu	v0,s1,v0
8023b768:	a040a3bd 	sb	zero,-23619(v0)
8023b76c:	2403fffb 	li	v1,-5
8023b770:	ac43a3c0 	sw	v1,-23616(v0)
8023b774:	3c028040 	lui	v0,0x8040
8023b778:	8c456458 	lw	a1,25688(v0)
8023b77c:	3406a3ac 	li	a2,0xa3ac
8023b780:	02263021 	addu	a2,s1,a2
8023b784:	0c00d050 	jal	80034140 <queue_work_on>
8023b788:	24040001 	li	a0,1
8023b78c:	1000ffde 	b	8023b708 <rtl9602c_offload_block_atomic+0x64>
8023b790:	00000000 	nop
8023b794:	9042a3bd 	lbu	v0,-23619(v0)
8023b798:	1440ffdb 	bnez	v0,8023b708 <rtl9602c_offload_block_atomic+0x64>
8023b79c:	3c028040 	lui	v0,0x8040
8023b7a0:	1000fff6 	b	8023b77c <rtl9602c_offload_block_atomic+0xd8>
8023b7a4:	8c456458 	lw	a1,25688(v0)

Disassembly of section .init.text:
