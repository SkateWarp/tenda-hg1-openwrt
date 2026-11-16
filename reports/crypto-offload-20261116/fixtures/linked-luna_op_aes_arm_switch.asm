
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

80248d98 <luna_op_aes_arm_switch>:
80248d98:	3c02805c 	lui	v0,0x805c
80248d9c:	9042cdb6 	lbu	v0,-12874(v0)
80248da0:	304200ff 	andi	v0,v0,0xff
80248da4:	10400091 	beqz	v0,80248fec <luna_op_aes_arm_switch+0x254>
80248da8:	00000000 	nop
80248dac:	27bdffd0 	addiu	sp,sp,-48
80248db0:	afbf002c 	sw	ra,44(sp)
80248db4:	afb60028 	sw	s6,40(sp)
80248db8:	afb50024 	sw	s5,36(sp)
80248dbc:	afb40020 	sw	s4,32(sp)
80248dc0:	afb3001c 	sw	s3,28(sp)
80248dc4:	afb20018 	sw	s2,24(sp)
80248dc8:	afb10014 	sw	s1,20(sp)
80248dcc:	afb00010 	sw	s0,16(sp)
80248dd0:	3c114000 	lui	s1,0x4000
80248dd4:	00b1102b 	sltu	v0,a1,s1
80248dd8:	10400078 	beqz	v0,80248fbc <luna_op_aes_arm_switch+0x224>
80248ddc:	00a08025 	move	s0,a1
80248de0:	3c13805c 	lui	s3,0x805c
80248de4:	8e74cdc0 	lw	s4,-12864(s3)
80248de8:	0000000f 	sync
80248dec:	3c128044 	lui	s2,0x8044
80248df0:	8e42aaf4 	lw	v0,-21772(s2)
80248df4:	0040f809 	jalr	v0
80248df8:	00000000 	nop
80248dfc:	8e821048 	lw	v0,4168(s4)
80248e00:	0000000f 	sync
80248e04:	02021023 	subu	v0,s0,v0
80248e08:	2631ffff 	addiu	s1,s1,-1
80248e0c:	00511024 	and	v0,v0,s1
80248e10:	2442ffff 	addiu	v0,v0,-1
80248e14:	3c031fff 	lui	v1,0x1fff
80248e18:	3463ffff 	ori	v1,v1,0xffff
80248e1c:	0043102b 	sltu	v0,v0,v1
80248e20:	1040006a 	beqz	v0,80248fcc <luna_op_aes_arm_switch+0x234>
80248e24:	3c14805c 	lui	s4,0x805c
80248e28:	8e82bb88 	lw	v0,-17528(s4)
80248e2c:	30420003 	andi	v0,v0,0x3
80248e30:	14400060 	bnez	v0,80248fb4 <luna_op_aes_arm_switch+0x21c>
80248e34:	3c11805c 	lui	s1,0x805c
80248e38:	2631a888 	addiu	s1,s1,-22392
80248e3c:	8e220010 	lw	v0,16(s1)
80248e40:	1040001b 	beqz	v0,80248eb0 <luna_op_aes_arm_switch+0x118>
80248e44:	24150001 	li	s5,1
80248e48:	a2350014 	sb	s5,20(s1)
80248e4c:	8c430008 	lw	v1,8(v0)
80248e50:	10600012 	beqz	v1,80248e9c <luna_op_aes_arm_switch+0x104>
80248e54:	8e240004 	lw	a0,4(s1)
80248e58:	0060f809 	jalr	v1
80248e5c:	00000000 	nop
80248e60:	10400014 	beqz	v0,80248eb4 <luna_op_aes_arm_switch+0x11c>
80248e64:	8e71cdc0 	lw	s1,-12864(s3)
80248e68:	8e83bb88 	lw	v1,-17528(s4)
80248e6c:	34630004 	ori	v1,v1,0x4
80248e70:	ae83bb88 	sw	v1,-17528(s4)
80248e74:	8fbf002c 	lw	ra,44(sp)
80248e78:	8fb60028 	lw	s6,40(sp)
80248e7c:	8fb50024 	lw	s5,36(sp)
80248e80:	8fb40020 	lw	s4,32(sp)
80248e84:	8fb3001c 	lw	s3,28(sp)
80248e88:	8fb20018 	lw	s2,24(sp)
80248e8c:	8fb10014 	lw	s1,20(sp)
80248e90:	8fb00010 	lw	s0,16(sp)
80248e94:	03e00008 	jr	ra
80248e98:	27bd0030 	addiu	sp,sp,48
80248e9c:	8c420000 	lw	v0,0(v0)
80248ea0:	0040f809 	jalr	v0
80248ea4:	00002825 	move	a1,zero
80248ea8:	14400040 	bnez	v0,80248fac <luna_op_aes_arm_switch+0x214>
80248eac:	00000000 	nop
80248eb0:	8e71cdc0 	lw	s1,-12864(s3)
80248eb4:	0000000f 	sync
80248eb8:	8e42aaf4 	lw	v0,-21772(s2)
80248ebc:	0040f809 	jalr	v0
80248ec0:	00000000 	nop
80248ec4:	8e221048 	lw	v0,4168(s1)
80248ec8:	0000000f 	sync
80248ecc:	02021023 	subu	v0,s0,v0
80248ed0:	3c153fff 	lui	s5,0x3fff
80248ed4:	36b5ffff 	ori	s5,s5,0xffff
80248ed8:	00551024 	and	v0,v0,s5
80248edc:	2442ffff 	addiu	v0,v0,-1
80248ee0:	3c111fff 	lui	s1,0x1fff
80248ee4:	3631ffff 	ori	s1,s1,0xffff
80248ee8:	0051102b 	sltu	v0,v0,s1
80248eec:	10400037 	beqz	v0,80248fcc <luna_op_aes_arm_switch+0x234>
80248ef0:	24053014 	li	a1,12308
80248ef4:	00002025 	move	a0,zero
80248ef8:	3c02805c 	lui	v0,0x805c
80248efc:	0c090d1f 	jal	8024347c <gpon_hwio_rd>
80248f00:	a040bb82 	sb	zero,-17534(v0)
80248f04:	02023026 	xor	a2,s0,v0
80248f08:	00d53024 	and	a2,a2,s5
80248f0c:	00c23026 	xor	a2,a2,v0
80248f10:	24053014 	li	a1,12308
80248f14:	0c090c36 	jal	802430d8 <gpon_hwio_wr>
80248f18:	00002025 	move	a0,zero
80248f1c:	8e76cdc0 	lw	s6,-12864(s3)
80248f20:	0000000f 	sync
80248f24:	8e42aaf4 	lw	v0,-21772(s2)
80248f28:	0040f809 	jalr	v0
80248f2c:	00000000 	nop
80248f30:	8ec23014 	lw	v0,12308(s6)
80248f34:	0000000f 	sync
80248f38:	00551024 	and	v0,v0,s5
80248f3c:	16020025 	bne	s0,v0,80248fd4 <luna_op_aes_arm_switch+0x23c>
80248f40:	8e73cdc0 	lw	s3,-12864(s3)
80248f44:	0000000f 	sync
80248f48:	8e42aaf4 	lw	v0,-21772(s2)
80248f4c:	0040f809 	jalr	v0
80248f50:	00000000 	nop
80248f54:	8e621048 	lw	v0,4168(s3)
80248f58:	0000000f 	sync
80248f5c:	02028023 	subu	s0,s0,v0
80248f60:	02158024 	and	s0,s0,s5
80248f64:	2610ffff 	addiu	s0,s0,-1
80248f68:	0211802b 	sltu	s0,s0,s1
80248f6c:	12000015 	beqz	s0,80248fc4 <luna_op_aes_arm_switch+0x22c>
80248f70:	8e82bb88 	lw	v0,-17528(s4)
80248f74:	2403fffb 	li	v1,-5
80248f78:	00431024 	and	v0,v0,v1
80248f7c:	ae82bb88 	sw	v0,-17528(s4)
80248f80:	00001025 	move	v0,zero
80248f84:	8fbf002c 	lw	ra,44(sp)
80248f88:	8fb60028 	lw	s6,40(sp)
80248f8c:	8fb50024 	lw	s5,36(sp)
80248f90:	8fb40020 	lw	s4,32(sp)
80248f94:	8fb3001c 	lw	s3,28(sp)
80248f98:	8fb20018 	lw	s2,24(sp)
80248f9c:	8fb10014 	lw	s1,20(sp)
80248fa0:	8fb00010 	lw	s0,16(sp)
80248fa4:	03e00008 	jr	ra
80248fa8:	27bd0030 	addiu	sp,sp,48
80248fac:	1000ffae 	b	80248e68 <luna_op_aes_arm_switch+0xd0>
80248fb0:	a2350014 	sb	s5,20(s1)
80248fb4:	1000ffaf 	b	80248e74 <luna_op_aes_arm_switch+0xdc>
80248fb8:	2402fff5 	li	v0,-11
80248fbc:	1000ffad 	b	80248e74 <luna_op_aes_arm_switch+0xdc>
80248fc0:	2402ffea 	li	v0,-22
80248fc4:	34420004 	ori	v0,v0,0x4
80248fc8:	ae82bb88 	sw	v0,-17528(s4)
80248fcc:	1000ffa9 	b	80248e74 <luna_op_aes_arm_switch+0xdc>
80248fd0:	2402ffc2 	li	v0,-62
80248fd4:	8e83bb88 	lw	v1,-17528(s4)
80248fd8:	2402fffb 	li	v0,-5
80248fdc:	34630004 	ori	v1,v1,0x4
80248fe0:	ae83bb88 	sw	v1,-17528(s4)
80248fe4:	1000ffa4 	b	80248e78 <luna_op_aes_arm_switch+0xe0>
80248fe8:	8fbf002c 	lw	ra,44(sp)
80248fec:	03e00008 	jr	ra
80248ff0:	2402fff5 	li	v0,-11

Disassembly of section .init.text:
