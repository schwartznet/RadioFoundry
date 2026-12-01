// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Privacy checks run outside the flow table. Included by uiFlowTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_DMR && CONFIG_DMR_PRIVACY
// Home's encryption with a 16-character channel name (the worst-case codeplug), at every display class: the padlock
// stands in for the badge where the badge would squeeze the name, and the chips line then names the scheme (BP8).
// At least one display class must take the fallback, or this checks nothing
static void enc_badge_fallback_checks(void)
{
	char err[300];
	int fallbacks = 0;
	for (int g = 0; g < sim_geom_count; g++) {
		sim_reset(&sim_geoms[g], SIM_MAP_K);
		bool ok = sim_run("worst ok 7 4 ok down ok 1 2 3 ok long:back quick 6 back", err, sizeof err) &&
			  sim_run("expect:privacy=1 expect:screen=home expect:padlock=1", err, sizeof err);
		if (ok && !ui_home_badge_drawn()) {
			fallbacks++;
			ok = sim_run("expect:shows=BP8", err, sizeof err);
		}
		if (!ok) {
			printf("FAIL encryption badge fallback [%s]: %s\n", sim_geoms[g].name, err);
			fails++;
		}
	}
	if (fallbacks == 0) {
		printf("FAIL encryption badge fallback: no display class drew the padlock for a 16-character name\n");
		fails++;
	}
}
#endif

#if CONFIG_DMR_AES
// Large-text Home on an AES channel and with basic privacy, at every display class, ordinary and 16-character names:
// the badge under the name or the padlock on the name's line, one of the two. Both must be seen across the classes
static void enc_large_checks(void)
{
	static const struct { const char *script, *name; } setups[] = {
		{ "aeschan large:on", "AES256" },
		{ "worst aeschan large:on", "AES256" },
#if CONFIG_DMR_PRIVACY
		{ "ok 7 4 ok down ok 1 2 3 ok long:back large:on quick 6 back", "BP8" },
		{ "worst ok 7 4 ok down ok 1 2 3 ok long:back large:on quick 6 back", "BP8" },
#endif
	};
	char err[300];
	int badges = 0, locks = 0;
	for (int g = 0; g < sim_geom_count; g++) {
		for (unsigned i = 0; i < sizeof setups / sizeof setups[0]; i++) {
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			bool ok = sim_run(setups[i].script, err, sizeof err) && sim_run("expect:screen=home", err, sizeof err);
			if (ok && ui_home_badge_drawn() == ui_home_lock_drawn()) {
				snprintf(err, sizeof err, "badge %d, padlock %d: one of the two", ui_home_badge_drawn(),
					 ui_home_lock_drawn());
				ok = false;
			}
			if (ok && ui_home_badge_drawn()) {
				char want[32];
				snprintf(want, sizeof want, "expect:shows=%s", setups[i].name);
				ok = sim_run(want, err, sizeof err);
			}
			badges += ui_home_badge_drawn();
			locks += ui_home_lock_drawn();
			if (!ok) {
				printf("FAIL large text encryption mark [%s] %s: %s\n", sim_geoms[g].name, setups[i].script, err);
				fails++;
			}
		}
	}
	if (badges == 0 || locks == 0) {
		printf("FAIL large text encryption mark: %d badges, %d padlocks (both expected)\n", badges, locks);
		fails++;
	}
}
#endif
