// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The nxdn section: NXDN conventional on the channel (docs/spec/nxdn.md 6, core/radio/radio_nxdn.h): the call heard,
// the settings, what the board's provider gives the rate, the engine's counters. The voice path's are the DMR side's
// (dmr_stats, ambe.*). "nxdn.built=0" without CONFIG_NXDN
#include "config.h"
#include "debuglink/debuglink.h"
#if CONFIG_NXDN
#include "radio/radio_nxdn.h"
#endif

void debuglink_view_nxdn(const radio_view_t *v, dl_text_t *t)
{
#if CONFIG_NXDN
	const radio_nxdn_view_t *n = &v->nxdn;
	radio_nxdn_settings_t s;
	radio_nxdn_stats_t c;

	// The call heard now, or the last one (on=0: the engine is not running on this channel)
	dl_text(t, "nxdn.built=1\nnxdn.on=%u\nnxdn.rx=%u\nnxdn.played=%u\nnxdn.enc=%u\nnxdn.unit=%u\nnxdn.late=%u\n",
		(n->flags & RADIO_NXDN_ON) != 0, (n->flags & RADIO_NXDN_RX) != 0, (n->flags & RADIO_NXDN_PLAYED) != 0,
		(n->flags & RADIO_NXDN_ENC) != 0, (n->flags & RADIO_NXDN_UNIT) != 0, (n->flags & RADIO_NXDN_LATE) != 0);
	dl_text(t, "nxdn.ran=%u\nnxdn.src=%u\nnxdn.dst=%u\nnxdn.emergency=%u\nnxdn.tx=%u\nnxdn.deny=%u\n", n->ran, n->src,
		n->dst, n->emergency, n->tx, v->tx_deny);
	// What the board's provider gives the rate in force (AIR_FIT_*: 1 receive, 2 transmit, 4 soft values, 32 rate
	// doubled, 32768 untested), each rate's too
	dl_text(t, "nxdn.fit=%u\nnxdn.fit4800=%u\nnxdn.fit9600=%u\n", n->fit, (unsigned)radio_nxdn_fit(false),
		(unsigned)radio_nxdn_fit(true));
	radio_nxdn_settings(&s);
	dl_text(t, "nxdn.rate=%u\nnxdn.rx_ran=%u\nnxdn.tx_ran=%u\nnxdn.rx_gid=%u\nnxdn.unit_id=%u\n",
		s.rate9600 ? 9600u : 4800u, s.rx_ran, s.tx_ran, s.rx_gid, s.unit_id);
	dl_text(t, "nxdn.unit_call=%u\nnxdn.tx_dst=%u\nnxdn.tx_emergency=%u\n", s.unit_call, s.tx_dst, s.emergency);
	if (radio_nxdn_in_force(&s)) {
		// What the engine runs on: a stored NXDN channel's own, else the settings above
		dl_text(t, "nxdn.run.rate=%u\nnxdn.run.rx_ran=%u\nnxdn.run.tx_ran=%u\nnxdn.run.rx_gid=%u\n",
			s.rate9600 ? 9600u : 4800u, s.rx_ran, s.tx_ran, s.rx_gid);
		dl_text(t, "nxdn.run.unit_id=%u\nnxdn.run.unit_call=%u\nnxdn.run.tx_dst=%u\n", s.unit_id, s.unit_call,
			s.tx_dst);
	}
	radio_nxdn_stats(&c);
	dl_text(t, "nxdn.begins=%u\nnxdn.begin_fails=%u\nnxdn.rx_calls=%u\nnxdn.tx_calls=%u\nnxdn.tx_filler=%u\n",
		(unsigned)c.begins, (unsigned)c.begin_fails, (unsigned)c.rx_calls, (unsigned)c.tx_calls,
		(unsigned)c.tx_filler);
	dl_text(t, "nxdn.frames=%u\nnxdn.lich_fail=%u\nnxdn.sacch_fail=%u\nnxdn.facch_fail=%u\nnxdn.voice=%u\n",
		(unsigned)c.frames, (unsigned)c.lich_fail, (unsigned)c.sacch_fail, (unsigned)c.facch_fail,
		(unsigned)c.voice);
	dl_text(t, "nxdn.voice_held=%u\nnxdn.fec_bits=%u\nnxdn.ran_rejects=%u\nnxdn.rx_chunks=%u\n",
		(unsigned)c.voice_held, (unsigned)c.fec_bits, (unsigned)c.ran_rejects, (unsigned)c.rx_chunks);
	dl_text(t, "nxdn.tx_underruns=%u\nnxdn.tx_syms=%u\nnxdn.tx_failed=%u\n", (unsigned)c.tx_underruns,
		(unsigned)c.tx_syms, (unsigned)c.tx_failed);
	// A radio whose modem plays the voice (dmr.modem_voice=1): its frames bypass the voice path's voice.rx_* counters
	dl_text(t, "nxdn.modem_frames=%u\nnxdn.modem_refused=%u\nnxdn.modem_tx_frames=%u\n", (unsigned)c.modem_frames,
		(unsigned)c.modem_refused, (unsigned)c.modem_tx_frames);
#else
	(void)v;
	dl_text(t, "nxdn.built=0\n");
#endif
}

// The nxdntc section: the NXDN Type-C (NEXEDGE) trunk follower -- RCCH lock, site identity, grant log and call follow.
// Split from the nxdn section (view version 8) so this trunk data always fits one reply: the nxdn section already
// fills one, and its tail (nxdn.follow.*, the grant log) was being truncated away.
void debuglink_view_nxdn_tc(const radio_view_t *v, dl_text_t *t)
{
#if CONFIG_NXDN && CONFIG_NXDN_TRUNK_C
	const radio_nxdn_view_t *n = &v->nxdn;
	const nxdn_rcch_view_t *rcch = &n->rcch;

	dl_text(t, "nxdntc.built=1\n");
	dl_text(t, "nxdn.rcch=%u\nnxdn.rcch.frames=%u\nnxdn.rcch.crc_fail=%u\nnxdn.rcch.sites=%u\n",
		(unsigned)(n->follow_control_hz != 0 && (n->flags & RADIO_NXDN_ON) != 0),
		(unsigned)rcch->frames, (unsigned)rcch->crc_fail, (unsigned)rcch->sites);
	dl_text(t, "nxdn.rcch.location=%06x\nnxdn.rcch.ran=%u\nnxdn.rcch.control=%u\nnxdn.rcch.alternate=%u\n",
		(unsigned)rcch->location, rcch->ran, rcch->control, rcch->alternate);
	dl_text(t, "nxdn.rcch.grants=%u\n", (unsigned)rcch->grants);
	dl_text(t, "nxdn.follow.location=%06x\nnxdn.follow.hz=%u\nnxdn.follow.channel=%u\nnxdn.follow.group=%u\n",
		(unsigned)n->follow_location, (unsigned)n->follow_hz, n->follow_channel, n->follow_group);
	dl_text(t, "nxdn.follow.control_hz=%u\n", (unsigned)n->follow_control_hz);
	dl_text(t, "nxdn.follow.calls=%u\nnxdn.follow.returns=%u\n", (unsigned)n->follows, (unsigned)n->returns);
	for (unsigned i = 0; i < NXDN_RCCH_GRANT_LOG && i < rcch->grants; i++) {
		unsigned seq = (unsigned)rcch->grants - i;
		const nxdn_rcch_grant_t *grant = &rcch->grant[(seq - 1) % NXDN_RCCH_GRANT_LOG];

		dl_text(t, "nxdn.rcch.grant.%u=%u,%u,%u,%u,%u\n", seq, grant->type, grant->call_type,
			grant->src, grant->dst, grant->channel);
	}
#else
	(void)v;
	dl_text(t, "nxdntc.built=0\n");
#endif
}

void debuglink_nxdn_reset(void)
{
#if CONFIG_NXDN
	radio_nxdn_reset_stats();
#endif
}
