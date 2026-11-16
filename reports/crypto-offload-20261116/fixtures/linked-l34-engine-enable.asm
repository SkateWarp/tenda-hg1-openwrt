
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

80233ae0 <l34_engine_on.part.0>:
80233ae0:	27bdffc8 	addiu	sp,sp,-56
80233ae4:	afbf0034 	sw	ra,52(sp)
80233ae8:	afb70030 	sw	s7,48(sp)
80233aec:	afb6002c 	sw	s6,44(sp)
80233af0:	afb50028 	sw	s5,40(sp)
80233af4:	afb40024 	sw	s4,36(sp)
80233af8:	afb30020 	sw	s3,32(sp)
80233afc:	afb2001c 	sw	s2,28(sp)
80233b00:	afb10018 	sw	s1,24(sp)
80233b04:	afb00014 	sw	s0,20(sp)
80233b08:	0c01f229 	jal	8007c8a4 <ktime_get>
80233b0c:	00809025 	move	s2,a0
80233b10:	3c17001e 	lui	s7,0x1e
80233b14:	36f78480 	ori	s7,s7,0x8480
80233b18:	0077b821 	addu	s7,v1,s7
80233b1c:	02e3a82b 	sltu	s5,s7,v1
80233b20:	02a2a821 	addu	s5,s5,v0
80233b24:	3c138044 	lui	s3,0x8044
80233b28:	3c160080 	lui	s6,0x80
80233b2c:	0c01f229 	jal	8007c8a4 <ktime_get>
80233b30:	00000000 	nop
80233b34:	0060a025 	move	s4,v1
80233b38:	00408025 	move	s0,v0
80233b3c:	8e510004 	lw	s1,4(s2)
80233b40:	0000000f 	sync
80233b44:	8e62aaf4 	lw	v0,-21772(s3)
80233b48:	0040f809 	jalr	v0
80233b4c:	02368821 	addu	s1,s1,s6
80233b50:	8e220104 	lw	v0,260(s1)
80233b54:	0000000f 	sync
80233b58:	3043ffec 	andi	v1,v0,0xffec
80233b5c:	02b0382a 	slt	a3,s5,s0
80233b60:	24060002 	li	a2,2
80233b64:	24050001 	li	a1,1
80233b68:	10600009 	beqz	v1,80233b90 <l34_engine_on.part.0+0xb0>
80233b6c:	24040001 	li	a0,1
80233b70:	14e00060 	bnez	a3,80233cf4 <l34_engine_on.part.0+0x214>
80233b74:	00000000 	nop
80233b78:	1215005c 	beq	s0,s5,80233cec <l34_engine_on.part.0+0x20c>
80233b7c:	02f4a02b 	sltu	s4,s7,s4
80233b80:	0c0eabb6 	jal	803aaed8 <usleep_range_state>
80233b84:	00000000 	nop
80233b88:	1000ffe8 	b	80233b2c <l34_engine_on.part.0+0x4c>
80233b8c:	00000000 	nop
80233b90:	3450ffec 	ori	s0,v0,0xffec
80233b94:	8e510004 	lw	s1,4(s2)
80233b98:	0000000f 	sync
80233b9c:	8e62aaf4 	lw	v0,-21772(s3)
80233ba0:	0040f809 	jalr	v0
80233ba4:	02368821 	addu	s1,s1,s6
80233ba8:	ae300104 	sw	s0,260(s1)
80233bac:	0c01f229 	jal	8007c8a4 <ktime_get>
80233bb0:	3c16001e 	lui	s6,0x1e
80233bb4:	36d68480 	ori	s6,s6,0x8480
80233bb8:	0076b021 	addu	s6,v1,s6
80233bbc:	02c3a02b 	sltu	s4,s6,v1
80233bc0:	0282a021 	addu	s4,s4,v0
80233bc4:	3c150080 	lui	s5,0x80
80233bc8:	0c01f229 	jal	8007c8a4 <ktime_get>
80233bcc:	00000000 	nop
80233bd0:	00608825 	move	s1,v1
80233bd4:	00408025 	move	s0,v0
80233bd8:	8e570004 	lw	s7,4(s2)
80233bdc:	0000000f 	sync
80233be0:	8e62aaf4 	lw	v0,-21772(s3)
80233be4:	0040f809 	jalr	v0
80233be8:	02f5b821 	addu	s7,s7,s5
80233bec:	8ee30104 	lw	v1,260(s7)
80233bf0:	0000000f 	sync
80233bf4:	3063ffec 	andi	v1,v1,0xffec
80233bf8:	0290102a 	slt	v0,s4,s0
80233bfc:	24060002 	li	a2,2
80233c00:	24050001 	li	a1,1
80233c04:	10600009 	beqz	v1,80233c2c <l34_engine_on.part.0+0x14c>
80233c08:	24040001 	li	a0,1
80233c0c:	1440003a 	bnez	v0,80233cf8 <l34_engine_on.part.0+0x218>
80233c10:	2402ff6f 	li	v0,-145
80233c14:	12140043 	beq	s0,s4,80233d24 <l34_engine_on.part.0+0x244>
80233c18:	02d1882b 	sltu	s1,s6,s1
80233c1c:	0c0eabb6 	jal	803aaed8 <usleep_range_state>
80233c20:	00000000 	nop
80233c24:	1000ffe8 	b	80233bc8 <l34_engine_on.part.0+0xe8>
80233c28:	00000000 	nop
80233c2c:	8e500004 	lw	s0,4(s2)
80233c30:	0000000f 	sync
80233c34:	8e62aaf4 	lw	v0,-21772(s3)
80233c38:	0040f809 	jalr	v0
80233c3c:	02158021 	addu	s0,s0,s5
80233c40:	8e100010 	lw	s0,16(s0)
80233c44:	0000000f 	sync
80233c48:	3c029fff 	lui	v0,0x9fff
80233c4c:	3442fcff 	ori	v0,v0,0xfcff
80233c50:	02028024 	and	s0,s0,v0
80233c54:	3c020080 	lui	v0,0x80
80233c58:	24421e00 	addiu	v0,v0,7680
80233c5c:	02028025 	or	s0,s0,v0
80233c60:	8e510004 	lw	s1,4(s2)
80233c64:	0000000f 	sync
80233c68:	8e62aaf4 	lw	v0,-21772(s3)
80233c6c:	0040f809 	jalr	v0
80233c70:	02358821 	addu	s1,s1,s5
80233c74:	ae300010 	sw	s0,16(s1)
80233c78:	8e500004 	lw	s0,4(s2)
80233c7c:	0000000f 	sync
80233c80:	8e62aaf4 	lw	v0,-21772(s3)
80233c84:	0040f809 	jalr	v0
80233c88:	02158021 	addu	s0,s0,s5
80233c8c:	8e100200 	lw	s0,512(s0)
80233c90:	0000000f 	sync
80233c94:	2402ffe3 	li	v0,-29
80233c98:	02028024 	and	s0,s0,v0
80233c9c:	3610000c 	ori	s0,s0,0xc
80233ca0:	8e510004 	lw	s1,4(s2)
80233ca4:	0000000f 	sync
80233ca8:	8e62aaf4 	lw	v0,-21772(s3)
80233cac:	0040f809 	jalr	v0
80233cb0:	02358821 	addu	s1,s1,s5
80233cb4:	ae300200 	sw	s0,512(s1)
80233cb8:	24050001 	li	a1,1
80233cbc:	02402025 	move	a0,s2
80233cc0:	8fbf0034 	lw	ra,52(sp)
80233cc4:	8fb70030 	lw	s7,48(sp)
80233cc8:	8fb6002c 	lw	s6,44(sp)
80233ccc:	8fb50028 	lw	s5,40(sp)
80233cd0:	8fb40024 	lw	s4,36(sp)
80233cd4:	8fb30020 	lw	s3,32(sp)
80233cd8:	8fb2001c 	lw	s2,28(sp)
80233cdc:	8fb10018 	lw	s1,24(sp)
80233ce0:	8fb00014 	lw	s0,20(sp)
80233ce4:	0808cd4b 	j	8023352c <l34_lookup_set>
80233ce8:	27bd0038 	addiu	sp,sp,56
80233cec:	1280ffa4 	beqz	s4,80233b80 <l34_engine_on.part.0+0xa0>
80233cf0:	00000000 	nop
80233cf4:	2402ff6f 	li	v0,-145
80233cf8:	8fbf0034 	lw	ra,52(sp)
80233cfc:	8fb70030 	lw	s7,48(sp)
80233d00:	8fb6002c 	lw	s6,44(sp)
80233d04:	8fb50028 	lw	s5,40(sp)
80233d08:	8fb40024 	lw	s4,36(sp)
80233d0c:	8fb30020 	lw	s3,32(sp)
80233d10:	8fb2001c 	lw	s2,28(sp)
80233d14:	8fb10018 	lw	s1,24(sp)
80233d18:	8fb00014 	lw	s0,20(sp)
80233d1c:	03e00008 	jr	ra
80233d20:	27bd0038 	addiu	sp,sp,56
80233d24:	1620fff4 	bnez	s1,80233cf8 <l34_engine_on.part.0+0x218>
80233d28:	2402ff6f 	li	v0,-145
80233d2c:	0c0eabb6 	jal	803aaed8 <usleep_range_state>
80233d30:	00000000 	nop
80233d34:	1000ffa4 	b	80233bc8 <l34_engine_on.part.0+0xe8>
80233d38:	00000000 	nop

Disassembly of section .init.text:
