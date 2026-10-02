/* Loader TU for the generated 32 px solar-term font asset.
 *
 * lv_font_conv emits file-local symbols with generic names (glyph_bitmap,
 * glyph_dsc, ...), so two generated fonts cannot share one translation unit.
 * This file keeps nest_font_32 in its own TU; nest_world_nature.c references
 * the public symbol via an extern declaration.
 *
 * Scope: only the 30 glyphs of scripts/nest_font_32_symbols.txt plus ASCII.
 * It carries no general-purpose vocabulary - use nest_font_16 for anything
 * outside the 24 solar terms.
 */
#include "assets/nest_font_32.c"
