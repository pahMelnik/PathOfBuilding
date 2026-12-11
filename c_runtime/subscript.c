#include "subscript.h"
#include "runtime.h"

#include <lauxlib.h>
#include <lualib.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef struct SubCall {
    struct SubCall *next;
    const char *name;
    char argument[];
} SubCall;

typedef struct SubScript {
    struct SubScript *next;
    lua_State *lua;
    lua_Integer id;
    pthread_mutex_t lock;
    SubCall *first_call;
    SubCall *last_call;
    atomic_int owners;
    bool finished;
    bool failed;
    bool aborted;
} SubScript;

static SubScript *jobs;
static lua_Integer next_id;

static void release_job(SubScript *job)
{
    // A detached worker may outlive an application restart.
    if (atomic_fetch_sub(&job->owners, 1) != 1)
        return;
    while (job->first_call) {
        SubCall *call = job->first_call;
        job->first_call = call->next;
        free(call);
    }
    lua_close(job->lua);
    pthread_mutex_destroy(&job->lock);
    free(job);
}

static bool copy_value(lua_State *from, int index, lua_State *to)
{
    switch (lua_type(from, index)) {
    case LUA_TNIL:
        lua_pushnil(to);
        return true;
    case LUA_TBOOLEAN:
        lua_pushboolean(to, lua_toboolean(from, index));
        return true;
    case LUA_TNUMBER:
        lua_pushnumber(to, lua_tonumber(from, index));
        return true;
    case LUA_TSTRING: {
        size_t length;
        const char *value = lua_tolstring(from, index, &length);
        lua_pushlstring(to, value, length);
        return true;
    }
    default:
        return false;
    }
}

static int queue_call(lua_State *L)
{
    SubScript *job = lua_touserdata(L, lua_upvalueindex(1));
    const char *name = lua_toboolean(L, lua_upvalueindex(2)) ? "Copy" : "OpenURL";
    const char *argument = luaL_checkstring(L, 1);
    size_t length = strlen(argument) + 1;
    SubCall *call = malloc(sizeof(*call) + length);
    if (!call)
        return luaL_error(L, "cannot queue %s", name);
    *call = (SubCall){ .name = name };
    memcpy(call->argument, argument, length);

    pthread_mutex_lock(&job->lock);
    if (job->last_call)
        job->last_call->next = call;
    else
        job->first_call = call;
    job->last_call = call;
    pthread_mutex_unlock(&job->lock);
    return 0;
}

static void *run_job(void *data)
{
    SubScript *job = data;
    lua_State *L = job->lua;
    job->failed = lua_pcall(L, lua_gettop(L) - 1, LUA_MULTRET, 0) != 0;
    pthread_mutex_lock(&job->lock);
    job->finished = true;
    pthread_mutex_unlock(&job->lock);
    release_job(job);
    return NULL;
}

static int launch_subscript(lua_State *L)
{
    size_t length;
    const char *script = luaL_checklstring(L, 1, &length);
    const char *host_functions = luaL_checkstring(L, 2);
    const char *callbacks = luaL_checkstring(L, 3);
    if (*host_functions) {
        lua_pushnil(L);
        lua_pushliteral(L, "native functions in background scripts are unavailable");
        return 2;
    }

    const char *error = "cannot start background script";
    SubScript *job = calloc(1, sizeof(*job));
    if (!job)
        goto fail;
    job->lua = luaL_newstate();
    if (!job->lua || pthread_mutex_init(&job->lock, NULL) != 0) {
        if (job->lua)
            lua_close(job->lua);
        free(job);
        goto fail;
    }
    atomic_init(&job->owners, 1);
    lua_State *worker = job->lua;
    luaL_openlibs(worker);

    lua_getglobal(L, "package");
    lua_getglobal(worker, "package");
    lua_getfield(L, -1, "path");
    copy_value(L, -1, worker);
    lua_setfield(worker, -2, "path");
    lua_pop(L, 1);
    lua_getfield(L, -1, "cpath");
    copy_value(L, -1, worker);
    lua_setfield(worker, -2, "cpath");
    lua_pop(L, 2);
    lua_pop(worker, 1);

    for (const char *name = callbacks; *name;) {
        size_t size = strcspn(name, ",");
        if (size == 9 && strncmp(name, "ConPrintf", size) == 0) {
            if (luaL_dostring(worker, "function ConPrintf(fmt, ...) print(string.format(fmt, ...)) end"))
                goto lua_error;
        } else if ((size == 4 && strncmp(name, "Copy", size) == 0) ||
                   (size == 7 && strncmp(name, "OpenURL", size) == 0)) {
            const char *function = size == 4 ? "Copy" : "OpenURL";
            lua_pushlightuserdata(worker, job);
            lua_pushboolean(worker, size == 4);
            lua_pushcclosure(worker, queue_call, 2);
            lua_setglobal(worker, function);
        }
        name += size;
        if (*name == ',')
            ++name;
    }

    if (luaL_loadbuffer(worker, script, length, "background script") != 0)
        goto lua_error;
    int argc = lua_gettop(L) - 3;
    if (!lua_checkstack(worker, argc))
        goto release;
    for (int i = 4; i <= argc + 3; ++i) {
        if (!copy_value(L, i, worker)) {
            error = "invalid background script argument";
            goto release;
        }
    }

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        goto release;
    int status = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (status == 0) {
        pthread_t thread;
        atomic_store(&job->owners, 2);
        status = pthread_create(&thread, &attr, run_job, job);
        if (status != 0)
            atomic_store(&job->owners, 1);
    }
    pthread_attr_destroy(&attr);
    if (status != 0)
        goto release;

    job->id = ++next_id;
    job->next = jobs;
    jobs = job;
    lua_pushinteger(L, job->id);
    return 1;

lua_error:
    lua_pushnil(L);
    lua_pushstring(L, lua_tostring(worker, -1));
    release_job(job);
    return 2;
release:
    release_job(job);
fail:
    lua_pushnil(L);
    lua_pushstring(L, error);
    return 2;
}

static SubScript *find_job(lua_State *L)
{
    lua_Integer id = luaL_checkinteger(L, 1);
    for (SubScript *job = jobs; job; job = job->next) {
        if (job->id == id)
            return job;
    }
    return NULL;
}

static int abort_subscript(lua_State *L)
{
    SubScript *job = find_job(L);
    if (job)
        job->aborted = true;
    return 0;
}

static int is_subscript_running(lua_State *L)
{
    SubScript *job = find_job(L);
    lua_pushboolean(L, job && !job->aborted);
    return 1;
}

static void finish_job(lua_State *L, SubScript *job)
{
    lua_State *worker = job->lua;
    int count = lua_gettop(worker);
    lua_pushinteger(L, job->id);
    if (!job->failed && lua_checkstack(L, count)) {
        for (int i = 1; i <= count; ++i) {
            if (!copy_value(worker, i, L))
                lua_pushnil(L);
        }
        pob_callback(L, "OnSubFinished", count + 1, 0);
    } else {
        const char *error = job->failed ? lua_tostring(worker, -1) : NULL;
        lua_pushstring(L, error ? error : "background script failed");
        pob_callback(L, "OnSubError", 2, 0);
    }
}

void poll_subscripts(lua_State *L)
{
    for (SubScript **link = &jobs; *link;) {
        SubScript *job = *link;
        pthread_mutex_lock(&job->lock);
        bool finished = job->finished;
        SubCall *call = job->first_call;
        job->first_call = job->last_call = NULL;
        pthread_mutex_unlock(&job->lock);

        if (finished)
            *link = job->next;
        while (call) {
            SubCall *next = call->next;
            if (!job->aborted) {
                lua_pushstring(L, call->name);
                lua_pushstring(L, call->argument);
                pob_callback(L, "OnSubCall", 2, 0);
            }
            free(call);
            call = next;
        }

        if (finished) {
            if (!job->aborted)
                finish_job(L, job);
            release_job(job);
        } else {
            link = &job->next;
        }
    }
}

void close_subscripts(void)
{
    while (jobs) {
        SubScript *job = jobs;
        jobs = job->next;
        release_job(job);
    }
}

void register_subscript_api(lua_State *L)
{
    lua_register(L, "LaunchSubScript", launch_subscript);
    lua_register(L, "AbortSubScript", abort_subscript);
    lua_register(L, "IsSubScriptRunning", is_subscript_running);
}
