/* SPDX-License-Identifier: GPL-2.0-only */
/* Caller serializes the indirect table port. Keep the reservation on errors. */
struct l34_cf_image {
	u32 match[2];
	u32 mask[2];
	u32 action[3];
};

static int l34_cf_snapshot(struct rtl9602c_l34 *l, u8 idx, struct l34_cf_image *row)
{
	int ret;

	ret = l34_cf_read(l, L2_CF_MATCH_TYPE, L2_CF_RULE_BASE + idx, row->match, 2);
	if (!ret)
		ret = l34_cf_read(l, L2_CF_MATCH_TYPE, idx, row->mask, 2);
	if (!ret)
		ret = l34_cf_read(l, L2_CF_ACTION_TYPE, idx, row->action, 3);
	return ret;
}

static bool l34_cf_words_owned(const u32 *actual, const u32 *expected, size_t n)
{
	static const u32 empty[3];

	return !memcmp(actual, empty, n * sizeof(*actual)) ||
	       !memcmp(actual, expected, n * sizeof(*actual));
}

static int l34_cf_wan_release(struct rtl9602c_l34 *l)
{
	struct l34_cf_image observed, expected, empty = {};
	u32 cfg, field, ctrl;
	u8 idx = l->cf_idx;
	int ret;

	if (!l->cf_owned)
		return 0;
	cfg = l34_rd(l, L34_CF_CFG);
	if (idx >= L2_CF_RULE_BASE - ((cfg >> L34_CF_P1_COUNT_SH) & 255))
		return -ESTALE;
	ret = l34_cf_snapshot(l, idx, &observed);
	if (ret)
		return ret;
	ctrl = l34_rd(l, L34_CF_ACTION_CTRL + 4 * idx);
	l34_cf_wan_encode(expected.match, expected.mask, expected.action, idx, l->cf_sid);
	if ((ctrl && ctrl != L34_CF_SID_ENABLE) ||
	    !l34_cf_words_owned(observed.match, expected.match, 2) ||
	    !l34_cf_words_owned(observed.mask, expected.mask, 2) ||
	    !l34_cf_words_owned(observed.action, expected.action, 3))
		return -ESTALE;

	ret = l34_cf_write(l, L2_CF_MATCH_TYPE, L2_CF_RULE_BASE + idx, empty.match, 2);
	if (!ret)
		ret = l34_cf_read(l, L2_CF_MATCH_TYPE, L2_CF_RULE_BASE + idx, observed.match, 2);
	if (ret)
		return ret;
	if (memcmp(observed.match, empty.match, sizeof(observed.match)))
		return -EIO;
	l34_wr(l, L34_CF_ACTION_CTRL + 4 * idx, 0);
	ret = l34_cf_write(l, L2_CF_MATCH_TYPE, idx, empty.mask, 2);
	if (!ret)
		ret = l34_cf_write(l, L2_CF_ACTION_TYPE, idx, empty.action, 3);
	if (!ret)
		ret = l34_cf_snapshot(l, idx, &observed);
	if (ret)
		return ret;
	if (memcmp(&observed, &empty, sizeof(observed)) ||
	    l34_rd(l, L34_CF_ACTION_CTRL + 4 * idx))
		return -EIO;

	/* Preserve an independent change to the global field or its neighbors. */
	cfg = l34_rd(l, L34_CF_CFG);
	field = 15u << L34_CF_L2_WAN_SH;
	if ((cfg & field) == field && l->cf_saved_wan != 15) {
		l34_wr(l, L34_CF_CFG, (cfg & ~field) | ((u32)l->cf_saved_wan << L34_CF_L2_WAN_SH));
		if (((l34_rd(l, L34_CF_CFG) & field) >> L34_CF_L2_WAN_SH) != l->cf_saved_wan)
			return -EIO;
	}
	l->cf_owned = false;
	return 0;
}

static int l34_cf_wan_claim(struct rtl9602c_l34 *l, u8 idx, u8 sid)
{
	struct l34_cf_image observed, expected, empty = {};
	u32 cfg, fld;
	int ret;

	if (sid >= 128)
		return -ERANGE;
	cfg = l34_rd(l, L34_CF_CFG);
	if (idx >= L2_CF_RULE_BASE - ((cfg >> L34_CF_P1_COUNT_SH) & 255))
		return -ENOSPC;
	ret = l34_cf_snapshot(l, idx, &observed);
	if (ret)
		return ret;
	fld = (cfg >> L34_CF_L2_WAN_SH) & 15;
	l34_cf_wan_encode(expected.match, expected.mask, expected.action, idx, sid);
	if (l->cf_owned) {
		if (l->cf_idx != idx || l->cf_sid != sid)
			return -EBUSY;
		return !memcmp(&observed, &expected, sizeof(observed)) &&
			l34_rd(l, L34_CF_ACTION_CTRL + 4 * idx) == L34_CF_SID_ENABLE &&
			fld == 15 ? 0 : -ESTALE;
	}
	if (memcmp(&observed, &empty, sizeof(observed)) ||
	    l34_rd(l, L34_CF_ACTION_CTRL + 4 * idx) || (fld && fld != 15))
		return -EBUSY;

	l->cf_idx = idx;
	l->cf_sid = sid;
	l->cf_saved_wan = fld;
	l->cf_owned = true;
	ret = l34_cf_write(l, L2_CF_MATCH_TYPE, idx, expected.mask, 2);
	if (!ret)
		ret = l34_cf_write(l, L2_CF_ACTION_TYPE, idx, expected.action, 3);
	if (!ret)
		ret = l34_cf_snapshot(l, idx, &observed);
	if (ret)
		return ret;
	if (memcmp(observed.match, empty.match, sizeof(observed.match)) ||
	    memcmp(observed.mask, expected.mask, sizeof(observed.mask)) ||
	    memcmp(observed.action, expected.action, sizeof(observed.action)))
		return -EIO;
	l34_wr(l, L34_CF_ACTION_CTRL + 4 * idx, L34_CF_SID_ENABLE);
	l34_wr(l, L34_CF_CFG, l34_rd(l, L34_CF_CFG) | (15u << L34_CF_L2_WAN_SH));
	if (l34_rd(l, L34_CF_ACTION_CTRL + 4 * idx) != L34_CF_SID_ENABLE ||
	    ((l34_rd(l, L34_CF_CFG) >> L34_CF_L2_WAN_SH) & 15) != 15)
		return -EIO;
	ret = l34_cf_write(l, L2_CF_MATCH_TYPE, L2_CF_RULE_BASE + idx, expected.match, 2);
	if (!ret)
		ret = l34_cf_snapshot(l, idx, &observed);
	if (ret)
		return ret;
	if (memcmp(&observed, &expected, sizeof(observed)) ||
	    l34_rd(l, L34_CF_ACTION_CTRL + 4 * idx) != L34_CF_SID_ENABLE ||
	    ((l34_rd(l, L34_CF_CFG) >> L34_CF_L2_WAN_SH) & 15) != 15)
		return -EIO;
	return 0;
}
