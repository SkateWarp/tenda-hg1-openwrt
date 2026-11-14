/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LUNA_HG1_OPTICS_H
#define LUNA_HG1_OPTICS_H

static void hg1_optics_service_locked(void);
static int hg1_optics_stop_locked(int error);
static int hg1_optics_check_tx_locked(bool disable);

#endif
