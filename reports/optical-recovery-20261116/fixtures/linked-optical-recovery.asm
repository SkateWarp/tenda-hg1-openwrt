
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

802505f0 <hg1_optics_recover_locked>:
802505f0:	27bdffb8 	addiu	sp,sp,-72
802505f4:	afbf0044 	sw	ra,68(sp)
802505f8:	afb70040 	sw	s7,64(sp)
802505fc:	afb6003c 	sw	s6,60(sp)
80250600:	afb50038 	sw	s5,56(sp)
80250604:	afb40034 	sw	s4,52(sp)
80250608:	afb30030 	sw	s3,48(sp)
8025060c:	afb2002c 	sw	s2,44(sp)
80250610:	afb10028 	sw	s1,40(sp)
80250614:	afb00024 	sw	s0,36(sp)
80250618:	3c12805b 	lui	s2,0x805b
8025061c:	26524f08 	addiu	s2,s2,20232
80250620:	924206b1 	lbu	v0,1713(s2)
80250624:	14400060 	bnez	v0,802507a8 <hg1_optics_recover_locked+0x1b8>
80250628:	afa0001c 	sw	zero,28(sp)
8025062c:	00809825 	move	s3,a0
80250630:	3c04805b 	lui	a0,0x805b
80250634:	24904eb8 	addiu	s0,a0,20152
80250638:	92020001 	lbu	v0,1(s0)
8025063c:	14400051 	bnez	v0,80250784 <hg1_optics_recover_locked+0x194>
80250640:	24020005 	li	v0,5
80250644:	0c08faed 	jal	8023ebb4 <hg1_optics_recovery_allowed_locked>
80250648:	a2000001 	sb	zero,1(s0)
8025064c:	104000ad 	beqz	v0,80250904 <hg1_optics_recover_locked+0x314>
80250650:	24020007 	li	v0,7
80250654:	12600025 	beqz	s3,802506ec <hg1_optics_recover_locked+0xfc>
80250658:	00000000 	nop
8025065c:	8e020014 	lw	v0,20(s0)
80250660:	1440009d 	bnez	v0,802508d8 <hg1_optics_recover_locked+0x2e8>
80250664:	90824eb8 	lbu	v0,20152(a0)
80250668:	1040003a 	beqz	v0,80250754 <hg1_optics_recover_locked+0x164>
8025066c:	2411fff5 	li	s1,-11
80250670:	0c01f229 	jal	8007c8a4 <ktime_get>
80250674:	00000000 	nop
80250678:	8e060044 	lw	a2,68(s0)
8025067c:	10c0001b 	beqz	a2,802506ec <hg1_optics_recover_locked+0xfc>
80250680:	00000000 	nop
80250684:	8e050034 	lw	a1,52(s0)
80250688:	8e040030 	lw	a0,48(s0)
8025068c:	00652823 	subu	a1,v1,a1
80250690:	0065382b 	sltu	a3,v1,a1
80250694:	00442023 	subu	a0,v0,a0
80250698:	00872023 	subu	a0,a0,a3
8025069c:	2c87008c 	sltiu	a3,a0,140
802506a0:	14e00051 	bnez	a3,802507e8 <hg1_optics_recover_locked+0x1f8>
802506a4:	24080001 	li	t0,1
802506a8:	00004025 	move	t0,zero
802506ac:	24040001 	li	a0,1
802506b0:	10c4000e 	beq	a2,a0,802506ec <hg1_optics_recover_locked+0xfc>
802506b4:	00000000 	nop
802506b8:	8e04003c 	lw	a0,60(s0)
802506bc:	8e050038 	lw	a1,56(s0)
802506c0:	00642023 	subu	a0,v1,a0
802506c4:	0064182b 	sltu	v1,v1,a0
802506c8:	00451023 	subu	v0,v0,a1
802506cc:	00431023 	subu	v0,v0,v1
802506d0:	2c43008c 	sltiu	v1,v0,140
802506d4:	10600005 	beqz	v1,802506ec <hg1_optics_recover_locked+0xfc>
802506d8:	2403008b 	li	v1,139
802506dc:	10430078 	beq	v0,v1,802508c0 <hg1_optics_recover_locked+0x2d0>
802506e0:	3c02b2c9 	lui	v0,0xb2c9
802506e4:	1500001b 	bnez	t0,80250754 <hg1_optics_recover_locked+0x164>
802506e8:	2411fff5 	li	s1,-11
802506ec:	8e030008 	lw	v1,8(s0)
802506f0:	8e4206b4 	lw	v0,1716(s2)
802506f4:	24040002 	li	a0,2
802506f8:	14600002 	bnez	v1,80250704 <hg1_optics_recover_locked+0x114>
802506fc:	ae040004 	sw	a0,4(s0)
80250700:	ae020008 	sw	v0,8(s0)
80250704:	00003025 	move	a2,zero
80250708:	3c05803d 	lui	a1,0x803d
8025070c:	24a53968 	addiu	a1,a1,14696
80250710:	27a4001c 	addiu	a0,sp,28
80250714:	0c088ae1 	jal	80222b84 <request_firmware_direct>
80250718:	ae02000c 	sw	v0,12(s0)
8025071c:	00408825 	move	s1,v0
80250720:	1440001b 	bnez	v0,80250790 <hg1_optics_recover_locked+0x1a0>
80250724:	8fa4001c 	lw	a0,28(sp)
80250728:	8c830000 	lw	v1,0(a0)
8025072c:	2402061e 	li	v0,1566
80250730:	10620037 	beq	v1,v0,80250810 <hg1_optics_recover_locked+0x220>
80250734:	00003025 	move	a2,zero
80250738:	10800028 	beqz	a0,802507dc <hg1_optics_recover_locked+0x1ec>
8025073c:	00000000 	nop
80250740:	0c088945 	jal	80222514 <release_firmware>
80250744:	2411ffea 	li	s1,-22
80250748:	24120004 	li	s2,4
8025074c:	ae110010 	sw	s1,16(s0)
80250750:	ae120004 	sw	s2,4(s0)
80250754:	02201025 	move	v0,s1
80250758:	8fbf0044 	lw	ra,68(sp)
8025075c:	8fb70040 	lw	s7,64(sp)
80250760:	8fb6003c 	lw	s6,60(sp)
80250764:	8fb50038 	lw	s5,56(sp)
80250768:	8fb40034 	lw	s4,52(sp)
8025076c:	8fb30030 	lw	s3,48(sp)
80250770:	8fb2002c 	lw	s2,44(sp)
80250774:	8fb10028 	lw	s1,40(sp)
80250778:	8fb00024 	lw	s0,36(sp)
8025077c:	03e00008 	jr	ra
80250780:	27bd0048 	addiu	sp,sp,72
80250784:	1000ffaf 	b	80250644 <hg1_optics_recover_locked+0x54>
80250788:	ae020004 	sw	v0,4(s0)
8025078c:	8fa4001c 	lw	a0,28(sp)
80250790:	1080ffee 	beqz	a0,8025074c <hg1_optics_recover_locked+0x15c>
80250794:	24120004 	li	s2,4
80250798:	0c088945 	jal	80222514 <release_firmware>
8025079c:	00000000 	nop
802507a0:	1000ffeb 	b	80250750 <hg1_optics_recover_locked+0x160>
802507a4:	ae110010 	sw	s1,16(s0)
802507a8:	00008825 	move	s1,zero
802507ac:	02201025 	move	v0,s1
802507b0:	8fbf0044 	lw	ra,68(sp)
802507b4:	8fb70040 	lw	s7,64(sp)
802507b8:	8fb6003c 	lw	s6,60(sp)
802507bc:	8fb50038 	lw	s5,56(sp)
802507c0:	8fb40034 	lw	s4,52(sp)
802507c4:	8fb30030 	lw	s3,48(sp)
802507c8:	8fb2002c 	lw	s2,44(sp)
802507cc:	8fb10028 	lw	s1,40(sp)
802507d0:	8fb00024 	lw	s0,36(sp)
802507d4:	03e00008 	jr	ra
802507d8:	27bd0048 	addiu	sp,sp,72
802507dc:	2411ffea 	li	s1,-22
802507e0:	1000ffda 	b	8025074c <hg1_optics_recover_locked+0x15c>
802507e4:	24120004 	li	s2,4
802507e8:	2407008b 	li	a3,139
802507ec:	1487ffb0 	bne	a0,a3,802506b0 <hg1_optics_recover_locked+0xc0>
802507f0:	24040001 	li	a0,1
802507f4:	3c04b2c9 	lui	a0,0xb2c9
802507f8:	24847000 	addiu	a0,a0,28672
802507fc:	00a4282b 	sltu	a1,a1,a0
80250800:	14a0ffab 	bnez	a1,802506b0 <hg1_optics_recover_locked+0xc0>
80250804:	24040001 	li	a0,1
80250808:	1000ffa9 	b	802506b0 <hg1_optics_recover_locked+0xc0>
8025080c:	00004025 	move	t0,zero
80250810:	8c840004 	lw	a0,4(a0)
80250814:	0c09663a 	jal	802598e8 <hg1_seq_startup_validate>
80250818:	2405061e 	li	a1,1566
8025081c:	00408825 	move	s1,v0
80250820:	1440002f 	bnez	v0,802508e0 <hg1_optics_recover_locked+0x2f0>
80250824:	8fb4001c 	lw	s4,28(sp)
80250828:	8e840004 	lw	a0,4(s4)
8025082c:	2406061e 	li	a2,1566
80250830:	3c05805b 	lui	a1,0x805b
80250834:	0c0e6d1d 	jal	8039b474 <memcmp>
80250838:	24a54f50 	addiu	a1,a1,20304
8025083c:	10400008 	beqz	v0,80250860 <hg1_optics_recover_locked+0x270>
80250840:	00000000 	nop
80250844:	1280002c 	beqz	s4,802508f8 <hg1_optics_recover_locked+0x308>
80250848:	00000000 	nop
8025084c:	0c088945 	jal	80222514 <release_firmware>
80250850:	02802025 	move	a0,s4
80250854:	2411ff69 	li	s1,-151
80250858:	1000ffbc 	b	8025074c <hg1_optics_recover_locked+0x15c>
8025085c:	24120004 	li	s2,4
80250860:	0c0927eb 	jal	80249fac <hg1_optics_stop_locked>
80250864:	8e4406b4 	lw	a0,1716(s2)
80250868:	1440ffc8 	bnez	v0,8025078c <hg1_optics_recover_locked+0x19c>
8025086c:	00408825 	move	s1,v0
80250870:	0c08fad4 	jal	8023eb50 <hg1_optics_inhibited>
80250874:	00000000 	nop
80250878:	1040000a 	beqz	v0,802508a4 <hg1_optics_recover_locked+0x2b4>
8025087c:	8fa4001c 	lw	a0,28(sp)
80250880:	0c092772 	jal	80249dc8 <luna_upstream_closed>
80250884:	00000000 	nop
80250888:	10400005 	beqz	v0,802508a0 <hg1_optics_recover_locked+0x2b0>
8025088c:	3c14805c 	lui	s4,0x805c
80250890:	2694c5f4 	addiu	s4,s4,-14860
80250894:	8e820004 	lw	v0,4(s4)
80250898:	1040001f 	beqz	v0,80250918 <hg1_optics_recover_locked+0x328>
8025089c:	3c02805c 	lui	v0,0x805c
802508a0:	8fa4001c 	lw	a0,28(sp)
802508a4:	10800003 	beqz	a0,802508b4 <hg1_optics_recover_locked+0x2c4>
802508a8:	00000000 	nop
802508ac:	0c088945 	jal	80222514 <release_firmware>
802508b0:	00000000 	nop
802508b4:	2411fff0 	li	s1,-16
802508b8:	1000ffa4 	b	8025074c <hg1_optics_recover_locked+0x15c>
802508bc:	24120004 	li	s2,4
802508c0:	24427000 	addiu	v0,v0,28672
802508c4:	0082202b 	sltu	a0,a0,v0
802508c8:	1080ff88 	beqz	a0,802506ec <hg1_optics_recover_locked+0xfc>
802508cc:	00000000 	nop
802508d0:	1000ff84 	b	802506e4 <hg1_optics_recover_locked+0xf4>
802508d4:	00000000 	nop
802508d8:	1000ff9e 	b	80250754 <hg1_optics_recover_locked+0x164>
802508dc:	2411fff5 	li	s1,-11
802508e0:	1280ff9a 	beqz	s4,8025074c <hg1_optics_recover_locked+0x15c>
802508e4:	24120004 	li	s2,4
802508e8:	0c088945 	jal	80222514 <release_firmware>
802508ec:	02802025 	move	a0,s4
802508f0:	1000ff97 	b	80250750 <hg1_optics_recover_locked+0x160>
802508f4:	ae110010 	sw	s1,16(s0)
802508f8:	2411ff69 	li	s1,-151
802508fc:	1000ff93 	b	8025074c <hg1_optics_recover_locked+0x15c>
80250900:	24120004 	li	s2,4
80250904:	ae020004 	sw	v0,4(s0)
80250908:	2402ffff 	li	v0,-1
8025090c:	ae020010 	sw	v0,16(s0)
80250910:	1000ff90 	b	80250754 <hg1_optics_recover_locked+0x164>
80250914:	2411ffff 	li	s1,-1
80250918:	9042cdb4 	lbu	v0,-12876(v0)
8025091c:	304200ff 	andi	v0,v0,0xff
80250920:	1440ffe0 	bnez	v0,802508a4 <hg1_optics_recover_locked+0x2b4>
80250924:	8fa4001c 	lw	a0,28(sp)
80250928:	0c0928e0 	jal	8024a380 <hg1_optics_read_tx_locked>
8025092c:	24040001 	li	a0,1
80250930:	00408825 	move	s1,v0
80250934:	24020001 	li	v0,1
80250938:	12220009 	beq	s1,v0,80250960 <hg1_optics_recover_locked+0x370>
8025093c:	00000000 	nop
80250940:	0620ff93 	bltz	s1,80250790 <hg1_optics_recover_locked+0x1a0>
80250944:	8fa4001c 	lw	a0,28(sp)
80250948:	1080003d 	beqz	a0,80250a40 <hg1_optics_recover_locked+0x450>
8025094c:	00000000 	nop
80250950:	0c088945 	jal	80222514 <release_firmware>
80250954:	2411fffb 	li	s1,-5
80250958:	1000ff7c 	b	8025074c <hg1_optics_recover_locked+0x15c>
8025095c:	24120004 	li	s2,4
80250960:	0c0931b8 	jal	8024c6e0 <luna_data_retire>
80250964:	00000000 	nop
80250968:	1440ff88 	bnez	v0,8025078c <hg1_optics_recover_locked+0x19c>
8025096c:	00408825 	move	s1,v0
80250970:	0c0901e6 	jal	80240798 <luna_omci_identity_reset.constprop.0>
80250974:	00000000 	nop
80250978:	3c05805c 	lui	a1,0x805c
8025097c:	24a5c95c 	addiu	a1,a1,-13988
80250980:	3c04805c 	lui	a0,0x805c
80250984:	0c09c6b8 	jal	80271ae0 <gpon_ploam_set_sn>
80250988:	2484c964 	addiu	a0,a0,-13980
8025098c:	16600035 	bnez	s3,80250a64 <hg1_optics_recover_locked+0x474>
80250990:	00000000 	nop
80250994:	8e020018 	lw	v0,24(s0)
80250998:	24420001 	addiu	v0,v0,1
8025099c:	0c01f229 	jal	8007c8a4 <ktime_get>
802509a0:	ae020018 	sw	v0,24(s0)
802509a4:	3c167e11 	lui	s6,0x7e11
802509a8:	36d6d600 	ori	s6,s6,0xd600
802509ac:	0076b021 	addu	s6,v1,s6
802509b0:	02c3982b 	sltu	s3,s6,v1
802509b4:	24420003 	addiu	v0,v0,3
802509b8:	8fa4001c 	lw	a0,28(sp)
802509bc:	02629821 	addu	s3,s3,v0
802509c0:	27b7001b 	addiu	s7,sp,27
802509c4:	afb70010 	sw	s7,16(sp)
802509c8:	02603025 	move	a2,s3
802509cc:	0c093f4c 	jal	8024fd30 <hg1_optics_start_attempt_locked>
802509d0:	02c03825 	move	a3,s6
802509d4:	93a3001b 	lbu	v1,27(sp)
802509d8:	10600008 	beqz	v1,802509fc <hg1_optics_recover_locked+0x40c>
802509dc:	0040a825 	move	s5,v0
802509e0:	0c08fad4 	jal	8023eb50 <hg1_optics_inhibited>
802509e4:	00000000 	nop
802509e8:	10400004 	beqz	v0,802509fc <hg1_optics_recover_locked+0x40c>
802509ec:	00000000 	nop
802509f0:	8e820004 	lw	v0,4(s4)
802509f4:	10400034 	beqz	v0,80250ac8 <hg1_optics_recover_locked+0x4d8>
802509f8:	00000000 	nop
802509fc:	16a00013 	bnez	s5,80250a4c <hg1_optics_recover_locked+0x45c>
80250a00:	8fa4001c 	lw	a0,28(sp)
80250a04:	92020001 	lbu	v0,1(s0)
80250a08:	10400003 	beqz	v0,80250a18 <hg1_optics_recover_locked+0x428>
80250a0c:	a2000002 	sb	zero,2(s0)
80250a10:	24020005 	li	v0,5
80250a14:	ae020004 	sw	v0,4(s0)
80250a18:	8e02001c 	lw	v0,28(s0)
80250a1c:	8fa4001c 	lw	a0,28(sp)
80250a20:	a2000001 	sb	zero,1(s0)
80250a24:	24420001 	addiu	v0,v0,1
80250a28:	10800003 	beqz	a0,80250a38 <hg1_optics_recover_locked+0x448>
80250a2c:	ae02001c 	sw	v0,28(s0)
80250a30:	0c088945 	jal	80222514 <release_firmware>
80250a34:	00000000 	nop
80250a38:	1000ff44 	b	8025074c <hg1_optics_recover_locked+0x15c>
80250a3c:	24120003 	li	s2,3
80250a40:	2411fffb 	li	s1,-5
80250a44:	1000ff41 	b	8025074c <hg1_optics_recover_locked+0x15c>
80250a48:	24120004 	li	s2,4
80250a4c:	1080001b 	beqz	a0,80250abc <hg1_optics_recover_locked+0x4cc>
80250a50:	00000000 	nop
80250a54:	0c088945 	jal	80222514 <release_firmware>
80250a58:	02a08825 	move	s1,s5
80250a5c:	1000ff3b 	b	8025074c <hg1_optics_recover_locked+0x15c>
80250a60:	24120004 	li	s2,4
80250a64:	0c01f229 	jal	8007c8a4 <ktime_get>
80250a68:	8e130040 	lw	s3,64(s0)
80250a6c:	00604825 	move	t1,v1
80250a70:	00404025 	move	t0,v0
80250a74:	8e040040 	lw	a0,64(s0)
80250a78:	8e050044 	lw	a1,68(s0)
80250a7c:	26630006 	addiu	v1,s3,6
80250a80:	000318c0 	sll	v1,v1,0x3
80250a84:	24840001 	addiu	a0,a0,1
80250a88:	02031821 	addu	v1,s0,v1
80250a8c:	30840001 	andi	a0,a0,0x1
80250a90:	2ca60002 	sltiu	a2,a1,2
80250a94:	ac690004 	sw	t1,4(v1)
80250a98:	ac680000 	sw	t0,0(v1)
80250a9c:	10c00003 	beqz	a2,80250aac <hg1_optics_recover_locked+0x4bc>
80250aa0:	ae040040 	sw	a0,64(s0)
80250aa4:	24a50001 	addiu	a1,a1,1
80250aa8:	ae050044 	sw	a1,68(s0)
80250aac:	8e020020 	lw	v0,32(s0)
80250ab0:	24420001 	addiu	v0,v0,1
80250ab4:	1000ffb7 	b	80250994 <hg1_optics_recover_locked+0x3a4>
80250ab8:	ae020020 	sw	v0,32(s0)
80250abc:	02a08825 	move	s1,s5
80250ac0:	1000ff22 	b	8025074c <hg1_optics_recover_locked+0x15c>
80250ac4:	24120004 	li	s2,4
80250ac8:	0c0928f4 	jal	8024a3d0 <hg1_optics_budget>
80250acc:	00000000 	nop
80250ad0:	1440ffca 	bnez	v0,802509fc <hg1_optics_recover_locked+0x40c>
80250ad4:	00000000 	nop
80250ad8:	0c0928e0 	jal	8024a380 <hg1_optics_read_tx_locked>
80250adc:	24040001 	li	a0,1
80250ae0:	24030001 	li	v1,1
80250ae4:	1443ffc5 	bne	v0,v1,802509fc <hg1_optics_recover_locked+0x40c>
80250ae8:	8fa4001c 	lw	a0,28(sp)
80250aec:	afb70010 	sw	s7,16(sp)
80250af0:	02603025 	move	a2,s3
80250af4:	0c093f4c 	jal	8024fd30 <hg1_optics_start_attempt_locked>
80250af8:	02c03825 	move	a3,s6
80250afc:	1040ffc1 	beqz	v0,80250a04 <hg1_optics_recover_locked+0x414>
80250b00:	3c02805c 	lui	v0,0x805c
80250b04:	ae5506b4 	sw	s5,1716(s2)
80250b08:	1000ffbc 	b	802509fc <hg1_optics_recover_locked+0x40c>
80250b0c:	ac55cdac 	sw	s5,-12884(v0)

Disassembly of section .init.text:
