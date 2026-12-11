// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// DL_CMD_DMR_DATA's IP operations (core/debuglink/debuglink_dmr_data.c, docs/spec/debuglink.md 3.12): IP_SETTINGS with
// and without the appended gateway ID, and IP_SEND's parsing with and without an IPv4 destination. The data service
// and the IP gateway are faked; dmrData.c gives the CAI addresses
#include <stdio.h>
#include <string.h>
#include "debuglink/debuglink.h"
#include "debuglink/debuglink_proto.h"
#include "debuglink/dl_frame.h"
#include "dmr/dmr_data_api.h"
#include "dmr/dmrData.h"
#include "dmr/ipGateway.h"
#include "codeplug/codeplug_kv.h"

static int failures, checks;

#define CHECK(cond)                                                                                                \
	do {                                                                                                       \
		checks++;                                                                                          \
		if (!(cond)) {                                                                                     \
			failures++;                                                                                \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                     \
		}                                                                                                  \
	} while (0)

// --- fakes ---

static dmrDataSettings_t settings;
static struct {
	int calls;
	bool group;
	uint32_t dst, src_ip, dst_ip;
	uint8_t ttl, protocol;
	uint8_t l4[8 + DL_REQ_MAX];
	int length;
} air;

#if CONFIG_OTAR
#include "otar/otar_api.h"
void otar_get_stats(otar_svc_stats_t *out) { memset(out, 0, sizeof *out); }	// the view's otar.* lines
#include "hostlink/hostlink_view.h"
radio_view_t hostlink_view;	// ... and the keysets they show: the host link task's copy of the radio view (hostlink_view.c)
#if CONFIG_OTAR_EXPIRY
#include "otar/otar_net.h"
#include "settings/settings.h"
// Key expiry's otar.xp_* lines: this radio's roster entry (its limit) and the settings they read
static otar_member_t xp_own;
static settings_t xp_set;
bool otar_roster_find(uint32_t id, otar_member_t *m)
{
	if (id == 0 || id != xp_own.id) {
		return false;
	}
	*m = xp_own;
	return true;
}
// The net policy's otar.pol_* lines (otar.md 58): a net control holding a PIN, one wrong try
bool otar_policy_get(otar_policy_t *p)
{
	memset(p, 0, sizeof(*p));
	p->flags = OTAR_POL_NO_LOCATE;
	p->co = OTAR_POL_CO_1H;
	p->pin_set = true;
	p->wrong = 1;
	return true;
}
const settings_t *settings_peek(void) { return &xp_set; }
void settings_peek_end(void) {}
#endif
#endif

void dmr_data_get_settings(dmrDataSettings_t *out) { *out = settings; }
void dmr_data_set_settings(const dmrDataSettings_t *in) { settings = *in; }
uint32_t dmr_data_serial(void) { return 0; }
dmrDataEvent_t dmr_data_last_event(void) { dmrDataEvent_t e; memset(&e, 0, sizeof e); return e; }
dmrArsState_t dmr_data_ars_state(void) { return DMR_ARS_STATE_OFF; }
bool dmr_signal_call_alert(uint32_t dst) { (void)dst; return false; }
bool dmr_signal_radio_check(uint32_t dst) { (void)dst; return false; }
dmr_req_state_t dmr_signal_state(uint8_t *kind, uint32_t *dst) { *kind = 0; *dst = 0; return DMR_REQ_IDLE; }
int sms_inbox_count(void) { return 0; }
int sms_inbox_unread(void) { return 0; }
static int inboxFormat = -1;		// the one inbox message's format, -1 none
bool sms_inbox_get(int i, dmrDataMessage_t *out)
{
	if ((i != 0) || (inboxFormat < 0)) {
		return false;
	}
	memset(out, 0, sizeof *out);
	out->src = 1234;
	out->dst = 5678;
	out->unread = true;
	out->format = (uint8_t)inboxFormat;
	strcpy(out->text, "hi");
	return true;
}
void sms_inbox_mark_read(int i) { (void)i; }
bool sms_send(uint32_t dst, bool group, const char *text, bool ack, dmr_sms_format_t f)
{
	(void)dst; (void)group; (void)text; (void)ack; (void)f;
	return false;
}
dmr_req_state_t sms_send_state(void) { return DMR_REQ_IDLE; }
void dmrDataServiceGetStats(dmrDataStats_t *s) { memset(s, 0, sizeof *s); }
void dmrDataServiceResetStats(void) { }
bool dmrDataServiceIsBusy(void) { return false; }
bool dmrDataServiceIpBusy(void) { return false; }
uint8_t dmrDataServiceIpResult(void) { return DMR_REQ_OK; }
int dmrDataServiceLrrpTriggerCount(void) { return 0; }
const char *dmrDataServiceTxKindName(uint8_t kind) { (void)kind; return "other"; }
void dmrDataServiceSetTxSpacing(uint16_t guardMs, bool chain) { (void)guardMs; (void)chain; }
static uint8_t cnfRate = DMR_TYPE_RATE_3_4;
void dmrDataServiceSetIpConfirmedRate(uint8_t dataType) { cnfRate = dataType; }
uint8_t dmrDataServiceIpConfirmedRate(void) { return cnfRate; }

// The codeplug's settings area: the gateway key, a write that can fail (a CPS session holds the flash)
static struct {
	bool present, fail;
	uint32_t id;
	int writes;
} kv;
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max)
{
	if (key != CODEPLUG_KEY_IP_GATEWAY || !kv.present) {
		return -1;
	}
	memcpy(buf, &kv.id, max < 4 ? max : 4);
	return 4;
}
static bool kv_set_u32(uint16_t key, uint32_t value)
{
	if (key != CODEPLUG_KEY_IP_GATEWAY || kv.fail) {
		return false;
	}
	kv.present = true;
	kv.id = value;
	kv.writes++;
	return true;
}
bool codeplug_kv_write(const codeplug_kv_op_t *ops, uint8_t n)
{
	// each op a u32 set, through the one-key fake
	for (uint8_t i = 0; i < n; i++) {
		const uint8_t *v = ops[i].value;
		if (ops[i].len != 4 ||
		    !kv_set_u32(ops[i].key, v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16 | (uint32_t)v[3] << 24)) {
			return false;
		}
	}
	return true;
}
void codeplug_kv_begin(codeplug_kv_cursor_t *c, uint16_t lo, uint16_t hi) { (void)c; (void)lo; (void)hi; }	// no walk here
int codeplug_kv_next(codeplug_kv_cursor_t *c, uint16_t *key, void *buf, uint16_t max)
{
	(void)c; (void)key; (void)buf; (void)max;
	return -1;
}
codeplug_kv_state_t codeplug_kv_info(uint16_t *length, uint16_t *entries)
{
	*length = kv.present ? 8 : 0;
	*entries = kv.present;
	return kv.present ? CODEPLUG_KV_VALID : CODEPLUG_KV_EMPTY;
}

bool ipGatewayIPToAir(bool group, uint32_t dst, uint32_t srcIp, uint32_t dstIp, uint8_t ttl, uint8_t protocol,
		      const uint8_t *l4, int length)
{
	air.calls++;
	air.group = group;
	air.dst = dst;
	air.src_ip = srcIp;
	air.dst_ip = dstIp;
	air.ttl = ttl;
	air.protocol = protocol;
	air.length = length;
	memcpy(air.l4, l4, (size_t)length);
	return true;
}

// --- helpers ---

static uint8_t out[256];

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static size_t cmd(const uint8_t *req, uint16_t len)
{
	memset(out, 0xEE, sizeof out);
	return debuglink_cmd_dmr_data(req, len, out, sizeof out);
}

// IP_SETTINGS: an older request (11 bytes) leaves the gateway ID, the longer one sets its 24 bits
static void test_ip_settings(void)
{
	uint8_t r[1 + 15];

	memset(&settings, 0, sizeof settings);
	settings.ipGatewayId = 9990500;
	r[0] = DL_DATA_OP_IP_SETTINGS;
	r[1] = DMR_UDPC_AUTO;
	r[2] = DMR_IPC_RULES;
	r[3] = 0;
	put32(r + 4, 1234);
	put32(r + 8, 0);
	CHECK(cmd(r, 1 + 11) == 1 && out[0] == DL_ST_OK);
	CHECK(settings.ipGatewayId == 9990500 && settings.ipConfirmedRule[0] == 1234 &&
	      settings.ipConfirmedTries == DMR_IPC_TRIES_DEFAULT);
	put32(r + 12, 0xFF000000u | 9996543u);
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_OK && settings.ipGatewayId == 9996543u);
	put32(r + 12, 0);
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_OK && settings.ipGatewayId == 0);
	// Between the two lengths: the old request, the gateway ID left alone
	settings.ipGatewayId = 77;
	CHECK(cmd(r, 1 + 13) == 1 && out[0] == DL_ST_OK && settings.ipGatewayId == 77);
	CHECK(cmd(r, 1 + 10) == 1 && out[0] == DL_ST_BAD_ARG);
	// A new gateway ID goes to the codeplug's key too (docs/spec/codeplug-settings.md 5); the same one writes nothing
	CHECK(kv.present && kv.id == 0 && kv.writes == 2);
	put32(r + 12, 3100600);
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_OK && kv.id == 3100600 && kv.writes == 3);
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_OK && kv.writes == 3);
	// The key can't be written: busy and nothing changed, as the radio core would put the key's value back
	kv.fail = true;
	put32(r + 12, 3100700);
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_BUSY && settings.ipGatewayId == 3100600);
	// ... unless the codeplug has no key: the radio's own setting, as before
	kv.present = false;
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_OK && settings.ipGatewayId == 3100700);
	kv.fail = false;
	// An ID above a radio's own range would read back from the key as absent: refused, nothing written
	put32(r + 12, CODEPLUG_DMR_ID_MAX + 1);
	CHECK(cmd(r, 1 + 15) == 1 && out[0] == DL_ST_BAD_ARG && settings.ipGatewayId == 3100700 && kv.writes == 3);
}

// IP_SEND: the ports little endian in, big endian in the UDP header; flags bit 1 takes a u32 IPv4 destination after
// the ports, else the destination ID's CAI address
static void test_ip_send(void)
{
	uint8_t r[1 + DL_REQ_MAX];
	const uint8_t text[] = { 'h', 'e', 'l', 'l', 'o' };

	memset(&air, 0, sizeof air);
	r[0] = DL_DATA_OP_IP_SEND;
	put32(r + 1, 0xAB000000u | 235u);
	r[5] = 0;
	r[6] = 5016 & 0xFF;
	r[7] = 5016 >> 8;
	r[8] = 161;
	r[9] = 0;
	memcpy(r + 10, text, sizeof text);
	CHECK(cmd(r, 10 + sizeof text) == 1 && out[0] == DL_ST_OK);
	CHECK(air.calls == 1 && !air.group && air.dst == 235 && air.dst_ip == dmrDataIdAddress(false, 235) &&
	      air.src_ip == IPGW_AIR_SRC_OURS && air.ttl == DMR_IP_TTL_DEFAULT && air.protocol == DMR_IP_PROTO_UDP);
	CHECK(air.length == 8 + (int)sizeof text && air.l4[0] == (5016 >> 8) && air.l4[1] == (5016 & 0xFF) &&
	      air.l4[2] == 0 && air.l4[3] == 161 && air.l4[4] == 0 && air.l4[5] == 8 + sizeof text &&
	      memcmp(air.l4 + 8, text, sizeof text) == 0);
	// A talkgroup: its 225.x.y.z
	r[5] = 1;
	put32(r + 1, 9);
	CHECK(cmd(r, 10 + sizeof text) == 1 && out[0] == DL_ST_OK);
	CHECK(air.calls == 2 && air.group && air.dst == 9 && air.dst_ip == dmrDataIdAddress(true, 9));
	// With an IPv4 destination (192.168.10.5, little endian like every u32 here): the payload after it
	put32(r + 1, 9990500);
	r[5] = 2;
	put32(r + 10, 0xC0A80A05u);
	memcpy(r + 14, text, sizeof text);
	CHECK(cmd(r, 14 + sizeof text) == 1 && out[0] == DL_ST_OK);
	CHECK(air.calls == 3 && !air.group && air.dst == 9990500 && air.dst_ip == 0xC0A80A05u &&
	      air.length == 8 + (int)sizeof text && air.l4[5] == 8 + sizeof text &&
	      memcmp(air.l4 + 8, text, sizeof text) == 0);
	// An empty payload is a datagram of 8; flag bit 1 without the address is malformed, as is a short header
	CHECK(cmd(r, 14) == 1 && out[0] == DL_ST_OK && air.calls == 4 && air.length == 8 && air.l4[5] == 8);
	CHECK(cmd(r, 13) == 1 && out[0] == DL_ST_BAD_ARG && air.calls == 4);
	CHECK(cmd(r, 10) == 1 && out[0] == DL_ST_BAD_ARG && air.calls == 4);
	r[5] = 0;
	CHECK(cmd(r, 9) == 1 && out[0] == DL_ST_BAD_ARG && air.calls == 4);
	CHECK(cmd(r, 10) == 1 && out[0] == DL_ST_OK && air.calls == 5 && air.length == 8);
	// The longest payload fits
	memset(r + 14, 'x', DL_REQ_MAX - 14);
	r[5] = 2;
	CHECK(cmd(r, DL_REQ_MAX) == 1 && out[0] == DL_ST_OK && air.calls == 6 && air.length == 8 + DL_REQ_MAX - 14);
}

// IP_CONFIRMED_RATE: 0 rate 3/4, 1 rate 1/2, 2 rate 1; anything else or nothing refused, the rate left
static void test_ip_confirmed_rate(void)
{
	uint8_t r[2] = { DL_DATA_OP_IP_CONFIRMED_RATE, 1 };

	CHECK(cmd(r, 2) == 1 && out[0] == DL_ST_OK && cnfRate == DMR_TYPE_RATE_1_2);
	r[1] = 2;
	CHECK(cmd(r, 2) == 1 && out[0] == DL_ST_OK && cnfRate == DMR_TYPE_RATE_1);
	r[1] = 3;
	CHECK(cmd(r, 2) == 1 && out[0] == DL_ST_BAD_ARG && cnfRate == DMR_TYPE_RATE_1);
	CHECK(cmd(r, 1) == 1 && out[0] == DL_ST_BAD_ARG && cnfRate == DMR_TYPE_RATE_1);
	r[1] = 0;
	CHECK(cmd(r, 2) == 1 && out[0] == DL_ST_OK && cnfRate == DMR_TYPE_RATE_3_4);
}

// INBOX: the flags byte says which format the message came in, one bit each but TMS (none)
static void test_inbox_format(void)
{
	static const struct { int format; uint8_t flags; } cases[] = {
		{ DMR_SMS_FORMAT_TMS, 1 }, { DMR_SMS_FORMAT_ETSI, 3 }, { DMR_SMS_FORMAT_ETSI_IP, 5 }, { DMR_SMS_FORMAT_T3_UDT, 9 },
	};
	uint8_t r[2] = { DL_DATA_OP_INBOX, 0 };

	inboxFormat = -1;
	CHECK(cmd(r, 2) == 1 && out[0] == DL_ST_UNAVAILABLE);
	for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		inboxFormat = cases[i].format;
		CHECK(cmd(r, 2) == 13 && out[0] == DL_ST_OK && out[10] == cases[i].flags && memcmp(out + 11, "hi", 2) == 0);
	}
	inboxFormat = -1;
}

#if CONFIG_OTAR && CONFIG_OTAR_EXPIRY
static bool has_line(const char *text, const char *line)
{
	size_t n = strlen(line);
	for (const char *p = strstr(text, line); p != NULL; p = strstr(p + 1, line)) {
		if ((p == text || p[-1] == '\n') && p[n] == '\n') {
			return true;
		}
	}
	return false;
}

// otar.xp_*: the own limit from the roster entry (none for a revoked or net control entry), the member's contact and
// erase from the settings, the net control's tracked and held members
static void test_xp_keys(void)
{
	static char buf[8192];
	dl_text_t t;

	memset(&xp_own, 0, sizeof xp_own);
	memset(&xp_set, 0, sizeof xp_set);
	hostlink_view.dmr.own_id = 4675810;
	dl_text_init(&t, buf, sizeof buf);
	debuglink_view_dmr_data(1, &t);
	CHECK(has_line(buf, "otar.xp_code=0") && has_line(buf, "otar.xp_expired=0") && has_line(buf, "otar.xp_held=0"));
	// The net policy (otar.md 58): its rules, the changeover, a PIN held and its wrong tries, never the PIN
	CHECK(has_line(buf, "otar.pol_rec=1") && has_line(buf, "otar.pol_flags=4") && has_line(buf, "otar.pol_co=1") &&
	      has_line(buf, "otar.pin_set=1") && has_line(buf, "otar.pin_wrong=1"));

	xp_own.id = 4675810;
	xp_own.flags = (uint8_t)(1u << OTAR_M_XP_SHIFT);
	xp_set.otar_xp_touch[0] = 0x07;
	xp_set.otar_xp_touch[1] = 0x68;
	xp_set.otar_xp_touch[2] = 0x7A;
	xp_set.otar_xp_bits[0] = 0x80 | 0x28;	// erased; a check
	xp_set.otar_xp_bits[1] = 0x55;		// quarters
	xp_set.otar_xp_bits[2] = 0x01;		// slot 8 held ...
	xp_set.otar_xp_bits[3] = 0x05;		// ... and slots 0 and 2
	dl_text_init(&t, buf, sizeof buf);
	debuglink_view_dmr_data(1, &t);
	CHECK(has_line(buf, "otar.xp_code=1") && has_line(buf, "otar.xp_touch=485498") && has_line(buf, "otar.xp_expired=1"));
	CHECK(has_line(buf, "otar.xp_held=3") && has_line(buf, "otar.xp_held_mask=261"));

	xp_own.flags |= OTAR_M_REVOKED;
	dl_text_init(&t, buf, sizeof buf);
	debuglink_view_dmr_data(1, &t);
	CHECK(has_line(buf, "otar.xp_code=0"));
	xp_own.flags &= (uint8_t)~OTAR_M_REVOKED;
	xp_own.rank = 1;
	dl_text_init(&t, buf, sizeof buf);
	debuglink_view_dmr_data(1, &t);
	CHECK(has_line(buf, "otar.xp_code=0"));
}
#endif

int main(void)
{
#if CONFIG_OTAR && CONFIG_OTAR_EXPIRY
	test_xp_keys();
#endif
	test_inbox_format();
	test_ip_confirmed_rate();
	test_ip_settings();
	test_ip_send();
	printf("# debuglinkDmrDataTest: %d checks, %s\n", checks, failures ? "FAILED" : "PASSED");
	return failures != 0;
}
