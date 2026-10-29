import bpy, sys, math
from mathutils import Vector
a = sys.argv[sys.argv.index('--')+1:]
obj_path, tex_path, prefix = a[0], a[1], a[2]
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.render.engine = 'BLENDER_WORKBENCH'
sc.display.shading.light = 'STUDIO'
sc.display.shading.color_type = 'TEXTURE'
sc.display.shading.show_backface_culling = True
sc.display.shading.show_cavity = True
sc.render.resolution_x, sc.render.resolution_y = 1000, 700
bpy.ops.wm.obj_import(filepath=obj_path, forward_axis='Y', up_axis='Z')
ob = bpy.context.selected_objects[0]
mat = bpy.data.materials.new('T'); mat.use_nodes = True
tex = mat.node_tree.nodes.new('ShaderNodeTexImage'); tex.image = bpy.data.images.load(tex_path); tex.interpolation = 'Closest'
mat.node_tree.links.new(mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'], tex.outputs['Color'])
ob.data.materials.clear(); ob.data.materials.append(mat)
c = bpy.data.objects.new('C', bpy.data.cameras.new('C')); sc.collection.objects.link(c); sc.camera = c
c.data.clip_start = 0.05
T = Vector((13.6, -6.4, -7.6))      # hand/grip centre (Quake view model coords)
views = {
    'goz':        (Vector((0, 0, 0)), 30),
    'avuc_ici':   (T + Vector((-1.5, 6.5, -2.0)), 45),     # from the gun's left (+Y), below: palm/finger tips side
    'el_sirti':   (T + Vector((-2.0, -7.0, 1.5)), 45),     # from the right (-Y): back of hand
    'alt':        (T + Vector((1.0, 0.0, -7.0)), 45),      # from below: finger wrap / gaps
    'on':         (T + Vector((7.0, -1.0, -0.5)), 45),     # from the muzzle side: fingers on the front strap
}
for name, (loc, fov) in views.items():
    c.data.lens_unit = 'FOV'; c.data.angle = math.radians(fov)
    c.location = loc
    c.rotation_euler = (T - loc).to_track_quat('-Z', 'Z').to_euler()
    sc.render.filepath = f'{prefix}_{name}.png'
    bpy.ops.render.render(write_still=True)
