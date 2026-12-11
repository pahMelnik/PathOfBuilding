#include "font.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FONT_PATH POB_ROOT "/runtime/SimpleGraphic/Fonts/"
#define SIZE_COUNT 16
#define ASCII_COUNT 128

typedef struct {
    int x, y, width, left, right;
} Metrics;

struct PobFontSize {
    const char *family;
    int height;
    Metrics metrics[ASCII_COUNT];
    Texture2D atlas;
};

static struct {
    const char *name, *family;
    PobFontSize sizes[SIZE_COUNT];
} fonts[] = {
    { .name = "VAR", .family = "Liberation Sans" },
    { .name = "VAR BOLD", .family = "Liberation Sans Bold" },
    { .name = "FIXED", .family = "Bitstream Vera Sans Mono" },
    { .name = "FONTIN", .family = "Fontin" },
    { .name = "FONTIN ITALIC", .family = "Fontin Italic" },
    { .name = "FONTIN SC", .family = "Fontin SmallCaps" },
    { .name = "FONTIN SC ITALIC", .family = "Fontin SmallCaps Italic" },
};

#define FONT_COUNT (sizeof(fonts) / sizeof(fonts[0]))

static bool read_metrics(size_t family)
{
    char path[4096], line[256];
    snprintf(path, sizeof(path), FONT_PATH "%s.tgf", fonts[family].family);
    FILE *file = fopen(path, "r");
    if (!file) return false;

    PobFontSize *sizes = fonts[family].sizes;
    bool valid = true;
    for (int i = 0; i < SIZE_COUNT && valid; ++i) {
        PobFontSize *s = &sizes[i];
        s->family = fonts[family].family;
        valid = fgets(line, sizeof(line), file) && sscanf(line, "HEIGHT %d;", &s->height) == 1;
        for (int code = 0; code < ASCII_COUNT && valid; ++code) {
            Metrics *m = &s->metrics[code];
            valid = fgets(line, sizeof(line), file) &&
                    sscanf(line, "GLYPH %d %d %d %d %d;", &m->x, &m->y, &m->width, &m->left, &m->right) == 5;
        }
    }
    fclose(file);
    if (!valid) memset(sizes, 0, SIZE_COUNT * sizeof(*sizes));
    return valid;
}

PobFontSize *pob_font(const char *name, float pixel_height)
{
    size_t family = 0;
    for (size_t i = 0; i < FONT_COUNT; ++i) {
        if (!strcmp(name, fonts[i].name)) {
            family = i;
            break;
        }
    }

    PobFontSize *sizes = fonts[family].sizes;
    if (!sizes[0].height && !read_metrics(family)) return NULL;
    PobFontSize *best = &sizes[0];
    for (int i = 1; i < SIZE_COUNT; ++i) {
        if (fabsf(sizes[i].height - pixel_height) < fabsf(best->height - pixel_height)) best = &sizes[i];
    }
    return best;
}

// The bundled font sheets are 32-bit RLE Targa files. Homebrew's raylib
// disables the optional TGA loader. Only the alpha channel carries glyph ink.
static Texture2D load_sheet(PobFontSize *size)
{
    char path[4096];
    snprintf(path, sizeof(path), FONT_PATH "%s.%d.tga", size->family, size->height);
    int length = 0;
    unsigned char *file = LoadFileData(path, &length);
    Texture2D texture = {0};
    if (!file) return texture;
    if (length < 18 || file[1] || file[2] != 10 || file[16] != 32) goto done;
    int width = file[12] | file[13] << 8;
    int height = file[14] | file[15] << 8;
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) goto done;
    int total = width * height, pos = 0;
    Color *pixels = malloc((size_t)total * sizeof(*pixels));
    if (!pixels) goto done;
    int p = 18 + file[0];
    while (pos < total && p < length) {
        int packet = file[p++], count = (packet & 127) + 1;
        bool repeat = (packet & 128) != 0;
        int bytes = repeat ? 4 : count * 4;
        if (count > total - pos || bytes > length - p) break;
        for (int i = 0; i < count; ++i, ++pos) {
            int row = pos / width;
            if (!(file[17] & 0x20)) row = height - row - 1;
            pixels[row * width + pos % width] = (Color){255, 255, 255, file[p + (repeat ? 0 : i * 4) + 3]};
        }
        p += bytes;
    }
    if (pos == total) {
        Image sheet = {pixels, width, height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
        texture = LoadTextureFromImage(sheet);
        SetTextureFilter(texture, TEXTURE_FILTER_BILINEAR);
    }
    free(pixels);
done:
    UnloadFileData(file);
    return texture;
}

// PoB's bitmap fonts contain ASCII. Use a macOS font for Latin extensions,
// Cyrillic, Greek and common punctuation found in names and tooltips.
static Font unicode_font;
static bool loaded_unicode_font;

static PobGlyph fallback_glyph(int codepoint, float height)
{
    if (!loaded_unicode_font) {
        int codes[1400], count = 0;
        codes[count++] = '?';
        for (int c = 0xa0; c <= 0x52f; ++c) codes[count++] = c;
        for (int c = 0x2000; c <= 0x206f; ++c) codes[count++] = c;
        for (int c = 0x2190; c <= 0x21ff; ++c) codes[count++] = c;
        unicode_font = LoadFontEx("/System/Library/Fonts/Supplemental/Arial.ttf", 32, codes, count);
        loaded_unicode_font = true;
        if (unicode_font.texture.id != GetFontDefault().texture.id)
            SetTextureFilter(unicode_font.texture, TEXTURE_FILTER_BILINEAR);
    }
    Font font = unicode_font;
    if (!font.glyphCount) font = GetFontDefault();
    int i = GetGlyphIndex(font, codepoint);
    Rectangle source = font.recs[i];
    GlyphInfo g = font.glyphs[i];
    float scale = height / font.baseSize;
    return (PobGlyph){font.texture, source,
        {g.offsetX * scale, g.offsetY * scale, source.width * scale, source.height * scale},
        (g.advanceX ? g.advanceX : source.width) * scale};
}

PobGlyph pob_glyph(PobFontSize *size, int codepoint, float height, bool draw)
{
    if (!size || codepoint >= ASCII_COUNT) return fallback_glyph(codepoint, height);
    bool tab = codepoint == '\t';
    Metrics g = size->metrics[tab ? ' ' : codepoint];
    float scale = height / size->height;
    float advance = (g.left + g.width + g.right) * scale;
    if (tab || codepoint == ' ') return (PobGlyph){.advance = tab ? 4 * advance : advance};
    if (draw && !size->atlas.id) size->atlas = load_sheet(size);
    return (PobGlyph){size->atlas, {g.x, g.y, g.width, size->height},
        {g.left * scale, 0, g.width * scale, height}, advance};
}

void pob_fonts_shutdown(void)
{
    for (size_t i = 0; i < FONT_COUNT; ++i) {
        for (int j = 0; j < SIZE_COUNT; ++j) {
            PobFontSize *size = &fonts[i].sizes[j];
            if (size->atlas.id) UnloadTexture(size->atlas);
            size->atlas = (Texture2D){0};
        }
    }
    if (loaded_unicode_font && unicode_font.texture.id != GetFontDefault().texture.id)
        UnloadFont(unicode_font);
    unicode_font = (Font){0};
    loaded_unicode_font = false;
}
