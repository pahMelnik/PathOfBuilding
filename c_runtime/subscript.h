#ifndef POB_SUBSCRIPT_H
#define POB_SUBSCRIPT_H

#include <lua.h>

void register_subscript_api(lua_State *L);
void poll_subscripts(lua_State *L);
void close_subscripts(void);

#endif
