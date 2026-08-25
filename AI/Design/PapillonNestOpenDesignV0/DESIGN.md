# PAPILLON Nest OpenDesign V0

Date: 2026-08-25
Owner: PAPILLON local repo
Output scope: deck, interactive prototype, landing page

## Source Selection

Selected design system: OpenDesign Apple.

Reason: PAPILLON Nest is a consumer hardware control hub, not an enterprise dashboard. The Apple system is listed by OpenDesign as "Media & Consumer" for consumer electronics, with premium whitespace, SF Pro-style typography, and cinematic product imagery. This is the closest base for a small, tactile hardware object.

Selected skill: OpenDesign 011 New Generation, executed locally with the Codex frontend-app-builder workflow.

Reason: the requested output is a new set of artifacts across surfaces: deck, prototype, and landing page. The same design contract must drive all three. No Figma write path is used in this version because the requested constraint is local repo output, not hosted cloud.

Reference constraints:

- Keep all artifacts as local files in this repository.
- Treat DESIGN.md as the shared contract.
- Avoid generic AI UI patterns: soft purple gradients, floating glass cards, oversized rounded panels, decorative blobs, fake metrics, and explanatory copy leakage.
- Establish clear title hierarchy: H1, H2, body, label, and caption must have visibly different size, weight, and color priority.
- For the hardware screen, keep copy minimal. State should be carried by color, layout, and motion.

Public references:

- OpenDesign design systems: https://opendesigner.io/design-systems
- OpenDesign skills: https://opendesigner.io/skills
- OpenDesign GitHub README: https://github.com/vustudio/opendesign/blob/main/README.md
- Apple DESIGN.md analysis: https://getdesign.md/apple/design-md

## Product Position

PAPILLON Nest is the desktop interaction hub for multiple electronic butterflies.

The product is not a phone app replacement. It is the physical daily control point: it shows the currently selected butterfly, keeps device identity stable by chip MAC, and turns temperature and humidity into an immediate light language.

## Visual Direction

Premium consumer hardware. Quiet, exact, and tactile.

The aesthetic should feel like a product system for a small object on a desk: clear typography, honest surfaces, sharp enough geometry, restrained color, and no decorative UI noise.

## Color Tokens

Use neutral light surfaces for deck and landing pages. Use near-black for the device screen because the actual 360 x 360 LCD and LED states need high contrast.

```css
:root {
  --paper: #f6f7f9;
  --paper-strong: #ffffff;
  --ink: #10131a;
  --ink-soft: #4f5867;
  --ink-faint: #8a93a3;
  --line: #d9dee7;
  --line-soft: #e9edf3;
  --panel: #ffffff;
  --screen: #080b10;
  --screen-line: #222936;
  --coral: #ff5d6c;
  --coral-deep: #e52f42;
  --mint: #22c7b8;
  --blue: #5ab7ff;
  --blue-deep: #1457d9;
  --green: #34c759;
  --yellow: #f5c84c;
}
```

Semantic mapping:

- Temperature: pink to red, left side.
- Humidity: light blue to deep blue, right side.
- Connected: green.
- Selected device: device-specific accent, with full MAC suffix visible.
- Disconnected or stale: low-contrast neutral gray.

## Type System

Font stack:

```css
font-family: -apple-system, BlinkMacSystemFont, "SF Pro Display", "SF Pro Text", "Helvetica Neue", Arial, sans-serif;
```

Hierarchy contract:

| Role | Desktop | Mobile | Weight | Color |
| --- | ---: | ---: | ---: | --- |
| H1 | 68-76 px | 42-48 px | 760-820 | `--ink` |
| H2 | 36-44 px | 30-34 px | 720-780 | `--ink` |
| H3 | 22-28 px | 20-24 px | 680-740 | `--ink` |
| Body | 17-19 px | 16-17 px | 400-460 | `--ink-soft` |
| Label | 12-14 px | 12-13 px | 680-760 | `--ink-faint` |
| Caption | 11-13 px | 11-12 px | 520-620 | `--ink-faint` |

Rules:

- H1 must carry the page idea alone.
- H2 introduces sections, not decorative subtitles.
- Body copy stays readable and lower contrast than headings.
- Captions and labels are compact, never competing with data values.
- No negative letter spacing.

## Layout Rules

- Prefer open layouts, thin rules, and measured spacing.
- Use 6-8 px radius for panels and repeated item frames.
- Avoid nested cards.
- Avoid bento grids unless they communicate device structure.
- Keep hardware imagery large enough to identify the real product.
- Keep first viewport product-led: name and object must be visible immediately.

Spacing scale:

```css
--space-1: 4px;
--space-2: 8px;
--space-3: 12px;
--space-4: 16px;
--space-5: 24px;
--space-6: 32px;
--space-7: 48px;
--space-8: 72px;
--space-9: 96px;
```

## Component Language

Header:

- Minimal text navigation.
- No heavy chrome.
- One clear primary action if needed.

Buttons:

- Radius 8 px or less.
- Filled black primary button, neutral secondary button.
- No pill buttons unless representing device status.

Panels:

- Thin border, white surface, subtle shadow only when needed.
- No glass blur and no floating blob decoration.

Hardware screen:

- 360 x 360 circular frame.
- Top: selected device name and full MAC suffix.
- Center: left temperature, right humidity.
- Bottom: multi-device dots.
- Temperature and humidity zones never swap positions.

## Motion Rules

Motion exists to show state.

- Normal: static or very slow breathing.
- Over threshold: fast flash for 60 seconds, then low breathing.
- Repeated over threshold: higher frequency, still capped for comfort.
- Screen prototype may simulate this with opacity and scale only.

## Content Voice

Direct, concrete, hardware-aware.

Do:

- Use short product claims.
- Prefer nouns and verbs over slogans.
- Name the real device and behavior.

Avoid:

- "AI-powered" as filler.
- Fake performance claims.
- Long instructional copy inside the prototype.

## Artifact Contract

The following files must share this DESIGN.md:

- `deck.html`
- `prototype.html`
- `landing.html`
- `design-system.css`

All files live in `AI/Design/PapillonNestOpenDesignV0/`.

## Known Limitations

- The YouTube URL supplied in the discussion could not be fetched directly by the available web tools. This V0 therefore uses the OpenDesign written walkthrough and user-provided rules as sources, not inferred video content.
- The HTML artifacts are local static outputs. They are not exported to Figma, Notion, or hosted OpenDesign cloud.
