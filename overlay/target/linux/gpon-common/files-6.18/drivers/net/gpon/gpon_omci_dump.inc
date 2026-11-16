// SPDX-License-Identifier: GPL-2.0-or-later
/* Read-only MIB enumeration, CORE tier: the effective instance set (the
 * static upload rows, the OLT-created store, the profile's PRESENT rules
 * and the concrete Huawei-managed objects), each instance's servable
 * attribute set, and the coherent freeze of one table or one opaque body
 * into caller memory.  Compiled inside the ME model's translation unit
 * (gpon_omci_mib.inc belongs to gpon_omci_me.c), so the private
 * descriptor table and the mib_* helpers above are visible here.
 *
 * Structural invariants:
 *  - metadata never computes a native byte: omci_me_fill() is not on the
 *    metadata path at all, so a local HIDE cannot leak what it masks;
 *  - no wildcard vendor instance is enumerated -- the vendor range is an
 *    addressing policy in omci_inst_exists(), not an inventory;
 *  - known attributes whose native values cannot be served are labelled
 *    UNAVAILABLE; unretained tables and masked values are labelled too.
 *
 * Bounded memory-only work: no allocation, no MMIO, no i2c, no side
 * effects -- o->mds, the adaptive MDS walk and the replay cache are
 * never touched.  No wall-clock claim is made; the per-call bounds are
 * stated where they matter.
 */
#include <linux/errno.h>

/* ---- class metadata: ONE descriptor walk, not one per attribute ---- */

/* @cls's known mask plus every attribute's wire width and dump flags, in
 * a single walk of the class's descriptor rows.  A Huawei class takes its
 * widths from the Huawei table before any descriptor row of the same
 * class, exactly as omci_me_attribute_width() serves them, so metadata
 * and serving can never disagree (ME 350 carries both tables). */
static u16 mib_dump_class_attrs(u16 cls, u8 width[16], u8 flags[16])
{
	const struct omci_attr *a;
	u16 known = 0;
	unsigned int i;

	for (i = 0; i < 16; i++) {
		width[i] = 0;
		flags[i] = 0;
	}
#ifdef CONFIG_OLT_HUAWEI
	if (omci_huawei_class(cls)) {
		for (i = 0; i < 16; i++) {
			width[i] = omci_huawei_attribute_width(cls, (u8)(i + 1));
			if (!width[i])
				break;
			known |= (u16)OMCI_ATTR_BIT(i + 1);
		}
		return known;
	}
#endif
	for (a = omci_me_find(cls); a && a->class_id == cls; a++) {
		if (!a->attr || a->attr > 16)
			continue;		/* the ME 50 marker row */
		i = a->attr - 1;
		known |= (u16)OMCI_ATTR_BIT(a->attr);
		width[i] = a->size;
		if (a->src == OMCI_SRC_CNT)
			flags[i] |= GPON_MIB_ATTR_UNAVAILABLE;
		if (a->src == OMCI_SRC_TBL) {
			flags[i] |= GPON_MIB_ATTR_TABLE;
			/* ME 171 #6 and ME 49 #1 hold their rows; every
			 * OMCI_TBL_HELD table is accepted and counted only
			 * -- no bytes for it exist anywhere in the model */
			flags[i] |= a->v == OMCI_TBL_HELD ?
				GPON_MIB_ATTR_COUNTED : GPON_MIB_ATTR_STORED;
		}
		if (a->access & OMCI_ACCESS_HIDDEN)
			flags[i] |= GPON_MIB_ATTR_HIDDEN_UPLOAD;
	}
	return known;
}

/* The one descriptor row of @attr, for the snapshot path's
 * retained-versus-counted test. */
static const struct omci_attr *mib_dump_attr_row(u16 cls, u8 attr)
{
	const struct omci_attr *a;

	for (a = omci_me_find(cls); a && a->class_id == cls; a++)
		if (a->attr == attr)
			return a;
	return NULL;
}

/* ---- the effective instance set ---- */

/* Which sources hold this exact (class, instance), and its store entry
 * when one does.  A stored instance of a class with no descriptors is
 * OPAQUE -- the GET arm serves its raw body -- unless the class sits in
 * a vendor-reserved range, whose stock answer carries no body at all. */
static u8 mib_dump_provenance(struct omci_onu *o, u16 cls, u16 inst,
			      const struct omci_me_inst **body)
{
	const struct gpon_mib_profile *p = o->mib_profile;
	const struct gpon_mib_rule *entity;
	const struct omci_me_inst *e = omci_store_find(o, cls, inst);
	unsigned int i;
	u8 prov = 0;

	*body = NULL;
	/* the base-instance seed: mib_base_instance() serves (2, 0) even
	 * when the row builder had no room for its upload row */
	if (cls == OMCI_ME_ONU_DATA && !inst)
		prov |= GPON_MIB_INST_STATIC;
	for (i = 0; i < o->nrows; i++)
		if (o->rows[i].class_id == cls && o->rows[i].inst == inst) {
			prov |= GPON_MIB_INST_STATIC;
			break;
		}
	if (e) {
		prov |= GPON_MIB_INST_DYNAMIC;
		if (!omci_class_described(cls)) {
			if (omci_vendor_class(cls))
				prov |= GPON_MIB_INST_VENDOR_POLICY;
			else
				prov |= GPON_MIB_INST_OPAQUE;
			*body = e;
		}
	}
	/* an attr-0 PRESENT rule is the only rule that creates an instance */
	entity = mib_find(p, cls, inst, 0);
	if (entity && entity->action == GPON_MIB_PRESENT)
		prov |= GPON_MIB_INST_LOCAL;
#ifdef CONFIG_OLT_HUAWEI
	/* the concrete objects only, and only while this ONU answers as
	 * their far end -- omci_inst_exists() delegates the same way */
	if (omci_huawei_managed(o, cls) && omci_huawei_instance(cls, inst))
		prov |= GPON_MIB_INST_HUAWEI;
#endif
	return prov;
}

/* The smallest effective instance key strictly after @after that the
 * class filter admits.  One bounded scan of every source -- at most the
 * seed, 768 rows, 128 store entries, 128 rules and the 3 Huawei objects;
 * class 0 is not a G.988 class ID and never enumerates (the query ABI
 * refuses it too). */
static bool mib_dump_inst_next(struct omci_onu *o, u32 after, u16 filter,
			       u16 *cls, u16 *inst)
{
	const struct gpon_mib_profile *p = o->mib_profile;
	u32 best = 0;
	u16 k;

#define MIB_DUMP_BETTER(key, c) \
	((key) > after && (!filter || (c) == filter) && (!best || (key) < best))
	{
		u32 key = rule_key(OMCI_ME_ONU_DATA, 0);

		if (MIB_DUMP_BETTER(key, OMCI_ME_ONU_DATA))
			best = key;
	}
	for (k = 0; k < o->nrows; k++) {
		u32 key = rule_key(o->rows[k].class_id, o->rows[k].inst);

		if (MIB_DUMP_BETTER(key, o->rows[k].class_id))
			best = key;
	}
	for (k = 0; k < OMCI_STORE_MAX; k++) {
		u32 key;

		if (!o->store[k].used || !o->store[k].class_id)
			continue;
		key = rule_key(o->store[k].class_id, o->store[k].inst);
		if (MIB_DUMP_BETTER(key, o->store[k].class_id))
			best = key;
	}
	if (p && p->count) {
		unsigned int i;

		for (i = 0; i < p->count; i++) {
			const struct gpon_mib_rule *r = &p->rules[i];
			u32 key;

			if (r->attribute || r->action != GPON_MIB_PRESENT)
				continue;	/* only PRESENT creates one */
			key = rule_key(r->class_id, r->instance);
			if (MIB_DUMP_BETTER(key, r->class_id))
				best = key;
		}
	}
#ifdef CONFIG_OLT_HUAWEI
	{
		u16 hc = 0, hi = 0;

		while (omci_huawei_inst_next(&hc, &hi)) {
			u32 key = rule_key(hc, hi);

			if (omci_huawei_managed(o, hc) &&
			    MIB_DUMP_BETTER(key, hc))
				best = key;
		}
	}
#endif
#undef MIB_DUMP_BETTER
	if (!best)
		return false;
	*cls = (u16)(best >> 16);
	*inst = (u16)best;
	return true;
}

/* ---- one instance: a header, then the attributes a Get can serve ---- */

/* Emit one header and the known attributes in ascending order. Unavailable
 * native backends remain visible with an explicit flag, matching the known
 * mask returned by the query without suggesting that a value was read. */
static void mib_dump_emit(struct omci_onu *o, u16 cls, u16 inst,
			  bool header_done, u8 first_attr,
			  struct gpon_mib_dump_entry *entries,
			  unsigned int capacity, unsigned int *used)
{
	const struct gpon_mib_profile *p = o->mib_profile;
	const struct omci_me_inst *body = NULL;
	const struct gpon_mib_rule *rule;
	u8 width[16], aflags[16], raction[16];
	u16 rlen[16];
	u16 desc_known, known, rules = 0;
	u8 prov = mib_dump_provenance(o, cls, inst, &body);
	bool base;
	u8 attr;

	if (!cls || !prov)
		return;		/* no source holds it: not effective state */
	/* A local HIDE masks the whole instance: one header, no attribute
	 * entries, and no native byte is even computed on this path. */
	if (!mib_visible(p, cls, inst)) {
		if (!header_done && *used < capacity) {
			struct gpon_mib_dump_entry *e = &entries[(*used)++];

			e->class_id = cls;
			e->instance = inst;
			e->attribute = 0;
			e->flags = prov | GPON_MIB_INST_MASKED;
			e->width = 0;
			e->reserved = 0;
			e->known = 0;
			e->body_len = 0;
		}
		return;
	}

	desc_known = mib_dump_class_attrs(cls, width, aflags);
	base = mib_base_instance(o, cls, inst);
	memset(raction, 0, sizeof(raction));
	memset(rlen, 0, sizeof(rlen));
	/* this instance's own rules, one short walk of the sorted profile */
	for (rule = mib_find(p, cls, inst, 1);
	     rule && rule < p->rules + p->count &&
	     rule->class_id == cls && rule->instance == inst; rule++) {
		if (rule->attribute >= 1 && rule->attribute <= 16) {
			rules |= (u16)OMCI_ATTR_BIT(rule->attribute);
			raction[rule->attribute - 1] = rule->action;
			rlen[rule->attribute - 1] = rule->length;
		}
	}
	/* Descriptor attributes need the instance to exist natively; rules
	 * are served either way, so a local-only instance lists its rules
	 * alone -- exactly the split omci_mib_query() answers. */
	known = (base ? desc_known : 0) | rules;

	if (!header_done && *used < capacity) {
		struct gpon_mib_dump_entry *e = &entries[(*used)++];

		e->class_id = cls;
		e->instance = inst;
		e->attribute = 0;
		e->flags = prov;
		e->width = 0;
		e->reserved = 0;
		e->known = known;
		/* the opaque body the GET arm serves (25 octets on the
		 * wire, the whole stored body here); a vendor-policy body
		 * is never exposed -- Get carries none of it either */
		e->body_len = (prov & GPON_MIB_INST_OPAQUE) && body ?
			body->blen : 0;
	}

	for (attr = first_attr ? first_attr : 1; attr <= 16; attr++) {
		struct gpon_mib_dump_entry *e;
		u8 act, flags, w;
		u16 bit = (u16)OMCI_ATTR_BIT(attr);

		if (!(known & bit))
			continue;		/* unsupported: a clear bit */
		if (*used >= capacity)
			return;			/* the batch is full */
		act = raction[attr - 1];
		flags = aflags[attr - 1];
		w = width[attr - 1];
		if (act == GPON_MIB_HIDE)
			flags |= GPON_MIB_ATTR_MASKED;
		else if (act == GPON_MIB_VALUE) {
			flags &= ~GPON_MIB_ATTR_UNAVAILABLE;
			flags |= GPON_MIB_ATTR_RULE;
			w = (u8)rlen[attr - 1];	/* the override's width */
		} else if (act == GPON_MIB_TABLE) {
			flags &= ~(GPON_MIB_ATTR_COUNTED | GPON_MIB_ATTR_UNAVAILABLE);
			flags |= GPON_MIB_ATTR_RULE | GPON_MIB_ATTR_TABLE |
				 GPON_MIB_ATTR_STORED;
		}
		e = &entries[(*used)++];
		e->class_id = cls;
		e->instance = inst;
		e->attribute = attr;
		e->flags = flags;
		e->width = w;
		e->reserved = 0;
		e->known = 0;
		e->body_len = 0;
	}
}

/* ---- the public entry points ---- */

/* One metadata batch.  The controller has validated the request (count
 * 1..BATCH, after_attribute 0..16, class filter), bound the epoch and
 * zeroed the response entries; this fills the entries, the out
 * generations, rows_dropped and MORE/END.  Entries are ordered by
 * (class, instance) key, an instance's header (attribute 0) before its
 * attributes 1..16, and the cursor advances strictly: the caller resumes
 * after the last triple it received.  A batch that exactly finishes the
 * dump answers MORE; the confirming call returns zero entries and END,
 * so no triple is ever repeated. */
void omci_mib_dump_meta(struct omci_onu *o, struct gpon_mib_dump *view)
{
	struct gpon_mib_dump_entry *entries = view->entries;
	unsigned int capacity = view->count;
	u16 filter = view->class_filter;
	u16 cls = view->after_class, inst = view->after_instance;
	bool end = false;
	unsigned int used = 0;

	view->epoch = o->mib_epoch;
	view->value_gen = o->mib_value_gen;
	view->rows_dropped = o->rows_dropped;

	if (!capacity || capacity > GPON_MIB_DUMP_BATCH) {
		/* the controller validates this; fail closed regardless */
		view->count = 0;
		view->status = GPON_MIB_DUMP_END;
		return;
	}

	/* Finish the cursor instance first: its header left in an earlier
	 * batch, its attributes from after_attribute + 1 on. */
	if ((cls || inst) && view->after_attribute < 16 &&
	    (!filter || cls == filter))
		mib_dump_emit(o, cls, inst, true,
			      (u8)(view->after_attribute + 1),
			      entries, capacity, &used);

	/* then every following instance the filter admits */
	while (used < capacity) {
		if (!mib_dump_inst_next(o, rule_key(cls, inst), filter,
					&cls, &inst)) {
			end = true;
			break;
		}
		mib_dump_emit(o, cls, inst, false, 1, entries, capacity,
			      &used);
	}

	view->count = (u8)used;
	view->status = end ? GPON_MIB_DUMP_END : GPON_MIB_DUMP_MORE;
}

/* Freeze one table (TAKE) or one opaque native body (BODY) into the
 * caller's memory.  TAKE applies exactly omci_mib_query()'s precedence
 * and visibility, in the same order; the frozen bytes never reference
 * the model or the profile again -- only copied data leaves this
 * function.  READ is the controller's: it pages out of the frozen
 * buffer and never calls this. */
int omci_mib_snapshot_copy(struct omci_onu *o, struct gpon_mib_snapshot *request,
			   u8 *table, u32 capacity)
{
	const struct gpon_mib_rule *rule;
	u16 cls = request->class_id, inst = request->instance;
	u8 attr = request->attribute;

	request->total_len = 0;
	request->value_len = 0;
	if (!cls)
		return -EINVAL;

	if (request->op == GPON_MIB_SNAPSHOT_BODY) {
		const struct omci_me_inst *e;

		/* The raw body the GET arm serves for an undescribed,
		 * non-vendor stored instance.  Never a hidden one, and
		 * never a vendor-range body: the stock answer for those
		 * carries no body at all. */
		if (!mib_visible(o->mib_profile, cls, inst))
			return -ENOENT;
		e = omci_store_find(o, cls, inst);
		if (!e || omci_class_described(cls) || omci_vendor_class(cls))
			return -ENOENT;
		memcpy(request->value, e->body, e->blen);
		request->total_len = e->blen;
		request->value_len = e->blen;
		return 0;
	}
	if (request->op != GPON_MIB_SNAPSHOT_TAKE)
		return -EINVAL;			/* READ is controller-owned */

	if (!attr || attr > 16)
		return -EINVAL;
	rule = mib_exact(o, cls, inst, attr);
	/* masked, exactly as the query answers it: nothing to freeze */
	if (!mib_visible(o->mib_profile, cls, inst) ||
	    (rule && rule->action == GPON_MIB_HIDE))
		return -ENOENT;
	if (!mib_base_instance(o, cls, inst) && !mib_exact(o, cls, inst, 0))
		return -ENOENT;			/* unknown instance */
	if (rule) {
		/* the rule wins, as in the query; a VALUE rule is a scalar
		 * override, not a table */
		if (rule->action != GPON_MIB_TABLE)
			return -EINVAL;
		if (rule->length > capacity)
			return -EMSGSIZE;
		memcpy(table, mib_value(o, rule), rule->length);
		request->total_len = rule->length;
		return 0;
	}
	if (!mib_base_instance(o, cls, inst))
		return -ENOENT;
	{
		const struct omci_attr *a;
		u8 size[4], chunk[2 + OMCI_TBL_CHUNK];
		u16 bit = (u16)OMCI_ATTR_BIT(attr);
		u16 served, known, seq = 0;
		u32 total, off = 0, n;

		/* a Huawei-managed class carries no tables, and
		 * omci_me_fill() would delegate to its getter rather than
		 * serve a size */
		if (omci_huawei_managed(o, cls))
			return -EINVAL;
		a = mib_dump_attr_row(cls, attr);
		if (!a || a->src != OMCI_SRC_TBL)
			return -EINVAL;		/* not a table attribute */
		if (a->v == OMCI_TBL_HELD)
			/* accepted and counted only: no bytes exist to copy.
			 * A genuinely empty retained table is NOT this case
			 * -- it returns total_len 0 below. */
			return -EOPNOTSUPP;
		/* the native total, exactly as the query's size read
		 * serves it */
		if (omci_me_fill(o, cls, inst, bit, true, size, size + 4,
				 &served, &known) != OMCI_RC_OK ||
		    !(served & bit))
			return -EIO;
		total = (u32)size[0] << 24 | (u32)size[1] << 16 |
			(u32)size[2] << 8 | size[3];
		if (total > capacity)
			return -EMSGSIZE;
		request->total_len = total;
		/* one forward walk, each chunk fetched exactly once, the
		 * same bytes a GetNext walk returns (ME 171 in key order,
		 * ME 49 in reverse insertion order) */
		while (off < total) {
			n = total - off;
			if (n > OMCI_TBL_CHUNK)
				n = OMCI_TBL_CHUNK;
			if (omci_me_table_next(o, cls, inst, bit, seq++,
					       chunk) != OMCI_RC_OK)
				return -EIO;
			memcpy(table + off, chunk + 2, n);
			off += n;
		}
	}
	return 0;
}
