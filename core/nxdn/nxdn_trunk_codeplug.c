// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// NXDN Type-C systems, sites and channel maps (docs/spec/nxdn-type-c-codeplug.md).
#include "config.h"
#include "nxdn/nxdn_codeplug.h"
#include "codeplug/codeplug_records.h"

#if CONFIG_NXDN_TRUNK_C
static bool valid_unit(uint32_t id)
{
	return id >= 1u && id <= NXDN_CP_UNIT_MAX;
}

static uint16_t read16(const uint8_t *b)
{
	return (uint16_t)(b[0] | b[1] << 8);
}

static uint16_t mode_unit_id(void)
{
	uint8_t b[2];
	int len = codeplug_mode_settings(CODEPLUG_KIND_NXDN, b, sizeof b);
	uint32_t id = len >= 2 ? read16(b) : 0;

	if (!valid_unit(id))
		id = codeplug_dmr_id();
	return valid_unit(id) ? (uint16_t)id : 0;
}

static uint32_t read32(const uint8_t *b)
{
	return read16(b) | (uint32_t)read16(b + 2) << 16;
}

bool nxdn_trunk_system(const channel_t *ch, nxdn_trunk_system_t *out)
{
	static const uint8_t site_bits[] = { 12, 5, 8 };
	codeplug_system_t sys;
	uint8_t b[CODEPLUG_SYS_HDR + 4];

	if (ch->kind != CODEPLUG_KIND_NXDN_TRUNK_C || codeplug_system(ch->system, &sys, b, 4) < 4 ||
	    sys.type != CODEPLUG_SYSTYPE_NXDN_TRUNK_C || sys.id_len != 4 || b[0] >= sizeof site_bits)
		return false;
	uint32_t code = read16(b + 1) | (uint32_t)b[3] << 16;
	uint8_t shift = site_bits[b[0]];

	if (!code || code >= (1u << (22 - shift)) - 1)
		return false;
	out->site_max = (uint16_t)((1u << shift) - 2);
	out->system_prefix = (uint32_t)b[0] << 22 | code << shift;
	out->unit_id = valid_unit(ch->dmr_id) ? (uint16_t)ch->dmr_id :
		       valid_unit(sys.own_id) ? (uint16_t)sys.own_id : mode_unit_id();
	return true;
}

static bool trunk_site(uint8_t system, uint8_t group, const nxdn_trunk_system_t *cfg, nxdn_trunk_control_t *out)
{
	codeplug_sys_entry_t e;
	uint8_t b[3];
	int at = -1;

	while (codeplug_sys_entry_next(&at, system, CODEPLUG_ENTRY_SITE, &e, b, sizeof b) >= 0) {
		if (e.group != group || e.len < sizeof b)
			continue;
		uint16_t site = read16(b);

		if (!site || site > cfg->site_max)
			return false;
		out->group = group;
		out->location = cfg->system_prefix | site;
		out->ran = (uint8_t)(site & NXDN_CP_RAN_MAX);
		out->rate9600 = (b[2] & 1) != 0;
		out->direct = (b[2] & 2) != 0;
		return true;
	}
	return false;
}

bool nxdn_trunk_control(uint8_t system, const nxdn_trunk_system_t *cfg, int *at, nxdn_trunk_control_t *out)
{
	codeplug_sys_entry_t e;
	uint8_t b[10];

	while (codeplug_sys_entry_next(at, system, CODEPLUG_ENTRY_CHANNEL, &e, b, sizeof b) >= 0) {
		if (e.len < sizeof b || !(e.flags & CODEPLUG_ENTRY_CONTROL) || e.group == CODEPLUG_GROUP_NONE)
			continue;
		uint32_t hz = read32(b + 2);

		if (hz && trunk_site(system, e.group, cfg, out)) {
			out->hz = hz;
			return true;
		}
	}
	return false;
}

uint32_t nxdn_trunk_downlink(uint8_t system, uint8_t group, uint16_t channel)
{
	codeplug_sys_entry_t e;
	uint8_t b[10];
	int at = -1;

	if (!channel || channel > 1023)
		return 0;
	while (codeplug_sys_entry_next(&at, system, CODEPLUG_ENTRY_CHANNEL, &e, b, sizeof b) >= 0)
		if (e.group == group && e.len >= sizeof b && read16(b) == channel)
			return read32(b + 2);
	return 0;
}

unsigned nxdn_trunk_groups(const channel_t *ch, uint16_t groups[CODEPLUG_LIST_LEN + 1])
{
	listen_list_t list;
	contact_t contact;
	unsigned n = 0;

	if (codeplug_contact(ch->contact, &contact) && contact.type == CONTACT_GROUP && contact.id && contact.id <= UINT16_MAX)
		groups[n++] = (uint16_t)contact.id;
	if (!codeplug_listen_list(ch->listen_list, &list))
		return n;
	for (unsigned i = 0; i < list.count && i < CODEPLUG_LIST_LEN; i++)
		if (codeplug_contact(list.contacts[i], &contact) && contact.type == CONTACT_GROUP &&
		    contact.id && contact.id <= UINT16_MAX)
			groups[n++] = (uint16_t)contact.id;
	return n;
}
#endif
