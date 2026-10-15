# -*- coding: utf-8 -*-
"""
Zero Engine Model Exporter (ZMESH v1) for Blender 5.2+
Part of Quake Zero project.

Exports selected mesh(es) to zmesh.json (+ skin PNG) according to ZMESH_FORMAT.md,
and optionally invokes zmdl_build.py to generate .mdl files with LODs.
"""

bl_info = {
    "name": "Export Zero Model (.zmesh.json / .mdl)",
    "author": "Antigravity (Zero Engine Team)",
    "version": (1, 0, 0),
    "blender": (5, 2, 0),
    "location": "File > Export > Zero Engine Model (.json -> .mdl)",
    "description": "Export evaluated mesh and animation to Quake Zero ZMESH format (.json) and build .mdl",
    "category": "Import-Export",
}

import os
import sys
import json
import math
import struct
import zlib
import re
import subprocess
import argparse

import bpy
import bmesh
from bpy_extras.io_utils import ExportHelper
from bpy.props import StringProperty, BoolProperty, FloatProperty, IntProperty
from bpy.types import Operator


# ---------------------------------------------------------------------------
# PNG Utilities (Self-Contained Pure Python Writer)
# ---------------------------------------------------------------------------

def write_png_rgba(filepath, width, height, rgba_bytes):
    """
    Writes an 8-bit RGBA PNG file from raw bytes (length width * height * 4).
    Inverts vertical order to map Blender's bottom-to-top pixel layout to PNG's top-to-bottom layout.
    """
    raw_rows = bytearray()
    row_stride = width * 4
    for y in range(height - 1, -1, -1):
        raw_rows.append(0)  # filter type 0 (None)
        start = y * row_stride
        raw_rows.extend(rgba_bytes[start:start + row_stride])

    compressed = zlib.compress(bytes(raw_rows), 6)

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)  # 8-bit RGBA
    png_data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', compressed) + chunk(b'IEND', b'')
    with open(filepath, 'wb') as f:
        f.write(png_data)


def write_flat_png(filepath, width=64, height=64, r=128, g=128, b=128, a=255):
    """Writes a solid color RGBA PNG."""
    pixel = bytes([r, g, b, a])
    rgba_bytes = pixel * (width * height)
    write_png_rgba(filepath, width, height, rgba_bytes)


def export_skin_texture(mesh_objects, output_dir, model_name):
    """
    Finds Image Texture attached to Base Color of materials on mesh_objects.
    Saves image as <model_name>_skin.png in output_dir.
    If no texture found or texture has no data, generates a flat gray 64x64 PNG and returns a warning string.
    If pixels are all identical (uniform color / empty generated image), attempts reload/pack and warns the user.
    Returns: (skin_filename, warning_message_or_None)
    """
    skin_filename = f"{model_name}_skin.png"
    target_path = os.path.join(output_dir, skin_filename)

    found_image = None
    for obj in mesh_objects:
        for slot in obj.material_slots:
            mat = slot.material
            if not mat or not mat.use_nodes:
                continue
            for node in mat.node_tree.nodes:
                if node.type == 'BSDF_PRINCIPLED':
                    base_col = node.inputs.get('Base Color')
                    if base_col and base_col.is_linked:
                        from_node = base_col.links[0].from_node
                        if from_node.type == 'TEX_IMAGE' and from_node.image:
                            found_image = from_node.image
                            break
                elif node.type == 'TEX_IMAGE' and node.image:
                    if not found_image:
                        found_image = node.image
            if found_image:
                break
        if found_image:
            break

    if not found_image:
        write_flat_png(target_path, 64, 64, 128, 128, 128, 255)
        warn = f"No image texture found on material. Generated default 64x64 gray skin: '{skin_filename}'"
        return skin_filename, warn

    w, h = found_image.size[0], found_image.size[1]
    if w <= 0 or h <= 0:
        write_flat_png(target_path, 64, 64, 128, 128, 128, 255)
        warn = f"Texture '{found_image.name}' has invalid dimensions ({w}x{h}). Generated default 64x64 gray skin: '{skin_filename}'"
        return skin_filename, warn

    # Step 1: If has_data is False, attempt reload or pack
    if hasattr(found_image, "has_data") and not found_image.has_data:
        try:
            found_image.reload()
        except Exception:
            pass
        if hasattr(found_image, "has_data") and not found_image.has_data:
            try:
                found_image.pack()
            except Exception:
                pass

    # Step 2: Try reading pixels
    raw_pixels = None
    try:
        raw_pixels = list(found_image.pixels)
    except Exception:
        raw_pixels = None

    if not raw_pixels or len(raw_pixels) != w * h * 4:
        # Try reload / pack once more to recover pixels
        try:
            found_image.reload()
            raw_pixels = list(found_image.pixels)
        except Exception:
            pass
        if not raw_pixels or len(raw_pixels) != w * h * 4:
            try:
                found_image.pack()
                raw_pixels = list(found_image.pixels)
            except Exception:
                pass

    if not raw_pixels or len(raw_pixels) != w * h * 4:
        write_flat_png(target_path, 64, 64, 128, 128, 128, 255)
        warn = (
            f"Texture '{found_image.name}' has no pixel data (has_data={getattr(found_image, 'has_data', False)}). "
            f"Reload and pack attempts failed. Generated default 64x64 gray skin: '{skin_filename}'"
        )
        return skin_filename, warn

    # Step 3: Check if all pixels are identical (e.g. all zeros or solid unvaried color)
    is_uniform = True
    r0, g0, b0, a0 = raw_pixels[0], raw_pixels[1], raw_pixels[2], raw_pixels[3]
    for i in range(4, len(raw_pixels), 4):
        if (raw_pixels[i] != r0 or raw_pixels[i+1] != g0 or
            raw_pixels[i+2] != b0 or raw_pixels[i+3] != a0):
            is_uniform = False
            break

    warn = None
    if is_uniform:
        # All pixels are identical; attempt reload/pack to check if uninitialized
        reloaded = False
        try:
            found_image.reload()
            re_pix = list(found_image.pixels)
            if len(re_pix) == w * h * 4:
                r1, g1, b1, a1 = re_pix[0], re_pix[1], re_pix[2], re_pix[3]
                diff = any(re_pix[j] != r1 or re_pix[j+1] != g1 or re_pix[j+2] != b1 or re_pix[j+3] != a1
                           for j in range(4, len(re_pix), 4))
                if diff:
                    raw_pixels = re_pix
                    is_uniform = False
                    reloaded = True
        except Exception:
            pass

        if is_uniform and not reloaded:
            try:
                found_image.pack()
                re_pix = list(found_image.pixels)
                if len(re_pix) == w * h * 4:
                    r1, g1, b1, a1 = re_pix[0], re_pix[1], re_pix[2], re_pix[3]
                    diff = any(re_pix[j] != r1 or re_pix[j+1] != g1 or re_pix[j+2] != b1 or re_pix[j+3] != a1
                               for j in range(4, len(re_pix), 4))
                    if diff:
                        raw_pixels = re_pix
                        is_uniform = False
                        reloaded = True
            except Exception:
                pass

        if is_uniform:
            warn = (
                f"Texture '{found_image.name}' has no varied pixel data (all pixels are identical: "
                f"RGBA=({r0:.2f}, {g0:.2f}, {b0:.2f}, {a0:.2f})). "
                "If this is a generated image in Blender, make sure to pack or save it (img.pack()) before exporting."
            )

    # Step 4: Write PNG from raw_pixels
    byte_arr = bytearray(len(raw_pixels))
    for i, val in enumerate(raw_pixels):
        byte_arr[i] = int(max(0.0, min(1.0, val)) * 255.0 + 0.5)

    write_png_rgba(target_path, w, h, byte_arr)
    return skin_filename, warn


# ---------------------------------------------------------------------------
# Animation & Group Detection
# ---------------------------------------------------------------------------

def determine_animation_frames(scene, mesh_objects, use_markers=True, frame_step=1):
    """
    Determines list of (frame_number, frame_name) to export.
    If use_markers is True and scene has timeline markers, uses markers.
    Otherwise uses scene.frame_start .. scene.frame_end stepping by frame_step.
    Ensures frame names are valid ASCII and at most 16 chars (MDL limit).
    """
    frame_step = max(1, frame_step)

    # Check for timeline markers
    if use_markers and scene.timeline_markers:
        sorted_markers = sorted(scene.timeline_markers, key=lambda m: m.frame)
        frames = []
        for m in sorted_markers:
            clean_name = re.sub(r'[^a-zA-Z0-9_]', '_', m.name.strip())
            if not clean_name:
                clean_name = f"frame_{len(frames)+1}"
            clean_name = clean_name[:16]
            frames.append((int(m.frame), clean_name))
        if frames:
            return frames

    # Fallback: scene frame range
    base_name = mesh_objects[0].name if mesh_objects else "frame"
    base_name = re.sub(r'[^a-zA-Z0-9_]', '_', base_name).lower()

    f_start = scene.frame_start
    f_end = scene.frame_end

    frames = []
    idx = 1
    for f in range(f_start, f_end + 1, frame_step):
        s_idx = str(idx)
        max_base = max(1, 16 - len(s_idx))
        name = f"{base_name[:max_base]}{s_idx}"
        frames.append((f, name))
        idx += 1

    return frames


def detect_frame_groups(frame_names, fps=10.0):
    """
    Detects groups from frame names that share a prefix ending in numbers.
    E.g. ["walk1", "walk2", "walk3", "stand1", "stand2"]
    -> groups: [
         {"name": "walk", "frames": [0, 1, 2], "interval": 0.1},
         {"name": "stand", "frames": [3, 4], "interval": 0.1}
       ]
    """
    groups_dict = {}
    for idx, name in enumerate(frame_names):
        m = re.match(r"^([a-zA-Z_]+)[0-9]+$", name)
        if m:
            prefix = m.group(1).rstrip('_')
            if prefix not in groups_dict:
                groups_dict[prefix] = []
            groups_dict[prefix].append(idx)

    interval = round(1.0 / max(1.0, fps), 4)
    groups = []
    for prefix, frame_indices in groups_dict.items():
        if len(frame_indices) >= 2:
            groups.append({
                "name": prefix,
                "frames": frame_indices,
                "interval": interval
            })

    return groups


# ---------------------------------------------------------------------------
# Core ZMESH Export Logic
# ---------------------------------------------------------------------------

def export_zmesh_data(context, filepath, mesh_objects, scale=32.0, frame_step=1,
                      use_markers=True, group_frames=False, flags=0, synctype=0):
    """
    Evaluates mesh_objects across all animation frames and builds the ZMESH v1 dictionary.
    Writes <name>.zmesh.json and skin PNG.
    """
    if not mesh_objects:
        raise ValueError("No mesh objects provided for export.")

    scene = context.scene
    depsgraph = context.evaluated_depsgraph_get()

    output_dir = os.path.dirname(os.path.abspath(filepath))
    model_name = os.path.splitext(os.path.basename(filepath))[0]
    if model_name.endswith(".zmesh"):
        model_name = model_name[:-6]
    model_name = re.sub(r'[^a-zA-Z0-9_-]', '_', model_name)
    if not model_name:
        model_name = "zero_model"

    # Deterministic object ordering
    sorted_objects = sorted(mesh_objects, key=lambda o: o.name)

    # 1. Skin Texture
    skin_filename, skin_warn = export_skin_texture(sorted_objects, output_dir, model_name)

    # 2. Frame list
    frame_list = determine_animation_frames(scene, sorted_objects, use_markers=use_markers, frame_step=frame_step)
    if not frame_list:
        raise ValueError("No animation frames found to export.")

    current_frame = scene.frame_current

    zmesh_frames = []
    uv_list = []
    uv_lookup = {}
    triangles = []

    expected_verts = None
    expected_tris = None
    expected_tri_verts = None

    try:
        for f_idx, (frame_num, frame_name) in enumerate(frame_list):
            scene.frame_set(frame_num)
            depsgraph.update()

            frame_positions = []
            frame_triangles = []
            total_v_offset = 0

            for obj in sorted_objects:
                eval_obj = obj.evaluated_get(depsgraph)
                eval_mesh = eval_obj.to_mesh()

                bm = bmesh.new()
                bm.from_mesh(eval_mesh)
                # Triangulate deterministically before world transform to ensure identical topology across animated frames
                bmesh.ops.triangulate(bm, faces=bm.faces[:], quad_method='FIXED', ngon_method='EAR_CLIP')
                # Apply world space transform so multiple meshes join properly
                bm.transform(eval_obj.matrix_world)
                bm.verts.ensure_lookup_table()
                bm.faces.ensure_lookup_table()

                uv_layer = bm.loops.layers.uv.active or (bm.loops.layers.uv[0] if bm.loops.layers.uv else None)

                # Collect vertex positions in Quake units (1 Blender unit = scale Quake units)
                for v in bm.verts:
                    frame_positions.append([
                        round(v.co.x * scale, 4),
                        round(v.co.y * scale, 4),
                        round(v.co.z * scale, 4)
                    ])

                # On first frame, build triangles and UV table
                if f_idx == 0:
                    for face in bm.faces:
                        tri = []
                        for loop in face.loops:
                            p_idx = loop.vert.index + total_v_offset
                            if uv_layer:
                                uv = loop[uv_layer].uv
                                # Clamp strictly into [0.0, 1.0] to satisfy ZMESH v1 spec
                                u = round(max(0.0, min(1.0, float(uv.x))), 6)
                                v = round(max(0.0, min(1.0, 1.0 - float(uv.y))), 6)  # v=0 is TOP in ZMESH
                            else:
                                u, v = 0.0, 0.0

                            key = (u, v)
                            if key not in uv_lookup:
                                uv_lookup[key] = len(uv_list)
                                uv_list.append([u, v])
                            t_idx = uv_lookup[key]
                            tri.append([p_idx, t_idx])
                        triangles.append(tri)
                else:
                    for face in bm.faces:
                        tri_p = [loop.vert.index + total_v_offset for loop in face.loops]
                        frame_triangles.append(tri_p)

                total_v_offset += len(bm.verts)
                bm.free()
                eval_obj.to_mesh_clear()

            # Topology consistency check across all frames
            if f_idx == 0:
                expected_verts = len(frame_positions)
                expected_tris = len(triangles)
                expected_tri_verts = [(tri[0][0], tri[1][0], tri[2][0]) for tri in triangles]
            else:
                if len(frame_positions) != expected_verts:
                    raise ValueError(
                        f"Topology changed between frames: frame '{frame_name}' ({frame_num}) has {len(frame_positions)} "
                        f"vertices, but frame 0 has {expected_verts}. Geometry must have constant vertex count across all frames."
                    )
                if len(frame_triangles) != expected_tris:
                    raise ValueError(
                        f"Topology changed between frames: frame '{frame_name}' ({frame_num}) has {len(frame_triangles)} "
                        f"triangles, but frame 0 has {expected_tris}."
                    )
                for tri_i, (t0, tk) in enumerate(zip(expected_tri_verts, frame_triangles)):
                    if t0 != tuple(tk):
                        raise ValueError(
                            f"Topology mismatch in triangle {tri_i} at frame '{frame_name}' ({frame_num})."
                        )

            zmesh_frames.append({
                "name": frame_name,
                "positions": frame_positions
            })

    finally:
        scene.frame_set(current_frame)

    # 3. Animation groups
    groups = []
    if group_frames:
        frame_names = [f["name"] for f in zmesh_frames]
        fps = float(scene.render.fps) / float(scene.render.fps_base) if scene.render.fps_base else 10.0
        groups = detect_frame_groups(frame_names, fps=fps)

    # 4. Construct dictionary
    zmesh_data = {
        "format": "zmesh",
        "version": 1,
        "name": model_name,
        "skin": skin_filename,
        "extra_skins": [],
        "flags": int(flags),
        "synctype": int(synctype),
        "uv": uv_list,
        "triangles": triangles,
        "frames": zmesh_frames,
    }
    if groups:
        zmesh_data["groups"] = groups

    # 5. Write JSON
    with open(filepath, 'w', encoding='utf-8') as f:
        json.dump(zmesh_data, f, indent=2)

    return zmesh_data, skin_warn


# ---------------------------------------------------------------------------
# MDL Compiler Integration
# ---------------------------------------------------------------------------

def invoke_zmdl_builder(json_path, zmdl_build_path, python_exe, generate_lod=False, install_to_game=False, game_dir=None):
    """
    Invokes zmdl_build.py on the exported json_path if builder script exists.
    Returns: (success: bool, message: str)
    """
    if not zmdl_build_path or not os.path.isfile(zmdl_build_path):
        return True, f"zmesh.json exported. (zmdl_build.py not found at '{zmdl_build_path}', skipping MDL build)"

    import shlex
    if not python_exe:
        # Claude: default is to run the builder inside Blender's own Python (it ships numpy;
        # zmdl_build.py falls back to a built-in PNG reader when Pillow is missing), so no
        # separate Python installation is needed.
        import importlib.util, io, contextlib
        args = [json_path]
        if generate_lod:
            args.append("--lod")
        if install_to_game and game_dir:
            args.extend(["--install", game_dir])
        build_dir = os.path.dirname(os.path.abspath(zmdl_build_path))
        if build_dir not in sys.path:
            sys.path.insert(0, build_dir)
        try:
            spec = importlib.util.spec_from_file_location("zmdl_build", zmdl_build_path)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                code = mod.main(args)
        except Exception as e:
            return False, f"zmdl_build failed inside Blender: {e}"
        if code == 0:
            return True, "MDL build succeeded:\n" + out.getvalue().strip()
        return False, f"zmdl_build failed (exit {code}):\n" + (err.getvalue().strip() or out.getvalue().strip())
    py_cmd = shlex.split(python_exe, posix=(os.name != 'nt'))

    cmd = py_cmd + [zmdl_build_path, json_path]
    if generate_lod:
        cmd.append("--lod")
    if install_to_game and game_dir:
        cmd.extend(["--install", game_dir])

    try:
        res = subprocess.run(cmd, capture_output=True, text=True, check=False)
        output_msg = res.stdout.strip()
        if res.returncode == 0:
            return True, f"MDL build succeeded:\n{output_msg}"
        else:
            err_msg = res.stderr.strip() or output_msg
            return False, f"zmdl_build.py failed (exit {res.returncode}):\n{err_msg}"
    except FileNotFoundError:
        return False, f"Could not find Python interpreter: '{python_exe}'. Exported JSON only."
    except Exception as e:
        return False, f"Failed to execute zmdl_build.py: {e}"


# ---------------------------------------------------------------------------
# Blender Operator & UI
# ---------------------------------------------------------------------------

class EXPORT_SCENE_OT_zero_model(Operator, ExportHelper):
    """Export selection to Quake Zero model (zmesh.json / .mdl)"""
    bl_idname = "export_scene.zero_model"
    bl_label = "Export Zero Model"
    bl_options = {'PRESET', 'UNDO'}

    filename_ext = ".json"
    filter_glob: StringProperty(default="*.json", options={'HIDDEN'})

    scale: FloatProperty(
        name="Scale",
        description="1 Blender unit = scale Quake units (default 32)",
        default=32.0,
        min=0.001,
        max=1000.0,
    )

    frame_step: IntProperty(
        name="Frame Step",
        description="Export every N frames (1 = all frames)",
        default=1,
        min=1,
        max=100,
    )

    use_timeline_markers: BoolProperty(
        name="Use Timeline Markers",
        description="Use timeline markers as frame names and timings if present",
        default=True,
    )

    group_frames: BoolProperty(
        name="Detect Groups",
        description="Group frames by name prefix (e.g. walk1..4). Keep OFF for QuakeC monsters (monsters drive frames individually). Enable only for self-looping decorative models (torches, coins etc.)",
        default=False,
    )

    flags: IntProperty(
        name="Flags",
        description="MDL flags (e.g. EF_ROTATE=8)",
        default=0,
    )

    synctype: IntProperty(
        name="Sync Type",
        description="Animation sync type (0 = sync, 1 = rand)",
        default=0,
    )

    # Builder integration
    run_build: BoolProperty(
        name="Build MDL",
        description="Run zmdl_build.py on exported JSON",
        default=True,
    )

    zmdl_build_path: StringProperty(
        name="zmdl_build.py Path",
        description="Path to zmdl_build.py script",
        default=r"C:\Qtools\tools\zero_pipeline\zmdl_build.py",
        subtype='FILE_PATH',
    )

    python_exe: StringProperty(
        name="Python Executable",
        description="Empty = build inside Blender (recommended). Or a Python with numpy, e.g. py -3",
        default="",
    )

    generate_lod: BoolProperty(
        name="Generate LODs",
        description="Generate _lod1 and _lod2 models via zmdl_build",
        default=False,
    )

    install_to_game: BoolProperty(
        name="Install to Game",
        description="Install compiled .mdl into game folder",
        default=False,
    )

    game_dir: StringProperty(
        name="Game Folder",
        description="Destination Quake game folder (progs/ will be used)",
        default=r"C:\Quake Zero\qzero",
        subtype='DIR_PATH',
    )

    def draw(self, context):
        layout = self.layout

        box = layout.box()
        box.label(text="Transform & Animation", icon='ARMATURE_DATA')
        box.prop(self, "scale")
        box.prop(self, "frame_step")
        box.prop(self, "use_timeline_markers")
        box.prop(self, "group_frames")
        col = box.column()
        col.scale_y = 0.75
        if self.group_frames:
            col.label(text="Notice: Use only for looping decor (torches/items).", icon='INFO')
            col.label(text="QuakeC monsters require this OFF.")
        else:
            col.label(text="Default OFF: QuakeC monsters drive frames by index.", icon='INFO')

        box = layout.box()
        box.label(text="Quake MDL Options", icon='OBJECT_DATA')
        box.prop(self, "flags")
        box.prop(self, "synctype")

        box = layout.box()
        box.label(text="MDL Compiler (zmdl_build.py)", icon='FILE_SCRIPT')
        box.prop(self, "run_build")
        if self.run_build:
            box.prop(self, "zmdl_build_path")
            box.prop(self, "python_exe")
            box.prop(self, "generate_lod")
            box.prop(self, "install_to_game")
            if self.install_to_game:
                box.prop(self, "game_dir")

    def execute(self, context):
        mesh_objs = [o for o in context.selected_objects if o.type == 'MESH']
        if not mesh_objs:
            if context.active_object and context.active_object.type == 'MESH':
                mesh_objs = [context.active_object]
            else:
                self.report({'ERROR'}, "No mesh objects selected. Please select at least one mesh to export.")
                return {'CANCELLED'}

        try:
            zmesh_data, warn = export_zmesh_data(
                context=context,
                filepath=self.filepath,
                mesh_objects=mesh_objs,
                scale=self.scale,
                frame_step=self.frame_step,
                use_markers=self.use_timeline_markers,
                group_frames=self.group_frames,
                flags=self.flags,
                synctype=self.synctype,
            )
        except Exception as e:
            self.report({'ERROR'}, f"Zero Model Export failed: {e}")
            return {'CANCELLED'}

        if warn:
            self.report({'WARNING'}, warn)

        num_verts = len(zmesh_data['frames'][0]['positions']) if zmesh_data['frames'] else 0
        num_tris = len(zmesh_data['triangles'])
        num_frames = len(zmesh_data['frames'])
        info_msg = f"Exported '{os.path.basename(self.filepath)}': {num_verts} verts, {num_tris} tris, {num_frames} frames."

        if self.run_build:
            ok, build_msg = invoke_zmdl_builder(
                json_path=self.filepath,
                zmdl_build_path=self.zmdl_build_path,
                python_exe=self.python_exe,
                generate_lod=self.generate_lod,
                install_to_game=self.install_to_game,
                game_dir=self.game_dir,
            )
            if ok:
                self.report({'INFO'}, f"{info_msg} {build_msg}")
            else:
                self.report({'WARNING'}, f"{info_msg}\n{build_msg}")
        else:
            self.report({'INFO'}, info_msg)

        return {'FINISHED'}


def menu_func_export(self, context):
    self.layout.operator(EXPORT_SCENE_OT_zero_model.bl_idname, text="Zero Engine Model (.json -> .mdl)")


def register():
    bpy.utils.register_class(EXPORT_SCENE_OT_zero_model)
    bpy.types.TOPBAR_MT_file_export.append(menu_func_export)


def unregister():
    bpy.types.TOPBAR_MT_file_export.remove(menu_func_export)
    bpy.utils.unregister_class(EXPORT_SCENE_OT_zero_model)


# ---------------------------------------------------------------------------
# CLI Entrypoint (blender --background model.blend --python zero_export.py -- ...)
# ---------------------------------------------------------------------------

def main_cli():
    if "--" not in sys.argv:
        return
    idx = sys.argv.index("--")
    args = sys.argv[idx + 1:]

    parser = argparse.ArgumentParser(description="Zero Engine ZMESH Exporter (Headless CLI mode)")
    parser.add_argument("--out", "-o", required=True, help="Output .json file path")
    parser.add_argument("--scale", type=float, default=32.0, help="Scale factor (default 32.0)")
    parser.add_argument("--step", type=int, default=1, help="Frame step (default 1)")
    parser.add_argument("--no-markers", action="store_true", help="Ignore timeline markers")
    parser.add_argument("--groups", "--group-frames", dest="group_frames", action="store_true", default=False,
                        help="Group frame names by prefix (default: False; QuakeC monsters drive frames individually)")
    parser.add_argument("--no-groups", dest="group_frames", action="store_false",
                        help="Do not group frame names (default)")
    parser.add_argument("--flags", type=int, default=0, help="MDL flags")
    parser.add_argument("--synctype", type=int, default=0, help="Sync type (0 sync, 1 rand)")
    parser.add_argument("--build", action="store_true", help="Run zmdl_build.py after export")
    parser.add_argument("--zmdl-build", default=r"C:\Qtools\tools\zero_pipeline\zmdl_build.py", help="Path to zmdl_build.py")
    parser.add_argument("--python-exe", default="", help="Empty = build inside Blender (default); or a Python with numpy")
    parser.add_argument("--lod", action="store_true", help="Generate LODs via zmdl_build")
    parser.add_argument("--install", default="", help="Install destination directory")

    opts = parser.parse_args(args)

    mesh_objs = [o for o in bpy.context.selected_objects if o.type == 'MESH']
    if not mesh_objs:
        mesh_objs = [o for o in bpy.context.scene.objects if o.type == 'MESH']
        for o in mesh_objs:
            o.select_set(True)

    if not mesh_objs:
        print("ERROR: No mesh objects found in blend file to export.", file=sys.stderr)
        sys.exit(1)

    print(f"ZeroExport: Exporting {len(mesh_objs)} mesh object(s) to '{opts.out}'...")
    try:
        zmesh_data, warn = export_zmesh_data(
            context=bpy.context,
            filepath=opts.out,
            mesh_objects=mesh_objs,
            scale=opts.scale,
            frame_step=opts.step,
            use_markers=not opts.no_markers,
            group_frames=opts.group_frames,
            flags=opts.flags,
            synctype=opts.synctype,
        )
        if warn:
            print(f"WARNING: {warn}")

        num_verts = len(zmesh_data['frames'][0]['positions']) if zmesh_data['frames'] else 0
        num_tris = len(zmesh_data['triangles'])
        num_frames = len(zmesh_data['frames'])
        print(f"ZeroExport SUCCESS: {num_verts} verts, {num_tris} tris, {num_frames} frames -> '{opts.out}'.")

        if opts.build:
            ok, msg = invoke_zmdl_builder(
                json_path=opts.out,
                zmdl_build_path=opts.zmdl_build,
                python_exe=opts.python_exe,
                generate_lod=opts.lod,
                install_to_game=bool(opts.install),
                game_dir=opts.install,
            )
            print(f"ZeroExport Builder: {msg}")
            if not ok:
                sys.exit(2)

    except Exception as e:
        print(f"ERROR: Export failed: {e}", file=sys.stderr)
        sys.exit(1)

    sys.exit(0)


if __name__ == "__main__":
    main_cli()
