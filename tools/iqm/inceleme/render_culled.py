"""Blender -b: render an OBJ (engine-posed IQM) and the source blend with backface culling,
like the engine. Args after --: obj png_texture out_prefix [source.blend]"""
import bpy, sys, math, os
from mathutils import Vector

args = sys.argv[sys.argv.index('--')+1:]
obj_path, tex_path, prefix = args[0], args[1], args[2]
src_blend = args[3] if len(args) > 3 else None

def setup_scene():
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'STUDIO'
    sc.display.shading.color_type = 'TEXTURE'
    sc.display.shading.show_backface_culling = True
    sc.render.resolution_x, sc.render.resolution_y = 900, 600
    sc.view_settings.view_transform = 'Standard'
    return sc

def cam(sc, loc, target, lens=None, fov=None):
    c = bpy.data.objects.get('RC')
    if not c:
        c = bpy.data.objects.new('RC', bpy.data.cameras.new('RC'))
        sc.collection.objects.link(c)
    sc.camera = c
    if fov:
        c.data.lens_unit = 'FOV'; c.data.angle = math.radians(fov)
    else:
        c.data.lens_unit = 'MILLIMETERS'; c.data.lens = lens
    c.data.clip_start = 0.05
    c.location = loc
    c.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat('-Z', 'Z').to_euler()

def shots(sc, tag):
    views = [('fpv', (0, 0, 0), (100, 0, 0), None, 90),
             ('goz_yakin', (0, 0, 0), (14.5, -5.6, -4.3), None, 22),
             ('goz_yakin2', (2.0, -1.0, 0.5), (15.5, -5.6, -4.3), None, 16),
             ('yan_oyuncu', (16.5, 6.0, -4.5), (16.5, -5.5, -4.8), 50, None),   # +Y side = side facing screen centre
             ('yan_dis', (16.5, -18.0, -4.5), (16.5, -5.5, -4.8), 50, None),
             ('ust', (16.5, -5.5, 8.0), (16.5, -5.5, -4.8), 50, None),
             ('arka', (5.0, -5.6, -3.5), (16.5, -5.5, -4.8), 50, None)]
    for name, loc, tgt, lens, fov in views:
        cam(sc, loc, tgt, lens, fov)
        sc.render.filepath = f'{prefix}_{tag}_{name}.png'
        bpy.ops.render.render(write_still=True)

# 1. engine-posed IQM
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = setup_scene()
bpy.ops.wm.obj_import(filepath=obj_path, forward_axis='Y', up_axis='Z')
ob = bpy.context.selected_objects[0]
mat = bpy.data.materials.new('T'); mat.use_nodes = True
tex = mat.node_tree.nodes.new('ShaderNodeTexImage'); tex.image = bpy.data.images.load(tex_path)
tex.interpolation = 'Closest'
mat.node_tree.links.new(mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'], tex.outputs['Color'])
ob.data.materials.clear(); ob.data.materials.append(mat)
shots(sc, 'iqm')

# 2. original source scene, same cameras
if src_blend:
    bpy.ops.wm.open_mainfile(filepath=src_blend)
    sc = setup_scene()
    for o in sc.objects:
        if o.type == 'MESH' and o.data.shape_keys:
            for i, k in enumerate(o.data.shape_keys.key_blocks):
                k.value = 0.0
    shots(sc, 'mdl')
