#include "input.h"
#include "render.h"
#include "runtime.h"
#include <lauxlib.h>
#include <raylib.h>
#include <math.h>
#include <string.h>

typedef struct {
    int code;
    const char *name;
} Key;

static const Key special_keys[] = {
    {KEY_ESCAPE, "ESCAPE"}, {KEY_ENTER, "RETURN"}, {KEY_KP_ENTER, "RETURN"},
    {KEY_TAB, "TAB"}, {KEY_BACKSPACE, "BACK"}, {KEY_SPACE, "SPACE"},
    {KEY_DELETE, "DELETE"}, {KEY_INSERT, "INSERT"}, {KEY_LEFT, "LEFT"},
    {KEY_RIGHT, "RIGHT"}, {KEY_UP, "UP"}, {KEY_DOWN, "DOWN"},
    {KEY_HOME, "HOME"}, {KEY_END, "END"}, {KEY_PAGE_UP, "PAGEUP"},
    {KEY_PAGE_DOWN, "PAGEDOWN"}, {KEY_PRINT_SCREEN, "PRINTSCREEN"},
    {KEY_PAUSE, "PAUSE"}, {KEY_LEFT_SHIFT, "SHIFT"}, {KEY_RIGHT_SHIFT, "SHIFT"},
    {KEY_LEFT_ALT, "ALT"}, {KEY_RIGHT_ALT, "ALT"}, {KEY_LEFT_CONTROL, "CTRL"},
    {KEY_RIGHT_CONTROL, "CTRL"}, {KEY_LEFT_SUPER, "CTRL"}, {KEY_RIGHT_SUPER, "CTRL"},
    {KEY_KP_ADD, "+"}, {KEY_KP_SUBTRACT, "-"}, {KEY_KP_DECIMAL, "."},
    {KEY_KP_DIVIDE, "/"}, {KEY_KP_MULTIPLY, "*"}, {KEY_KP_EQUAL, "="}
};
static const char *const function_keys[] = {
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"
};
static const Key buttons[] = {
    {MOUSE_BUTTON_LEFT, "LEFTBUTTON"}, {MOUSE_BUTTON_RIGHT, "RIGHTBUTTON"},
    {MOUSE_BUTTON_MIDDLE, "MIDDLEBUTTON"}, {MOUSE_BUTTON_SIDE, "MOUSE4"},
    {MOUSE_BUTTON_EXTRA, "MOUSE5"}
};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static float wheel_remainder;
static int last_button;
static double last_press;
static Vector2 last_position;

static const char *key_name(int key, char printable[2])
{
    if (key >= KEY_F1 && key <= KEY_F12) return function_keys[key - KEY_F1];
    if (key >= KEY_KP_0 && key <= KEY_KP_9) key = KEY_ZERO + key - KEY_KP_0;
    if (key > KEY_SPACE && key <= KEY_GRAVE) {
        printable[0] = (char)(key >= KEY_A && key <= KEY_Z ? key + 'a' - 'A' : key);
        printable[1] = '\0';
        return printable;
    }
    for (size_t i = 0; i < COUNT(special_keys); ++i) {
        if (special_keys[i].code == key) return special_keys[i].name;
    }
    return NULL;
}

static int key_down(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    bool down = false;
    for (size_t i = 0; i < COUNT(buttons); ++i) {
        if (strcmp(name, buttons[i].name) == 0) down = IsMouseButtonDown(buttons[i].code);
    }
    if (name[0] && !name[1]) {
        int key = (unsigned char)name[0];
        if (key >= 'a' && key <= 'z') key += 'A' - 'a';
        if (key >= KEY_SPACE && key <= KEY_GRAVE) down = IsKeyDown(key);
        if (key >= '0' && key <= '9') down |= IsKeyDown(KEY_KP_0 + key - '0');
    }
    for (size_t i = 0; i < COUNT(special_keys); ++i) {
        if (strcmp(name, special_keys[i].name) == 0) down |= IsKeyDown(special_keys[i].code);
    }
    for (size_t i = 0; i < COUNT(function_keys); ++i)
        if (strcmp(name, function_keys[i]) == 0) down = IsKeyDown(KEY_F1 + (int)i);
    lua_pushboolean(L, down);
    return 1;
}

static bool key_event(lua_State *L, const char *name, bool down, bool double_click)
{
    lua_pushstring(L, name);
    if (down) lua_pushboolean(L, double_click);
    return pob_callback(L, down ? "OnKeyDown" : "OnKeyUp", down ? 2 : 1, 0);
}

bool poll_input(lua_State *L)
{
    for (int key = KEY_SPACE; key <= KEY_KB_MENU; ++key) {
        bool down = IsKeyPressed(key) || IsKeyPressedRepeat(key);
        bool up = IsKeyReleased(key);
        if (!down && !up) continue;
        char printable[2];
        const char *name = key_name(key, printable);
        if (name && down && !key_event(L, name, true, false)) return false;
        if (name && up && !key_event(L, name, false, false)) return false;
    }
    for (int c; (c = GetCharPressed()) != 0;) {
        int size;
        const char *text = CodepointToUTF8(c, &size);
        lua_pushlstring(L, text, (size_t)size);
        if (!pob_callback(L, "OnChar", 1, 0)) return false;
    }
    for (size_t i = 0; i < COUNT(buttons); ++i) {
        int button = buttons[i].code;
        if (IsMouseButtonPressed(button)) {
            Vector2 pos = GetMousePosition();
            double now = GetTime();
            bool twice = button == last_button && now - last_press <= 0.5 &&
                fabsf(pos.x - last_position.x) <= 5 && fabsf(pos.y - last_position.y) <= 5;
            if (!key_event(L, buttons[i].name, true, twice)) return false;
            last_press = now;
            last_position = pos;
            last_button = twice ? -1 : button;
        }
        if (IsMouseButtonReleased(button) && !key_event(L, buttons[i].name, false, false)) return false;
    }
    wheel_remainder += GetMouseWheelMoveV().y;
    while (fabsf(wheel_remainder) >= 1) {
        bool up = wheel_remainder > 0;
        const char *name = up ? "WHEELUP" : "WHEELDOWN";
        if (!key_event(L, name, true, false) || !key_event(L, name, false, false)) return false;
        wheel_remainder += up ? -1 : 1;
    }
    return true;
}

static int cursor_pos(lua_State *L)
{
    Vector2 pos = GetMousePosition();
    lua_pushnumber(L, pos.x / render_scale());
    lua_pushnumber(L, pos.y / render_scale());
    return 2;
}

static int set_cursor(lua_State *L)
{
    SetMousePosition((int)lround(luaL_checknumber(L, 1) * render_scale()),
                     (int)lround(luaL_checknumber(L, 2) * render_scale()));
    return 0;
}

static int show_cursor(lua_State *L)
{
    if (lua_toboolean(L, 1)) ShowCursor(); else HideCursor();
    return 0;
}

static int copy(lua_State *L)
{
    SetClipboardText(luaL_checkstring(L, 1));
    return 0;
}

static int paste(lua_State *L)
{
    lua_pushstring(L, GetClipboardText());
    return 1;
}

void register_input_api(lua_State *L)
{
    last_button = -1;
    wheel_remainder = 0;
    lua_register(L, "GetCursorPos", cursor_pos);
    lua_register(L, "SetCursorPos", set_cursor);
    lua_register(L, "ShowCursor", show_cursor);
    lua_register(L, "IsKeyDown", key_down);
    lua_register(L, "Copy", copy);
    lua_register(L, "Paste", paste);
}
