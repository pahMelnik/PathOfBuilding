#ifndef POB_RENDER_H
#define POB_RENDER_H

#include <lua.h>

void register_render_api(lua_State *L);
void render_reset(void);
void render_frame(void);
void render_shutdown(void);
float render_scale(void);

#endif
