/* Loader TU for the generated font asset.
 *
 * lv_font_conv emits file-local symbols with generic names (glyph_bitmap,
 * glyph_dsc, ...), so two generated fonts cannot share one translation unit.
 * This file keeps nest_font_16 in its own TU; nest_ui.c references the public
 * symbol via an extern declaration.
 */
#include "assets/nest_font_16.c"
