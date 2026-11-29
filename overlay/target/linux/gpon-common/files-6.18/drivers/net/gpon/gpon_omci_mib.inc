// SPDX-License-Identifier: GPL-2.0-or-later
#include <linux/kernel.h>
#include <linux/string.h>

#include "gpon_omci_mib.h"
#include "gpon_omci_me.h"

/* Positions in the sorted profile. */
static u32 rule_key(u16 class_id, u16 inst)
{
	return ((u32)class_id << 16) | inst;
}

static unsigned int rule_lower_bound(const struct gpon_mib_profile *profile,
				    u16 class_id, u16 inst, u8 attr)
{
	unsigned int lo = 0, hi = profile->count;
	u32 key = rule_key(class_id, inst);

	while (lo < hi) {
		unsigned int mid = lo + (hi - lo) / 2;
		const struct gpon_mib_rule *rule = &profile->rules[mid];
		u32 candidate = rule_key(rule->class_id, rule->instance);

		if (candidate < key || (candidate == key && rule->attribute < attr))
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

bool omci_mib_rule_valid(const struct gpon_mib_rule *rule)
{
	bool table;
	u8 width;

	if (!rule->class_id || rule->attribute > 16 || rule->reserved)
		return false;
	switch (rule->action) {
	case GPON_MIB_PRESENT:
		return !rule->attribute && !rule->length;
	case GPON_MIB_HIDE:
		return !rule->length;
	case GPON_MIB_VALUE:
	case GPON_MIB_TABLE:
		if (!rule->attribute ||
		    (rule->action == GPON_MIB_VALUE && (!rule->length || rule->length > 25)) ||
		    rule->length > GPON_MIB_MAX_DATA)
			return false;
		width = omci_me_attribute_width(rule->class_id, rule->attribute, &table);
		return !width || (table == (rule->action == GPON_MIB_TABLE) &&
				  (table || rule->length == width));
	}
	return false;
}

bool omci_mib_profile_valid(const struct gpon_mib_profile *profile, size_t bytes)
{
	u32 last = 0;
	unsigned int i;
	u8 last_attr = 0;

	if (bytes < sizeof(*profile) || profile->version != GPON_MIB_ABI_VERSION ||
	    profile->count > GPON_MIB_MAX_RULES ||
	    profile->data_size > GPON_MIB_MAX_DATA ||
	    bytes != sizeof(*profile) + profile->data_size)
		return false;

	for (i = 0; i < profile->count; i++) {
		const struct gpon_mib_rule *rule = &profile->rules[i];
		u32 key = rule_key(rule->class_id, rule->instance);

		if (!omci_mib_rule_valid(rule) ||
		    key < last || (key == last && rule->attribute <= last_attr) ||
		    rule->offset + rule->length > profile->data_size)
			return false;
		last = key;
		last_attr = rule->attribute;
	}

	return true;
}

static const struct gpon_mib_rule *mib_find(const struct gpon_mib_profile *profile,
					   u16 class_id, u16 inst, u8 attr)
{
	const struct gpon_mib_rule *rule;
	unsigned int index;

	if (!profile || !profile->count)
		return NULL;
	index = rule_lower_bound(profile, class_id, inst, attr);
	if (index >= profile->count)
		return NULL;
	rule = &profile->rules[index];
	if (rule->class_id != class_id || rule->instance != inst)
		return NULL;
	return rule;
}

const struct gpon_mib_rule *omci_mib_rule(const struct omci_onu *o, u16 class_id,
					u16 inst, u8 attr)
{
	return mib_find(o->mib_profile, class_id, inst, attr);
}

static const struct gpon_mib_rule *mib_exact(const struct omci_onu *o, u16 cls,
					    u16 inst, u8 attr)
{
	const struct gpon_mib_rule *rule = omci_mib_rule(o, cls, inst, attr);

	return rule && rule->attribute == attr ? rule : NULL;
}

bool omci_mib_has_rules(const struct omci_onu *o, u16 class_id, u16 inst)
{
	return omci_mib_rule(o, class_id, inst, 0) != NULL;
}

static bool mib_visible(const struct gpon_mib_profile *profile, u16 class_id, u16 inst)
{
	const struct gpon_mib_rule *rule = mib_find(profile, class_id, inst, 0);

	return !rule || rule->attribute || rule->action != GPON_MIB_HIDE;
}

/* Only use the model for attributes of an instance that actually exists.
 * Vendors may reserve a class without supplying an inventory for it.
 */
static bool mib_base_instance(struct omci_onu *o, u16 cls, u16 inst)
{
	return cls == OMCI_ME_ONU_DATA ? !inst : omci_inst_exists(o, cls, inst);
}

static const u8 *mib_value(const struct omci_onu *o, const struct gpon_mib_rule *rule)
{
	return o->mib_profile->data + rule->offset;
}

u8 omci_mib_fill_local(struct omci_onu *o, u16 class_id, u16 inst, u16 mask,
		       u8 *out, unsigned int size, u16 *served, u16 *known)
{
	const struct gpon_mib_rule *entity = mib_exact(o, class_id, inst, 0);
	bool base = mib_base_instance(o, class_id, inst);
	unsigned int attr;

	*served = *known = 0;
	if (entity && entity->action == GPON_MIB_HIDE)
		return OMCI_RC_UNKNOWN_INST;
	if (!base && !entity)
		return omci_class_modelled(class_id) || omci_mib_has_class(o, class_id) ?
			OMCI_RC_UNKNOWN_INST : OMCI_RC_UNKNOWN_ME;

	for (attr = 1; attr <= 16; attr++) {
		const struct gpon_mib_rule *rule;
		u16 bit = OMCI_ATTR_BIT(attr);
		u16 got, have;
		bool table;
		u8 width;

		if (!(mask & bit))
			continue;

		rule = mib_exact(o, class_id, inst, attr);
		if (rule) {
			if (rule->action == GPON_MIB_HIDE)
				continue;
			*known |= bit;
			width = rule->action == GPON_MIB_TABLE ? 4 : rule->length;
			if (width > size)
				continue;
			if (rule->action == GPON_MIB_TABLE) {
				omci_put_be16(out, 0);
				omci_put_be16(out + 2, rule->length);
			} else {
				memcpy(out, mib_value(o, rule), width);
			}
		} else {
			if (!base)
				continue;
			width = omci_me_attribute_width(class_id, attr, &table);
			if (!width)
				continue;
			if (table)
				width = 4;
			omci_me_fill(o, class_id, inst, bit, true, out, out + size,
				     &got, &have);
			*known |= have & bit;
			if (!(got & bit))
				continue;
		}
		*served |= bit;
		out += width;
		size -= width;
	}
	return OMCI_RC_OK;
}

u8 omci_mib_table_local(struct omci_onu *o, u16 class_id, u16 inst,
			u16 mask, u16 seq, u8 *out)
{
	unsigned int attr, offset = (u32)seq * OMCI_TBL_CHUNK;

	if (!mib_visible(o->mib_profile, class_id, inst) ||
	    (!mib_base_instance(o, class_id, inst) && !mib_exact(o, class_id, inst, 0)))
		return OMCI_RC_UNKNOWN_INST;
	for (attr = 1; attr <= 16; attr++) {
		const struct gpon_mib_rule *rule;

		if (mask != OMCI_ATTR_BIT(attr))
			continue;
		rule = mib_exact(o, class_id, inst, attr);
		if (!rule)
			break;
		if (rule->action != GPON_MIB_TABLE || offset >= rule->length)
			return OMCI_RC_PARAM_ERROR;
		omci_put_be16(out, mask);
		memcpy(out + 2, mib_value(o, rule) + offset,
		       min_t(unsigned int, OMCI_TBL_CHUNK, rule->length - offset));
		return OMCI_RC_OK;
	}
	return OMCI_RC_NOT_SUPPORTED;
}

/* Preserve native upload rows and emit each local scalar once. An empty
 * locally created instance needs an inventory row as well.
 */
static u16 mib_unmodified_mask(const struct gpon_mib_profile *profile, u16 cls,
				u16 inst, u16 mask)
{
	const struct gpon_mib_rule *rule = mib_find(profile, cls, inst, 1);

	for (; rule && rule < profile->rules + profile->count &&
	     rule->class_id == cls && rule->instance == inst; rule++)
		mask &= ~OMCI_ATTR_BIT(rule->attribute);
	return mask;
}

static bool mib_native_row(struct omci_onu *o, u16 cls, u16 inst)
{
	u16 i;

	if (omci_store_find(o, cls, inst))
		return true;
	for (i = 0; i < o->nrows; i++)
		if (o->rows[i].class_id == cls && o->rows[i].inst == inst)
			return true;
	return false;
}

static void mib_upload_header(u8 *out, u16 cls, u16 inst, u16 mask)
{
	omci_put_be16(out, cls);
	omci_put_be16(out + 2, inst);
	omci_put_be16(out + 4, mask);
}

/* The caller holds the ONU lock throughout capture. Each 1 KiB slab block
 * holds 32 Upload Next payloads. A cold ONU has no snapshot allocation. */
#ifdef __KERNEL__
#include <linux/slab.h>
#define mib_alloc(n) kzalloc((n), GFP_ATOMIC | __GFP_NOWARN)
#define mib_free(p) kfree(p)
#else
#include <stdlib.h>
static void *mib_alloc(size_t size)
{
	void *p = malloc(size);

	if (p)
		memset(p, 0, size);
	return p;
}
#define mib_free(p) free(p)
#endif

static void mib_upload_free(struct omci_upload *upload)
{
	unsigned int i;

	if (!upload)
		return;
	for (i = 0; i < OMCI_UPLOAD_BLOCKS && upload->blocks[i]; i++)
		mib_free(upload->blocks[i]);
	mib_free(upload);
}

void omci_mib_upload_clear(struct omci_onu *o)
{
	mib_upload_free(o->upload);
	o->upload = NULL;
	o->mib_upload_started = false;
}

static u8 *mib_upload_append(struct omci_upload *upload)
{
	unsigned int row = upload->count;
	struct omci_upload_block **block;

	if (row >= OMCI_UPLOAD_MAX_ROWS)
		return NULL;
	block = &upload->blocks[row / OMCI_UPLOAD_BLOCK_ROWS];
	if (!*block) {
		*block = mib_alloc(sizeof(**block));
		if (!*block)
			return NULL;
	}
	upload->count++;
	return (*block)->rows[row % OMCI_UPLOAD_BLOCK_ROWS];
}

bool omci_mib_upload_read(const struct omci_onu *o, u16 seq, u8 *out)
{
	const struct omci_upload_block *block;

	if (!o->mib_upload_started || seq >= o->upload->count)
		return false;
	block = o->upload->blocks[seq / OMCI_UPLOAD_BLOCK_ROWS];
	memcpy(out, block->rows[seq % OMCI_UPLOAD_BLOCK_ROWS], OMCI_UPLOAD_ROW_BYTES);
	return true;
}

static bool mib_capture_native(struct omci_onu *o, struct omci_upload *upload,
			       u16 cls, u16 inst, u16 mask)
{
	const struct gpon_mib_profile *profile = o->mib_profile;
	u16 served = 0, known;
	u8 *out;

	if (!mib_visible(profile, cls, inst))
		return true;
	out = mib_upload_append(upload);
	if (!out)
		return false;
	if (profile)
		mask = mib_unmodified_mask(profile, cls, inst, mask);
	if (mask)
		omci_me_fill(o, cls, inst, mask, false, out + 6, out + OMCI_UPLOAD_ROW_BYTES,
			     &served, &known);
	mib_upload_header(out, cls, inst, served);
	return true;
}

static bool mib_capture_rows(struct omci_onu *o, struct omci_upload *upload)
{
	const struct gpon_mib_profile *profile = o->mib_profile;
	unsigned int i;
	u8 *out;

	for (i = 0; i < o->nrows; i++) {
		const struct omci_mib_row *r = &o->rows[i];
		if (!mib_capture_native(o, upload, r->class_id, r->inst, r->mask))
			return false;
	}
	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *e = &o->store[i];
		unsigned int part;

		if (!e->used)
			continue;
		for (part = 0; part < omci_store_upload_parts(e->class_id); part++) {
			u16 mask = omci_store_upload_mask(e->class_id, part);
			if (!omci_me_dense_len(e->class_id))
				mask = 0;
			if (!mib_capture_native(o, upload, e->class_id, e->inst, mask))
				return false;
		}
	}
	if (!profile)
		return true;
	for (i = 0; i < profile->count; i++) {
		const struct gpon_mib_rule *rule = &profile->rules[i];
		u16 cls = rule->class_id, inst = rule->instance;

		if (rule->action == GPON_MIB_PRESENT) {
			unsigned int j;

			if (mib_native_row(o, cls, inst))
				continue;
			for (j = i + 1; j < profile->count; j++) {
				const struct gpon_mib_rule *attr = &profile->rules[j];

				if (attr->class_id != cls || attr->instance != inst ||
				    attr->action == GPON_MIB_VALUE)
					break;
			}
			if (j < profile->count && profile->rules[j].class_id == cls &&
			    profile->rules[j].instance == inst)
				continue;
			out = mib_upload_append(upload);
			if (!out)
				return false;
			mib_upload_header(out, cls, inst, 0);
		} else if (rule->action == GPON_MIB_VALUE && mib_visible(profile, cls, inst)) {
			const struct gpon_mib_rule *entity = mib_find(profile, cls, inst, 0);

			if ((!entity || entity->attribute) && !mib_base_instance(o, cls, inst))
				continue;
			out = mib_upload_append(upload);
			if (!out)
				return false;
			mib_upload_header(out, cls, inst, OMCI_ATTR_BIT(rule->attribute));
			memcpy(out + 6, profile->data + rule->offset, rule->length);
		}
	}
	return true;
}

bool omci_mib_upload_start(struct omci_onu *o)
{
	struct omci_upload *next = mib_alloc(sizeof(*next));

	if (!next)
		return false;
	if (!mib_capture_rows(o, next)) {
		mib_upload_free(next);
		return false;
	}
	/* A failed replacement leaves the previously acknowledged upload
	 * available. The caller serializes this publication with profile/ME
	 * changes, session teardown and the two request priority channels. */
	mib_upload_free(o->upload);
	o->upload = next;
	o->mib_upload_started = true;
	return true;
}

void omci_mib_query(struct omci_onu *o, struct gpon_mib_query *query)
{
	u16 cls = query->class_id, inst = query->instance;
	const struct gpon_mib_rule *rule = mib_exact(o, cls, inst, query->attribute);
	u32 offset = query->offset;
	u16 bit, served, known;
	bool table;
	u8 width;

	query->source = GPON_MIB_NATIVE;
	query->table = 0;
	query->length = 0;
	memset(query->value, 0, sizeof(query->value));
	if (!query->attribute || query->attribute > 16) {
		query->result = OMCI_RC_PARAM_ERROR;
		return;
	}
	bit = OMCI_ATTR_BIT(query->attribute);
	if (!mib_visible(o->mib_profile, cls, inst) || (rule && rule->action == GPON_MIB_HIDE)) {
		query->source = GPON_MIB_MASKED;
		query->result = OMCI_RC_ATTR_FAILED;
		return;
	}
	if (!mib_base_instance(o, cls, inst) && !mib_exact(o, cls, inst, 0)) {
		query->result = OMCI_RC_UNKNOWN_INST;
		return;
	}
	if (rule) {
		query->source = GPON_MIB_OVERRIDE;
		query->table = rule->action == GPON_MIB_TABLE;
		query->length = rule->length;
		if (offset < rule->length)
			memcpy(query->value, mib_value(o, rule) + offset,
			       min_t(u32, sizeof(query->value), rule->length - offset));
		query->result = OMCI_RC_OK;
		return;
	}
	if (!mib_base_instance(o, cls, inst)) {
		query->result = OMCI_RC_UNKNOWN_INST;
		return;
	}
	width = omci_me_attribute_width(cls, query->attribute, &table);
	query->result = omci_me_fill(o, cls, inst, bit, true, query->value,
				     query->value + sizeof(query->value), &served, &known);
	if (!width || !(served & bit)) {
		query->result = OMCI_RC_ATTR_FAILED;
		return;
	}
	if (table) {
		u32 end;

		query->table = true;
		query->length = (u32)query->value[0] << 24 | (u32)query->value[1] << 16 |
				query->value[2] << 8 | query->value[3];
		memset(query->value, 0, sizeof(query->value));
		if (offset >= query->length || offset / OMCI_TBL_CHUNK > 0xffff)
			return;
		end = offset + min_t(u32, sizeof(query->value), query->length - offset);
		while (offset < end) {
			u8 chunk[2 + OMCI_TBL_CHUNK] = {};
			u16 seq = offset / OMCI_TBL_CHUNK;
			unsigned int start = offset % OMCI_TBL_CHUNK;
			unsigned int copy = min_t(unsigned int, OMCI_TBL_CHUNK - start, end - offset);

			query->result = omci_me_table_next(o, cls, inst, bit, seq, chunk);
			if (query->result)
				return;
			memcpy(query->value + offset - query->offset, chunk + 2 + start, copy);
			offset += copy;
		}
	} else {
		query->length = width;
		if (offset >= width)
			memset(query->value, 0, sizeof(query->value));
		else if (offset)
			memmove(query->value, query->value + offset, width - offset);
	}
}

/* Read-only dump metadata and snapshot freeze.  Same translation unit as
 * the ME model: gpon_omci_me.c owns this file's compilation. */
#include "gpon_omci_dump.inc"
