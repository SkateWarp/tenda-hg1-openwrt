/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LUNA_UPSTREAM_LEASE_H
#define LUNA_UPSTREAM_LEASE_H

#include <linux/types.h>

/* Scope is one NIC attachment and one module lifetime. The NIC must pin the
 * module while retaining a lease. It owns the Linux route/PPP generation. */
struct luna_upstream_lease {
	u64 version;
	u16 vid, gem, alloc;
	u8 flow, qid;
};

/* Reserve in process context before taking NIC TC/table locks. Use invokes
 * the caller under the lease lock; the callback must not sleep or reenter
 * GPON. It may commit a final bounded operation, never stage a table there.
 * A Linux route change must request retirement and wait for zero before
 * reusing the old edge. No userspace or hardware permission is granted. */
int luna_gpon_upstream_reserve(void *cookie, u16 vid, struct luna_upstream_lease *out);
int luna_gpon_upstream_use(void *cookie, const struct luna_upstream_lease *lease,
			  int (*use)(void *, const struct luna_upstream_lease *));
int luna_gpon_upstream_release(void *cookie, const struct luna_upstream_lease *lease);

#endif
