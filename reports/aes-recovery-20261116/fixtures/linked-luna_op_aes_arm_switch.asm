
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

80249270 <luna_op_aes_arm_switch>:
80249270:	27bdffd0 	addiu	sp,sp,-48
80249274:	afbf002c 	sw	ra,44(sp)
80249278:	afb30028 	sw	s3,40(sp)
8024927c:	afb20024 	sw	s2,36(sp)
80249280:	afb10020 	sw	s1,32(sp)
80249284:	afb0001c 	sw	s0,28(sp)
80249288:	00a08825 	move	s1,a1
8024928c:	27a50014 	addiu	a1,sp,20
80249290:	0c0923df 	jal	80248f7c <gpon_aes_arm_switch>
80249294:	02202025 	move	a0,s1
80249298:	8fb20014 	lw	s2,20(sp)
8024929c:	16400009 	bnez	s2,802492c4 <luna_op_aes_arm_switch+0x54>
802492a0:	00408025 	move	s0,v0
802492a4:	02001025 	move	v0,s0
802492a8:	8fbf002c 	lw	ra,44(sp)
802492ac:	8fb30028 	lw	s3,40(sp)
802492b0:	8fb20024 	lw	s2,36(sp)
802492b4:	8fb10020 	lw	s1,32(sp)
802492b8:	8fb0001c 	lw	s0,28(sp)
802492bc:	03e00008 	jr	ra
802492c0:	27bd0030 	addiu	sp,sp,48
802492c4:	3c13805c 	lui	s3,0x805c
802492c8:	0c09c0de 	jal	80270378 <gpon_ploam_key_uncertain>
802492cc:	2664c96c 	addiu	a0,s3,-13972
802492d0:	24020001 	li	v0,1
802492d4:	1642fff4 	bne	s2,v0,802492a8 <luna_op_aes_arm_switch+0x38>
802492d8:	02001025 	move	v0,s0
802492dc:	0c09c0e9 	jal	802703a4 <gpon_ploam_poll_keys>
802492e0:	2664c96c 	addiu	a0,s3,-13972
802492e4:	2673c96c 	addiu	s3,s3,-13972
802492e8:	92620288 	lbu	v0,648(s3)
802492ec:	1040ffee 	beqz	v0,802492a8 <luna_op_aes_arm_switch+0x38>
802492f0:	02001025 	move	v0,s0
802492f4:	9262028b 	lbu	v0,651(s3)
802492f8:	1440ffeb 	bnez	v0,802492a8 <luna_op_aes_arm_switch+0x38>
802492fc:	02001025 	move	v0,s0
80249300:	27a50014 	addiu	a1,sp,20
80249304:	0c0923df 	jal	80248f7c <gpon_aes_arm_switch>
80249308:	02202025 	move	a0,s1
8024930c:	8fa30014 	lw	v1,20(sp)
80249310:	1060ffe4 	beqz	v1,802492a4 <luna_op_aes_arm_switch+0x34>
80249314:	00408025 	move	s0,v0
80249318:	0c09c0de 	jal	80270378 <gpon_ploam_key_uncertain>
8024931c:	02602025 	move	a0,s3
80249320:	1000ffe1 	b	802492a8 <luna_op_aes_arm_switch+0x38>
80249324:	02001025 	move	v0,s0

Disassembly of section .init.text:
