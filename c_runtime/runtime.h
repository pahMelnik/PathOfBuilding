#ifndef POB_RUNTIME_H
#define POB_RUNTIME_H

#include <stdbool.h>
#include <lua.h>

/* Consume the arguments already on the stack. Leave results on success. */
bool pob_callback(lua_State *L, const char *name, int nargs, int results);

#endif
