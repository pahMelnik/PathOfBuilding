#include "runtime.h"
#include "images.h"
#include "input.h"
#include "platform.h"
#include "render.h"
#include "subscript.h"
#include <lauxlib.h>
#include <lualib.h>
#include <raylib.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char callbacks[] = "pob.callbacks";
static const char main_object[] = "pob.main";
static bool exit_requested, restart_requested;

static int set_callback(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    luaL_argcheck(L, lua_isfunction(L, 2) || lua_isnoneornil(L, 2), 2, "expected function or nil");
    lua_settop(L, 2);
    lua_getfield(L, LUA_REGISTRYINDEX, callbacks);
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, name);
    return 0;
}

static int get_callback(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, callbacks);
    lua_getfield(L, -1, name);
    return 1;
}

static int set_main_object(lua_State *L)
{
    lua_settop(L, 1);
    luaL_argcheck(L, lua_istable(L, 1) || lua_isnil(L, 1), 1, "expected table or nil");
    lua_setfield(L, LUA_REGISTRYINDEX, main_object);
    return 0;
}

static int traceback(lua_State *L)
{
    luaL_traceback(L, L, lua_tostring(L, 1), 1);
    return 1;
}

bool pob_callback(lua_State *L, const char *name, int nargs, int results)
{
    int first = lua_gettop(L) - nargs + 1;
    lua_getfield(L, LUA_REGISTRYINDEX, callbacks);
    lua_getfield(L, -1, name);
    lua_remove(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_insert(L, first);
    } else {
        lua_pop(L, 1);
        lua_getfield(L, LUA_REGISTRYINDEX, main_object);
        if (lua_istable(L, -1)) lua_getfield(L, -1, name);
        if (!lua_isfunction(L, -1)) {
            lua_settop(L, first - 1);
            for (int i = 0; i < results; ++i) lua_pushnil(L);
            return true;
        }
        lua_insert(L, first);
        lua_insert(L, first + 1); /* receiver before the original arguments */
        ++nargs;
    }
    lua_pushcfunction(L, traceback);
    lua_insert(L, first);
    if (lua_pcall(L, nargs, results, first) != 0) {
        fprintf(stderr, "%s: %s\n", name, lua_tostring(L, -1));
        lua_settop(L, first - 1);
        return false;
    }
    lua_remove(L, first);
    return true;
}

static int time_millis(lua_State *L)
{
    lua_pushnumber(L, (lua_Number)(unsigned long long)(GetTime() * 1000));
    return 1;
}

static int window_title(lua_State *L)
{
    SetWindowTitle(luaL_checkstring(L, 1));
    return 0;
}

static int foreground(lua_State *L)
{
    (void)L;
    SetWindowFocused();
    return 0;
}

static int request_exit(lua_State *L)
{
    if (lua_isstring(L, 1)) fprintf(stderr, "%s\n", lua_tostring(L, 1));
    exit_requested = true;
    return 0;
}

static int request_restart(lua_State *L)
{
    (void)L;
    restart_requested = true;
    return 0;
}

static void register_host(lua_State *L)
{
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, callbacks);
    lua_register(L, "SetCallback", set_callback);
    lua_register(L, "GetCallback", get_callback);
    lua_register(L, "SetMainObject", set_main_object);
    lua_register(L, "GetTime", time_millis);
    lua_register(L, "SetWindowTitle", window_title);
    lua_register(L, "SetForeground", foreground);
    lua_register(L, "Exit", request_exit);
    lua_register(L, "Restart", request_restart);
    register_input_api(L);
    register_platform_api(L);
    register_macos_api(L);
    register_subscript_api(L);
    register_image_api(L);
    register_render_api(L);
}

static bool run_file(lua_State *L, const char *file)
{
    int status = luaL_loadfile(L, file);
    if (status == 0) status = lua_pcall(L, 0, 0, 0);
    if (status == 0) return true;
    fprintf(stderr, "%s: %s\n", file, lua_tostring(L, -1));
    lua_pop(L, 1);
    return false;
}

static bool run_application(void)
{
    lua_State *L = luaL_newstate();
    if (!L) return false;
    luaL_openlibs(L);
    register_host(L);
    bool ok = run_file(L, POB_ROOT "/c_runtime/bootstrap.lua") &&
              run_file(L, "Launch.lua") && pob_callback(L, "OnInit", 0, 0);
    while (ok && !exit_requested && !restart_requested) {
        if (WindowShouldClose()) {
            ok = pob_callback(L, "CanExit", 0, 1);
            if (!ok) break;
            bool close = lua_toboolean(L, -1);
            lua_pop(L, 1);
            if (close) break;
        }
        render_reset();
        poll_subscripts(L);
        ok = poll_input(L) && pob_callback(L, "OnFrame", 0, 0);
        BeginDrawing();
        render_frame();
        EndDrawing();
        images_flush_unloads();
    }
    if (ok) ok = pob_callback(L, "OnExit", 0, 0);
    close_subscripts();
    render_shutdown();
    lua_close(L);
    images_flush_unloads();
    return ok;
}

int main(void)
{
    if (chdir(POB_ROOT "/src") != 0) {
        perror(POB_ROOT "/src");
        return EXIT_FAILURE;
    }
    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
    InitWindow(1280, 800, "Path of Building");
    if (!IsWindowReady()) {
        fprintf(stderr, "Could not open the raylib window\n");
        return EXIT_FAILURE;
    }
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    bool ok;
    do {
        exit_requested = restart_requested = false;
        ok = run_application();
    } while (ok && restart_requested && !exit_requested);
    CloseWindow();
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
