"""Mark problems on a review image with red numbered ellipses (Blender, no other dependencies).

    blender -b --factory-startup --python isaretle.py -- in.png out.png "x,y,rx,ry,n" ["x,y,rx,ry,n" ...]

x,y = centre in pixels from the top-left, rx,ry = radii, n = number drawn next to the ellipse (1-9)."""
import bpy, sys, math

DIGITS = {  # 5x7 bitmap font
    '1': ["..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."],
    '2': [".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"],
    '3': [".###.", "#...#", "....#", "..##.", "....#", "#...#", ".###."],
    '4': ["...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."],
    '5': ["#####", "#....", "####.", "....#", "....#", "#...#", ".###."],
    '6': [".###.", "#....", "####.", "#...#", "#...#", "#...#", ".###."],
    '7': ["#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."],
    '8': [".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."],
    '9': [".###.", "#...#", "#...#", ".####", "....#", "...#.", ".##.."],
}

a = sys.argv[sys.argv.index('--') + 1:]
img = bpy.data.images.load(a[0])
W, H = img.size
px = list(img.pixels)

def put(x, y):
    if 0 <= x < W and 0 <= y < H:
        i = ((H - 1 - y) * W + x) * 4          # top-left origin -> Blender bottom-left
        px[i:i + 4] = [1.0, 0.0, 0.0, 1.0]

for spec in a[2:]:
    x, y, rx, ry, n = spec.split(',')
    x, y, rx, ry = float(x), float(y), float(rx), float(ry)
    steps = int(2 * math.pi * max(rx, ry))
    for t in range(steps):
        ang = 2 * math.pi * t / steps
        for w in range(-2, 3):                # 5 px thick line
            put(int(x + (rx + w) * math.cos(ang)), int(y + (ry + w) * math.sin(ang)))
    gx, gy, s = int(x + rx * 0.75 + 6), int(y - ry * 0.75 - 30), 4   # number at the upper right
    for row, line in enumerate(DIGITS.get(n, [])):
        for col, ch in enumerate(line):
            if ch == '#':
                for dy in range(s):
                    for dx in range(s):
                        put(gx + col * s + dx, gy + row * s + dy)

out = bpy.data.images.new('o', W, H)
out.pixels = px
out.filepath_raw = a[1]
out.file_format = 'PNG'
out.save()
print('marked', a[1], len(a) - 2)
