#ifndef POB_PLATFORM_H
#define POB_PLATFORM_H

#include <lua.h>

void register_platform_api(lua_State *L);
void register_macos_api(lua_State *L);

#endif
