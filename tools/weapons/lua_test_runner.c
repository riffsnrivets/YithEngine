/* Standalone Lua 5.4 test host; never links or starts the engine. */
#include <stdio.h>
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
static int require_script(lua_State *L) {
 const char *name=luaL_checkstring(L,1); char path[512];
 size_t i;
 if (!*name || strlen(name)>32) return luaL_error(L,"invalid module");
 for(i=0;name[i];i++) if(!((name[i]>='a'&&name[i]<='z') ||
   (name[i]>='0'&&name[i]<='9') || name[i]=='_')) return luaL_error(L,"invalid module");
 lua_getfield(L,LUA_REGISTRYINDEX,name);
 if (!lua_isnil(L,-1)) return 1;
 lua_pop(L,1);
 snprintf(path,sizeof(path),"scripts/server/%s.lua",name);
 if(luaL_loadfilex(L,path,"t") || lua_pcall(L,0,1,0)) return lua_error(L);
 lua_pushvalue(L,-1); lua_setfield(L,LUA_REGISTRYINDEX,name); return 1;
}
int main(int argc, char **argv) {
 lua_State *L=luaL_newstate(); int result;
 if(!L) return 2;
 luaL_requiref(L,"_G",luaopen_base,1); lua_pop(L,1);
 luaL_requiref(L,"table",luaopen_table,1); lua_pop(L,1);
 luaL_requiref(L,"string",luaopen_string,1); lua_pop(L,1);
 luaL_requiref(L,"math",luaopen_math,1); lua_pop(L,1);
 lua_pushnil(L); lua_setglobal(L,"load");
 lua_pushnil(L); lua_setglobal(L,"loadfile");
 lua_pushnil(L); lua_setglobal(L,"dofile");
 lua_getglobal(L,"string"); lua_pushnil(L); lua_setfield(L,-2,"dump"); lua_pop(L,1);
 lua_pushcfunction(L,require_script); lua_setglobal(L,"require");
 result=luaL_loadfilex(L,"scripts/client/main.lua","t") || lua_pcall(L,0,1,0);
 if(!result) lua_setglobal(L,"TEST_CLIENT");
 if(!result) result=luaL_loadfilex(L,argc>1 ? argv[1] : "test_weapons.lua","t") || lua_pcall(L,0,0,0);
 if(result) fprintf(stderr,"%s\n",lua_tostring(L,-1));
 lua_close(L); return result ? 1 : 0;
}
