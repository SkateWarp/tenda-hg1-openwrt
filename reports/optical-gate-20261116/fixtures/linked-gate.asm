
/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

8024c164 <hg1_optics_start_attempt_locked>:
8024c164:	27bdffa8 	addiu	sp,sp,-88
8024c168:	afbf0054 	sw	ra,84(sp)
8024c16c:	afbe0050 	sw	s8,80(sp)
8024c170:	afb7004c 	sw	s7,76(sp)
8024c174:	afb60048 	sw	s6,72(sp)
8024c178:	afb50044 	sw	s5,68(sp)
8024c17c:	afb40040 	sw	s4,64(sp)
8024c180:	afb3003c 	sw	s3,60(sp)
8024c184:	afb20038 	sw	s2,56(sp)
8024c188:	afb10034 	sw	s1,52(sp)
8024c18c:	afb00030 	sw	s0,48(sp)
8024c190:	8fb20068 	lw	s2,104(sp)
8024c194:	3c13805b 	lui	s3,0x805b
8024c198:	26714ec0 	addiu	s1,s3,20160
8024c19c:	3c02001e 	lui	v0,0x1e
8024c1a0:	34428480 	ori	v0,v0,0x8480
8024c1a4:	00808025 	move	s0,a0
8024c1a8:	00c0a825 	move	s5,a2
8024c1ac:	a2400000 	sb	zero,0(s2)
8024c1b0:	240606e0 	li	a2,1760
8024c1b4:	00002825 	move	a1,zero
8024c1b8:	02202025 	move	a0,s1
8024c1bc:	00e0a025 	move	s4,a3
8024c1c0:	afa20024 	sw	v0,36(sp)
8024c1c4:	afa20028 	sw	v0,40(sp)
8024c1c8:	0c0e8e40 	jal	803a3900 <memset>
8024c1cc:	afa2002c 	sw	v0,44(sp)
8024c1d0:	8e020004 	lw	v0,4(s0)
8024c1d4:	26230048 	addiu	v1,s1,72
8024c1d8:	24480610 	addiu	t0,v0,1552
8024c1dc:	88470000 	lwl	a3,0(v0)
8024c1e0:	88460004 	lwl	a2,4(v0)
8024c1e4:	88450008 	lwl	a1,8(v0)
8024c1e8:	8844000c 	lwl	a0,12(v0)
8024c1ec:	98470003 	lwr	a3,3(v0)
8024c1f0:	98460007 	lwr	a2,7(v0)
8024c1f4:	9845000b 	lwr	a1,11(v0)
8024c1f8:	9844000f 	lwr	a0,15(v0)
8024c1fc:	24420010 	addiu	v0,v0,16
8024c200:	ac670000 	sw	a3,0(v1)
8024c204:	ac660004 	sw	a2,4(v1)
8024c208:	ac650008 	sw	a1,8(v1)
8024c20c:	ac64000c 	sw	a0,12(v1)
8024c210:	1448fff2 	bne	v0,t0,8024c1dc <hg1_optics_start_attempt_locked+0x78>
8024c214:	24630010 	addiu	v1,v1,16
8024c218:	88460000 	lwl	a2,0(v0)
8024c21c:	88450004 	lwl	a1,4(v0)
8024c220:	88440008 	lwl	a0,8(v0)
8024c224:	98460003 	lwr	a2,3(v0)
8024c228:	98450007 	lwr	a1,7(v0)
8024c22c:	9844000b 	lwr	a0,11(v0)
8024c230:	ac660000 	sw	a2,0(v1)
8024c234:	ac650004 	sw	a1,4(v1)
8024c238:	ac640008 	sw	a0,8(v1)
8024c23c:	9044000c 	lbu	a0,12(v0)
8024c240:	a064000c 	sb	a0,12(v1)
8024c244:	9042000d 	lbu	v0,13(v0)
8024c248:	a062000d 	sb	v0,13(v1)
8024c24c:	24020001 	li	v0,1
8024c250:	a22206b0 	sb	v0,1712(s1)
8024c254:	3c028025 	lui	v0,0x8025
8024c258:	2442bb00 	addiu	v0,v0,-17664
8024c25c:	ae220004 	sw	v0,4(s1)
8024c260:	3c028025 	lui	v0,0x8025
8024c264:	2442ba84 	addiu	v0,v0,-17788
8024c268:	ae220008 	sw	v0,8(s1)
8024c26c:	3c028025 	lui	v0,0x8025
8024c270:	2442b9dc 	addiu	v0,v0,-17956
8024c274:	ae22000c 	sw	v0,12(s1)
8024c278:	3c028024 	lui	v0,0x8024
8024c27c:	24420c6c 	addiu	v0,v0,3180
8024c280:	ae220010 	sw	v0,16(s1)
8024c284:	ae31001c 	sw	s1,28(s1)
8024c288:	3c028025 	lui	v0,0x8025
8024c28c:	2442bce4 	addiu	v0,v0,-17180
8024c290:	ae220020 	sw	v0,32(s1)
8024c294:	ae3506a8 	sw	s5,1704(s1)
8024c298:	0c092abe 	jal	8024aaf8 <luna_quiesce_begin_locked>
8024c29c:	ae3406ac 	sw	s4,1708(s1)
8024c2a0:	0c090c44 	jal	80243110 <luna_quiesce_finish_locked>
8024c2a4:	00402025 	move	a0,v0
8024c2a8:	10400017 	beqz	v0,8024c308 <hg1_optics_start_attempt_locked+0x1a4>
8024c2ac:	00408025 	move	s0,v0
8024c2b0:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c2b4:	00402025 	move	a0,v0
8024c2b8:	1040002f 	beqz	v0,8024c378 <hg1_optics_start_attempt_locked+0x214>
8024c2bc:	3c13803d 	lui	s3,0x803d
8024c2c0:	0000a025 	move	s4,zero
8024c2c4:	26732474 	addiu	s3,s3,9332
8024c2c8:	2402ff6f 	li	v0,-145
8024c2cc:	120201c1 	beq	s0,v0,8024c9d4 <hg1_optics_start_attempt_locked+0x870>
8024c2d0:	a2540000 	sb	s4,0(s2)
8024c2d4:	02001025 	move	v0,s0
8024c2d8:	8fbf0054 	lw	ra,84(sp)
8024c2dc:	8fbe0050 	lw	s8,80(sp)
8024c2e0:	8fb7004c 	lw	s7,76(sp)
8024c2e4:	8fb60048 	lw	s6,72(sp)
8024c2e8:	8fb50044 	lw	s5,68(sp)
8024c2ec:	8fb40040 	lw	s4,64(sp)
8024c2f0:	8fb3003c 	lw	s3,60(sp)
8024c2f4:	8fb20038 	lw	s2,56(sp)
8024c2f8:	8fb10034 	lw	s1,52(sp)
8024c2fc:	8fb00030 	lw	s0,48(sp)
8024c300:	03e00008 	jr	ra
8024c304:	27bd0058 	addiu	sp,sp,88
8024c308:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c30c:	00000000 	nop
8024c310:	1440003c 	bnez	v0,8024c404 <hg1_optics_start_attempt_locked+0x2a0>
8024c314:	00408025 	move	s0,v0
8024c318:	0c08fa85 	jal	8023ea14 <hg1_optics_inhibited>
8024c31c:	00000000 	nop
8024c320:	10400128 	beqz	v0,8024c7c4 <hg1_optics_start_attempt_locked+0x660>
8024c324:	00000000 	nop
8024c328:	0c092dcc 	jal	8024b730 <hg1_optics_check_tx_inhibit_locked>
8024c32c:	24040001 	li	a0,1
8024c330:	10400026 	beqz	v0,8024c3cc <hg1_optics_start_attempt_locked+0x268>
8024c334:	00408025 	move	s0,v0
8024c338:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c33c:	02002025 	move	a0,s0
8024c340:	a2400000 	sb	zero,0(s2)
8024c344:	02001025 	move	v0,s0
8024c348:	8fbf0054 	lw	ra,84(sp)
8024c34c:	8fbe0050 	lw	s8,80(sp)
8024c350:	8fb7004c 	lw	s7,76(sp)
8024c354:	8fb60048 	lw	s6,72(sp)
8024c358:	8fb50044 	lw	s5,68(sp)
8024c35c:	8fb40040 	lw	s4,64(sp)
8024c360:	8fb3003c 	lw	s3,60(sp)
8024c364:	8fb20038 	lw	s2,56(sp)
8024c368:	8fb10034 	lw	s1,52(sp)
8024c36c:	8fb00030 	lw	s0,48(sp)
8024c370:	03e00008 	jr	ra
8024c374:	27bd0058 	addiu	sp,sp,88
8024c378:	26732474 	addiu	s3,s3,9332
8024c37c:	2402ff6f 	li	v0,-145
8024c380:	1602ffef 	bne	s0,v0,8024c340 <hg1_optics_start_attempt_locked+0x1dc>
8024c384:	3c03803f 	lui	v1,0x803f
8024c388:	8e2206c8 	lw	v0,1736(s1)
8024c38c:	38420003 	xori	v0,v0,0x3
8024c390:	2c420001 	sltiu	v0,v0,1
8024c394:	a2420000 	sb	v0,0(s2)
8024c398:	8e2206c8 	lw	v0,1736(s1)
8024c39c:	00021080 	sll	v0,v0,0x2
8024c3a0:	24633224 	addiu	v1,v1,12836
8024c3a4:	00431021 	addu	v0,v0,v1
8024c3a8:	8c460000 	lw	a2,0(v0)
8024c3ac:	8e2706cc 	lw	a3,1740(s1)
8024c3b0:	10e00197 	beqz	a3,8024ca10 <hg1_optics_start_attempt_locked+0x8ac>
8024c3b4:	02602825 	move	a1,s3
8024c3b8:	3c04803d 	lui	a0,0x803d
8024c3bc:	0c00085a 	jal	80002168 <_printk>
8024c3c0:	24842310 	addiu	a0,a0,8976
8024c3c4:	1000ffc3 	b	8024c2d4 <hg1_optics_start_attempt_locked+0x170>
8024c3c8:	2410ff6f 	li	s0,-145
8024c3cc:	0c01f229 	jal	8007c8a4 <ktime_get>
8024c3d0:	3c15805b 	lui	s5,0x805b
8024c3d4:	3c062cb4 	lui	a2,0x2cb4
8024c3d8:	24c61780 	addiu	a2,a2,6016
8024c3dc:	00663021 	addu	a2,v1,a2
8024c3e0:	8ea455bc 	lw	a0,21948(s5)
8024c3e4:	00c3182b 	sltu	v1,a2,v1
8024c3e8:	00621821 	addu	v1,v1,v0
8024c3ec:	00002825 	move	a1,zero
8024c3f0:	ae2306b8 	sw	v1,1720(s1)
8024c3f4:	0c0779eb 	jal	801de7ac <gpiod_direction_output_raw>
8024c3f8:	ae2606bc 	sw	a2,1724(s1)
8024c3fc:	1040000b 	beqz	v0,8024c42c <hg1_optics_start_attempt_locked+0x2c8>
8024c400:	00408025 	move	s0,v0
8024c404:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c408:	02002025 	move	a0,s0
8024c40c:	10400004 	beqz	v0,8024c420 <hg1_optics_start_attempt_locked+0x2bc>
8024c410:	0000a025 	move	s4,zero
8024c414:	3c13803d 	lui	s3,0x803d
8024c418:	1000ffab 	b	8024c2c8 <hg1_optics_start_attempt_locked+0x164>
8024c41c:	2673245c 	addiu	s3,s3,9308
8024c420:	3c13803d 	lui	s3,0x803d
8024c424:	1000ffd5 	b	8024c37c <hg1_optics_start_attempt_locked+0x218>
8024c428:	2673245c 	addiu	s3,s3,9308
8024c42c:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c430:	00000000 	nop
8024c434:	1440fff3 	bnez	v0,8024c404 <hg1_optics_start_attempt_locked+0x2a0>
8024c438:	00408025 	move	s0,v0
8024c43c:	3c16805b 	lui	s6,0x805b
8024c440:	3c14805b 	lui	s4,0x805b
8024c444:	27a70024 	addiu	a3,sp,36
8024c448:	2406061e 	li	a2,1566
8024c44c:	26c54f08 	addiu	a1,s6,20232
8024c450:	0c096781 	jal	80259e04 <hg1_seq_cold_init>
8024c454:	26844edc 	addiu	a0,s4,20188
8024c458:	14400043 	bnez	v0,8024c568 <hg1_optics_start_attempt_locked+0x404>
8024c45c:	00408025 	move	s0,v0
8024c460:	2406061e 	li	a2,1566
8024c464:	26c54f08 	addiu	a1,s6,20232
8024c468:	0c0969a0 	jal	8025a680 <hg1_seq_post_cold_init>
8024c46c:	26844edc 	addiu	a0,s4,20188
8024c470:	14400047 	bnez	v0,8024c590 <hg1_optics_start_attempt_locked+0x42c>
8024c474:	00408025 	move	s0,v0
8024c478:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c47c:	00000000 	nop
8024c480:	1440005a 	bnez	v0,8024c5ec <hg1_optics_start_attempt_locked+0x488>
8024c484:	00408025 	move	s0,v0
8024c488:	0c08fa85 	jal	8023ea14 <hg1_optics_inhibited>
8024c48c:	00000000 	nop
8024c490:	104000db 	beqz	v0,8024c800 <hg1_optics_start_attempt_locked+0x69c>
8024c494:	00000000 	nop
8024c498:	0c092dcc 	jal	8024b730 <hg1_optics_check_tx_inhibit_locked>
8024c49c:	24040001 	li	a0,1
8024c4a0:	1440ffa5 	bnez	v0,8024c338 <hg1_optics_start_attempt_locked+0x1d4>
8024c4a4:	00408025 	move	s0,v0
8024c4a8:	0c077059 	jal	801dc164 <gpiod_get_direction>
8024c4ac:	8ea455bc 	lw	a0,21948(s5)
8024c4b0:	14400143 	bnez	v0,8024c9c0 <hg1_optics_start_attempt_locked+0x85c>
8024c4b4:	00000000 	nop
8024c4b8:	0c076ecf 	jal	801dbb3c <gpiod_get_raw_value>
8024c4bc:	8ea455bc 	lw	a0,21948(s5)
8024c4c0:	0440004a 	bltz	v0,8024c5ec <hg1_optics_start_attempt_locked+0x488>
8024c4c4:	00408025 	move	s0,v0
8024c4c8:	0c01f229 	jal	8007c8a4 <ktime_get>
8024c4cc:	3c17805b 	lui	s7,0x805b
8024c4d0:	3c061dcd 	lui	a2,0x1dcd
8024c4d4:	24c66500 	addiu	a2,a2,25856
8024c4d8:	00663021 	addu	a2,v1,a2
8024c4dc:	8ee455c0 	lw	a0,21952(s7)
8024c4e0:	00c3182b 	sltu	v1,a2,v1
8024c4e4:	00621021 	addu	v0,v1,v0
8024c4e8:	00002825 	move	a1,zero
8024c4ec:	ae2206c0 	sw	v0,1728(s1)
8024c4f0:	0c077103 	jal	801dc40c <gpiod_set_raw_value>
8024c4f4:	ae2606c4 	sw	a2,1732(s1)
8024c4f8:	10400047 	beqz	v0,8024c618 <hg1_optics_start_attempt_locked+0x4b4>
8024c4fc:	00408025 	move	s0,v0
8024c500:	8ee455c0 	lw	a0,21952(s7)
8024c504:	0c077103 	jal	801dc40c <gpiod_set_raw_value>
8024c508:	24050001 	li	a1,1
8024c50c:	00409825 	move	s3,v0
8024c510:	0000a025 	move	s4,zero
8024c514:	00001825 	move	v1,zero
8024c518:	00001025 	move	v0,zero
8024c51c:	ae2306c4 	sw	v1,1732(s1)
8024c520:	16600121 	bnez	s3,8024c9a8 <hg1_optics_start_attempt_locked+0x844>
8024c524:	ae2206c0 	sw	v0,1728(s1)
8024c528:	0c092dcc 	jal	8024b730 <hg1_optics_check_tx_inhibit_locked>
8024c52c:	24040001 	li	a0,1
8024c530:	104000a9 	beqz	v0,8024c7d8 <hg1_optics_start_attempt_locked+0x674>
8024c534:	00402825 	move	a1,v0
8024c538:	3c04803d 	lui	a0,0x803d
8024c53c:	0c00085a 	jal	80002168 <_printk>
8024c540:	248424a4 	addiu	a0,a0,9380
8024c544:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c548:	02002025 	move	a0,s0
8024c54c:	1440002b 	bnez	v0,8024c5fc <hg1_optics_start_attempt_locked+0x498>
8024c550:	00000000 	nop
8024c554:	3c13803d 	lui	s3,0x803d
8024c558:	1680ff5b 	bnez	s4,8024c2c8 <hg1_optics_start_attempt_locked+0x164>
8024c55c:	26732430 	addiu	s3,s3,9264
8024c560:	1000ff87 	b	8024c380 <hg1_optics_start_attempt_locked+0x21c>
8024c564:	2402ff6f 	li	v0,-145
8024c568:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c56c:	00402025 	move	a0,v0
8024c570:	10400004 	beqz	v0,8024c584 <hg1_optics_start_attempt_locked+0x420>
8024c574:	0000a025 	move	s4,zero
8024c578:	3c13803d 	lui	s3,0x803d
8024c57c:	1000ff52 	b	8024c2c8 <hg1_optics_start_attempt_locked+0x164>
8024c580:	26732448 	addiu	s3,s3,9288
8024c584:	3c13803d 	lui	s3,0x803d
8024c588:	1000ff7c 	b	8024c37c <hg1_optics_start_attempt_locked+0x218>
8024c58c:	26732448 	addiu	s3,s3,9288
8024c590:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c594:	00402025 	move	a0,v0
8024c598:	14400004 	bnez	v0,8024c5ac <hg1_optics_start_attempt_locked+0x448>
8024c59c:	0000a025 	move	s4,zero
8024c5a0:	3c13803d 	lui	s3,0x803d
8024c5a4:	1000ff75 	b	8024c37c <hg1_optics_start_attempt_locked+0x218>
8024c5a8:	2673247c 	addiu	s3,s3,9340
8024c5ac:	3c13803d 	lui	s3,0x803d
8024c5b0:	1000ff45 	b	8024c2c8 <hg1_optics_start_attempt_locked+0x164>
8024c5b4:	2673247c 	addiu	s3,s3,9340
8024c5b8:	00001825 	move	v1,zero
8024c5bc:	00001025 	move	v0,zero
8024c5c0:	ae2306c4 	sw	v1,1732(s1)
8024c5c4:	1660010c 	bnez	s3,8024c9f8 <hg1_optics_start_attempt_locked+0x894>
8024c5c8:	ae2206c0 	sw	v0,1728(s1)
8024c5cc:	0c092dcc 	jal	8024b730 <hg1_optics_check_tx_inhibit_locked>
8024c5d0:	24040001 	li	a0,1
8024c5d4:	104000b3 	beqz	v0,8024c8a4 <hg1_optics_start_attempt_locked+0x740>
8024c5d8:	00408025 	move	s0,v0
8024c5dc:	02002825 	move	a1,s0
8024c5e0:	3c04803d 	lui	a0,0x803d
8024c5e4:	0c00085a 	jal	80002168 <_printk>
8024c5e8:	248424a4 	addiu	a0,a0,9380
8024c5ec:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c5f0:	02002025 	move	a0,s0
8024c5f4:	10400005 	beqz	v0,8024c60c <hg1_optics_start_attempt_locked+0x4a8>
8024c5f8:	00000000 	nop
8024c5fc:	0000a025 	move	s4,zero
8024c600:	3c13803d 	lui	s3,0x803d
8024c604:	1000ff30 	b	8024c2c8 <hg1_optics_start_attempt_locked+0x164>
8024c608:	26732430 	addiu	s3,s3,9264
8024c60c:	3c13803d 	lui	s3,0x803d
8024c610:	1000ff5a 	b	8024c37c <hg1_optics_start_attempt_locked+0x218>
8024c614:	26732430 	addiu	s3,s3,9264
8024c618:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c61c:	00000000 	nop
8024c620:	1440ffb7 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c624:	00408025 	move	s0,v0
8024c628:	24060002 	li	a2,2
8024c62c:	240527d8 	li	a1,10200
8024c630:	0c0ea66e 	jal	803a99b8 <usleep_range_state>
8024c634:	24042710 	li	a0,10000
8024c638:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c63c:	00000000 	nop
8024c640:	1440ffaf 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c644:	00408025 	move	s0,v0
8024c648:	240600ff 	li	a2,255
8024c64c:	24050259 	li	a1,601
8024c650:	0c096b67 	jal	8025ad9c <hg1_map_write>
8024c654:	02202025 	move	a0,s1
8024c658:	1440ffa9 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c65c:	00408025 	move	s0,v0
8024c660:	240600ff 	li	a2,255
8024c664:	2405025a 	li	a1,602
8024c668:	0c096b67 	jal	8025ad9c <hg1_map_write>
8024c66c:	02202025 	move	a0,s1
8024c670:	1440ffa3 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c674:	00408025 	move	s0,v0
8024c678:	24060001 	li	a2,1
8024c67c:	24050381 	li	a1,897
8024c680:	0c096b67 	jal	8025ad9c <hg1_map_write>
8024c684:	02202025 	move	a0,s1
8024c688:	1440ff9d 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c68c:	00408025 	move	s0,v0
8024c690:	27a60020 	addiu	a2,sp,32
8024c694:	24050384 	li	a1,900
8024c698:	0c096b41 	jal	8025ad04 <hg1_map_read>
8024c69c:	26644ec0 	addiu	a0,s3,20160
8024c6a0:	1440ff97 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c6a4:	00408025 	move	s0,v0
8024c6a8:	27a60020 	addiu	a2,sp,32
8024c6ac:	24050385 	li	a1,901
8024c6b0:	0c096b41 	jal	8025ad04 <hg1_map_read>
8024c6b4:	26644ec0 	addiu	a0,s3,20160
8024c6b8:	1440ff91 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c6bc:	00408025 	move	s0,v0
8024c6c0:	240600fe 	li	a2,254
8024c6c4:	24050259 	li	a1,601
8024c6c8:	0c096b67 	jal	8025ad9c <hg1_map_write>
8024c6cc:	26644ec0 	addiu	a0,s3,20160
8024c6d0:	1440ff8b 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c6d4:	00408025 	move	s0,v0
8024c6d8:	240600ff 	li	a2,255
8024c6dc:	2405025a 	li	a1,602
8024c6e0:	0c096b67 	jal	8025ad9c <hg1_map_write>
8024c6e4:	26644ec0 	addiu	a0,s3,20160
8024c6e8:	1440ff85 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c6ec:	00408025 	move	s0,v0
8024c6f0:	27be001f 	addiu	s8,sp,31
8024c6f4:	26d64f08 	addiu	s6,s6,20232
8024c6f8:	26944edc 	addiu	s4,s4,20188
8024c6fc:	2413fff5 	li	s3,-11
8024c700:	afbe0010 	sw	s8,16(sp)
8024c704:	27a70020 	addiu	a3,sp,32
8024c708:	2406061e 	li	a2,1566
8024c70c:	02c02825 	move	a1,s6
8024c710:	0c096a96 	jal	8025aa58 <hg1_seq_tx_power_try>
8024c714:	02802025 	move	a0,s4
8024c718:	14530013 	bne	v0,s3,8024c768 <hg1_optics_start_attempt_locked+0x604>
8024c71c:	00408025 	move	s0,v0
8024c720:	93a2001f 	lbu	v0,31(sp)
8024c724:	1040ff77 	beqz	v0,8024c504 <hg1_optics_start_attempt_locked+0x3a0>
8024c728:	8ee455c0 	lw	a0,21952(s7)
8024c72c:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c730:	00000000 	nop
8024c734:	24060002 	li	a2,2
8024c738:	240527d8 	li	a1,10200
8024c73c:	24042710 	li	a0,10000
8024c740:	1440ff6f 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c744:	00408025 	move	s0,v0
8024c748:	0c0ea66e 	jal	803a99b8 <usleep_range_state>
8024c74c:	00000000 	nop
8024c750:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c754:	00000000 	nop
8024c758:	1040ffe9 	beqz	v0,8024c700 <hg1_optics_start_attempt_locked+0x59c>
8024c75c:	00408025 	move	s0,v0
8024c760:	1000ff68 	b	8024c504 <hg1_optics_start_attempt_locked+0x3a0>
8024c764:	8ee455c0 	lw	a0,21952(s7)
8024c768:	1440ff66 	bnez	v0,8024c504 <hg1_optics_start_attempt_locked+0x3a0>
8024c76c:	8ee455c0 	lw	a0,21952(s7)
8024c770:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c774:	00000000 	nop
8024c778:	1440ff61 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c77c:	00408025 	move	s0,v0
8024c780:	8ea455bc 	lw	a0,21948(s5)
8024c784:	0c0779eb 	jal	801de7ac <gpiod_direction_output_raw>
8024c788:	00002825 	move	a1,zero
8024c78c:	1440ff5c 	bnez	v0,8024c500 <hg1_optics_start_attempt_locked+0x39c>
8024c790:	00408025 	move	s0,v0
8024c794:	0c092dfd 	jal	8024b7f4 <hg1_optics_read_tx_locked>
8024c798:	00002025 	move	a0,zero
8024c79c:	1840001f 	blez	v0,8024c81c <hg1_optics_start_attempt_locked+0x6b8>
8024c7a0:	00408025 	move	s0,v0
8024c7a4:	8ee455c0 	lw	a0,21952(s7)
8024c7a8:	38540001 	xori	s4,v0,0x1
8024c7ac:	24050001 	li	a1,1
8024c7b0:	0c077103 	jal	801dc40c <gpiod_set_raw_value>
8024c7b4:	2e940001 	sltiu	s4,s4,1
8024c7b8:	00409825 	move	s3,v0
8024c7bc:	1000ff55 	b	8024c514 <hg1_optics_start_attempt_locked+0x3b0>
8024c7c0:	2410fffb 	li	s0,-5
8024c7c4:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c7c8:	2404ffff 	li	a0,-1
8024c7cc:	2410ffff 	li	s0,-1
8024c7d0:	1000fedc 	b	8024c344 <hg1_optics_start_attempt_locked+0x1e0>
8024c7d4:	a2400000 	sb	zero,0(s2)
8024c7d8:	0c077059 	jal	801dc164 <gpiod_get_direction>
8024c7dc:	8ea455bc 	lw	a0,21948(s5)
8024c7e0:	14400070 	bnez	v0,8024c9a4 <hg1_optics_start_attempt_locked+0x840>
8024c7e4:	00000000 	nop
8024c7e8:	0c076ecf 	jal	801dbb3c <gpiod_get_raw_value>
8024c7ec:	8ea455bc 	lw	a0,21948(s5)
8024c7f0:	0441ff54 	bgez	v0,8024c544 <hg1_optics_start_attempt_locked+0x3e0>
8024c7f4:	00409825 	move	s3,v0
8024c7f8:	1000006c 	b	8024c9ac <hg1_optics_start_attempt_locked+0x848>
8024c7fc:	02602825 	move	a1,s3
8024c800:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c804:	2404ffff 	li	a0,-1
8024c808:	1040fff0 	beqz	v0,8024c7cc <hg1_optics_start_attempt_locked+0x668>
8024c80c:	00000000 	nop
8024c810:	a2400000 	sb	zero,0(s2)
8024c814:	1000feaf 	b	8024c2d4 <hg1_optics_start_attempt_locked+0x170>
8024c818:	2410ffff 	li	s0,-1
8024c81c:	1440ff39 	bnez	v0,8024c504 <hg1_optics_start_attempt_locked+0x3a0>
8024c820:	8ee455c0 	lw	a0,21952(s7)
8024c824:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c828:	00000000 	nop
8024c82c:	8ee455c0 	lw	a0,21952(s7)
8024c830:	24050001 	li	a1,1
8024c834:	0c077103 	jal	801dc40c <gpiod_set_raw_value>
8024c838:	00408025 	move	s0,v0
8024c83c:	1600006c 	bnez	s0,8024c9f0 <hg1_optics_start_attempt_locked+0x88c>
8024c840:	00409825 	move	s3,v0
8024c844:	0c01f229 	jal	8007c8a4 <ktime_get>
8024c848:	00000000 	nop
8024c84c:	8e2406c0 	lw	a0,1728(s1)
8024c850:	0044282b 	sltu	a1,v0,a0
8024c854:	14a0ff58 	bnez	a1,8024c5b8 <hg1_optics_start_attempt_locked+0x454>
8024c858:	00000000 	nop
8024c85c:	14820006 	bne	a0,v0,8024c878 <hg1_optics_start_attempt_locked+0x714>
8024c860:	24020003 	li	v0,3
8024c864:	8e2206c4 	lw	v0,1732(s1)
8024c868:	0062102b 	sltu	v0,v1,v0
8024c86c:	1440ff53 	bnez	v0,8024c5bc <hg1_optics_start_attempt_locked+0x458>
8024c870:	00001825 	move	v1,zero
8024c874:	24020003 	li	v0,3
8024c878:	ae2206c8 	sw	v0,1736(s1)
8024c87c:	ae2006cc 	sw	zero,1740(s1)
8024c880:	00001825 	move	v1,zero
8024c884:	00001025 	move	v0,zero
8024c888:	ae2306c4 	sw	v1,1732(s1)
8024c88c:	ae2206c0 	sw	v0,1728(s1)
8024c890:	0000a025 	move	s4,zero
8024c894:	1260ff24 	beqz	s3,8024c528 <hg1_optics_start_attempt_locked+0x3c4>
8024c898:	2410ff6f 	li	s0,-145
8024c89c:	10000043 	b	8024c9ac <hg1_optics_start_attempt_locked+0x848>
8024c8a0:	02602825 	move	a1,s3
8024c8a4:	0c077059 	jal	801dc164 <gpiod_get_direction>
8024c8a8:	8ea455bc 	lw	a0,21948(s5)
8024c8ac:	1440003b 	bnez	v0,8024c99c <hg1_optics_start_attempt_locked+0x838>
8024c8b0:	00000000 	nop
8024c8b4:	0c076ecf 	jal	801dbb3c <gpiod_get_raw_value>
8024c8b8:	8ea455bc 	lw	a0,21948(s5)
8024c8bc:	0440ff47 	bltz	v0,8024c5dc <hg1_optics_start_attempt_locked+0x478>
8024c8c0:	00408025 	move	s0,v0
8024c8c4:	14400035 	bnez	v0,8024c99c <hg1_optics_start_attempt_locked+0x838>
8024c8c8:	00000000 	nop
8024c8cc:	0c092e11 	jal	8024b844 <hg1_optics_budget>
8024c8d0:	00000000 	nop
8024c8d4:	1440002e 	bnez	v0,8024c990 <hg1_optics_start_attempt_locked+0x82c>
8024c8d8:	00408025 	move	s0,v0
8024c8dc:	24130001 	li	s3,1
8024c8e0:	00002025 	move	a0,zero
8024c8e4:	3c02805c 	lui	v0,0x805c
8024c8e8:	24030001 	li	v1,1
8024c8ec:	a043cd68 	sb	v1,-12952(v0)
8024c8f0:	3c02805c 	lui	v0,0x805c
8024c8f4:	ac53c500 	sw	s3,-15104(v0)
8024c8f8:	3c02805c 	lui	v0,0x805c
8024c8fc:	a040c618 	sb	zero,-14824(v0)
8024c900:	3c02805c 	lui	v0,0x805c
8024c904:	a040c5c2 	sb	zero,-14910(v0)
8024c908:	3c02805c 	lui	v0,0x805c
8024c90c:	a040c5c0 	sb	zero,-14912(v0)
8024c910:	3c02805b 	lui	v0,0x805b
8024c914:	0c092f7e 	jal	8024bdf8 <luna_activate_locked>
8024c918:	a04055ec 	sb	zero,21996(v0)
8024c91c:	14400014 	bnez	v0,8024c970 <hg1_optics_start_attempt_locked+0x80c>
8024c920:	00408025 	move	s0,v0
8024c924:	3c028045 	lui	v0,0x8045
8024c928:	8c433284 	lw	v1,12932(v0)
8024c92c:	8c423284 	lw	v0,12932(v0)
8024c930:	a23306b1 	sb	s3,1713(s1)
8024c934:	ae23069c 	sw	v1,1692(s1)
8024c938:	244201f4 	addiu	v0,v0,500
8024c93c:	ae230698 	sw	v1,1688(s1)
8024c940:	ae230694 	sw	v1,1684(s1)
8024c944:	0c08ffaf 	jal	8023febc <luna_resume_poll>
8024c948:	ae2206a0 	sw	v0,1696(s1)
8024c94c:	3c028040 	lui	v0,0x8040
8024c950:	8c454298 	lw	a1,17048(v0)
8024c954:	00003825 	move	a3,zero
8024c958:	3c06805c 	lui	a2,0x805c
8024c95c:	24c6c51c 	addiu	a2,a2,-15076
8024c960:	0c00d12b 	jal	800344ac <queue_delayed_work_on>
8024c964:	24040001 	li	a0,1
8024c968:	1000fe5b 	b	8024c2d8 <hg1_optics_start_attempt_locked+0x174>
8024c96c:	02001025 	move	v0,s0
8024c970:	3c13803d 	lui	s3,0x803d
8024c974:	26732494 	addiu	s3,s3,9364
8024c978:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c97c:	02002025 	move	a0,s0
8024c980:	1040fe7e 	beqz	v0,8024c37c <hg1_optics_start_attempt_locked+0x218>
8024c984:	0000a025 	move	s4,zero
8024c988:	1000fe50 	b	8024c2cc <hg1_optics_start_attempt_locked+0x168>
8024c98c:	2402ff6f 	li	v0,-145
8024c990:	3c13803d 	lui	s3,0x803d
8024c994:	1000fff8 	b	8024c978 <hg1_optics_start_attempt_locked+0x814>
8024c998:	26732430 	addiu	s3,s3,9264
8024c99c:	1000ff0f 	b	8024c5dc <hg1_optics_start_attempt_locked+0x478>
8024c9a0:	2410fffb 	li	s0,-5
8024c9a4:	2413fffb 	li	s3,-5
8024c9a8:	02602825 	move	a1,s3
8024c9ac:	3c04803d 	lui	a0,0x803d
8024c9b0:	0c00085a 	jal	80002168 <_printk>
8024c9b4:	248424a4 	addiu	a0,a0,9380
8024c9b8:	1000fee2 	b	8024c544 <hg1_optics_start_attempt_locked+0x3e0>
8024c9bc:	00000000 	nop
8024c9c0:	0c092b08 	jal	8024ac20 <hg1_optics_stop_locked>
8024c9c4:	2404fffb 	li	a0,-5
8024c9c8:	2410fffb 	li	s0,-5
8024c9cc:	1000fe5d 	b	8024c344 <hg1_optics_start_attempt_locked+0x1e0>
8024c9d0:	a2400000 	sb	zero,0(s2)
8024c9d4:	8e2206c8 	lw	v0,1736(s1)
8024c9d8:	3c03803f 	lui	v1,0x803f
8024c9dc:	00021080 	sll	v0,v0,0x2
8024c9e0:	24633224 	addiu	v1,v1,12836
8024c9e4:	00431021 	addu	v0,v0,v1
8024c9e8:	1000fe70 	b	8024c3ac <hg1_optics_start_attempt_locked+0x248>
8024c9ec:	8c460000 	lw	a2,0(v0)
8024c9f0:	1000fec8 	b	8024c514 <hg1_optics_start_attempt_locked+0x3b0>
8024c9f4:	0000a025 	move	s4,zero
8024c9f8:	02602825 	move	a1,s3
8024c9fc:	3c04803d 	lui	a0,0x803d
8024ca00:	0c00085a 	jal	80002168 <_printk>
8024ca04:	248424a4 	addiu	a0,a0,9380
8024ca08:	1000fef8 	b	8024c5ec <hg1_optics_start_attempt_locked+0x488>
8024ca0c:	02608025 	move	s0,s3
8024ca10:	3c04803d 	lui	a0,0x803d
8024ca14:	0c00085a 	jal	80002168 <_printk>
8024ca18:	24842350 	addiu	a0,a0,9040
8024ca1c:	1000fe2d 	b	8024c2d4 <hg1_optics_start_attempt_locked+0x170>
8024ca20:	2410ff6f 	li	s0,-145

Disassembly of section .init.text:

/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware/build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux:     file format elf32-tradbigmips


Disassembly of section .text:

8025aa58 <hg1_seq_tx_power_try>:
8025aa58:	27bdffd0 	addiu	sp,sp,-48
8025aa5c:	afbf002c 	sw	ra,44(sp)
8025aa60:	afb30028 	sw	s3,40(sp)
8025aa64:	afb20024 	sw	s2,36(sp)
8025aa68:	afb10020 	sw	s1,32(sp)
8025aa6c:	afb0001c 	sw	s0,28(sp)
8025aa70:	00808025 	move	s0,a0
8025aa74:	00a08825 	move	s1,a1
8025aa78:	8fb30040 	lw	s3,64(sp)
8025aa7c:	12600002 	beqz	s3,8025aa88 <hg1_seq_tx_power_try+0x30>
8025aa80:	00e09025 	move	s2,a3
8025aa84:	a2600000 	sb	zero,0(s3)
8025aa88:	02202825 	move	a1,s1
8025aa8c:	0c096331 	jal	80258cc4 <hg1_seq_startup_check>
8025aa90:	02002025 	move	a0,s0
8025aa94:	14400014 	bnez	v0,8025aae8 <hg1_seq_tx_power_try+0x90>
8025aa98:	8fbf002c 	lw	ra,44(sp)
8025aa9c:	9203001d 	lbu	v1,29(s0)
8025aaa0:	10600010 	beqz	v1,8025aae4 <hg1_seq_tx_power_try+0x8c>
8025aaa4:	2402ffea 	li	v0,-22
8025aaa8:	92030013 	lbu	v1,19(s0)
8025aaac:	1060000e 	beqz	v1,8025aae8 <hg1_seq_tx_power_try+0x90>
8025aab0:	00000000 	nop
8025aab4:	1240000c 	beqz	s2,8025aae8 <hg1_seq_tx_power_try+0x90>
8025aab8:	00000000 	nop
8025aabc:	922305dc 	lbu	v1,1500(s1)
8025aac0:	2c630002 	sltiu	v1,v1,2
8025aac4:	10600007 	beqz	v1,8025aae4 <hg1_seq_tx_power_try+0x8c>
8025aac8:	27a60014 	addiu	a2,sp,20
8025aacc:	24050253 	li	a1,595
8025aad0:	0c095bcd 	jal	80256f34 <hg1_seq_read_value>
8025aad4:	02002025 	move	a0,s0
8025aad8:	10400009 	beqz	v0,8025ab00 <hg1_seq_tx_power_try+0xa8>
8025aadc:	8fa20014 	lw	v0,20(sp)
8025aae0:	8e020008 	lw	v0,8(s0)
8025aae4:	8fbf002c 	lw	ra,44(sp)
8025aae8:	8fb30028 	lw	s3,40(sp)
8025aaec:	8fb20024 	lw	s2,36(sp)
8025aaf0:	8fb10020 	lw	s1,32(sp)
8025aaf4:	8fb0001c 	lw	s0,28(sp)
8025aaf8:	03e00008 	jr	ra
8025aafc:	27bd0030 	addiu	sp,sp,48
8025ab00:	30420010 	andi	v0,v0,0x10
8025ab04:	10400008 	beqz	v0,8025ab28 <hg1_seq_tx_power_try+0xd0>
8025ab08:	02403025 	move	a2,s2
8025ab0c:	16600003 	bnez	s3,8025ab1c <hg1_seq_tx_power_try+0xc4>
8025ab10:	00000000 	nop
8025ab14:	1000fff3 	b	8025aae4 <hg1_seq_tx_power_try+0x8c>
8025ab18:	2402fff5 	li	v0,-11
8025ab1c:	24020001 	li	v0,1
8025ab20:	1000fffc 	b	8025ab14 <hg1_seq_tx_power_try+0xbc>
8025ab24:	a2620000 	sb	v0,0(s3)
8025ab28:	02202825 	move	a1,s1
8025ab2c:	0c095e91 	jal	80257a44 <hg1_seq_tx_power_update>
8025ab30:	02002025 	move	a0,s0
8025ab34:	1000ffec 	b	8025aae8 <hg1_seq_tx_power_try+0x90>
8025ab38:	8fbf002c 	lw	ra,44(sp)

Disassembly of section .init.text:
