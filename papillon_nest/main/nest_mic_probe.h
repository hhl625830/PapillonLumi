#pragma once

/*
 * Microphone listen probe (2026-10-12, ICS-43434 / Rev 2.0 board).
 *
 * A diagnostic, not a feature. It answers one question - "can this board hear
 * anything?" - and prints a GO / NO-GO verdict on the serial log (AGENTS.md
 * SS6). Nothing here is reachable from the UI, and with
 * CONFIG_PAPILLON_NEST_MIC_PROBE=n the whole module compiles away.
 *
 * The board's microphone is the ICS-43434 (TDK InvenSense), an I2S
 * *digital-output* MEMS mic with no I2C control surface at all - the ES7210
 * recording ADC the earlier probe chased is NOT on this board (T24 /
 * AGENTS.md). It is a clock-less I2S slave on MIC_SCK=IO15 / MIC_WS=IO2 /
 * MIC_SD=IO39.
 *
 * NOTE ON THE OLD PART NUMBER: older BOMs and the old schematic name an
 * MSM261S4030H0R. That part is discontinued and is NOT what is fitted - the
 * Rev 2.0 board carries the ICS-43434 instead, and the two are not
 * pin-compatible (the ICS-43434 has no CHIPEN pin). Do not "correct" this
 * back to MSM261.
 *
 * The probe SCANS wire formats rather than assuming one, because the working
 * configuration is not the one the datasheet suggests: 24-bit is unusable here
 * (see the file header of nest_mic_probe.c), and 16-bit @ 48 kHz with
 * mclk_multiple 256 is the only one measured to produce audio.
 *
 * Loopback, and why the channel is throwaway
 * ------------------------------------------
 * dout is I2S_GPIO_UNUSED so the ESP32's TX output can never feed back into
 * its RX input, and app_main.c calls this before nest_audio_init() so no TX
 * channel exists yet. The channel is destroyed with i2s_del_channel() so the
 * GPIO matrix is free for the capture task that T02 builds later.
 */

/* Run the whole probe once: for each sample rate, open a throwaway I2S RX
 * channel on the mic pins, read blocks, print per-slot statistics, close it.
 * Always prints exactly one verdict line: MIC_PRESENT / MIC_ABSENT /
 * MIC_ABSENT(INCONCLUSIVE).
 *
 * Blocking for a few seconds (2 rates x 5 blocks x ~0.2 s each). Safe to call
 * only from app_main, before nest_audio_init(). Not reentrant; not
 * thread-safe; returns void because a probe has no caller to report to. */
void nest_mic_probe_run(void);

/* Continuous listen follow-up: after the sweep has shown the chain is wired,
 * this answers the NEXT question - which I2S slot the microphone drives. The
 * un-driven slot reads as floating full-scale noise, so both slots look alike
 * until something makes a sound; each 0.5 s window prints both slots' RMS and
 * peak, and the slot that moves with a clap/voice is marked <<< BURST.
 *
 * Blocking for ~20 s. Same preconditions as nest_mic_probe_run(): app_main
 * only, before nest_audio_init(). */
void nest_mic_probe_listen(void);

/*
 * Capture smoke test: drive the real capture module (nest_mic) into the real
 * detector (nest_beat) and print what comes out.
 *
 * This is the end-to-end check that neither half alone can give: the probe
 * proves the wire carries something, and nest_beat's own host test proves the
 * detector works on synthetic PCM - but only this proves the two agree, that
 * the sample rate matches, and that a clap in the room turns into a rising
 * energy with onsets on top of it.
 *
 * Lives here rather than in nest_mic because a HAL may not call up into a
 * service; this file is the one diagnostic already licensed to touch
 * nest_beat.h (AGENTS.md §3.3). It does not grant ownership of the capture
 * path - see R4 - it is a boot-time measurement that stops before returning.
 *
 * Blocking for ~15 s. app_main only.
 */
void nest_mic_probe_capture_smoke(void);
