#pragma once

/*
 * STEP 05 / T01 - one-shot microphone hardware probe.
 *
 * A diagnostic, not a feature. It exists to answer exactly one question -
 * "can this board hear anything?" - and to print a GO / NO-GO verdict on the
 * serial log, which AGENTS.md SS6 names as this project's first diagnostic
 * surface. It adds no product-visible behaviour: nothing here is reachable
 * from the UI, and with CONFIG_PAPILLON_NEST_MIC_PROBE=n the whole module
 * compiles away (see Kconfig.projbuild).
 *
 * Why it is L0 but not *only* L0
 * ------------------------------
 * The probe is a boot-time L0 diagnostic: it drives I2C through nest_i2c
 * (never nest_lcd), and it never calls the audio arbiter - it builds its own
 * throwaway I2S RX channel and deletes it again, so "can we hear" and "wire
 * the arbiter up" stay two separate, separately revertable questions.
 *
 * It does read nest_beat.h, which is nominally L2, so the dependency arrow
 * points up. Two things make that acceptable *for this module only*:
 *   1. nest_beat is a pure algorithm TU - its header pulls in nothing but
 *      <stdbool.h>/<stddef.h>/<stdint.h>, so no layer is actually dragged in;
 *   2. the exception disappears the moment CONFIG_PAPILLON_NEST_MIC_PROBE=n,
 *      and it disappears for good in T02, when the capture task (L2, above
 *      both) is what feeds nest_beat.
 * A permanent L0 -> L2 edge would be a layering defect; this is a scaffolding
 * edge with an expiry date, and it is called out here so nobody copies it.
 *
 * Step 0 is a report, not a gate
 * -----------------------------
 * The first field run stopped the probe at Step 0 with "I2C MAIN bus dead",
 * because the playback codec at 0x18 did not ACK. The bus was not dead: the
 * PCF85063 at 0x51 reads and writes on that same bus every boot. One silent
 * device is not evidence about a bus, and gating on it meant the full scan -
 * the only step that can answer whether the ES7210 is present - never ran.
 * 0x18 is now logged as a diagnostic finding (and it is a real one: the
 * playback codec is not answering, which is a MUSIC-side defect) while the
 * scan carries the actual connectivity verdict. See step0_report_es8311().
 *
 * What it does NOT do, deliberately
 * ---------------------------------
 * T01 only READS the ES7210 over I2C. It writes no codec register at all -
 * no reset, no clock, no MICBIAS, no gain. So the expected result once the
 * ES7210 does answer is "registers read back, I2S RX returns all zeros", and
 * that is reported as NO-GO-B pointing at T02 - not a bug to work around.
 * See the NO-GO-B wording in nest_mic_probe.c.
 *
 * Loopback, and why the channel is throwaway
 * ------------------------------------------
 * If dout == din, IDF's i2s_std_set_gpio() silently wires the ESP32's own
 * TX data output back into its RX data input. Playback would then "prove"
 * that the microphone works while measuring nothing but the speaker. The
 * probe defends against that twice over: dout is I2S_GPIO_UNUSED so the
 * loopback branch is unreachable, and app_main.c calls this before
 * nest_audio_init() so no TX channel exists yet at all. The channel is then
 * destroyed with i2s_del_channel() - disable alone leaves the GPIO matrix
 * routed and would contend with the channel T02 builds.
 */

/* Run the whole probe once: I2C liveness -> bus scan -> ES7210 registers ->
 * MIC_SD active level -> I2S RX contents -> nest_beat. Always prints exactly
 * one verdict line: MIC_PRESENT / MIC_ABSENT / MIC_ABSENT(INCONCLUSIVE).
 *
 * Blocking for roughly 12 s (I2C ~1 s, MIC_SD sweep 1.2 s, RX blocks 0.2 s,
 * beat window 10 s - SS5.2's "~1.5-2 s" estimate predates the 10 s beat
 * window mandated by SS5.3 Step 5, and the specific requirement wins).
 *
 * Safe to call only from app_main, before nest_audio_init(). Not reentrant;
 * not thread-safe; returns void because a probe has no caller to report to. */
void nest_mic_probe_run(void);
