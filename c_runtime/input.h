#ifndef POB_INPUT_H
#define POB_INPUT_H

#include <stdbool.h>
#include <lua.h>

void register_input_api(lua_State *L);
bool poll_input(lua_State *L);

#endif
