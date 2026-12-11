#include "images.h"

#include <lauxlib.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <turbojpeg.h>
#include <webp/decode.h>

#define IMAGE_HANDLE "pob.image"

typedef struct ImageTexture {
    Texture2D texture;
    struct ImageTexture *next;
} ImageTexture;

typedef struct {
    ImageTexture *current;
} ImageHandle;

// A DrawImage queued earlier this frame can still reference a released texture.
static ImageTexture *pending_unloads;

void images_flush_unloads(void)
{
    while (pending_unloads) {
        ImageTexture *node = pending_unloads;
        pending_unloads = node->next;
        UnloadTexture(node->texture);
        free(node);
    }
}

static void release_image(ImageHandle *handle)
{
    if (handle->current) {
        handle->current->next = pending_unloads;
        pending_unloads = handle->current;
        handle->current = NULL;
    }
}

static Image allocate_rgba(int width, int height)
{
    if (width <= 0 || height <= 0 || width > INT_MAX / 4 ||
        (uint64_t)width * height * 4 > INT_MAX)
        return (Image){0};
    void *pixels = MemAlloc((unsigned int)width * height * 4);
    if (!pixels) return (Image){0};
    return (Image){pixels, width, height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
}

static Image decode_jpeg(const unsigned char *bytes, size_t size)
{
    Image image = {0};
    tjhandle decoder = tj3Init(TJINIT_DECOMPRESS);
    if (!decoder) return image;
    if (tj3DecompressHeader(decoder, bytes, size) == 0) {
        image = allocate_rgba(tj3Get(decoder, TJPARAM_JPEGWIDTH),
                              tj3Get(decoder, TJPARAM_JPEGHEIGHT));
        if (image.data && tj3Decompress8(decoder, bytes, size, image.data, 0, TJPF_RGBA) < 0) {
            UnloadImage(image);
            image = (Image){0};
        }
    }
    tj3Destroy(decoder);
    return image;
}

static Image decode_webp(const unsigned char *bytes, size_t size)
{
    int width, height;
    if (!WebPGetInfo(bytes, size, &width, &height)) return (Image){0};
    Image image = allocate_rgba(width, height);
    if (image.data && !WebPDecodeRGBAInto(bytes, size, image.data,
                                          (size_t)width * height * 4, width * 4)) {
        UnloadImage(image);
        return (Image){0};
    }
    return image;
}

static Image read_image(const char *path)
{
    int size = 0;
    unsigned char *bytes = LoadFileData(path, &size);
    if (!bytes) return (Image){0};

    Image image;
    if (size >= 12 && !memcmp(bytes, "RIFF", 4) && !memcmp(bytes + 8, "WEBP", 4))
        image = decode_webp(bytes, size);
    else if (size >= 2 && bytes[0] == 0xff && bytes[1] == 0xd8)
        image = decode_jpeg(bytes, size);
    else
        image = LoadImageFromMemory(GetFileExtension(path), bytes, size);
    UnloadFileData(bytes);
    return image;
}

static ImageHandle *check_image(lua_State *L, int index)
{
    return luaL_checkudata(L, index, IMAGE_HANDLE);
}

Texture2D pob_image_texture(lua_State *L, int index, int layer)
{
    if (lua_isnoneornil(L, index)) return (Texture2D){0};
    ImageHandle *handle = check_image(L, index);
    // All bundled tree sheets are single-layer textures with normalized UVs.
    if (!handle->current || layer > 1) return (Texture2D){0};
    return handle->current->texture;
}

static int new_image(lua_State *L)
{
    ImageHandle *handle = lua_newuserdata(L, sizeof(*handle));
    handle->current = NULL;
    luaL_getmetatable(L, IMAGE_HANDLE);
    lua_setmetatable(L, -2);
    return 1;
}

static int image_load(lua_State *L)
{
    ImageHandle *handle = check_image(L, 1);
    const char *path = luaL_checkstring(L, 2);
    bool clamp = false, mipmap = false, nearest = false;
    for (int i = 3; i <= lua_gettop(L); ++i) {
        const char *flag = luaL_optstring(L, i, "");
        if (strcmp(flag, "CLAMP") == 0) clamp = true;
        if (strcmp(flag, "MIPMAP") == 0) mipmap = true;
        if (strcmp(flag, "NEAREST") == 0) nearest = true;
    }

    release_image(handle);
    Image image = read_image(path);
    if (!image.data) {
        TraceLog(LOG_WARNING, "PoB: could not decode image %s", path);
        return 0;
    }
    ImageTexture *node = malloc(sizeof(*node));
    if (!node) {
        UnloadImage(image);
        return luaL_error(L, "out of memory loading %s", path);
    }
    node->texture = LoadTextureFromImage(image);
    UnloadImage(image);
    if (!node->texture.id) {
        free(node);
        TraceLog(LOG_WARNING, "PoB: could not upload image %s", path);
        return 0;
    }
    if (mipmap) GenTextureMipmaps(&node->texture);
    SetTextureFilter(node->texture, nearest ? TEXTURE_FILTER_POINT :
                     (mipmap ? TEXTURE_FILTER_TRILINEAR : TEXTURE_FILTER_BILINEAR));
    SetTextureWrap(node->texture, clamp ? TEXTURE_WRAP_CLAMP : TEXTURE_WRAP_REPEAT);
    node->next = NULL;
    handle->current = node;
    return 0;
}

static int image_unload(lua_State *L)
{
    release_image(check_image(L, 1));
    return 0;
}

static int image_size(lua_State *L)
{
    ImageTexture *node = check_image(L, 1)->current;
    lua_pushinteger(L, node ? node->texture.width : 0);
    lua_pushinteger(L, node ? node->texture.height : 0);
    return 2;
}

static int image_is_valid(lua_State *L)
{
    lua_pushboolean(L, check_image(L, 1)->current != NULL);
    return 1;
}

static int image_is_loading(lua_State *L)
{
    lua_pushboolean(L, false);
    return 1;
}

static int set_loading_priority(lua_State *L)
{
    (void)L;
    return 0;
}

static int get_async_count(lua_State *L)
{
    lua_pushinteger(L, 0);
    return 1;
}

void register_image_api(lua_State *L)
{
    static const luaL_Reg methods[] = {
        {"Load", image_load}, {"Unload", image_unload}, {"__gc", image_unload},
        {"IsValid", image_is_valid}, {"ImageSize", image_size},
        {"IsLoading", image_is_loading}, {"SetLoadingPriority", set_loading_priority},
        {NULL, NULL}
    };
    luaL_newmetatable(L, IMAGE_HANDLE);
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_register(L, NULL, methods);
    lua_pop(L, 1);
    lua_register(L, "NewImageHandle", new_image);
    lua_register(L, "GetAsyncCount", get_async_count);
}
