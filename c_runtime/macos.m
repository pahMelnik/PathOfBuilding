#import <AppKit/AppKit.h>
#include "platform.h"
#include <lauxlib.h>

static int open_url(lua_State *L)
{
    const char *address = luaL_checkstring(L, 1);
    @autoreleasepool {
        NSString *text = [NSString stringWithUTF8String:address];
        NSURL *url = text ? [NSURL URLWithString:text] : nil;
        if (url && [[NSWorkspace sharedWorkspace] openURL:url])
            return 0;
    }
    lua_pushliteral(L, "Could not open URL");
    return 1;
}

void register_macos_api(lua_State *L)
{
    lua_register(L, "OpenURL", open_url);
}
