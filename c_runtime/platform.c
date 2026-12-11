#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <lauxlib.h>
#include <limits.h>
#include <removefile.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define SEARCH_TYPE "pob.fileSearch"

typedef struct {
    DIR *directory;
    bool directories_only;
    const char *name;
    struct stat info;
    char pattern[];
} FileSearch;

static int file_result(lua_State *L, int result)
{
    if (result == 0) {
        lua_pushboolean(L, 1);
        return 1;
    }
    const char *message = strerror(errno);
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

static int make_dir(lua_State *L)
{
    return file_result(L, mkdir(luaL_checkstring(L, 1), 0777));
}

static int remove_dir(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    if (!lua_toboolean(L, 2))
        return file_result(L, rmdir(path));

    struct stat info;
    if (lstat(path, &info) != 0)
        return file_result(L, -1);
    if (!S_ISDIR(info.st_mode)) {
        errno = ENOTDIR;
        return file_result(L, -1);
    }
    return file_result(L, removefile(path, NULL, REMOVEFILE_RECURSIVE));
}

static int set_work_dir(lua_State *L)
{
    return file_result(L, chdir(luaL_checkstring(L, 1)));
}

static int get_work_dir(lua_State *L)
{
    char path[PATH_MAX];
    if (!getcwd(path, sizeof(path)))
        return file_result(L, -1);
    lua_pushstring(L, path);
    return 1;
}

static int get_script_path(lua_State *L)
{
    lua_pushvalue(L, lua_upvalueindex(1));
    return 1;
}

static void close_search(FileSearch *search)
{
    if (search->directory) {
        closedir(search->directory);
        search->directory = NULL;
    }
    search->name = NULL;
}

static int search_gc(lua_State *L)
{
    close_search(luaL_checkudata(L, 1, SEARCH_TYPE));
    return 0;
}

static bool next_match(FileSearch *search)
{
    struct dirent *entry;
    while (search->directory && (entry = readdir(search->directory))) {
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        // A literal build name can contain glob metacharacters such as brackets.
        if (strpbrk(search->pattern, "*?")) {
            if (fnmatch(search->pattern, name, FNM_CASEFOLD | FNM_PERIOD | FNM_NOESCAPE))
                continue;
        } else if (strcasecmp(search->pattern, name)) {
            continue;
        }
        int fd = dirfd(search->directory);
        if (fstatat(fd, name, &search->info, AT_SYMLINK_NOFOLLOW) != 0)
            continue;
        if (S_ISLNK(search->info.st_mode)) {
            // BuildListHelpers recursively visits every returned directory.
            if (search->directories_only || fstatat(fd, name, &search->info, 0) != 0)
                continue;
        }
        if (search->directories_only ? !S_ISDIR(search->info.st_mode) : !S_ISREG(search->info.st_mode))
            continue;
        search->name = name;
        return true;
    }
    close_search(search);
    return false;
}

static int new_file_search(lua_State *L)
{
    const char *spec = luaL_checkstring(L, 1);
    bool directories_only = lua_toboolean(L, 2);
    const char *slash = strrchr(spec, '/');
    const char *pattern = slash ? slash + 1 : spec;
    const char *directory = ".";
    if (slash) {
        lua_pushlstring(L, spec, slash - spec + 1);
        directory = lua_tostring(L, -1);
    }
    size_t length = strlen(pattern) + 1;
    FileSearch *search = lua_newuserdata(L, sizeof(*search) + length);
    *search = (FileSearch){ .directories_only = directories_only };
    memcpy(search->pattern, pattern, length);
    luaL_getmetatable(L, SEARCH_TYPE);
    lua_setmetatable(L, -2);
    search->directory = opendir(directory);
    if (!next_match(search))
        lua_pushnil(L);
    return 1;
}

static int next_file(lua_State *L)
{
    lua_pushboolean(L, next_match(luaL_checkudata(L, 1, SEARCH_TYPE)));
    return 1;
}

static int file_name(lua_State *L)
{
    FileSearch *search = luaL_checkudata(L, 1, SEARCH_TYPE);
    lua_pushstring(L, search->name);
    return 1;
}

static int file_size(lua_State *L)
{
    FileSearch *search = luaL_checkudata(L, 1, SEARCH_TYPE);
    if (!search->name) return 0;
    lua_pushnumber(L, (lua_Number)search->info.st_size);
    return 1;
}

static int file_modified(lua_State *L)
{
    FileSearch *search = luaL_checkudata(L, 1, SEARCH_TYPE);
    if (!search->name) return 0;
    lua_pushnumber(L, (lua_Number)search->info.st_mtime);
    return 1;
}

static int zlib_transform(lua_State *L, bool compress)
{
    size_t size;
    const char *data = luaL_checklstring(L, 1, &size);
    luaL_argcheck(L, size <= UINT_MAX, 1, "input too large");

    z_stream stream = { 0 };
    stream.next_in = (Bytef *)data;
    stream.avail_in = (uInt)size;
    int status = compress
        ? deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, lua_toboolean(L, 2) ? 31 : 15, 8, Z_DEFAULT_STRATEGY)
        : inflateInit2(&stream, 15 + 32); // Accept both zlib and gzip.

    if (status == Z_OK) {
        luaL_Buffer output;
        luaL_buffinit(L, &output);
        do {
            stream.next_out = (Bytef *)luaL_prepbuffer(&output);
            stream.avail_out = LUAL_BUFFERSIZE;
            status = compress ? deflate(&stream, Z_FINISH) : inflate(&stream, Z_NO_FLUSH);
            luaL_addsize(&output, LUAL_BUFFERSIZE - stream.avail_out);
        } while (status == Z_OK);
        if (compress)
            deflateEnd(&stream);
        else
            inflateEnd(&stream);
        if (status == Z_STREAM_END) {
            luaL_pushresult(&output);
            return 1;
        }
    }
    lua_pushnil(L);
    lua_pushstring(L, zError(status));
    return 2;
}

static int compress_data(lua_State *L) { return zlib_transform(L, true); }
static int decompress_data(lua_State *L) { return zlib_transform(L, false); }

void register_platform_api(lua_State *L)
{
    const luaL_Reg search_methods[] = {
        {"__gc", search_gc}, {"NextFile", next_file}, {"GetFileName", file_name},
        {"GetFileSize", file_size}, {"GetFileModifiedTime", file_modified}, {NULL, NULL}
    };
    luaL_newmetatable(L, SEARCH_TYPE);
    luaL_register(L, NULL, search_methods);
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    if (get_work_dir(L) != 1)
        luaL_error(L, "cannot resolve script directory: %s", lua_tostring(L, -1));
    lua_pushcclosure(L, get_script_path, 1);
    lua_setglobal(L, "GetScriptPath");
    lua_register(L, "GetWorkDir", get_work_dir);
    lua_register(L, "SetWorkDir", set_work_dir);
    lua_register(L, "MakeDir", make_dir);
    lua_register(L, "RemoveDir", remove_dir);
    lua_register(L, "NewFileSearch", new_file_search);
    lua_register(L, "Deflate", compress_data);
    lua_register(L, "Inflate", decompress_data);
}
