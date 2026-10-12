# Product

<!-- impeccable:product-schema 1 -->

## Platform

adaptive

## Users

PAPILLON Nest began as an interest-driven personal hardware product shaped through coding, testing, and iterative refinement.

Its audience may expand if commercialization makes the product better and lets more people experience music, time, seasons, and spatial presence in a calmer way.

Primary audience hypothesis: people who want a small ambient companion that helps them pause for a moment, sense music and nature more gently, and return attention to everyday life.

Open decision: which market segment, price point, and usage scene should lead if PAPILLON Nest moves from personal project to commercial product.

## Product Purpose

PAPILLON Nest is a round-screen companion device with time, nature, music, spatial, and life-response qualities. It should help people feel music while also sensing time, seasons, and space, creating moments where they can slow down and notice life.

It should feel calm while idle, respond gently when handled or tilted after hardware validation, and listen to ambient rhythm only when the user explicitly enters RHYTHM.

Success means the device preserves a continuous experience:

- Resting companionship.
- Gentle world response to being picked up or lightly tilted.
- Explicit RHYTHM listening with local Beat/energy response.
- Returning to a quiet state when the interaction ends.

## Positioning

The product is not a sensor dashboard, device list, spectrum analyzer, or conventional music player. Hardware capability should be translated into world behavior: planets, butterflies, nature fields, music atmosphere, and rhythm resonance.

The neighboring-product distinction is the relationship between Nest and Butterfly: technical connection is expressed as a living spatial relationship rather than as a list of devices.

Commercialization, if pursued, should strengthen this emotional and reflective value rather than turn the product into a generic smart speaker, clock, or IoT control panel.

## Operating Context

The product runs on an ESP32-S3R8 round touch-screen device with 360x360 display, local firmware, SD music playback, RTC-backed time, optional Wi-Fi provisioning/time sync, and Butterfly communication through BLE/ESP-NOW paths.

The fixed world structure is:

- BOOT: white butterfly entry, optional seasonal element, colored butterfly exit.
- TIME: time only, including Wi-Fi status/provisioning entry and sleep behavior.
- COSMOS: spatial Planet-to-Butterfly relationship for up to 9 butterflies.
- NATURE: 24 solar terms, 72 microseasons, and nature-life state.
- MUSIC: Nest plays SD-card music.
- RHYTHM: ambient sound listening, Beat, Butterfly connection/count/identity, and shared rhythm.

Butterfly Response System is a global life-response layer, not a separate page or overlay.

## Capabilities and Constraints

Confirmed product facts:

- TIME only manages time and Wi-Fi status/provisioning behavior; Butterfly connection, numbering, listening, and rhythm belong to RHYTHM.
- COSMOS uses Planet-to-Butterfly spatial mapping for 0-9 butterflies; it is not a device list.
- NATURE keeps 24 solar terms and 72 microseasons.
- MUSIC is Nest's own SD-card playback; RHYTHM is external ambient sound.
- Entering RHYTHM stops SD playback first; leaving RHYTHM does not automatically resume SD playback.
- Raw microphone audio stays local in RAM and is not recorded, stored, networked, used for wake words, or used for speech recognition.
- Derived Beat/energy semantics may drive local screen behavior and supported Butterfly responses.
- QMI8658C IMU, if enabled after validation, provides posture/motion context only; it must not become navigation, deletion, pairing, health/activity tracking, compass, or absolute-orientation behavior.
- Wi-Fi is not a constant connection requirement; it is mainly used on demand for provisioning and time sync. MUSIC/RHYTHM prioritize audio and Butterfly connectivity.

Open or gated facts:

- H1: physical board revision, BOM, and schematic match must be verified on the actual sample.
- H2: microphone component, routing, I2S format, enable behavior, and electrical details require hardware validation before productized microphone capture.
- IMU thresholds, orientation mapping, wake behavior, and motion feedback remain validation-dependent.
- RHYTHM visual curves and resonance parameters need prototype testing before freezing.
- Weather data/source/display remains undecided and is not a current TIME requirement.

## Brand Commitments

Confirmed names and terms include PAPILLON Nest, Butterfly, TIME, COSMOS, NATURE, MUSIC, RHYTHM, Planet, Beat, and Butterfly Response System.

Brand language should preserve the idea of a living, calm, relationship-oriented device. It should avoid turning the product into a technical control panel unless a diagnostic or development surface explicitly calls for that.

## Evidence on Hand

Primary product fact source:

- `docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md`

Supporting repository facts:

- ESP-IDF firmware code under `main/`.
- Project engineering rules in `AGENTS.md`.
- `README.md` exists but is known to be less authoritative than the frozen product manual and project rules.

Future work must not invent testimonials, customers, market claims, weather behavior, voice features, health features, or production hardware guarantees beyond the verified documents and hardware evidence.

## Product Principles

- Preserve the world model: five worlds plus BOOT, with clear ownership of each behavior.
- Serve the moment of pause: music, time, seasons, and space should help the user become quieter and more present.
- Translate technical capability into quiet life response instead of exposing raw hardware.
- Require explicit user intent for listening; privacy boundaries are product behavior, not just implementation detail.
- Degrade locally and calmly: missing optional sensors should not break touch-first core worlds.
- Treat unverified hardware facts as open gates, not as product truth.

## Accessibility & Inclusion

No product-specific accessibility standard has been defined yet.

Current inclusion commitments implied by the product manual:

- Do not rely on hidden continuous listening.
- Keep important interactions explicit through touch and visible state.
- Avoid technical wording in user-facing Wi-Fi/provisioning status.
