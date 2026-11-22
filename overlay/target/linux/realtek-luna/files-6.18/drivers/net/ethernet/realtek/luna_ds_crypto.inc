/* SPDX-License-Identifier: GPL-2.0-only */
/* Called under the GPON FSM exclusion, or before that FSM starts. Only the
 * admission flag and a separately locked binding snapshot reach the NIC.
 * Port-ID zero is an ordinary identity.
 * This records encryption policy, never key material. */
#define LUNA_DS_PORTS 4096
#define LUNA_DS_FLOWS 128
#define LUNA_DS_AES BIT(4)

enum luna_ds_state {
	LUNA_DS_UNUSED,
	LUNA_DS_INSTALLING,
	LUNA_DS_APPLIED,
	LUNA_DS_PENDING,
	LUNA_DS_RETIRING,
};

static struct {
	u32 encrypted[LUNA_DS_PORTS / 32];
	/* A cleared CAM may still have packets in flight. Keep its last
	 * attempted identity in port[] even after retirement, and distinguish
	 * confirmed installations from uncertain writes and never-used rows. */
	u32 cam_attempted[LUNA_DS_FLOWS / 32], cam_confirmed[LUNA_DS_FLOWS / 32];
	u16 port[LUNA_DS_FLOWS];
	u8 state[LUNA_DS_FLOWS], attributes[LUNA_DS_FLOWS];
} luna_ds_crypto;
static bool luna_ds_crypto_ready = true;

static bool luna_ds_encrypted(u16 port)
{
	return port < LUNA_DS_PORTS &&
	       (luna_ds_crypto.encrypted[port / 32] & BIT(port % 32));
}

static void luna_ds_crypto_admission(void)
{
	unsigned int i;

	for (i = 0; i < LUNA_DS_FLOWS; i++)
		if (luna_ds_crypto.state[i] != LUNA_DS_UNUSED &&
		    luna_ds_crypto.state[i] != LUNA_DS_APPLIED) {
			WRITE_ONCE(luna_ds_crypto_ready, false);
			return;
		}
	WRITE_ONCE(luna_ds_crypto_ready, true);
}

static void luna_ds_port_forget(unsigned int flow)
{
	if (flow >= LUNA_DS_FLOWS)
		return;
	luna_rx_binding_set(flow, 0, false);
	luna_ds_crypto.state[flow] = LUNA_DS_UNUSED;
	luna_ds_crypto_admission();
}

static void luna_ds_port_retiring(unsigned int flow)
{
	if (flow < LUNA_DS_FLOWS && luna_ds_crypto.state[flow] != LUNA_DS_UNUSED) {
		luna_rx_binding_set(flow, 0, false);
		luna_ds_crypto.state[flow] = LUNA_DS_RETIRING;
		WRITE_ONCE(luna_ds_crypto_ready, false);
	}
}

/* Preserve the routing and reserved fields when changing only encryption.
 * A stale or unconfirmed CAM identity must not receive another port's flag. */
static int luna_ds_crypto_reconcile(void)
{
	unsigned int i;
	int rc;
	bool blocked = false;

	for (i = 0; i < LUNA_DS_FLOWS; i++) {
		u32 reg, expected;

		if (luna_ds_crypto.state[i] != LUNA_DS_PENDING &&
		    luna_ds_crypto.state[i] != LUNA_DS_INSTALLING)
			continue;
		if (!blocked) {
			rc = luna_data_offload_block();
			if (rc)
				return rc;
			blocked = true;
		}
		rc = gpon_ds_cam_read(i);
		if (rc < 0 || !(rc & BIT(16)) ||
		    (rc & 0xfff) != luna_ds_crypto.port[i])
			return rc < 0 ? rc : -ESTALE;
		reg = GPON_GTC_DS_TRAFFIC_CFG + i * DS_TRAFFIC_CFG_STRIDE;
		expected = gpon_rd(reg);
		if (luna_ds_crypto.state[i] == LUNA_DS_INSTALLING)
			expected = (expected & ~0x1fu) | luna_ds_crypto.attributes[i];
		expected = (expected & ~LUNA_DS_AES) |
			   (luna_ds_encrypted(luna_ds_crypto.port[i]) ? LUNA_DS_AES : 0);
		gpon_wr(reg, expected);
		if (gpon_rd(reg) != expected)
			return -EIO;
		luna_ds_crypto.state[i] = LUNA_DS_APPLIED;
		luna_ds_crypto.cam_confirmed[i / 32] |= BIT(i % 32);
		luna_rx_binding_set(i, luna_ds_crypto.port[i],
			(expected & (DS_TRAFFIC_IS_OMCI | BIT(1))) == BIT(1));
	}
	luna_ds_crypto_admission();
	return 0;
}

static void luna_ds_encrypt_port(u16 port, bool enabled)
{
	unsigned int i;

	if (port >= LUNA_DS_PORTS)
		return;
	if (enabled)
		luna_ds_crypto.encrypted[port / 32] |= BIT(port % 32);
	else
		luna_ds_crypto.encrypted[port / 32] &= ~BIT(port % 32);
	for (i = 0; i < LUNA_DS_FLOWS; i++)
		if (luna_ds_crypto.state[i] == LUNA_DS_APPLIED &&
		    luna_ds_crypto.port[i] == port) {
			luna_rx_binding_set(i, 0, false);
			luna_ds_crypto.state[i] = LUNA_DS_PENDING;
		}
	luna_ds_crypto_admission();
	/* PLOAM acknowledges the accepted policy. A failed application stays
	 * pending, closes CPU data admission and is retried by the FSM. */
	luna_ds_crypto_reconcile();
}

/* An ONU-ID loss ends the old activation's encryption policy. A temporary
 * O6 loss or an OMCI MIB reset does not, and must not call this function. */
static void luna_ds_crypto_reset(void)
{
	unsigned int i;

	memset(luna_ds_crypto.encrypted, 0, sizeof(luna_ds_crypto.encrypted));
	for (i = 0; i < LUNA_DS_FLOWS; i++)
		if (luna_ds_crypto.state[i] == LUNA_DS_APPLIED) {
			luna_rx_binding_set(i, 0, false);
			luna_ds_crypto.state[i] = LUNA_DS_PENDING;
		}
	luna_ds_crypto_admission();
}

/* Retain the intended identity before the first possibly effective write.
 * Complete CAM and attribute readback before declaring it applied.
 * A previously received Encrypted_Port-ID is applied on the first write,
 * including after a service is deleted and recreated in another slot. */
static int luna_ds_port_install(unsigned int flow, u16 port, u32 attributes)
{
	u32 reg, expected;
	int rc;

	if (flow >= LUNA_DS_FLOWS || port >= LUNA_DS_PORTS || (attributes & ~0x7u))
		return -EINVAL;
	if (luna_ds_crypto.state[flow] == LUNA_DS_RETIRING ||
	    (luna_ds_crypto.state[flow] != LUNA_DS_UNUSED &&
	     luna_ds_crypto.port[flow] != port))
		return -EBUSY;
	/* No CAM write is submitted before this acknowledgement. Preserve an
	 * existing owner, or leave an unused slot unused, on a refused gate. */
	rc = luna_data_offload_block();
	if (rc)
		return rc;
	luna_rx_binding_set(flow, 0, false);
	luna_ds_crypto.port[flow] = port;
	luna_ds_crypto.attributes[flow] = attributes;
	luna_ds_crypto.state[flow] = LUNA_DS_INSTALLING;
	WRITE_ONCE(luna_ds_crypto_ready, false);
	luna_ds_crypto.cam_attempted[flow / 32] |= BIT(flow % 32);
	luna_ds_crypto.cam_confirmed[flow / 32] &= ~BIT(flow % 32);
	rc = luna_port_cam_write(flow, port);
	if (rc)
		return rc;
	rc = gpon_ds_cam_read(flow);
	if (rc < 0 || !(rc & BIT(16)) || (rc & 0xfff) != port)
		return rc < 0 ? rc : -EIO;
	reg = GPON_GTC_DS_TRAFFIC_CFG + flow * DS_TRAFFIC_CFG_STRIDE;
	expected = (gpon_rd(reg) & ~0x1fu) | attributes |
		   (luna_ds_encrypted(port) ? LUNA_DS_AES : 0);
	gpon_wr(reg, expected);
	if (gpon_rd(reg) != expected)
		return -EIO;
	luna_ds_crypto.state[flow] = LUNA_DS_APPLIED;
	luna_ds_crypto.cam_confirmed[flow / 32] |= BIT(flow % 32);
	luna_rx_binding_set(flow, port,
		(expected & (DS_TRAFFIC_IS_OMCI | BIT(1))) == BIT(1));
	luna_ds_crypto_admission();
	return 0;
}
