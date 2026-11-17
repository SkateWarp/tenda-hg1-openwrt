# SPDX-License-Identifier: GPL-2.0-only
# Hardware-independent protocol objects. The HG1's loadable Luna driver
# links these into its module. Other targets build the same objects in.
gpon-protocol-y := gpon_ddm.o gpon_sn.o gpon_range_gate.o gpon_gem_us.o \
	gpon_omci_core.o gpon_omci_me.o gpon_omci_packet.o gpon_omci_policy.o \
	gpon_omci_runtime.o gpon_omci_trace.o gpon_ploam.o
gpon-protocol-$(CONFIG_OLT_HUAWEI) += gpon_omci_huawei.o
gpon-protocol-$(CONFIG_GPON_PLOAM_DIAG) += gpon_ploam_diag.o
gpon-protocol-$(CONFIG_GPON_OMCI_DIAG) += gpon_omci_diag.o
gpon-protocol-$(CONFIG_GPON_GEM_DIAG) += gpon_gem_diag.o
gpon-protocol-$(CONFIG_GPON_OLT_DIAG) += gpon_olt_diag.o
gpon-protocol-$(CONFIG_GPON_REGSEQ) += gpon_regseq.o
