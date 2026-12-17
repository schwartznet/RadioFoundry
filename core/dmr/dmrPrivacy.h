// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
/*
 * DMR privacy schemes (static keystream "basic privacy"): voice, and packet data where the scheme defines it
 *
 * Each scheme is one entry of a table in dmrPrivacy.c: its name, key range, voice keystream and what it does with
 * packet data (dmrPrivacyDataMode_t). A new scheme is a new dmrPrivacyType_t and a table entry; the call stack and the
 * data layers (core/dmr/dmrData.c, dmrDataService.c) ask the table and never test a scheme.
 */

#ifndef RFOUNDRY_DMRPRIVACY_H
#define RFOUNDRY_DMRPRIVACY_H

#include <stdbool.h>
#include <stdint.h>

/*
 * The keystream is XORed onto the 49 AMBE+2 parameter bits of each vocoder frame (ambe_d[] order, as in mbelib and
 * DSD-FME), between the FEC decode and the vocoder. A voice burst holds 3 frames, a superframe (bursts A-F) 18, and the
 * keystream position restarts at each burst A. The burst is handled in its on-air form (27 bytes, 3 x 72 FEC coded bits),
 * so it is applied where the burst sequence is known: when the burst is handed to the HR-C6000 for TX, and before the
 * vocoder on RX.
 */

typedef enum
{
	DMR_PRIVACY_OFF = 0,
	DMR_PRIVACY_MOTOROLA_BP,  // Motorola Basic Privacy, key 1-255
	DMR_PRIVACY_ANYTONE_BP,   // Anytone 16-bit Basic Privacy, key 0x0000-0xFFFF
	DMR_PRIVACY_KENWOOD_SCR,  // Kenwood 15-bit Digital Bit Scrambler, key 1-32767 (the NXDN TS 1-D scrambler on DMR)
	DMR_PRIVACY_HYTERA_BP,    // Hytera Basic Privacy, a 40, 128 or 256-bit key (dmrPrivacyKey_t.wide): per channel only
	DMR_PRIVACY_NUM_TYPES
} dmrPrivacyType_t;

#define DMR_PRIVACY_FID                 0x10 // FID sent in the voice LC of a private call (Motorola)
#define DMR_PRIVACY_HYTERA_FID          0x68 // Hytera's FID, sent in the voice LC of a Hytera Basic Privacy call
#define DMR_PRIVACY_SERVICE_OPTION      0x40 // Privacy bit of the Service Options (ETSI TS 102 361-2 7.2.1)

#define DMR_PRIVACY_AMBE_FRAME_BITS     49
#define DMR_PRIVACY_AMBE_FRAME_BYTES    9    // 72 FEC coded bits
#define DMR_PRIVACY_AMBE_BURST_FRAMES   3

// A 16-bit scheme's key in range. False for a scheme whose key is wider (dmrPrivacyKeyOk takes those)
bool dmrPrivacyKeyIsValid(dmrPrivacyType_t type, uint16_t key);
uint16_t dmrPrivacyKeyMax(dmrPrivacyType_t type);
const char *dmrPrivacyTypeName(dmrPrivacyType_t type);

// The Service Options byte of a voice LC with the privacy bit set when a scheme is in use
uint8_t dmrPrivacyServiceOptions(dmrPrivacyType_t type, uint8_t serviceOptions);
uint8_t dmrPrivacyFID(dmrPrivacyType_t type, uint8_t fid);
// Whether a received voice LC marks the call as private
bool dmrPrivacyLCIsPrivate(const uint8_t *lc);

// Encrypt (TX) or decrypt (RX) the 3 frames of a voice burst in place. voiceSequence is the burst, 0 (A) to 5 (F).
// correctErrors runs the frames through the FEC decoder first (RX); TX frames come straight from the encoder.
void dmrPrivacyApplyBurst(dmrPrivacyType_t type, uint16_t key, uint8_t *ambe, uint8_t voiceSequence, bool correctErrors);

// The AMBE+2 3600x2450 FEC of one vocoder frame: 49 parameter bits (one per byte) <-> 9 interleaved bytes on air
void dmrPrivacyAmbeEncode(const uint8_t *bits, uint8_t *frame);
void dmrPrivacyAmbeExtract(const uint8_t *frame, uint8_t *bits); // no error correction
// Receive, one frame: the FEC-corrected parameter bits to decrypt, and in err what the channel did to the frame. False
// when the C0 word failed: decrypt nothing and leave the frame as received, so the voice layer counts it bad and
// conceals it as in a clear call
bool dmrPrivacyRxOpen(const uint8_t *frame, uint8_t *bits, uint8_t err[DMR_PRIVACY_AMBE_FRAME_BYTES]);
// Then the decrypted bits back into the frame with the same bit errors: the codes are linear, so the voice layer
// corrects and counts what the channel did, not a clean re-encode
void dmrPrivacyRxClose(const uint8_t *bits, const uint8_t err[DMR_PRIVACY_AMBE_FRAME_BYTES], uint8_t *frame);

#define DMR_PRIVACY_WIDE_MAX            32   // the longest key a scheme takes: Hytera's 256 bits

// A key as the call stack's privacy hook takes it (dmr_call_config_t.privacy_ctx). A scheme with a key wider than 16
// bits (Hytera BP) has it in wide, first octet first, wide_len octets; key is then unused
typedef struct
{
	dmrPrivacyType_t type;
	uint16_t key;
	uint8_t wide_len;
	uint8_t wide[DMR_PRIVACY_WIDE_MAX];
} dmrPrivacyKey_t;

// Whether a scheme takes its key in octets (dmrPrivacyKey_t.wide) rather than a 16-bit value, and whether len octets is
// one of its key lengths (Hytera BP: 5, 16 or 32)
bool dmrPrivacyKeyIsWide(dmrPrivacyType_t type);
bool dmrPrivacyWideLenOk(dmrPrivacyType_t type, unsigned len);
// The whole key valid for its scheme: a 16-bit one in range, or a wide one of a length the scheme takes, not all zero
bool dmrPrivacyKeyOk(const dmrPrivacyKey_t *key);
// dmrPrivacyApplyBurst with the whole key (a wide one too)
void dmrPrivacyApplyBurstKey(const dmrPrivacyKey_t *key, uint8_t *ambe, uint8_t voiceSequence, bool correctErrors);
// Received frames left clear because they were the AMBE+2 silence frame, the stand-in a modem gives for a frame that
// never came: a scrambled call that runs it up played gaps, its voice never reached the MCU
uint32_t dmrPrivacyRxSilenceKept(void);

// The call stack's voice privacy hook (dmr_privacy_fn, core/dmr/call/dmr_call.h): ctx is a dmrPrivacyKey_t. RX bursts
// are FEC corrected (core/dmr/ambe/ambeFec) before the keystream is removed, TX bursts are taken as encoded
void dmrPrivacyCallHook(uint8_t *ambe27, uint8_t voiceIndex, bool tx, void *ctx);

// Packet data (docs/spec/dmr-data.md 13): what the key's scheme does with data, for the data layer
// (dmrDataSetPrivacy, core/dmr/dmrData.h): clear (no key), encrypt, or block when the scheme has no data form. The
// result points at key, which must outlive it. A key that isn't valid gives clear
struct dmrDataPrivacy_s;
void dmrPrivacyDataConfig(const dmrPrivacyKey_t *key, struct dmrDataPrivacy_s *out);
// Encrypts or decrypts (the same XOR) the user data octets of one packet in place: the IP datagram or compressed
// header and payload, never the pad octets or the CRC-32. alg and mi are the privacy header's. False when the key's
// scheme doesn't handle alg (the data is left as it is)
bool dmrPrivacyDataCrypt(const dmrPrivacyKey_t *key, uint8_t alg, uint32_t mi, uint8_t *data, int length);

#endif
