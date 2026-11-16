
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

802499c8 <luna_op_aes_stage_key>:
802499c8:	27bdffc0 	addiu	sp,sp,-64
802499cc:	afbf003c 	sw	ra,60(sp)
802499d0:	afbe0038 	sw	s8,56(sp)
802499d4:	afb70034 	sw	s7,52(sp)
802499d8:	afb60030 	sw	s6,48(sp)
802499dc:	afb5002c 	sw	s5,44(sp)
802499e0:	afb40028 	sw	s4,40(sp)
802499e4:	afb30024 	sw	s3,36(sp)
802499e8:	afb20020 	sw	s2,32(sp)
802499ec:	afb1001c 	sw	s1,28(sp)
802499f0:	afb00018 	sw	s0,24(sp)
802499f4:	3c1e805c 	lui	s8,0x805c
802499f8:	8fc2bb88 	lw	v0,-17528(s8)
802499fc:	3c17805c 	lui	s7,0x805c
80249a00:	34420002 	ori	v0,v0,0x2
80249a04:	afc2bb88 	sw	v0,-17528(s8)
80249a08:	92e2cdb6 	lbu	v0,-12874(s7)
80249a0c:	304200ff 	andi	v0,v0,0xff
80249a10:	10400005 	beqz	v0,80249a28 <luna_op_aes_stage_key+0x60>
80249a14:	3c02805c 	lui	v0,0x805c
80249a18:	afa20014 	sw	v0,20(sp)
80249a1c:	9042bb82 	lbu	v0,-17534(v0)
80249a20:	1440000e 	bnez	v0,80249a5c <luna_op_aes_stage_key+0x94>
80249a24:	00000000 	nop
80249a28:	2402fff5 	li	v0,-11
80249a2c:	8fbf003c 	lw	ra,60(sp)
80249a30:	8fbe0038 	lw	s8,56(sp)
80249a34:	8fb70034 	lw	s7,52(sp)
80249a38:	8fb60030 	lw	s6,48(sp)
80249a3c:	8fb5002c 	lw	s5,44(sp)
80249a40:	8fb40028 	lw	s4,40(sp)
80249a44:	8fb30024 	lw	s3,36(sp)
80249a48:	8fb20020 	lw	s2,32(sp)
80249a4c:	8fb1001c 	lw	s1,28(sp)
80249a50:	8fb00018 	lw	s0,24(sp)
80249a54:	03e00008 	jr	ra
80249a58:	27bd0040 	addiu	sp,sp,64
80249a5c:	0c0917d8 	jal	80245f60 <luna_aes_park_valid.part.0>
80249a60:	00a0b025 	move	s6,a1
80249a64:	1040fff0 	beqz	v0,80249a28 <luna_op_aes_stage_key+0x60>
80249a68:	3c10805c 	lui	s0,0x805c
80249a6c:	2610a888 	addiu	s0,s0,-22392
80249a70:	8e020010 	lw	v0,16(s0)
80249a74:	1040000a 	beqz	v0,80249aa0 <luna_op_aes_stage_key+0xd8>
80249a78:	00000000 	nop
80249a7c:	24110001 	li	s1,1
80249a80:	a2110014 	sb	s1,20(s0)
80249a84:	8c430008 	lw	v1,8(v0)
80249a88:	10600089 	beqz	v1,80249cb0 <luna_op_aes_stage_key+0x2e8>
80249a8c:	8e040004 	lw	a0,4(s0)
80249a90:	0060f809 	jalr	v1
80249a94:	00000000 	nop
80249a98:	1440ffe5 	bnez	v0,80249a30 <luna_op_aes_stage_key+0x68>
80249a9c:	8fbf003c 	lw	ra,60(sp)
80249aa0:	92e2cdb6 	lbu	v0,-12874(s7)
80249aa4:	304200ff 	andi	v0,v0,0xff
80249aa8:	1040ffdf 	beqz	v0,80249a28 <luna_op_aes_stage_key+0x60>
80249aac:	8fa20014 	lw	v0,20(sp)
80249ab0:	9042bb82 	lbu	v0,-17534(v0)
80249ab4:	1040ffdd 	beqz	v0,80249a2c <luna_op_aes_stage_key+0x64>
80249ab8:	2402fff5 	li	v0,-11
80249abc:	0c0917d8 	jal	80245f60 <luna_aes_park_valid.part.0>
80249ac0:	00000000 	nop
80249ac4:	1040ffd8 	beqz	v0,80249a28 <luna_op_aes_stage_key+0x60>
80249ac8:	3c13805c 	lui	s3,0x805c
80249acc:	8e71cdc0 	lw	s1,-12864(s3)
80249ad0:	0000000f 	sync
80249ad4:	3c128044 	lui	s2,0x8044
80249ad8:	8e42aaf4 	lw	v0,-21772(s2)
80249adc:	0040f809 	jalr	v0
80249ae0:	00000000 	nop
80249ae4:	8e70cdc0 	lw	s0,-12864(s3)
80249ae8:	ae203010 	sw	zero,12304(s1)
80249aec:	0000000f 	sync
80249af0:	8e42aaf4 	lw	v0,-21772(s2)
80249af4:	0040f809 	jalr	v0
80249af8:	00000000 	nop
80249afc:	34028000 	li	v0,0x8000
80249b00:	ae023010 	sw	v0,12304(s0)
80249b04:	8e70cdc0 	lw	s0,-12864(s3)
80249b08:	0000000f 	sync
80249b0c:	8e42aaf4 	lw	v0,-21772(s2)
80249b10:	0040f809 	jalr	v0
80249b14:	00000000 	nop
80249b18:	8e023010 	lw	v0,12304(s0)
80249b1c:	0000000f 	sync
80249b20:	30424000 	andi	v0,v0,0x4000
80249b24:	0000a825 	move	s5,zero
80249b28:	14400073 	bnez	v0,80249cf8 <luna_op_aes_stage_key+0x330>
80249b2c:	241400c8 	li	s4,200
80249b30:	92d00000 	lbu	s0,0(s6)
80249b34:	92c20001 	lbu	v0,1(s6)
80249b38:	8e71cdc0 	lw	s1,-12864(s3)
80249b3c:	00108200 	sll	s0,s0,0x8
80249b40:	02028025 	or	s0,s0,v0
80249b44:	0000000f 	sync
80249b48:	8e42aaf4 	lw	v0,-21772(s2)
80249b4c:	0040f809 	jalr	v0
80249b50:	00000000 	nop
80249b54:	8e263024 	lw	a2,12324(s1)
80249b58:	0000000f 	sync
80249b5c:	02061026 	xor	v0,s0,a2
80249b60:	3042ffff 	andi	v0,v0,0xffff
80249b64:	00463026 	xor	a2,v0,a2
80249b68:	24053024 	li	a1,12324
80249b6c:	0c090c36 	jal	802430d8 <gpon_hwio_wr>
80249b70:	00002025 	move	a0,zero
80249b74:	8e71cdc0 	lw	s1,-12864(s3)
80249b78:	0000000f 	sync
80249b7c:	8e42aaf4 	lw	v0,-21772(s2)
80249b80:	0040f809 	jalr	v0
80249b84:	00000000 	nop
80249b88:	8e223024 	lw	v0,12324(s1)
80249b8c:	0000000f 	sync
80249b90:	3042ffff 	andi	v0,v0,0xffff
80249b94:	16020058 	bne	s0,v0,80249cf8 <luna_op_aes_stage_key+0x330>
80249b98:	8e70cdc0 	lw	s0,-12864(s3)
80249b9c:	0000000f 	sync
80249ba0:	8e42aaf4 	lw	v0,-21772(s2)
80249ba4:	0040f809 	jalr	v0
80249ba8:	00000000 	nop
80249bac:	ae153020 	sw	s5,12320(s0)
80249bb0:	36b08000 	ori	s0,s5,0x8000
80249bb4:	8e71cdc0 	lw	s1,-12864(s3)
80249bb8:	0000000f 	sync
80249bbc:	8e42aaf4 	lw	v0,-21772(s2)
80249bc0:	0040f809 	jalr	v0
80249bc4:	00000000 	nop
80249bc8:	ae303020 	sw	s0,12320(s1)
80249bcc:	10000005 	b	80249be4 <luna_op_aes_stage_key+0x21c>
80249bd0:	00008025 	move	s0,zero
80249bd4:	0c0e9294 	jal	803a4a50 <__udelay>
80249bd8:	26100001 	addiu	s0,s0,1
80249bdc:	12140053 	beq	s0,s4,80249d2c <luna_op_aes_stage_key+0x364>
80249be0:	00000000 	nop
80249be4:	8e71cdc0 	lw	s1,-12864(s3)
80249be8:	0000000f 	sync
80249bec:	8e42aaf4 	lw	v0,-21772(s2)
80249bf0:	0040f809 	jalr	v0
80249bf4:	00000000 	nop
80249bf8:	8e223020 	lw	v0,12320(s1)
80249bfc:	0000000f 	sync
80249c00:	30424000 	andi	v0,v0,0x4000
80249c04:	1040fff3 	beqz	v0,80249bd4 <luna_op_aes_stage_key+0x20c>
80249c08:	24040005 	li	a0,5
80249c0c:	8e70cdc0 	lw	s0,-12864(s3)
80249c10:	0000000f 	sync
80249c14:	8e42aaf4 	lw	v0,-21772(s2)
80249c18:	0040f809 	jalr	v0
80249c1c:	00000000 	nop
80249c20:	8e023020 	lw	v0,12320(s0)
80249c24:	0000000f 	sync
80249c28:	30420007 	andi	v0,v0,0x7
80249c2c:	14550033 	bne	v0,s5,80249cfc <luna_op_aes_stage_key+0x334>
80249c30:	2402fffb 	li	v0,-5
80249c34:	92e2cdb6 	lbu	v0,-12874(s7)
80249c38:	304200ff 	andi	v0,v0,0xff
80249c3c:	1040002e 	beqz	v0,80249cf8 <luna_op_aes_stage_key+0x330>
80249c40:	8fa20014 	lw	v0,20(sp)
80249c44:	9042bb82 	lbu	v0,-17534(v0)
80249c48:	1040002c 	beqz	v0,80249cfc <luna_op_aes_stage_key+0x334>
80249c4c:	2402fffb 	li	v0,-5
80249c50:	0c0917d8 	jal	80245f60 <luna_aes_park_valid.part.0>
80249c54:	00000000 	nop
80249c58:	10400027 	beqz	v0,80249cf8 <luna_op_aes_stage_key+0x330>
80249c5c:	26b50001 	addiu	s5,s5,1
80249c60:	24020008 	li	v0,8
80249c64:	16a2ffb2 	bne	s5,v0,80249b30 <luna_op_aes_stage_key+0x168>
80249c68:	26d60002 	addiu	s6,s6,2
80249c6c:	8fc3bb88 	lw	v1,-17528(s8)
80249c70:	00001025 	move	v0,zero
80249c74:	2404fffd 	li	a0,-3
80249c78:	00641824 	and	v1,v1,a0
80249c7c:	afc3bb88 	sw	v1,-17528(s8)
80249c80:	8fbf003c 	lw	ra,60(sp)
80249c84:	8fbe0038 	lw	s8,56(sp)
80249c88:	8fb70034 	lw	s7,52(sp)
80249c8c:	8fb60030 	lw	s6,48(sp)
80249c90:	8fb5002c 	lw	s5,44(sp)
80249c94:	8fb40028 	lw	s4,40(sp)
80249c98:	8fb30024 	lw	s3,36(sp)
80249c9c:	8fb20020 	lw	s2,32(sp)
80249ca0:	8fb1001c 	lw	s1,28(sp)
80249ca4:	8fb00018 	lw	s0,24(sp)
80249ca8:	03e00008 	jr	ra
80249cac:	27bd0040 	addiu	sp,sp,64
80249cb0:	8c420000 	lw	v0,0(v0)
80249cb4:	0040f809 	jalr	v0
80249cb8:	00002825 	move	a1,zero
80249cbc:	1040ff78 	beqz	v0,80249aa0 <luna_op_aes_stage_key+0xd8>
80249cc0:	00000000 	nop
80249cc4:	a2110014 	sb	s1,20(s0)
80249cc8:	8fbf003c 	lw	ra,60(sp)
80249ccc:	8fbe0038 	lw	s8,56(sp)
80249cd0:	8fb70034 	lw	s7,52(sp)
80249cd4:	8fb60030 	lw	s6,48(sp)
80249cd8:	8fb5002c 	lw	s5,44(sp)
80249cdc:	8fb40028 	lw	s4,40(sp)
80249ce0:	8fb30024 	lw	s3,36(sp)
80249ce4:	8fb20020 	lw	s2,32(sp)
80249ce8:	8fb1001c 	lw	s1,28(sp)
80249cec:	8fb00018 	lw	s0,24(sp)
80249cf0:	03e00008 	jr	ra
80249cf4:	27bd0040 	addiu	sp,sp,64
80249cf8:	2402fffb 	li	v0,-5
80249cfc:	8fbf003c 	lw	ra,60(sp)
80249d00:	8fbe0038 	lw	s8,56(sp)
80249d04:	8fb70034 	lw	s7,52(sp)
80249d08:	8fb60030 	lw	s6,48(sp)
80249d0c:	8fb5002c 	lw	s5,44(sp)
80249d10:	8fb40028 	lw	s4,40(sp)
80249d14:	8fb30024 	lw	s3,36(sp)
80249d18:	8fb20020 	lw	s2,32(sp)
80249d1c:	8fb1001c 	lw	s1,28(sp)
80249d20:	8fb00018 	lw	s0,24(sp)
80249d24:	03e00008 	jr	ra
80249d28:	27bd0040 	addiu	sp,sp,64
80249d2c:	8e70cdc0 	lw	s0,-12864(s3)
80249d30:	0000000f 	sync
80249d34:	8e42aaf4 	lw	v0,-21772(s2)
80249d38:	0040f809 	jalr	v0
80249d3c:	00000000 	nop
80249d40:	8e023020 	lw	v0,12320(s0)
80249d44:	0000000f 	sync
80249d48:	30424000 	andi	v0,v0,0x4000
80249d4c:	1440ffb0 	bnez	v0,80249c10 <luna_op_aes_stage_key+0x248>
80249d50:	8e70cdc0 	lw	s0,-12864(s3)
80249d54:	1000ff35 	b	80249a2c <luna_op_aes_stage_key+0x64>
80249d58:	2402ff6f 	li	v0,-145

Disassembly of section .init.text:
