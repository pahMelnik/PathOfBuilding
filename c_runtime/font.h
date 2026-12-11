#ifndef POB_FONT_H
#define POB_FONT_H

#include <raylib.h>
#include <stdbool.h>

typedef struct PobFontSize PobFontSize;
typedef struct {
    Texture2D texture;
    Rectangle source, destination;
    float advance;
} PobGlyph;

PobFontSize *pob_font(const char *name, float pixel_height);
PobGlyph pob_glyph(PobFontSize *font, int codepoint, float height, bool draw);
void pob_fonts_shutdown(void);

#endif
