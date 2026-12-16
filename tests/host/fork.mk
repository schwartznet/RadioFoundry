# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# The fork's host tests (key check, key fill, group key fill, OTAR, emergency wipe, key PIN, Auto DMR ID, ARC4), in
# the order they stood in tests/host/Makefile. Included by it next to the boards' host.mk fragments; each test is in
# TESTS and run by a run-* group of its own, as there

# DMR ARC4 voice decryption (core/dmr/dmrArc4.c, its branch of the hook in dmrAes.c): RC4, the MI sequence, a captured
# test call, TX round trip and late entry
TESTS   += dmrArc4Test
dmrArc4Test: dmrArc4Test.c $(CORE)/dmr/dmrArc4.c $(CORE)/dmr/dmrArc4.h $(CORE)/dmr/dmrAes.c $(CORE)/dmr/dmrAes.h \
	     $(CORE)/dmr/dmrPrivacy.c $(CORE)/dmr/ambe/ambeFec.c
	$(CC) $(CFLAGS) -I$(ROOT)/hal -Wshadow -o $@ dmrArc4Test.c $(CORE)/dmr/dmrArc4.c $(CORE)/dmr/dmrAes.c \
		$(CORE)/dmr/dmrPrivacy.c $(CORE)/dmr/ambe/ambeFec.c
run: run-arc4
run-arc4: dmrArc4Test
	./dmrArc4Test

# Auto DMR ID (core/support/auto_dmr_id.c, docs/spec/auto-dmr-id.md): the formula against tests/vectors/auto-dmr-id.txt,
# the vectors tools/dmrid_from_uid.py --self-test checks too
TESTS   += autoDmrIdTest
AUTOIDT := autoDmrIdTest.c $(CORE)/support/auto_dmr_id.c $(CORE)/support/sha256.c
autoDmrIdTest: $(AUTOIDT) $(CORE)/support/auto_dmr_id.h ../vectors/auto-dmr-id.txt
	$(CC) $(CFLAGS) -I$(ROOT)/hal -DCONFIG_AUTO_DMR_ID=1 -DAUTO_DMR_ID_NO_BOARD -o $@ $(AUTOIDT)
run: run-auto-dmr-id
run-auto-dmr-id: autoDmrIdTest
	./autoDmrIdTest
.PHONY: run-auto-dmr-id

# The key primitives (core/support): HMAC and HKDF over SHA-256, X25519, key check values (docs/spec/key-check.md)
TESTS   += keyCryptoTest
# The AES block cipher an AES key's check value uses (kcv_aes, with DMR_AES)
KCV_AES := $(CORE)/dmr/dmrAes.c $(CORE)/dmr/dmrArc4.c $(CORE)/dmr/dmrPrivacy.c $(CORE)/dmr/ambe/ambeFec.c
KEYCRYPTO := $(CORE)/support/sha256.c $(CORE)/support/hkdf.c $(CORE)/support/x25519.c $(CORE)/support/kcv.c
keyCryptoTest: keyCryptoTest.c $(KEYCRYPTO) $(wildcard $(CORE)/support/*.h) ../vectors/key-check.txt
	$(CC) $(CFLAGS) -Wshadow -o $@ keyCryptoTest.c $(KEYCRYPTO) $(KCV_AES) -I$(ROOT)/hal
run: run-key-crypto
run-key-crypto: keyCryptoTest
	./keyCryptoTest
.PHONY: run-key-crypto
# Group key fill's message (core/keyfill/groupkey.c, docs/spec/group-key-fill.md 4): a known message, the round trip,
# every octet altered
TESTS   += groupKeyTest
GROUPKEY := $(CORE)/keyfill/groupkey.c $(CORE)/support/sha256.c $(CORE)/support/hkdf.c
groupKeyTest: groupKeyTest.c $(GROUPKEY) $(CORE)/keyfill/groupkey.h $(wildcard $(CORE)/support/*.h)
	$(CC) $(CFLAGS) -Wshadow -DCONFIG_GROUP_KEY_FILL=1 -o $@ groupKeyTest.c $(GROUPKEY)
run: run-group-key
run-group-key: groupKeyTest
	./groupKeyTest
.PHONY: run-group-key
# Key fill between radios (core/keyfill, docs/spec/key-fill.md): two engines end to end, the randomness pool, and the
# emergency wipe of a running session (the UI glue's zeroize_ram_hook; stubs/keyfill_rtos holds the stand-in FreeRTOS
# headers)
TESTS   += keyFillTest
KEYFILL := $(CORE)/keyfill/keyfill.c $(CORE)/support/entropy.c $(CORE)/support/noise.c $(KEYCRYPTO) $(CORE)/ui/ui_svc_keyfill.c $(KCV_AES)
keyFillTest: keyFillTest.c $(KEYFILL) $(wildcard $(CORE)/keyfill/*.h $(CORE)/support/*.h stubs/keyfill_rtos/*.h) \
             $(CORE)/ui/ui_svc.h $(CORE)/zeroize/zeroize.h fuzz.h
	$(CC) $(CFLAGS) -Istubs/keyfill_rtos -I$(ROOT)/hal -Wshadow -DCONFIG_KEY_FILL=1 -DCONFIG_GROUP_KEY_FILL=0 -DCONFIG_OTAR=0 -DCONFIG_ZEROIZE=1 -o $@ \
		keyFillTest.c $(KEYFILL)
run: run-key-fill
run-key-fill: keyFillTest
	./keyFillTest
.PHONY: run-key-fill
# The receiver's noise as randomness (core/support/noise.c, key-fill.md 6.1): the health tests and the mailbox
TESTS   += noiseTest
noiseTest: noiseTest.c $(CORE)/support/noise.c $(CORE)/support/noise.h
	$(CC) $(CFLAGS) -I$(ROOT)/hal -Wshadow -DCONFIG_KEY_FILL=1 -o $@ noiseTest.c $(CORE)/support/noise.c 		$(CORE)/support/sha256.c $(CORE)/support/hkdf.c
run: run-noise
run-noise: noiseTest
	./noiseTest
.PHONY: run-noise
# The OTAR engine (core/ui/ui_svc_otar.c, otar.md 7-10, 23): the real engine, roster and messages, the radio core,
# codeplug, settings and transport faked; the test plays the other radio
TESTS   += otarEngineTest
OTARZONE := $(CORE)/otar/otar_zone.c $(CORE)/dmr/zoneShare.c
otarEngineTest: otarEngineTest.c otarEngineTest_zone.h otarEngineTest_watch.h $(CORE)/ui/ui_svc_otar.c $(CORE)/ui/ui_svc_otar_xp.h $(CORE)/ui/ui_svc_otar_zone.c $(wildcard $(CORE)/ui/ui_svc_otar_*.c) $(OTARCRYPTO) $(OTARZONE) $(CORE)/otar/otar_net.c $(CORE)/otar/otar_keys.c $(CORE)/support/kcv.c
otarEngineTest: otarEngineTest.c otarEngineTest_zone.h otarEngineTest_status.h $(CORE)/ui/ui_svc_otar.c $(CORE)/ui/ui_svc_otar_zone.c $(CORE)/ui/ui_svc_otar_status.c $(OTARCRYPTO) $(OTARZONE) $(CORE)/otar/otar_net.c $(CORE)/otar/otar_keys.c $(CORE)/support/kcv.c
	$(CC) $(CFLAGS) -Istubs/keyfill_rtos -I$(ROOT)/hal -I$(CORE)/ui -DCONFIG_OTAR=1 -DCONFIG_KEY_FILL=1 -DCONFIG_DMR_ROAMING=1 -o $@ 		otarEngineTest.c $(CORE)/ui/ui_svc_otar.c $(OTARCRYPTO) $(OTARZONE) $(CORE)/otar/otar_net.c $(CORE)/otar/otar_keys.c $(CORE)/support/kcv.c
run: run-otar-engine
run-otar-engine: otarEngineTest
	./otarEngineTest
.PHONY: run-otar-engine
# OTAR's cryptography (core/otar/otar_crypto.c, otar.md 5, 7): AES-256 decryption, key wrap and CMAC against the
# published vectors, the pair keys
TESTS   += otarCryptoTest
OTARCRYPTO := $(CORE)/otar/otar_crypto.c $(CORE)/otar/otar_msg.c $(CORE)/support/x25519.c $(CORE)/support/hkdf.c $(CORE)/support/sha256.c $(KCV_AES)
otarCryptoTest: otarCryptoTest.c $(OTARCRYPTO) $(CORE)/otar/otar_crypto.h $(CORE)/otar/otar_msg.h
	$(CC) $(CFLAGS) -I$(ROOT)/hal -Wshadow -o $@ otarCryptoTest.c $(OTARCRYPTO)
run: run-otar-crypto
run-otar-crypto: otarCryptoTest
	./otarCryptoTest
.PHONY: run-otar-crypto
# OTAR keysets (core/otar/otar_keys.c, otar.md 8): start, next, changeover by clock and by hand, the previous keyset
# and its erase list, the UTC minutes and calendar
TESTS   += otarKeysTest
otarKeysTest: otarKeysTest.c $(CORE)/otar/otar_keys.c $(CORE)/otar/otar_keys.h
	$(CC) $(CFLAGS) -Wshadow -o $@ otarKeysTest.c $(CORE)/otar/otar_keys.c
run: run-otar-keys
run-otar-keys: otarKeysTest
	./otarKeysTest
.PHONY: run-otar-keys
# Generate a key (core/ui/ui_svc_groupkey.c, group-key-fill.md 8): the key from the pool, the ID offered, the store,
# the wipe on every way out
TESTS   += keyGenTest
KEYGEN := $(CORE)/ui/ui_svc_groupkey.c $(CORE)/keyfill/groupkey.c $(CORE)/support/entropy.c $(KEYCRYPTO) $(KCV_AES)
keyGenTest: keyGenTest.c $(KEYGEN) $(wildcard $(CORE)/keyfill/*.h $(CORE)/support/*.h stubs/keyfill_rtos/*.h)             $(CORE)/ui/ui_svc.h
	$(CC) $(CFLAGS) -Istubs/keyfill_rtos -I$(ROOT)/hal -Wshadow -DCONFIG_KEY_FILL=1 -DCONFIG_GROUP_KEY_FILL=1 -DCONFIG_OTAR=0 -DCONFIG_DMR_AES=1 -DCONFIG_DMR_CHAN_PRIVACY=1 -o $@ keyGenTest.c $(KEYGEN)
run: run-key-gen
run-key-gen: keyGenTest
	./keyGenTest
.PHONY: run-key-gen
# Storing a filled key (core/codeplug/key_store.c, key-fill.md 8): privacy slots, traffic keys into the matching
# system, on a simulated flash with an in-memory settings record
TESTS   += keyStoreTest
KEYSTORE := $(CORE)/codeplug/key_store.c $(CORE)/codeplug/codeplug.c $(CORE)/codeplug/codeplug_kv.c $(CORE)/keypin/keypin_state.c \
            $(CORE)/codeplug/codeplug_tag.c $(CORE)/codeplug/codeplug_records.c $(CORE)/storage/storage.c sim/sim_flash.c \
            $(CORE)/dmr/dmrPrivacy.c $(CORE)/dmr/ambe/ambeFec.c $(CORE)/support/sha256.c $(CORE)/support/hkdf.c \
            $(CORE)/support/kcv.c $(CORE)/dmr/dmrAes.c $(CORE)/dmr/dmrArc4.c $(CORE)/otar/otar_net.c \
            $(CORE)/codeplug/key_name.c
keyStoreTest: keyStoreTest.c $(KEYSTORE) $(wildcard $(CORE)/codeplug/*.h $(CORE)/support/*.h $(CORE)/storage/*.h sim/sim_flash.h)
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I. -Wshadow -DCONFIG_KEY_CHECK=1 -DCONFIG_DMR_PRIVACY=1 -DCODEPLUG_MODE_RECORDS=1 -DCONFIG_OTAR=1 \
		-o $@ keyStoreTest.c $(KEYSTORE)
run: run-key-store
run-key-store: keyStoreTest
	./keyStoreTest
.PHONY: run-key-store

# The emergency wipe (core/zeroize, docs/spec/zeroize.md) on a simulated NOR flash with the real storage, settings store
# and codeplug: the code's hash, the key sequence, whole wipes in both scopes (no copy of a key left, exactly the
# expected sectors erased, the calibration and the rest byte for byte), failures reported; and the wipe as the UI
# starts it, a storage job (core/ui/ui_svc_zeroize.c)
ZEROIZE := $(CORE)/zeroize/zeroize.c $(CORE)/support/sha256.c $(CORE)/settings/settings.c $(CPEDIT) \
           $(CORE)/codeplug/codeplug_records.c $(CORE)/ui/ui_svc_zeroize.c
TESTS   += zeroizeTest

# Built without the __attribute__ override: the test's zeroize_ram_hook takes the weak default's place, as key fill's
# does (keyFillTest tests that one)
zeroizeTest: zeroizeTest.c $(ZEROIZE) $(wildcard $(CORE)/zeroize/*.h $(CORE)/codeplug/*.h $(CORE)/storage/*.h $(CORE)/settings/*.h sim/sim_flash.h)
	$(CC) -std=gnu99 -Wall -Wextra -Wno-unused-parameter -g $(COVFLAGS) $(SANFLAGS) -I$(CORE) -I$(ROOT)/drivers -Iout/gen 		-I$(ROOT)/hal -I. -Wshadow -o $@ zeroizeTest.c $(ZEROIZE)
# The same without OTAR (CONFIG_OTAR=0): the keys-only wipe still clears the OTAR net's fields and the randomness
# pool's seed from the settings (zeroize.md 4.1)
TESTS   += zeroizeTestNoOtar
zeroizeTestNoOtar: zeroizeTest.c $(ZEROIZE) $(wildcard $(CORE)/zeroize/*.h $(CORE)/codeplug/*.h $(CORE)/storage/*.h $(CORE)/settings/*.h sim/sim_flash.h)
	$(CC) -std=gnu99 -Wall -Wextra -Wno-unused-parameter -g $(COVFLAGS) $(SANFLAGS) -I$(CORE) -I$(ROOT)/drivers -Iout/gen 		-I$(ROOT)/hal -I. -Wshadow -DCONFIG_OTAR=0 -o $@ zeroizeTest.c $(ZEROIZE)

run: run-zeroize
run-zeroize: zeroizeTest zeroizeTestNoOtar
	./zeroizeTest
	./zeroizeTestNoOtar
.PHONY: run-zeroize

# The key PIN (core/keypin, docs/spec/key-pin.md) on a simulated NOR flash with the real storage and settings store:
# its hash, set / check / clear and the back-off, a try stored before it is compared. With the detour's hold
# (CONFIG_RADIO_DETOUR), which must not undo a counted try
KEYPIN  := $(CORE)/keypin/keypin.c $(CORE)/keypin/keypin_state.c $(CORE)/support/sha256.c $(STORE)
TESTS   += keypinTest
keypinTest: keypinTest.c $(KEYPIN) $(wildcard $(CORE)/keypin/*.h $(CORE)/storage/*.h $(CORE)/settings/*.h sim/sim_flash.h)
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I. -Wshadow -DCONFIG_RADIO_DETOUR=1 -o $@ keypinTest.c $(KEYPIN)
# The same without OTAR (CONFIG_OTAR=0): the Nth wrong PIN still saves the mark of the wipe owed (key-pin.md 4.1)
TESTS   += keypinTestNoOtar
keypinTestNoOtar: keypinTest.c $(KEYPIN) $(wildcard $(CORE)/keypin/*.h $(CORE)/storage/*.h $(CORE)/settings/*.h sim/sim_flash.h)
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I. -Wshadow -DCONFIG_RADIO_DETOUR=1 -DCONFIG_OTAR=0 -o $@ keypinTest.c $(KEYPIN)

run: run-keypin
run-keypin: keypinTest keypinTestNoOtar
	./keypinTest
	./keypinTestNoOtar
.PHONY: run-keypin

# The fork's parts: files an upstream source or test #includes where the code stood (core/ui/ui_menus_*.c and the
# rest, tests' <test>_*.h). The rules here list their sources by hand, so no test sees those includes: every test
# depends on them all, and an edit to one rebuilds whatever may use it
FORK_PARTS := $(wildcard $(CORE)/ui/ui_svc_fork.h $(CORE)/ui/ui_menus_*.c $(CORE)/ui/ui_menus_*.h $(CORE)/ui/ui_app_*.c \
	      $(CORE)/ui/ui_app_*.h $(CORE)/radio/radio_aes_otar.c $(CORE)/codeplug/codeplug_kv_*.c \
	      $(CORE)/codeplug/codeplug_tag_priv.c $(CORE)/ui/ui_svc_storage_*.h $(CORE)/radio/radio_keys_fork.h \
	      $(CORE)/codeplug/codeplug_kv_fork.h \
	      $(CORE)/settings/settings_*.c *Test_*.h sim/ui_sim_*.h)
$(TESTS): $(FORK_PARTS)
# The net's zone through zone sharing's import and export (otar.md 47.5): zoneImportTest's fixtures and its own tests,
# then the net's; plain, and with the modes part (the sender's OTAR system carried, put on the receiver's)
TESTS   += zoneImportNetTest zoneImportNetModesTest
zoneImportNetTest: zoneImportNetTest.c zoneImportTest.c $(ZIMPORT) $(CORE)/codeplug/zone_import.h
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I. -Wshadow -DCONFIG_OTAR=1 -DCONFIG_DMR_TRUNK=0 -o $@ zoneImportNetTest.c $(ZIMPORT)
zoneImportNetModesTest: zoneImportNetTest.c zoneImportTest.c $(ZIMPORT) $(CORE)/codeplug/codeplug_records.c $(CORE)/codeplug/zone_import.h
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I. -Wshadow -DCONFIG_OTAR=1 -DCONFIG_AIR=1 -DCONFIG_P25=1 -o $@ zoneImportNetTest.c $(ZIMPORT) $(CORE)/codeplug/codeplug_records.c
run: run-zimport-net
run-zimport-net: zoneImportNetTest zoneImportNetModesTest
	./zoneImportNetTest
	./zoneImportNetModesTest
.PHONY: run-zimport-net
# OTAR's sealed zones in zone sharing's buffer (core/dmr/zoneShareSvc.c with CONFIG_OTAR, otar.md 47.7):
# zoneShareSvcTest's own tests, then the buffer's sharing
TESTS   += zoneShareSvcNetTest
zoneShareSvcNetTest: zoneShareSvcNetTest.c zoneShareSvcTest.c $(CORE)/dmr/zoneShareSvc.c $(CORE)/dmr/zone_share_api.h 		$(CORE)/dmr/zoneShare.c $(CORE)/dmr/dmrAirQueue.c $(DATA) $(FRAME)
	$(CC) $(CFLAGS) -Wshadow -DCONFIG_OTAR=1 -o $@ zoneShareSvcNetTest.c $(CORE)/dmr/zoneShareSvc.c $(CORE)/dmr/zoneShare.c 		$(CORE)/dmr/dmrAirQueue.c $(DATA) $(FRAME)
run: run-zss-net
run-zss-net: zoneShareSvcNetTest
	./zoneShareSvcNetTest
.PHONY: run-zss-net

# The radio-wide basic privacy key (CONFIG_RADIO_BP, config/fork.mk) is off on the fork's builds, as per-channel privacy
# is on; these still test it with it on, as upstream builds without per-channel privacy carry it
radioCoreTest radioCoreTestNoVfoDmr radioCoreTestNoAm radioCoreTestP25 radioCoreTestP25T radioCoreTestNxdn \
radioCoreTestNxdnTrunk \
radioCoreTestP25Nxdn radioCoreTestAprs radioCoreTestAprsDmr radioCoreTestModemVoice radioCoreTestNxdnModemVoice \
radioCoreTestP25NoCodec: CFLAGS += -DCONFIG_RADIO_BP=1
uiFlowTest uiFlowTestSatellite: UIFLAGS += -DCONFIG_RADIO_BP=1
