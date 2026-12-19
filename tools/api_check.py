#!/usr/bin/env python3
"""api_check: the Lua API document must match the engine.

Every function the engine registers for Lua (server table and client
table, both called `engine`) and every `game.<hook>` the engine calls must
appear in sdk/LUA_API.md as `engine.<name>` / `game.<hook>`; and the
document must not name an `engine.` or `game.` entry the engine lacks.
Exit 0 = in step, 1 = drift, 2 = files missing.
    py -3 tools/api_check.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = {"server": "Quake/zero_game_lua.c", "client": "Quake/zero_cl_lua.c"}
TABLES = {"server": "zl_engine_funcs", "client": "zc_funcs"}
HOOK = re.compile(r'Hook\s*\(\s*(?:NULL\s*,\s*)?"([a-z_]+)"')
ENTRY = re.compile(r'\{\s*"([a-z_][a-z0-9_]*)"\s*,')
DOCREF = re.compile(r'\b(engine|game)\.([a-z_][a-z0-9_]*)')


def registered(text, table):
    m = re.search(r'luaL_Reg\s+' + table + r'\s*\[\s*\]\s*=\s*\{(.*?)\{\s*NULL', text, re.S)
    return set(ENTRY.findall(m.group(1))) if m else set()


def engine_api(root):
    funcs, hooks = set(), set()
    for side, rel in SOURCES.items():
        with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        got = registered(text, TABLES[side])
        if not got:
            raise SystemExit("api_check: no luaL_Reg %s in %s" % (TABLES[side], rel))
        funcs |= got
        hooks |= set(HOOK.findall(text))
    return funcs, hooks


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    root = argv[0] if argv else ROOT
    doc = os.path.join(root, "sdk", "LUA_API.md")
    if not os.path.exists(doc):
        print("api_check: %s yok" % doc)
        return 2
    funcs, hooks = engine_api(root)
    with open(doc, encoding="utf-8") as fh:
        refs = set(DOCREF.findall(fh.read()))
    said_f = {n for t, n in refs if t == "engine"}
    said_h = {n for t, n in refs if t == "game"}
    problems = ["belgede yok: engine.%s" % n for n in sorted(funcs - said_f)]
    problems += ["belgede yok: game.%s" % n for n in sorted(hooks - said_h)]
    problems += ["motorda yok: engine.%s" % n for n in sorted(said_f - funcs)]
    problems += ["motorda yok: game.%s" % n for n in sorted(said_h - hooks)]
    for p in problems:
        print("API: " + p)
    print("api_check: %d islev, %d kanca, %d sorun" % (len(funcs), len(hooks), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
