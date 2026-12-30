// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Bluetooth device layer (drivers/bluetooth/bt_dev.c) over a command set and a fake transport, run as the board's
// key scan runs it, with the AT+ command set: the speaker mic's hello answered in its tunnel, the host stream's chunk and
// its trailer, and the BT01 on the hand microphone's cable
#include <stdio.h>
#include <string.h>
#include "bluetooth/bt_dev.h"
#include "bluetooth/bt_spkmic.h"
#include "bluetooth/cmd_at/bt_cmd_at.h"
#include "hal_time.h"

#define NAME	"btDevTest"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static uint32_t now;
static uint8_t out[4096];
static size_t out_n;
static unsigned sends;

uint32_t hal_millis(void)
{
	return now;
}

void hal_delay_ms(uint32_t ms)
{
	now += ms;
}

static bool fake_send(const bt_part_t *parts, uint8_t count)
{
	CHECK(count >= 1u && count <= BT_PARTS_MAX);
	for (uint8_t k = 0; k < count; k++) {
		CHECK(parts[k].n != 0u);
		if (out_n + parts[k].n <= sizeof(out)) {
			memcpy(out + out_n, parts[k].p, parts[k].n);
			out_n += parts[k].n;
		}
	}
	sends++;
	return true;
}

static bool fake_supply(bool on)
{
	(void)on;
	return true;
}

// One task here: the lock between tasks counts its depth, which must be back to 0 after every call
static int task_depth;
void bt_dev_task_lock(void) { task_depth++; }
void bt_dev_task_unlock(void) { task_depth--; }

const bt_port_t bt_port = {
	.cmdset = &bt_cmdset_at,
	.send = fake_send,
	.supply = fake_supply,
};

static void feed_n(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		bt_dev_byte(p[i]);
	}
}

static void feed(const char *s)
{
	feed_n((const uint8_t *)s, strlen(s));
}

// 10 ms key scans
static void run(uint32_t ms)
{
	for (uint32_t end = now + ms; now < end; now += 10u) {
		(void)bt_dev_poll(now);
	}
}

static void clear(void)
{
	out_n = 0;
	sends = 0;
}

// Answer the request lines the radio sends (none may be out while a data send waits), until it sends no more
static void settle(void)
{
	for (unsigned i = 0; i < 20u; i++) {
		unsigned was = sends;
		run(20);
		if (sends == was) {
			return;
		}
		feed("OK\r\n");
	}
}

// Where s (n bytes) sits in what was sent, -1 nowhere
static long sent_at(const void *s, size_t n)
{
	for (size_t i = 0; n <= out_n && i + n <= out_n; i++) {
		if (memcmp(out + i, s, n) == 0) {
			return (long)i;
		}
	}
	return -1;
}

static long sent_text(const char *s)
{
	return sent_at(s, strlen(s));
}

static uint8_t hal_state(void)
{
	hal_bt_status_t st;
	bt_dev_hal.status(&st);
	return st.state;
}

static void host_link_on(void)
{
	hal_bt_config_t c;
	memset(&c, 0, sizeof(c));
	c.on = true;
	c.host_link = true;
	c.mic_gain = HAL_BT_GAIN_DEFAULT;
	c.spk_gain = HAL_BT_GAIN_DEFAULT;
	bt_dev_hal.config(&c);
}

// On: the module answered and its set-up ran out
static void at_on(void)
{
	now = 0;
	bt_dev_init();
	host_link_on();
	feed("+READY\r\n");
	for (unsigned i = 0; i < 400u && hal_state() != HAL_BT_ON; i++) {
		run(50);
		feed("OK\r\n");
	}
	CHECK(hal_state() == HAL_BT_ON);
	CHECK(bt_dev_hal.lacks() == 0u);
}

// The hello in the speaker mic's tunnel: the answer in tunnel 01, as one send
static void test_at_hello(void)
{
	at_on();
	run(1000);
	clear();
	feed("+ADATA:01,7\r\n+BT MIC");
	run(20);
	CHECK(sent_text("AT+ADATA=01,009\r\n+RADIO OK\r\n") == 0 && sends == 1);
}

// A speaker mic's answer ends in CR LF: the module passes a payload on only once that comes
static void test_at_mic_answer(void)
{
	static const uint8_t open[] = "+ADATA:00,016\r\n\x01" "ANY-UV COM MODE\r\n";
	at_on();
	feed("+CONN:3C8DB2101B00,AG\r\n");
	run(1000);
	clear();
	feed_n(open, sizeof(open) - 1u);
	run(1000);
	long at = sent_text("AT+ADATA=01,");
	CHECK(at >= 0 && out_n >= 2u && out[out_n - 2u] == '\r' && out[out_n - 1u] == '\n');
}

// The host stream: the chunk in the tunnel the last payload came in, CR LF after, the next after the module's answer
static void test_at_stream(void)
{
	at_on();
	feed("+CONN=0123456789AB,SPP\r\n");
	CHECK(bt_dev_hal.allow((const uint8_t *)"\x01\x23\x45\x67\x89\xAB", HAL_BT_USE_ALL));
	feed("+ADATA:00,2\r\nhi");
	uint8_t got[4];
	CHECK(bt_dev_hal.stream->read(got, sizeof(got)) == 2u && memcmp(got, "hi", 2) == 0);
	settle();
	clear();
	CHECK(bt_dev_hal.stream->write((const uint8_t *)"abc", 3) == 3u);
	run(20);
	CHECK(sent_text("AT+ADATA=00,003\r\nabc\r\n") == 0 && sends == 1);
	feed("OK\r\n");	// the module's answer frees the chunk (a writer waits for that: one thread here)
	settle();
	clear();
	CHECK(bt_dev_hal.stream->write((const uint8_t *)"d", 1) == 1u);
	run(20);
	CHECK(sent_text("AT+ADATA=00,001\r\nd\r\n") == 0 && sends == 1);
	// ERR to a send: the rest of the write is dropped, counted refused
	feed("ERR\r\n");
	run(10);
	bt_diag_t d;
	bt_dev_diag(&d);
	CHECK(d.chunks == 2u && d.refused == 1u);
	// The SPP link stays the host's through the refusal, until BT_DATA_GONE_MS without a payload
	CHECK(bt_dev_hal.stream->connected());
	settle();
	run(11000);
	CHECK(!bt_dev_hal.stream->connected());
	feed("+ADATA:00,1\r\nz");
	run(10);
	CHECK(bt_dev_hal.stream->connected());
}

// A request line and a data send are never out together: the module's OK or ERR carries no tag, and an ERR meant for
// the request line must not end the data link
static void test_at_request_then_data(void)
{
	at_on();
	feed("+CONN=0123456789AB,SPP\r\n");
	CHECK(bt_dev_hal.allow((const uint8_t *)"\x01\x23\x45\x67\x89\xAB", HAL_BT_USE_ALL));
	feed("+ADATA:00,2\r\nhi");
	settle();
	clear();
	CHECK(bt_dev_hal.set_name("Radio"));
	run(10);
	CHECK(sent_text("AT+") == 0 && sends == 1);	// the request line, no answer yet
	CHECK(bt_dev_hal.stream->write((const uint8_t *)"abc", 3) == 3u);
	run(20);
	CHECK(sends == 1);				// the chunk waits for the request's answer
	feed("ERR\r\n");				// the module refuses the request line
	for (unsigned i = 0; i < 20u && sent_text("AT+ADATA=") < 0; i++) {
		run(20);
		if (sent_text("AT+ADATA=") < 0) {
			feed("OK\r\n");		// the request lines queued behind it
		}
	}
	CHECK(sent_text("AT+ADATA=00,003\r\nabc\r\n") > 0);
	feed("OK\r\n");
	run(10);
	bt_diag_t d;
	bt_dev_diag(&d);
	CHECK(d.refused == 0u);
}

// A data send whose answer is lost holds the request lines back BT_SEND_WAIT_MS at most
static void test_at_lost_answer(void)
{
	at_on();
	feed("+CONN=0123456789AB,SPP\r\n");
	CHECK(bt_dev_hal.allow((const uint8_t *)"\x01\x23\x45\x67\x89\xAB", HAL_BT_USE_ALL));
	feed("+ADATA:00,2\r\nhi");
	settle();
	clear();
	CHECK(bt_dev_hal.stream->write((const uint8_t *)"x", 1) == 1u);
	run(20);
	CHECK(sent_text("AT+ADATA=00,001\r\nx\r\n") == 0);
	CHECK(bt_dev_hal.set_name("Radio"));
	run(500);
	CHECK(sent_text("AT+LENAME=") > 0);
}

// The debug link's AT line goes through the same gate: the chunk waits for its answer
static void test_at_raw_then_data(void)
{
	at_on();
	feed("+CONN=0123456789AB,SPP\r\n");
	CHECK(bt_dev_hal.allow((const uint8_t *)"\x01\x23\x45\x67\x89\xAB", HAL_BT_USE_ALL));
	feed("+ADATA:00,2\r\nhi");
	settle();
	clear();
	CHECK(bt_dev_hal.at("AT+VER"));
	run(10);
	CHECK(sent_text("AT+VER") == 0 && sends == 1);
	CHECK(bt_dev_hal.stream->write((const uint8_t *)"abc", 3) == 3u);
	run(20);
	CHECK(sends == 1);
	feed("ERR\r\n");
	for (unsigned i = 0; i < 20u && sent_text("AT+ADATA=") < 0; i++) {
		run(20);
		if (sent_text("AT+ADATA=") < 0) {
			feed("OK\r\n");
		}
	}
	CHECK(sent_text("AT+ADATA=00,003\r\nabc\r\n") > 0);
	feed("OK\r\n");
	run(10);
	bt_diag_t d;
	bt_dev_diag(&d);
	CHECK(d.refused == 0u);
}

// --- The BT01 on the hand microphone's cable (bt_dev_cable_payload, bt_dev_cable_poll) ---

#define MIC_ADDR	((const uint8_t *)"\x01\x23\x45\x67\x89\xAB")
static const uint8_t mic_open[16] = "\x01" "ANY-UV COM MOD";
static const uint8_t mic_alive[1] = { 0x61 };
static uint8_t cab_out[BT_SPKMIC_OUT];

static void cable_in(const uint8_t *p, uint16_t n)
{
	bt_dev_cable_payload(p, n < 24u ? n : 24u, n, now);
}

static void mic_keys(uint8_t v[23], bool ptt, uint8_t key)
{
	memset(v, 0, 23);
	v[0] = 0x56;
	v[1] = ptt;
	v[2] = key;
	v[3] = key != 0u;
}

// One key scan with the cable quiet or not: the payload for the cable's length, and what the scan reads
static uint16_t cable_scan(bool *ptt, bool *on, uint8_t *keys)
{
	uint8_t k = bt_dev_poll(now);
	uint16_t n = bt_dev_cable_poll(now, false, cab_out, ptt, on);
	if (keys != NULL) {
		*keys = k;
	}
	now += 10u;
	return n;
}

// Scans until an answer to id goes out on the cable
static bool cable_answers(uint8_t id)
{
	bool ptt, on;
	for (unsigned i = 0; i < 100u; i++) {
		uint16_t n = cable_scan(&ptt, &on, NULL);
		if (n >= 4u && cab_out[0] == 0x03 && cab_out[1] == id) {
			return true;
		}
	}
	return false;
}

// Nothing paired and nothing linked: the cable alone links, keys and types, and none of it goes to the module
static void test_cable_alone(void)
{
	bool ptt, on;
	uint8_t v[23];
	at_on();
	settle();
	clear();
	(void)cable_scan(&ptt, &on, NULL);
	CHECK(!on && !ptt);
	cable_in(mic_open, sizeof(mic_open));
	CHECK(cable_answers(0x01));
	mic_keys(v, true, 5);
	cable_in(v, sizeof(v));
	(void)cable_scan(&ptt, &on, NULL);
	CHECK(on && ptt && bt_dev_mic_key() == 5u);
	mic_keys(v, false, 0);
	cable_in(v, sizeof(v));
	(void)cable_scan(&ptt, &on, NULL);
	CHECK(on && !ptt && bt_dev_mic_key() == 0u);
	CHECK(sent_text("AT+ADATA=") < 0);
}

// Pulled out with PTT down: the transmitter is let go, and the cable's session ends
static void test_cable_unplugged(void)
{
	bool ptt = true, on = true;
	uint8_t v[23];
	at_on();
	cable_in(mic_open, sizeof(mic_open));
	mic_keys(v, true, 0);
	cable_in(v, sizeof(v));
	uint32_t t0 = now;
	while (on && now - t0 < 10000u) {
		(void)cable_scan(&ptt, &on, NULL);
	}
	CHECK(!on && !ptt && now - t0 <= BT_CABLE_GONE_MS + 100u);
	cable_in(mic_alive, sizeof(mic_alive));		// plugged in again
	CHECK(cable_answers(0x61));
}

static void bt_payload(const uint8_t *p, unsigned n)
{
	char head[24];
	snprintf(head, sizeof(head), "+ADATA:00,%03u\r\n", n);
	feed(head);
	feed_n(p, n);
	feed("\r\n");
}

// Linked over Bluetooth, then plugged in: the cable takes the session with nothing held over, the data link neither
// keys nor gets the microphone's payloads, and unplugged the microphone's opening gives it back
static void test_cable_and_bluetooth(void)
{
	bool ptt, on;
	uint8_t v[23], keys;
	at_on();
	feed("+CONN=0123456789AB,SPP\r\n");
	CHECK(bt_dev_hal.allow(MIC_ADDR, HAL_BT_USE_PTT));
	bt_payload(mic_open, sizeof(mic_open));
	settle();
	mic_keys(v, true, 0);
	bt_payload(v, sizeof(v));
	(void)cable_scan(&ptt, &on, &keys);
	CHECK(!on && !ptt && (keys & BT_KEY_PTT) != 0u);

	cable_in(mic_alive, sizeof(mic_alive));		// no opening, which would let PTT go by itself
	(void)cable_scan(&ptt, &on, &keys);
	CHECK(on && !ptt && (keys & BT_KEY_PTT) == 0u);
	cable_in(mic_open, sizeof(mic_open));
	settle();
	clear();
	bt_payload(v, sizeof(v));			// its Bluetooth side, late
	bt_payload(mic_open, sizeof(mic_open));		// and an opening while the cable talks
	(void)cable_scan(&ptt, &on, &keys);
	CHECK(on && !ptt && (keys & BT_KEY_PTT) == 0u);
	run(500);
	CHECK(sent_text("AT+ADATA=") < 0);

	now += BT_CABLE_QUIET_MS;
	bt_payload(mic_open, sizeof(mic_open));
	(void)cable_scan(&ptt, &on, &keys);
	CHECK(!on);
	run(500);
	CHECK(sent_text("AT+ADATA=01,") >= 0);
	bt_payload(v, sizeof(v));
	(void)cable_scan(&ptt, &on, &keys);
	CHECK(!on && (keys & BT_KEY_PTT) != 0u);
}

// The microphone's speaker (5B) follows the radio's reception while the cable has it
static void test_cable_speaker(void)
{
	bool ptt, on, spk_on = false, spk_off = false;
	at_on();
	cable_in(mic_open, sizeof(mic_open));
	CHECK(cable_answers(0x01));
	for (unsigned i = 0; i < 200u; i++) {
		if (i % 50u == 0u) {
			cable_in(mic_alive, sizeof(mic_alive));
		}
		uint16_t n = bt_dev_cable_poll(now, i < 100u, cab_out, &ptt, &on);
		if (n >= 2u && cab_out[0] == 0x5B) {
			spk_on = spk_on || (i < 100u && cab_out[1] == 1u);
			spk_off = spk_off || (i >= 100u && cab_out[1] == 0u);
		}
		now += 10u;
	}
	CHECK(spk_on && spk_off);
}

int main(void)
{
	test_cable_alone();
	test_cable_unplugged();
	test_cable_and_bluetooth();
	test_cable_speaker();
	test_at_hello();
	test_at_mic_answer();
	test_at_stream();
	test_at_request_then_data();
	test_at_lost_answer();
	test_at_raw_then_data();
	CHECK(task_depth == 0);
	if (failures != 0) {
		printf("# " NAME " FAILED: %d\n", failures);
		return 1;
	}
	printf("# " NAME " PASSED\n");
	return 0;
}
