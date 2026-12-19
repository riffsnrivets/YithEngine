#!/usr/bin/env python3
"""Write oda1.map and oda2.map, the two levels of sdk/example_lua's game.

    py -3 gen_oda.py        then build_map.cmd (ericw-tools)

A level is a list of rooms: boxes of air, corridors and door openings included. shell() puts walls,
floors and ceilings around them, so a level cannot leak; two rooms that share a side are one space.
Walls between rooms are W thick. Everything else (pillars, crates, doors, lamps) is added by hand.
Textures: ../zero_test1/zero_test1.wad (all of them our own).
"""
from itertools import product
from pathlib import Path

HERE = Path(__file__).resolve().parent
W = 16                                          # wall thickness
DOOR = 112                                      # height of every door opening


# --- map file -------------------------------------------------------------------------------------

def box(a, b, side, top=None, bottom=None, faces=None):
    """Axis-aligned brush from corner a to corner b (Quake's standard map format).
    faces: textures in the order -x -y -z +z +y +x, in place of side/top/bottom."""
    (x0, y0, z0), (x1, y1, z1) = a, b
    f = faces or (side, side, bottom or side, top or side, side, side)
    planes = [((x0, y0, z0), (x0, y0 + 1, z0), (x0, y0, z0 + 1)), ((x0, y0, z0), (x0, y0, z0 + 1), (x0 + 1, y0, z0)),
              ((x0, y0, z0), (x0 + 1, y0, z0), (x0, y0 + 1, z0)), ((x1, y1, z1), (x1, y1 + 1, z1), (x1 + 1, y1, z1)),
              ((x1, y1, z1), (x1 + 1, y1, z1), (x1, y1, z1 + 1)), ((x1, y1, z1), (x1, y1, z1 + 1), (x1, y1 + 1, z1))]
    return '{\n%s}\n' % ''.join('( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s 0 0 0 1 1\n' % (*p, *q, *r, t)
                                for (p, q, r), t in zip(planes, f))


def entity(classname, origin=None, brush='', **keys):
    if origin:
        keys['origin'] = '%d %d %d' % origin
    return '{\n"classname" "%s"\n%s%s}\n' % (classname, ''.join('"%s" "%s"\n' % kv for kv in keys.items()), brush)


def level(name, title, rooms, brushes, entities):
    world = entity('worldspawn', wad='../zero_test1/zero_test1.wad', message=title, worldtype='2', _minlight='18',
                   brush=''.join(shell(rooms) + brushes))
    (HERE / (name + '.map')).write_text('// Written by gen_oda.py. Game: Quake, format: Standard\n' + world
                                        + ''.join(entities), newline='\n')
    print(name + '.map')


# --- rooms ----------------------------------------------------------------------------------------

def room(x, y, z, style):
    """Air from (x[0], y[0], z[0]) to (x[1], y[1], z[1]); style = (wall, floor, ceiling) textures."""
    return tuple(zip(x, y, z)) + (style,)


def shell(rooms):
    """The solid cells next to the rooms, merged into as few boxes as a simple pass finds."""
    cut = [sorted({v for r in rooms for v in (r[0][a] - W, r[0][a], r[1][a], r[1][a] + W)}) for a in range(3)]
    size = [len(c) - 1 for c in cut]

    def style(cell):
        if any(not 0 <= cell[a] < size[a] for a in range(3)):
            return None
        mid = [(cut[a][cell[a]] + cut[a][cell[a] + 1]) / 2 for a in range(3)]
        return next((r[2] for r in rooms if all(r[0][a] < mid[a] < r[1][a] for a in range(3))), None)

    air = {c: style(c) for c in product(*(range(-1, n + 1) for n in size))}
    sides = [((-1, 0, 0), 0), ((0, -1, 0), 0), ((0, 0, -1), 2), ((0, 0, 1), 1), ((0, 1, 0), 0), ((1, 0, 0), 0)]
    boxes = []
    for c in product(*map(range, size)):
        around = [tuple(c[a] + d[a] for a in range(3)) for d in product((-1, 0, 1), repeat=3)]
        if air[c] or not any(air.get(n) for n in around):
            continue
        faces = []
        for d, part in sides:                   # a face shows the style of the room it looks into
            s = air[tuple(c[a] + d[a] for a in range(3))]
            faces.append(s[part] if s else None)
        boxes.append([[cut[a][c[a]] for a in range(3)], [cut[a][c[a] + 1] for a in range(3)], faces])

    for axis, (low, high) in ((0, (0, 5)), (1, (1, 4)), (2, (2, 3))):
        others = [a for a in range(3) if a != axis]
        boxes.sort(key=lambda b: ([b[0][a] for a in others], b[0][axis]))
        merged = []
        for b in boxes:
            m = merged[-1] if merged else None
            same = m and m[1][axis] == b[0][axis] and all(m[k][a] == b[k][a] for k in (0, 1) for a in others)
            if same and all(p is None or q is None or p == q
                            for i, (p, q) in enumerate(zip(m[2], b[2])) if i not in (low, high)):
                m[2] = [q if i == high else p if i == low else p or q for i, (p, q) in enumerate(zip(m[2], b[2]))]
                m[1] = b[1]
            else:
                merged.append(b)
        boxes = merged
    return [box(lo, hi, None, faces=[f or 'concrete_dk' for f in faces]) for lo, hi, faces in boxes]


def pillar(x, y, height, texture, r=24):
    return box((x - r, y - r, 0), (x + r, y + r, height), texture)


def crate(x, y, z=0, r=32, texture='container_b'):
    return box((x - r, y - r, z), (x + r, y + r, z + 2 * r), texture)


def frame(x, y, z, texture):
    """Frame around the exit, on a wall that faces -x."""
    return [box((x - 16, y - 64, z), (x, y - 48, z + 112), texture), box((x - 16, y + 48, z), (x, y + 64, z + 112), texture),
            box((x - 16, y - 64, z + 112), (x, y + 64, z + 128), texture)]


def lamps(light, colour, z, xs, ys=(0,)):
    """Point lights close under the ceiling."""
    return [entity('light', (x, y, z), light=str(light), _color=colour) for x in xs for y in ys]


def door(opening, **keys):
    """A door that fills an opening (one of the rooms) and slides up into the wall. Without a
    targetname it opens when somebody comes near; with one it waits for a button or a trigger."""
    (x0, y0, z0), (x1, y1, z1), _ = opening
    if x1 - x0 == W:
        x0, x1 = x0 + 4, x1 - 4
    else:
        y0, y1 = y0 + 4, y1 - 4
    if 'targetname' in keys:
        keys['wait'] = '-1'                     # stays open
    return entity('func_door', brush=box((x0, y0, z0), (x1, y1, z1), 'zt_door', 'metal_dk', 'metal_dk'),
                  angle='-1', speed='160', sounds='2', **keys)


def trigger(a, b, target):
    return entity('trigger_once', brush=box(a, b, 'zt_tech'), target=target)


def button(a, b, angle, target):
    """angle: the way it is pushed, into its wall. It stays in."""
    return entity('func_button', brush=box(a, b, 'hazard'), angle=str(angle), wait='-1', sounds='2', target=target)


def soldier(x, y, angle, z=0):
    return entity('monster_soldier_lua', (x, y, z + 32), angle=str(angle))


def robot(x, y, angle, z=0):
    return entity('monster_robot_lua', (x, y, z + 32), angle=str(angle))


# --- oda 1: store rooms. Axe, pistol; one switch opens the way on -----------------------------------

WARM, GREEN = '1 0.95 0.84', '0.5 1 0.6'
HALL = ('concrete', 'tile_bge', 'ceil_tile')
PASSAGE = ('concrete_dk', 'grate_flr', 'concrete')
STORE = ('steel_pnl', 'pit_conc', 'ceil_tile')
CONTROL = ('zt_tech', 'carpet_red', 'ceil_tile')
LAST = ('wall_bge', 'tile_bge', 'ceil_tile')

door_hall = room((448, 464), (-48, 48), (0, DOOR), PASSAGE)
door_east = room((1248, 1264), (720, 816), (0, DOOR), PASSAGE)
door_closet = room((1008, 1104), (1072, 1088), (0, DOOR), PASSAGE)
door_ambush = room((1936, 2032), (1056, 1072), (64, 64 + DOOR), PASSAGE)

level('oda1', 'Oda 1', [
    room((-448, 448), (-160, 160), (0, 160), HALL),             # start
    door_hall,
    room((464, 848), (-64, 64), (0, 128), PASSAGE),             # passage, turns north
    room((720, 848), (64, 448), (0, 128), PASSAGE),
    room((736, 832), (448, 464), (0, DOOR), PASSAGE),
    room((480, 1248), (464, 1072), (0, 224), STORE),            # store
    room((464, 480), (736, 832), (0, DOOR), PASSAGE),
    room((96, 464), (640, 928), (0, 160), CONTROL),             # control room with the switch
    door_closet,
    room((992, 1120), (1088, 1216), (0, 128), PASSAGE),         # closet: opens with the switch
    door_east,
    room((1264, 1648), (704, 832), (0, 192), PASSAGE),          # stairs
    room((1648, 1664), (720, 816), (64, 64 + DOOR), PASSAGE),
    room((1664, 2304), (480, 1056), (64, 288), LAST),           # last room, 64 higher
    door_ambush,
    room((1920, 2048), (1072, 1200), (64, 192), PASSAGE),       # closet: opens half way through the room
], [
    pillar(-96, 112, 160, 'brick_dk'), pillar(-96, -112, 160, 'brick_dk'),
    pillar(224, 112, 160, 'brick_dk'), pillar(224, -112, 160, 'brick_dk'),
    crate(672, 672), crate(672, 736, texture='container_r'), crate(672, 672, 64, 24),
    crate(960, 640, r=48, texture='container_r'), crate(928, 880), crate(992, 880, texture='container_r'),
    *[box((1392 + 32 * i, 704, 0), (1648 if i == 3 else 1424 + 32 * i, 832, 16 * i + 16), 'concrete_dk', 'hazard' if i < 3 else 'grate_flr')
      for i in range(4)],
    box((1840, 560, 64), (1888, 656, 128), 'container_b'), box((1840, 880, 64), (1888, 976, 128), 'container_r'),
    *frame(2304, 768, 64, 'hazard'),
], [
    entity('info_player_start', (-384, 0, 32), angle='0'),
    soldier(-32, 0, 0),                                         # looks away: the axe gets its chance
    entity('weapon_pistol', (128, 0, 0)), entity('item_medkit', (272, 0, 0)),
    door(door_hall),
    entity('ammo_pistol', (784, 0, 0)), soldier(784, 384, 90),
    entity('ammo_pistol', (784, 528, 0)), entity('item_medkit', (544, 528, 0)), entity('ammo_pistol', (1184, 1008, 0)),
    entity('ammo_pistol', (1184, 528, 0)), entity('ammo_pistol', (1056, 1184, 0)),
    soldier(1120, 560, 180), soldier(1120, 944, 180), soldier(576, 976, 0),
    entity('ammo_pistol', (400, 688, 0)), entity('item_medkit', (160, 880, 0)),
    button((96, 768, 32), (104, 800, 64), 180, 'salter'),
    door(door_closet, targetname='salter'), robot(1056, 1152, 270),
    door(door_east, targetname='salter', message='Locked.\\n\\nThe switch is in the control room.'),
    entity('ammo_pistol', (1312, 768, 0)), entity('item_medkit', (1600, 768, 64)),
    entity('item_medkit', (1728, 528, 64)), entity('ammo_pistol_big', (1728, 1008, 64)),
    soldier(2176, 624, 180, 64), soldier(2176, 912, 180, 64),
    trigger((1920, 480, 64), (1936, 1056, 192), 'pusu'),
    door(door_ambush, targetname='pusu'), robot(1984, 1136, 270, 64),
    entity('item_medkit', (2112, 768, 64)),
    entity('lua_exit', (2264, 768, 64), target='oda2'),
    *lamps(260, WARM, 136, (-320, -64, 192)), *lamps(260, WARM, 136, (400,)),
    *lamps(220, WARM, 104, (592, 784)), *lamps(220, WARM, 104, (784,), (256,)),
    *lamps(290, WARM, 200, (608, 864, 1120), (608, 928)),
    *lamps(260, '0.6 0.85 1', 136, (200, 360), (784,)),
    *lamps(150, '1 0.5 0.4', 104, (1056,), (1152,)), *lamps(150, '1 0.5 0.4', 168, (1984,), (1136,)),
    *lamps(260, WARM, 160, (1328, 1552), (768,)),
    *lamps(250, WARM, 264, (1792, 2048), (608, 928)), *lamps(280, GREEN, 264, (2240,), (768,)),
])


# --- oda 2: two wings around a hub; a switch in each opens the arena --------------------------------

COLD, ORANGE = '0.6 0.75 1', '1 0.55 0.3'
BRICK = ('brick_dk', 'asphalt', 'ceil_tile')
HUB = ('concrete', 'pit_conc', 'ceil_tile')
NORTH = ('wall_teal', 'tile_bge', 'ceil_tile')
SOUTH = ('wall_grn', 'asphalt', 'ceil_tile')
RUST = ('rust_plate', 'grate_flr', 'concrete_dk')

door_hub = room((448, 464), (-48, 48), (0, DOOR), RUST)
door_north = room((736, 832), (320, 336), (0, DOOR), RUST)
door_south = room((736, 832), (-336, -320), (0, DOOR), RUST)
door_locked = room((1104, 1120), (-48, 48), (0, DOOR), RUST)
door_arena = room((1504, 1520), (-48, 48), (0, DOOR), RUST)
door_closet = room((1104, 1120), (-928, -832), (0, DOOR), RUST)
door_ambush = room((1856, 1952), (384, 400), (0, DOOR), RUST)

level('oda2', 'Oda 2', [
    room((-448, 448), (-160, 160), (0, 160), BRICK),            # start
    door_hub,
    room((464, 1104), (-320, 320), (0, 224), HUB),              # hub
    door_north,
    room((720, 848), (336, 640), (0, 128), RUST),
    room((736, 832), (640, 656), (0, DOOR), RUST),
    room((464, 1104), (656, 1104), (0, 192), NORTH),            # north wing
    door_south,
    room((720, 848), (-640, -336), (0, 128), RUST),
    room((736, 832), (-656, -640), (0, DOOR), RUST),
    room((464, 1104), (-1104, -656), (0, 192), SOUTH),          # south wing
    door_closet,
    room((1120, 1248), (-944, -816), (0, 128), RUST),
    door_locked,
    room((1120, 1504), (-64, 64), (0, 128), RUST),              # supplies before the arena
    door_arena,
    room((1520, 2288), (-384, 384), (0, 256), BRICK),           # arena
    door_ambush,
    room((1840, 1968), (400, 528), (0, 128), RUST),
], [
    box((-32, 64, 0), (32, 160, 64), 'container_b'), box((-32, -160, 0), (32, -64, 64), 'container_r'),
    pillar(784, 0, 224, 'steel_pnl', 64),
    crate(592, 832), crate(976, 832, texture='container_r'), crate(976, 832, 64, 24),
    crate(592, -832, r=48, texture='container_r'), crate(960, -992),
    box((1680, -256, 0), (1744, -128, 64), 'container_b'), box((1680, 128, 0), (1744, 256, 64), 'container_r'),
    pillar(1984, -160, 256, 'brick_dk', 32), pillar(1984, 160, 256, 'brick_dk', 32),
    *frame(2288, 0, 0, 'zt_door'),
], [
    entity('info_player_start', (-384, 0, 32), angle='0'),
    entity('ammo_pistol', (-256, 0, 0)), soldier(256, 0, 180),
    entity('item_medkit', (384, 0, 0)), door(door_hub),
    soldier(960, -208, 180), soldier(960, 208, 180),
    entity('item_medkit', (528, 256, 0)), entity('ammo_pistol', (528, -256, 0)),
    door(door_north), door(door_south),
    soldier(528, 1024, 270), soldier(1040, 1024, 270), robot(784, 944, 270),
    entity('ammo_pistol', (528, 704, 0)), entity('ammo_pistol', (1040, 704, 0)), entity('item_medkit', (1040, 768, 0)),
    button((768, 1096, 32), (800, 1104, 64), 90, 'sayac'),
    soldier(528, -1024, 90), robot(784, -976, 90),
    entity('ammo_pistol_big', (528, -704, 0)), entity('item_medkit', (1040, -704, 0)),
    trigger((464, -912, 0), (1104, -896, 128), 'pusu1'),
    door(door_closet, targetname='pusu1'), robot(1184, -880, 180),
    button((768, -1104, 32), (800, -1096, 64), 270, 'sayac'),
    entity('trigger_counter', (784, 0, 240), targetname='sayac', count='2', target='kapi'),
    door(door_locked, targetname='kapi', message='Locked.\\n\\nTwo switches open it: north and south.'),
    entity('ammo_pistol_big', (1232, 0, 0)), entity('item_medkit', (1312, 0, 0)), entity('item_medkit', (1392, 0, 0)),
    door(door_arena),
    soldier(2080, -288, 180), soldier(2080, 288, 180), soldier(1904, 0, 180), robot(2160, 0, 180),
    entity('ammo_pistol', (1584, -320, 0)), entity('ammo_pistol', (1584, 320, 0)), entity('item_medkit', (2208, -320, 0)),
    entity('item_medkit', (2208, 320, 0)),
    trigger((1792, -384, 0), (1808, 384, 128), 'pusu2'),
    door(door_ambush, targetname='pusu2'), robot(1904, 464, 270),
    entity('lua_exit', (2248, 0, 0)),                           # no target: the game ends here
    *lamps(260, COLD, 136, (-320, -64, 192)), *lamps(260, ORANGE, 136, (400,)),
    *lamps(330, COLD, 200, (592, 976), (-192, 0, 192)),
    *lamps(220, ORANGE, 104, (784,), (416, 560)), *lamps(220, ORANGE, 104, (784,), (-416, -560)),
    *lamps(250, COLD, 168, (592, 784, 976), (768, 992)), *lamps(300, '0.6 1 0.7', 168, (592, 784, 976), (-768, -992)),
    *lamps(150, '1 0.5 0.4', 104, (1184,), (-880,)), *lamps(150, '1 0.5 0.4', 104, (1904,), (464,)),
    *lamps(220, ORANGE, 104, (1216, 1408)),
    *lamps(360, COLD, 232, (1648, 1904), (-224, 0, 224)), *lamps(360, ORANGE, 232, (2176,), (-192, 0, 192)),
])
