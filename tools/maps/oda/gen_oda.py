#!/usr/bin/env python3
"""Write oda1.map and oda2.map, the two small levels of sdk/example_lua's game.

    py -3 gen_oda.py        then build_map.cmd (ericw-tools)

Each level is one closed room, 896 x 320 x 160 units, seen along +x: start, enemy, pickups, exit.
Everything a script or a player has to reach stands on the line y = 0.
Textures: ../zero_test1/zero_test1.wad (all of them our own).
"""
from pathlib import Path

HERE = Path(__file__).resolve().parent
X0, X1, Y, H, W = -448, 448, 160, 160, 16       # inside walls, height, wall thickness


def box(a, b, side, top=None, bottom=None):
    """Axis-aligned brush from corner a to corner b (Quake's standard map format)."""
    (x0, y0, z0), (x1, y1, z1) = a, b
    planes = [((x0, y0, z0), (x0, y0 + 1, z0), (x0, y0, z0 + 1), side),
              ((x0, y0, z0), (x0, y0, z0 + 1), (x0 + 1, y0, z0), side),
              ((x0, y0, z0), (x0 + 1, y0, z0), (x0, y0 + 1, z0), bottom or side),
              ((x1, y1, z1), (x1, y1 + 1, z1), (x1 + 1, y1, z1), top or side),
              ((x1, y1, z1), (x1 + 1, y1, z1), (x1, y1, z1 + 1), side),
              ((x1, y1, z1), (x1, y1, z1 + 1), (x1, y1 + 1, z1), side)]
    return '{\n%s}\n' % ''.join('( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s 0 0 0 1 1\n' % (*p, *q, *r, t)
                                for p, q, r, t in planes)


def entity(classname, origin=None, **keys):
    if origin:
        keys['origin'] = '%d %d %d' % origin
    return '{\n"classname" "%s"\n%s}\n' % (classname, ''.join('"%s" "%s"\n' % kv for kv in keys.items()))


def room(title, wall, floor, ceiling, trim, brushes, entities):
    walls = [box((X0 - W, -Y - W, -W), (X1 + W, Y + W, 0), wall, top=floor),
             box((X0 - W, -Y - W, H), (X1 + W, Y + W, H + W), wall, bottom=ceiling),
             box((X0 - W, -Y - W, 0), (X0, Y + W, H), wall), box((X1, -Y - W, 0), (X1 + W, Y + W, H), wall),
             box((X0, -Y - W, 0), (X1, -Y, H), wall), box((X0, Y, 0), (X1, Y + W, H), wall)]
    # frame around the exit in the end wall
    walls += [box((X1 - 16, -64, 0), (X1, -48, 112), trim), box((X1 - 16, 48, 0), (X1, 64, 112), trim),
              box((X1 - 16, -64, 112), (X1, 64, 128), trim)]
    world = '{\n"classname" "worldspawn"\n"wad" "../zero_test1/zero_test1.wad"\n"message" "%s"\n' \
            '"worldtype" "2"\n"_minlight" "28"\n%s}\n' % (title, ''.join(walls + brushes))
    return '// Written by gen_oda.py. Game: Quake, format: Standard\n' + world + ''.join(entities)


def pillar(x, y, texture):
    return box((x - 24, y - 24, 0), (x + 24, y + 24, H), texture)


def lamp(x, y, z, light, colour):
    return entity('light', (x, y, z), light=str(light), _color=colour)


def lamps(light, colour):
    """Two rows along the side walls, well below the ceiling: one row in the middle, close under the
    ceiling, left the corners at half the brightness of the floor."""
    return [lamp(x, y, 104, light, colour) for x in (-368, -208, 0, 128, 272) for y in (-64, 64)]


ODA1 = room('Oda 1', 'concrete', 'tile_bge', 'ceil_tile', 'hazard',
            [pillar(-96, 112, 'brick_dk'), pillar(-96, -112, 'brick_dk'),
             pillar(224, 112, 'brick_dk'), pillar(224, -112, 'brick_dk')],
            [entity('info_player_start', (-384, 0, 32), angle='0'),
             entity('monster_soldier_lua', (-32, 0, 32), angle='0'),      # looks away: the axe gets its chance
             entity('weapon_pistol', (128, 0, 0)),
             entity('item_medkit', (272, 0, 0)),
             entity('lua_exit', (408, 0, 0), target='oda2'),
             *lamps(200, '1 0.95 0.84'), lamp(400, 0, 104, 300, '0.4 1 0.5')])

ODA2 = room('Oda 2', 'brick_dk', 'asphalt', 'ceil_tile', 'zt_door',
            [box((-32, 64, 0), (32, 160, 64), 'container_b'), box((-32, -160, 0), (32, -64, 64), 'container_r')],
            [entity('info_player_start', (-384, 0, 32), angle='0'),
             entity('ammo_pistol', (-256, 0, 0)),
             entity('monster_soldier_lua', (256, 0, 32), angle='180'),
             entity('lua_exit', (408, 0, 0)),                              # no target: the game ends here
             *lamps(205, '0.6 0.75 1'), lamp(400, 0, 104, 300, '1 0.5 0.25')])

for name, text in (('oda1', ODA1), ('oda2', ODA2)):
    (HERE / (name + '.map')).write_text(text, newline='\n')
    print(name + '.map')
