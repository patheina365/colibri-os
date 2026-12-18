/* Colibri SDK -- inside: names of letters in fonts and old encodings (glyphs.c) */
#pragma once
extern const unsigned short glyph_standard[256], glyph_win[256], glyph_mac[256], glyph_symbol[256], glyph_dingbats[256];    /* byte -> Unicode, 0 = nothing */
extern const char *const glyph_cff_names[229];
int glyph_unicode(const char *name);            /* "Aacute", "uni00C1", "a.small" -> Unicode, 0 = unknown */
const char *glyph_name(int code);               /* Unicode -> a name, 0 = none */
