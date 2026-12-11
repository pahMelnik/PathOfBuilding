#include "render.h"
#include "font.h"
#include "images.h"

#include <lauxlib.h>
#include <raylib.h>
#include <rlgl.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Vector2 xy, uv;
} Vertex;

typedef struct {
    int layer, sublayer, blend;
    Rectangle clip;
    Color color;
} State;

typedef struct {
    State state;
    size_t order;
    unsigned int texture;
    Vertex vertices[4];
} Quad;

static State state;
static Color clear_color = {0, 0, 0, 255};
static int dpi_override;
static Quad *commands;
static size_t count, capacity;

float render_scale(void)
{
    return dpi_override > 0 ? dpi_override / 100.f : 1.f;
}

static Rectangle whole_screen(void)
{
    return (Rectangle){0, 0, GetScreenWidth() / render_scale(), GetScreenHeight() / render_scale()};
}

void render_reset(void)
{
    count = 0;
    state = (State){.color = WHITE, .clip = whole_screen(), .blend = BLEND_ALPHA};
}

static int compare_commands(const void *a, const void *b)
{
    const Quad *left = a, *right = b;
    if (left->state.layer != right->state.layer) return left->state.layer < right->state.layer ? -1 : 1;
    if (left->state.sublayer != right->state.sublayer) return left->state.sublayer < right->state.sublayer ? -1 : 1;
    return (left->order > right->order) - (left->order < right->order);
}

static bool same_rect(Rectangle a, Rectangle b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// Scissor coordinates are framebuffer pixels measured from the bottom left.
// Quads use raylib window points, including on Retina.
static void apply_clip(Rectangle clip)
{
    float sx = render_scale() * GetRenderWidth() / GetScreenWidth();
    float sy = render_scale() * GetRenderHeight() / GetScreenHeight();
    int x = (int)floorf(clip.x * sx), top = (int)floorf(clip.y * sy);
    int right = (int)ceilf((clip.x + clip.width) * sx);
    int bottom = (int)ceilf((clip.y + clip.height) * sy);
    rlScissor(x, GetRenderHeight() - bottom, right - x, bottom - top);
}

void render_frame(void)
{
    ClearBackground(clear_color);
    if (!count || !GetScreenWidth() || !GetScreenHeight()) return;
    qsort(commands, count, sizeof(*commands), compare_commands);
    Rectangle clip = {0};
    int blend = BLEND_ALPHA;
    float scale = render_scale();
    rlDisableBackfaceCulling(); // PoB emits both clockwise and counter-clockwise quads.
    rlEnableScissorTest();
    for (size_t i = 0; i < count; ++i) {
        const Quad *q = &commands[i];
        if (!i || !same_rect(clip, q->state.clip)) {
            rlDrawRenderBatchActive();
            clip = q->state.clip;
            apply_clip(clip);
        }
        if (blend != q->state.blend) {
            blend = q->state.blend;
            rlSetBlendMode(blend);
        }
        rlSetTexture(q->texture);
        rlBegin(RL_QUADS);
        Color c = q->state.color;
        rlColor4ub(c.r, c.g, c.b, c.a);
        for (int j = 0; j < 4; ++j) {
            Vertex v = q->vertices[j];
            rlTexCoord2f(v.uv.x, v.uv.y);
            rlVertex2f((clip.x + v.xy.x) * scale, (clip.y + v.xy.y) * scale);
        }
        rlEnd();
    }
    rlDrawRenderBatchActive();
    rlSetTexture(0);
    rlSetBlendMode(BLEND_ALPHA);
    rlDisableScissorTest();
    rlEnableBackfaceCulling();
}

static void enqueue(lua_State *L, unsigned int texture, Color color, const Vertex v[4])
{
    if (!color.a || state.clip.width <= 0 || state.clip.height <= 0) return;
    // TreeView submits the entire tree, including nodes far outside the viewport.
    if ((v[0].xy.x < 0 && v[1].xy.x < 0 && v[2].xy.x < 0 && v[3].xy.x < 0) ||
        (v[0].xy.y < 0 && v[1].xy.y < 0 && v[2].xy.y < 0 && v[3].xy.y < 0) ||
        (v[0].xy.x > state.clip.width && v[1].xy.x > state.clip.width &&
         v[2].xy.x > state.clip.width && v[3].xy.x > state.clip.width) ||
        (v[0].xy.y > state.clip.height && v[1].xy.y > state.clip.height &&
         v[2].xy.y > state.clip.height && v[3].xy.y > state.clip.height)) return;
    if (count == capacity) {
        size_t next = capacity ? capacity * 2 : 1024;
        if (next <= capacity || next > SIZE_MAX / sizeof(Quad)) luaL_error(L, "Too many draw commands");
        Quad *buffer = realloc(commands, next * sizeof(*commands));
        if (!buffer) luaL_error(L, "Out of memory queueing draw commands");
        commands = buffer;
        capacity = next;
    }
    Quad *q = &commands[count];
    q->state = state;
    q->state.color = color;
    q->order = count++;
    q->texture = texture;
    memcpy(q->vertices, v, sizeof(q->vertices));
}

static void rectangle(lua_State *L, unsigned int texture, Color color, Rectangle box,
                      float left, float top, float right, float bottom)
{
    Vertex corners[4] = {
        {{box.x, box.y}, {left, top}}, {{box.x + box.width, box.y}, {right, top}},
        {{box.x + box.width, box.y + box.height}, {right, bottom}}, {{box.x, box.y + box.height}, {left, bottom}}
    };
    enqueue(L, texture, color, corners);
}

static unsigned int image_texture(lua_State *L, int layer)
{
    if (lua_isnil(L, 1)) return rlGetTextureIdDefault();
    return pob_image_texture(L, 1, layer).id;
}

static int draw_image(lua_State *L)
{
    Rectangle box = {luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checknumber(L, 4), luaL_checknumber(L, 5)};
    bool has_uv = lua_gettop(L) >= 9;
    unsigned int texture = image_texture(L, luaL_optint(L, has_uv ? 10 : 6, 1));
    if (texture) rectangle(L, texture, state.color, box,
        has_uv ? luaL_optnumber(L, 6, 0) : 0, has_uv ? luaL_optnumber(L, 7, 0) : 0,
        has_uv ? luaL_optnumber(L, 8, 1) : 1, has_uv ? luaL_optnumber(L, 9, 1) : 1);
    return 0;
}

static int draw_quad(lua_State *L)
{
    bool has_uv = lua_gettop(L) >= 17;
    unsigned int texture = image_texture(L, luaL_optint(L, has_uv ? 18 : 10, 1));
    if (!texture) return 0;
    Vertex vertices[4];
    for (int i = 0; i < 4; ++i) {
        vertices[i].xy = (Vector2){luaL_checknumber(L, 2 + i * 2), luaL_checknumber(L, 3 + i * 2)};
        vertices[i].uv = has_uv ? (Vector2){luaL_checknumber(L, 10 + i * 2), luaL_checknumber(L, 11 + i * 2)}
                                : (Vector2){i == 1 || i == 2, i >= 2};
    }
    enqueue(L, texture, state.color, vertices);
    return 0;
}

static int get_size(lua_State *L)
{
    lua_pushinteger(L, GetScreenWidth());
    lua_pushinteger(L, GetScreenHeight());
    return 2;
}

static int get_scale(lua_State *L)
{
    lua_pushnumber(L, render_scale());
    return 1;
}

static int get_dpi_override(lua_State *L)
{
    lua_pushinteger(L, dpi_override);
    return 1;
}

static int set_dpi_override(lua_State *L)
{
    dpi_override = luaL_checkint(L, 1);
    state.clip = whole_screen();
    return 0;
}

static int set_viewport(lua_State *L)
{
    state.clip = lua_isnoneornil(L, 1) ? whole_screen() :
        (Rectangle){luaL_checknumber(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checknumber(L, 4)};
    return 0;
}

static int set_layer(lua_State *L)
{
    state.layer = luaL_optint(L, 1, state.layer);
    state.sublayer = luaL_optint(L, 2, 0);
    return 0;
}

static int get_layer(lua_State *L)
{
    lua_pushinteger(L, state.layer);
    lua_pushinteger(L, state.sublayer);
    return 2;
}

static int set_blend(lua_State *L)
{
    const char *mode = luaL_checkstring(L, 1);
    state.blend = !strcmp(mode, "ADDITIVE") ? BLEND_ADDITIVE :
                  !strcmp(mode, "PREALPHA") ? BLEND_ALPHA_PREMULTIPLY : BLEND_ALPHA;
    return 0;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int read_escape(const char *s, Color *color)
{
    static const unsigned int palette[] = {
        0x000000, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00,
        0xff00ff, 0x00ffff, 0xffffff, 0xb2b2b2, 0x666666
    };
    if (s[0] != '^') return 0;
    unsigned int rgb = 0;
    int size = 2;
    if (s[1] >= '0' && s[1] <= '9') {
        rgb = palette[s[1] - '0'];
    } else if (s[1] == 'x' || s[1] == 'X') {
        for (int i = 2; i < 8; ++i) {
            int d = hex_digit(s[i]);
            if (d < 0) return 0;
            rgb = rgb * 16 + (unsigned int)d;
        }
        size = 8;
    } else {
        return 0;
    }
    if (color) *color = (Color){rgb >> 16, rgb >> 8, rgb, color->a};
    return size;
}

static unsigned char channel(lua_State *L, int index, float default_value)
{
    float n = luaL_optnumber(L, index, default_value);
    return (unsigned char)lroundf(255 * fmaxf(0, fminf(1, n)));
}

static Color lua_color(lua_State *L)
{
    if (lua_type(L, 1) == LUA_TSTRING) {
        Color c = WHITE;
        read_escape(lua_tostring(L, 1), &c);
        return c;
    }
    return (Color){channel(L, 1, 1), channel(L, 2, 1), channel(L, 3, 1), channel(L, 4, 1)};
}

static int set_clear(lua_State *L)
{
    clear_color = lua_color(L);
    return 0;
}

static int set_color(lua_State *L)
{
    state.color = lua_color(L);
    return 0;
}

static int get_color(lua_State *L)
{
    lua_pushnumber(L, state.color.r / 255.);
    lua_pushnumber(L, state.color.g / 255.);
    lua_pushnumber(L, state.color.b / 255.);
    lua_pushnumber(L, state.color.a / 255.);
    return 4;
}

static int strip_escapes(lua_State *L)
{
    const char *s = luaL_checkstring(L, 1);
    luaL_Buffer result;
    luaL_buffinit(L, &result);
    while (*s) {
        int size = read_escape(s, NULL);
        if (size) s += size;
        else luaL_addchar(&result, *s++);
    }
    luaL_pushresult(&result);
    return 1;
}

typedef struct {
    PobFontSize *size;
    float height;
} TextStyle;

static TextStyle text_style(lua_State *L, int arg)
{
    float height = fmaxf(1, luaL_checknumber(L, arg));
    float pixels_per_unit = render_scale() * GetWindowScaleDPI().y;
    return (TextStyle){pob_font(luaL_optstring(L, arg + 1, "VAR"), height * pixels_per_unit), height};
}

// Layout, painting and hit testing traverse the same UTF-8 bytes and advances.
// Lua edit controls use the returned byte offset directly with string.sub.
static const char *layout_line(lua_State *L, TextStyle style, const char *s, Vector2 origin,
                               float *width, float cursor, Color *ink)
{
    float x = 0;
    while (*s && *s != '\n') {
        int length = read_escape(s, ink);
        if (length) {
            s += length;
            continue;
        }
        int code = GetCodepointNext(s, &length);
        PobGlyph g = pob_glyph(style.size, code, style.height, ink != NULL);
        if (cursor < x + g.advance / 2) break;
        if (ink && g.texture.id) {
            Rectangle box = g.destination, src = g.source;
            box.x += origin.x + x;
            box.y += origin.y;
            rectangle(L, g.texture.id, *ink, box, src.x / g.texture.width, src.y / g.texture.height,
                      (src.x + src.width) / g.texture.width, (src.y + src.height) / g.texture.height);
        }
        x += g.advance;
        s += length;
    }
    *width = x;
    return s;
}

static int draw_string(lua_State *L)
{
    float x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2);
    const char *align = luaL_optstring(L, 3, "LEFT");
    TextStyle style = text_style(L, 4);
    const char *s = luaL_checkstring(L, 6);
    Color ink = state.color;
    bool center = !strcmp(align, "CENTER") || !strcmp(align, "CENTER_X");
    bool right = !strcmp(align, "RIGHT") || !strcmp(align, "RIGHT_X");
    if (!strcmp(align, "CENTER")) x += state.clip.width / 2;
    if (!strcmp(align, "RIGHT")) x += state.clip.width;
    while (*s) {
        float width = 0, start = x;
        if (center || right) {
            layout_line(L, style, s, (Vector2){0}, &width, INFINITY, NULL);
            start -= center ? width / 2 : width;
        }
        s = layout_line(L, style, s, (Vector2){start, y}, &width, INFINITY, &ink);
        if (*s) ++s;
        y += style.height;
    }
    return 0;
}

static int string_width(lua_State *L)
{
    TextStyle style = text_style(L, 1);
    const char *s = luaL_checkstring(L, 3);
    float longest = 0;
    while (*s) {
        float width;
        s = layout_line(L, style, s, (Vector2){0}, &width, INFINITY, NULL);
        longest = fmaxf(longest, width);
        if (*s) ++s;
    }
    lua_pushinteger(L, (lua_Integer)ceilf(longest));
    return 1;
}

static int cursor_index(lua_State *L)
{
    TextStyle style = text_style(L, 1);
    const char *s = luaL_checkstring(L, 3), *line = s;
    float x = luaL_checknumber(L, 4), y = luaL_checknumber(L, 5);
    while (y >= style.height) {
        const char *next = strchr(line, '\n');
        if (!next) {
            lua_pushinteger(L, strlen(s));
            return 1;
        }
        line = next + 1;
        y -= style.height;
    }
    float width;
    const char *pos = layout_line(L, style, line, (Vector2){0}, &width, x, NULL);
    lua_pushinteger(L, pos - s);
    return 1;
}

static int render_init(lua_State *L)
{
    (void)L;
    return 0;
}

void register_render_api(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"GetScreenSize", get_size}, {"GetScreenScale", get_scale},
        {"GetDPIScaleOverridePercent", get_dpi_override}, {"SetDPIScaleOverridePercent", set_dpi_override},
        {"SetClearColor", set_clear}, {"SetDrawColor", set_color}, {"GetDrawColor", get_color},
        {"SetViewport", set_viewport}, {"SetDrawLayer", set_layer}, {"GetDrawLayer", get_layer},
        {"SetBlendMode", set_blend}, {"DrawImage", draw_image}, {"DrawImageQuad", draw_quad},
        {"DrawString", draw_string}, {"DrawStringWidth", string_width},
        {"DrawStringCursorIndex", cursor_index}, {"StripEscapes", strip_escapes}, {"RenderInit", render_init},
        {NULL, NULL}
    };
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    luaL_register(L, NULL, functions);
    lua_pop(L, 1);
    render_reset();
}

void render_shutdown(void)
{
    free(commands);
    commands = NULL;
    count = capacity = 0;
    dpi_override = 0;
    clear_color = BLACK;
    pob_fonts_shutdown();
}
