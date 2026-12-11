#ifndef POB_IMAGES_H
#define POB_IMAGES_H

#include <lua.h>
#include <raylib.h>

void register_image_api(lua_State *L);
Texture2D pob_image_texture(lua_State *L, int index, int layer);
// Call after EndDrawing, and after lua_close while the GPU context is alive.
void images_flush_unloads(void);

#endif
