# -*- coding: utf-8 -*-
"""
Zero Engine Skeletal Model Exporter (IQM v2 + .zsk) for Blender 5.2+
Part of Quake Zero / Zero Engine project (Tasks I & Q).

Exports an Armature + skinned mesh(es) to Inter-Quake Model v2 (.iqm) and
Zero Engine skeletal sidecar (.zsk), including ragdoll definitions, bodygroups,
controllers, attachments, hitboxes, sequences, events, and skin texture (.png).

References & License Note:
- IQM v2 binary format specification by Lee Salzman (Public Domain, iqm.txt / iqm.h).
- Clean-room implementation written from scratch for Zero Engine; no Half-Life SDK code used.

CLI Usage:
  blender --background x.blend --python zero_export_skel.py -- --out models/x.iqm
"""

bl_info = {
    "name": "Export Zero Skeletal Model (.iqm)",
    "author": "Antigravity (Zero Engine Team)",
    "version": (1, 1, 0),
    "blender": (5, 2, 0),
    "location": "File > Export > Export Zero Skeletal Model (.iqm)",
    "description": "Export Armature and skinned mesh(es) to Zero Engine IQM v2 (.iqm) and sidecar (.zsk)",
    "category": "Import-Export",
}

import os
import sys
import math
import struct
import zlib
import re
import argparse

import bpy
import bmesh
from mathutils import Matrix, Vector, Quaternion
from bpy_extras.io_utils import ExportHelper
from bpy.props import StringProperty, BoolProperty, FloatProperty, EnumProperty
from bpy.types import Operator


# ---------------------------------------------------------------------------
# Coordinate System / Forward Axis Conversion (Blender -> Quake)
# ---------------------------------------------------------------------------

FORWARD_AXIS_ITEMS = [
    ("-Y", "-Y Forward (Blender Default -> Quake +X)", "Rotate +90 deg around +Z so Blender -Y maps to Quake +X"),
    ("+X", "+X Forward (Identity -> Quake +X)",        "No rotation; Blender +X maps directly to Quake +X"),
    ("+Y", "+Y Forward (-> Quake +X)",                 "Rotate -90 deg around +Z so Blender +Y maps to Quake +X"),
    ("-X", "-X Forward (-> Quake +X)",                 "Rotate 180 deg around +Z so Blender -X maps to Quake +X"),
]


def get_forward_axis_matrix(forward_axis="-Y"):
    """
    Returns the 4x4 right-handed basis rotation matrix around +Z that maps the
    specified Blender forward axis (-Y, +X, +Y, -X) to Quake's forward axis (+X),
    preserving +Z as Up.
    """
    fa = str(forward_axis).strip().upper()
    if fa in ("-Y", "Y-", "MINUS_Y", "BLENDER"):
        # (x, y, z) -> (-y, x, z)  [+90 deg around +Z]
        return Matrix((
            (0.0, -1.0, 0.0, 0.0),
            (1.0,  0.0, 0.0, 0.0),
            (0.0,  0.0, 1.0, 0.0),
            (0.0,  0.0, 0.0, 1.0),
        ))
    elif fa in ("+X", "X", "X+", "QUAKE", "IDENTITY"):
        return Matrix.Identity(4)
    elif fa in ("+Y", "Y", "Y+"):
        # (x, y, z) -> (y, -x, z)  [-90 deg around +Z]
        return Matrix((
            ( 0.0, 1.0, 0.0, 0.0),
            (-1.0, 0.0, 0.0, 0.0),
            ( 0.0, 0.0, 1.0, 0.0),
            ( 0.0, 0.0, 0.0, 1.0),
        ))
    elif fa in ("-X", "X-", "MINUS_X"):
        # (x, y, z) -> (-x, -y, z) [180 deg around +Z]
        return Matrix((
            (-1.0,  0.0, 0.0, 0.0),
            ( 0.0, -1.0, 0.0, 0.0),
            ( 0.0,  0.0, 1.0, 0.0),
            ( 0.0,  0.0, 0.0, 1.0),
        ))
    else:
        raise ValueError(f"Unsupported forward_axis '{forward_axis}' (expected -Y, +X, +Y, or -X)")


# ---------------------------------------------------------------------------
# IQM v2 Constants (Public Domain spec)
# ---------------------------------------------------------------------------

IQM_MAGIC = b"INTERQUAKEMODEL\x00"
IQM_VERSION = 2

IQM_POSITION     = 0
IQM_TEXCOORD     = 1
IQM_NORMAL       = 2
IQM_TANGENT      = 3
IQM_BLENDINDEXES = 4
IQM_BLENDWEIGHTS = 5
IQM_COLOR        = 6

IQM_BYTE   = 0
IQM_UBYTE  = 1
IQM_SHORT  = 2
IQM_USHORT = 3
IQM_INT    = 4
IQM_UINT   = 5
IQM_HALF   = 6
IQM_FLOAT  = 7
IQM_DOUBLE = 8

IQM_LOOP = 1 << 0


# ---------------------------------------------------------------------------
# Pure-Python PNG Writer (Zero External Dependencies)
# ---------------------------------------------------------------------------

def write_png_rgba(filepath, width, height, rgba_bytes):
    """
    Writes an 8-bit RGBA PNG file from raw bytes (length width * height * 4).
    Flips rows vertically to map Blender's bottom-up image buffer to top-down PNG.
    """
    raw_rows = bytearray()
    row_stride = width * 4
    for y in range(height - 1, -1, -1):
        raw_rows.append(0)  # Filter type 0 (None)
        start = y * row_stride
        raw_rows.extend(rgba_bytes[start:start + row_stride])

    compressed = zlib.compress(bytes(raw_rows), 6)

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png_data = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", compressed)
        + chunk(b"IEND", b"")
    )
    with open(filepath, "wb") as f:
        f.write(png_data)


def write_flat_png(filepath, width=64, height=64, r=128, g=128, b=128, a=255):
    pixel = bytes([r, g, b, a])
    write_png_rgba(filepath, width, height, pixel * (width * height))


def export_skin_texture(mesh_objects, output_dir, model_name):
    """
    Extracts Base Color image texture from mesh materials and writes <model_name>.png
    into output_dir. Falls back to a procedural 64x64 checkerboard/gray PNG if missing.
    Returns: (png_filename, material_name, warning_or_None)
    """
    png_filename = f"{model_name}.png"
    target_path = os.path.join(output_dir, png_filename)

    found_image = None
    mat_name = model_name
    for obj in mesh_objects:
        for slot in obj.material_slots:
            mat = slot.material
            if not mat:
                continue
            mat_name = mat.name
            if not mat.use_nodes:
                continue
            for node in mat.node_tree.nodes:
                if node.type == "BSDF_PRINCIPLED":
                    base_col = node.inputs.get("Base Color")
                    if base_col and base_col.is_linked:
                        from_node = base_col.links[0].from_node
                        if from_node.type == "TEX_IMAGE" and from_node.image:
                            found_image = from_node.image
                            break
                elif node.type == "TEX_IMAGE" and node.image and not found_image:
                    found_image = node.image
            if found_image:
                break
        if found_image:
            break

    if not found_image:
        write_flat_png(target_path, 64, 64, 140, 150, 165, 255)
        return png_filename, model_name, f"No image texture found; wrote fallback '{png_filename}'."

    w, h = found_image.size[0], found_image.size[1]
    if w <= 0 or h <= 0:
        write_flat_png(target_path, 64, 64, 140, 150, 165, 255)
        return png_filename, model_name, f"Invalid texture size ({w}x{h}); wrote fallback '{png_filename}'."

    if hasattr(found_image, "has_data") and not found_image.has_data:
        try:
            found_image.reload()
        except Exception:
            pass

    raw_pixels = None
    try:
        raw_pixels = list(found_image.pixels)
    except Exception:
        raw_pixels = None

    if not raw_pixels or len(raw_pixels) != w * h * 4:
        write_flat_png(target_path, 64, 64, 140, 150, 165, 255)
        return png_filename, model_name, f"Empty pixel buffer on '{found_image.name}'; wrote fallback '{png_filename}'."

    byte_arr = bytearray(len(raw_pixels))
    for i, val in enumerate(raw_pixels):
        byte_arr[i] = int(max(0.0, min(1.0, val)) * 255.0 + 0.5)

    write_png_rgba(target_path, w, h, byte_arr)
    return png_filename, model_name, None


# ---------------------------------------------------------------------------
# String Table Builder (IQM text chunk)
# ---------------------------------------------------------------------------

class IQMStringTable:
    """
    Manages deduplicated null-terminated strings for the IQM text lump.
    Offset 0 is guaranteed to be the empty string b'\\x00'.
    """
    def __init__(self):
        self.buf = bytearray(b"\x00")
        self.offsets = {"": 0}

    def add(self, text):
        if not text:
            return 0
        s = str(text)[:95]  # ZSKEL_NAME is 96 including null terminator
        if s in self.offsets:
            return self.offsets[s]
        ofs = len(self.buf)
        self.buf.extend(s.encode("utf-8", errors="replace") + b"\x00")
        self.offsets[s] = ofs
        return ofs

    def get_bytes(self):
        return bytes(self.buf)


# ---------------------------------------------------------------------------
# Scene Discovery: Armature, Skinned Meshes, Bones
# ---------------------------------------------------------------------------

def find_armature_and_meshes(scene):
    """
    Finds the target Armature and all visible Mesh objects skinned to it.
    """
    arm_obj = None
    selected = [o for o in bpy.context.selected_objects]

    for o in selected:
        if o.type == "ARMATURE":
            arm_obj = o
            break

    if not arm_obj:
        for o in scene.objects:
            if o.type == "ARMATURE":
                arm_obj = o
                break

    if not arm_obj:
        raise RuntimeError("No Armature object found in the scene.")

    mesh_objs = []
    for o in scene.objects:
        if o.type != "MESH" or o.hide_get():
            continue
        is_skinned = (o.parent == arm_obj)
        for mod in o.modifiers:
            if mod.type == "ARMATURE" and mod.object == arm_obj:
                is_skinned = True
                break
        if is_skinned:
            mesh_objs.append(o)

    if not mesh_objs:
        # Fallback: any visible mesh in scene
        mesh_objs = [o for o in scene.objects if o.type == "MESH" and not o.hide_get()]

    if not mesh_objs:
        raise RuntimeError(f"No Mesh objects found associated with Armature '{arm_obj.name}'.")

    def mesh_sort_key(o):
        order_val = o.get("mesh_order", 9999)
        try:
            order_val = int(order_val)
        except Exception:
            order_val = 9999
        return (order_val, o.name)

    mesh_objs.sort(key=mesh_sort_key)
    return arm_obj, mesh_objs


def collect_sorted_bones(arm_obj):
    """
    Returns deforming bones (or all bones if none marked) in topological order
    such that every parent bone appears at a strictly smaller index than its children
    (parent_idx < bone_idx), as required by IQM v2 and zero_skel.c.
    """
    bones = list(arm_obj.data.bones)
    deform_bones = [b for b in bones if b.use_deform]
    if not deform_bones:
        deform_bones = bones

    if len(deform_bones) > 128:
        raise RuntimeError(f"Armature has {len(deform_bones)} bones, exceeding ZSKEL_MAX_BONES (128).")

    deform_set = {b.name: b for b in deform_bones}
    ordered = []
    visited = set()

    def visit(bone):
        if bone.name in visited:
            return
        p = bone.parent
        while p and p.name not in deform_set:
            p = p.parent
        if p:
            visit(p)
        visited.add(bone.name)
        ordered.append(bone)

    for b in deform_bones:
        visit(b)

    bone_index_map = {b.name: idx for idx, b in enumerate(ordered)}
    parent_indices = []
    for idx, b in enumerate(ordered):
        p = b.parent
        while p and p.name not in bone_index_map:
            p = p.parent
        p_idx = bone_index_map[p.name] if p else -1
        assert p_idx < idx, f"Topological sort violation: bone {b.name} ({idx}) has parent {p_idx}"
        parent_indices.append(p_idx)

    return ordered, bone_index_map, parent_indices


def decompose_local_matrix(local_mat, scale_factor, ref_quat=None):
    """
    Decomposes a bone's local 4x4 matrix (relative to parent) into
    IQM pose channels: (tx, ty, tz, rx, ry, rz, rw, sx, sy, sz).
    Translation is scaled by scale_factor. Quaternion is normalized and
    hemisphere-aligned with ref_quat (or w >= 0) for smooth quantization.
    """
    loc, quat, sca = local_mat.decompose()
    quat = quat.normalized()

    if ref_quat is not None:
        dot = quat.w * ref_quat.w + quat.x * ref_quat.x + quat.y * ref_quat.y + quat.z * ref_quat.z
        if dot < 0.0:
            quat = Quaternion((-quat.w, -quat.x, -quat.y, -quat.z))
    else:
        if quat.w < 0.0:
            quat = Quaternion((-quat.w, -quat.x, -quat.y, -quat.z))

    tx = float(loc.x * scale_factor)
    ty = float(loc.y * scale_factor)
    tz = float(loc.z * scale_factor)
    rx = float(quat.x)
    ry = float(quat.y)
    rz = float(quat.z)
    rw = float(quat.w)
    sx = float(sca.x) if abs(sca.x) > 1e-6 else 1.0
    sy = float(sca.y) if abs(sca.y) > 1e-6 else 1.0
    sz = float(sca.z) if abs(sca.z) > 1e-6 else 1.0

    return (tx, ty, tz, rx, ry, rz, rw, sx, sy, sz), quat


# ---------------------------------------------------------------------------
# Weight Normalization (Max 4 bones/vertex, sum == 255)
# ---------------------------------------------------------------------------

def quantize_vertex_weights(raw_weights):
    """
    Takes a list of (bone_index, float_weight) pairs for a vertex.
    Keeps at most the 4 largest weights, normalizes them, and converts to
    4 uint8 values whose sum is guaranteed to be exactly 255.
    Returns: (b0, b1, b2, b3), (w0, w1, w2, w3)
    """
    valid = [(b, float(w)) for b, w in raw_weights if w > 1e-7]
    if not valid:
        return (0, 0, 0, 0), (255, 0, 0, 0)

    merged = {}
    for b, w in valid:
        merged[b] = merged.get(b, 0.0) + w

    top = sorted(merged.items(), key=lambda item: (-item[1], item[0]))[:4]
    total = sum(w for _, w in top)
    if total <= 1e-9:
        return (top[0][0], 0, 0, 0), (255, 0, 0, 0)

    scaled = [w / total * 255.0 for _, w in top]
    w_int = [int(math.floor(x + 0.5)) for x in scaled]
    w_int = [max(0, min(255, v)) for v in w_int]

    diff = 255 - sum(w_int)
    if diff != 0:
        w_int[0] = max(0, min(255, w_int[0] + diff))
        rem = 255 - sum(w_int)
        for i in range(len(w_int)):
            if rem == 0:
                break
            can_add = max(-w_int[i], min(255 - w_int[i], rem))
            w_int[i] += can_add
            rem -= can_add

    indices = [b for b, _ in top]
    while len(indices) < 4:
        indices.append(0)
        w_int.append(0)

    paired = sorted(zip(w_int, indices), key=lambda x: -x[0])
    final_w = [p[0] for p in paired]
    final_b = [p[1] if p[0] > 0 else 0 for p in paired]

    assert sum(final_w) == 255, f"Weight sum error: {final_w}"
    return tuple(final_b), tuple(final_w)


# ---------------------------------------------------------------------------
# Mesh Extraction in Bind Pose
# ---------------------------------------------------------------------------

def extract_meshes_bind_pose(context, arm_obj, mesh_objs, bone_index_map, scale_factor, default_material, axis_mat=None):
    """
    Evaluates mesh_objs with the Armature in REST pose, triangulates deterministically,
    and builds unified vertex arrays + per-mesh ranges.
    Winding order is reversed (v0, v2, v1) to match IQM / Quake clockwise front-face convention.
    """
    if axis_mat is None:
        axis_mat = get_forward_axis_matrix("-Y")

    orig_pose_pos = arm_obj.data.pose_position
    arm_obj.data.pose_position = "REST"
    context.view_layer.update()

    depsgraph = context.evaluated_depsgraph_get()
    arm_world_inv = arm_obj.matrix_world.inverted_safe()

    positions = []      # (x, y, z)
    texcoords = []      # (u, v)
    normals = []        # (nx, ny, nz)
    tangents = []       # (tx, ty, tz, tw)
    blend_indices = []  # (b0, b1, b2, b3)
    blend_weights = []  # (w0, w1, w2, w3)
    colors = []         # (r, g, b, a)
    has_any_colors = False

    triangles = []      # (i0, i1, i2)
    iqm_meshes = []     # dict: name, material, first_vertex, num_vertices, first_triangle, num_triangles

    try:
        for obj in mesh_objs:
            eval_obj = obj.evaluated_get(depsgraph)
            temp_mesh = eval_obj.to_mesh()

            bm = bmesh.new()
            bm.from_mesh(temp_mesh)
            bmesh.ops.triangulate(bm, faces=bm.faces[:], quad_method="FIXED", ngon_method="EAR_CLIP")
            bm.to_mesh(temp_mesh)
            bm.free()

            if hasattr(temp_mesh, "calc_normals_split"):
                try:
                    temp_mesh.calc_normals_split()
                except Exception:
                    pass
            if temp_mesh.uv_layers.active:
                try:
                    temp_mesh.calc_tangents()
                except Exception:
                    pass

            to_arm = axis_mat @ (arm_world_inv @ eval_obj.matrix_world)
            normal_mat = to_arm.to_3x3().inverted_safe().transposed()

            vg_to_bone = {}
            for vg in obj.vertex_groups:
                if vg.name in bone_index_map:
                    vg_to_bone[vg.index] = bone_index_map[vg.name]

            fallback_bone = 0
            if obj.parent == arm_obj and obj.parent_type == "BONE" and obj.parent_bone in bone_index_map:
                fallback_bone = bone_index_map[obj.parent_bone]

            uv_layer = temp_mesh.uv_layers.active.data if temp_mesh.uv_layers.active else None
            color_attr = None
            if hasattr(temp_mesh, "color_attributes") and temp_mesh.color_attributes.active_color:
                color_attr = temp_mesh.color_attributes.active_color
                has_any_colors = True

            first_vertex = len(positions)
            first_triangle = len(triangles)
            vert_dedup = {}
            local_tris = []

            vert_pos_cache = []
            vert_weights_cache = []
            for v in temp_mesh.vertices:
                p_arm = to_arm @ v.co
                vert_pos_cache.append((
                    float(p_arm.x * scale_factor),
                    float(p_arm.y * scale_factor),
                    float(p_arm.z * scale_factor),
                ))
                raw_w = []
                for g in v.groups:
                    if g.group in vg_to_bone and g.weight > 0.0:
                        raw_w.append((vg_to_bone[g.group], g.weight))
                if not raw_w:
                    raw_w = [(fallback_bone, 1.0)]
                vert_weights_cache.append(quantize_vertex_weights(raw_w))

            for poly in temp_mesh.polygons:
                if len(poly.loop_indices) != 3:
                    continue
                tri_indices = []
                for li in poly.loop_indices:
                    loop = temp_mesh.loops[li]
                    vi = loop.vertex_index
                    pos = vert_pos_cache[vi]
                    b_idx, b_wgt = vert_weights_cache[vi]

                    if uv_layer:
                        uv = uv_layer[li].uv
                        u = float(uv[0])
                        v_coord = float(1.0 - uv[1])
                    else:
                        u, v_coord = 0.0, 0.0

                    n_vec = (normal_mat @ loop.normal).normalized()
                    if n_vec.length < 1e-6:
                        n_vec = (normal_mat @ temp_mesh.vertices[vi].normal).normalized()
                    if n_vec.length < 1e-6:
                        n_vec = Vector((0.0, 0.0, 1.0))
                    nrm = (float(n_vec.x), float(n_vec.y), float(n_vec.z))

                    if uv_layer and hasattr(loop, "tangent"):
                        t_vec = (normal_mat @ loop.tangent).normalized()
                        if t_vec.length < 1e-6:
                            t_vec = Vector((1.0, 0.0, 0.0))
                        b_sign = float(loop.bitangent_sign) if hasattr(loop, "bitangent_sign") else 1.0
                        tan = (float(t_vec.x), float(t_vec.y), float(t_vec.z), b_sign)
                    else:
                        tan = (1.0, 0.0, 0.0, 1.0)

                    if color_attr:
                        if color_attr.domain == "CORNER":
                            c = color_attr.data[li].color
                        else:
                            c = color_attr.data[vi].color
                        col = (
                            int(max(0.0, min(1.0, c[0])) * 255.0 + 0.5),
                            int(max(0.0, min(1.0, c[1])) * 255.0 + 0.5),
                            int(max(0.0, min(1.0, c[2])) * 255.0 + 0.5),
                            int(max(0.0, min(1.0, c[3])) * 255.0 + 0.5),
                        )
                    else:
                        col = (255, 255, 255, 255)

                    key = (
                        vi,
                        round(u, 6),
                        round(v_coord, 6),
                        round(nrm[0], 5),
                        round(nrm[1], 5),
                        round(nrm[2], 5),
                        col,
                    )
                    out_idx = vert_dedup.get(key)
                    if out_idx is None:
                        out_idx = len(positions)
                        vert_dedup[key] = out_idx
                        positions.append(pos)
                        texcoords.append((u, v_coord))
                        normals.append(nrm)
                        tangents.append(tan)
                        blend_indices.append(b_idx)
                        blend_weights.append(b_wgt)
                        colors.append(col)
                    tri_indices.append(out_idx)

                # Reverse winding (v0, v2, v1) for IQM / Quake front-face convention
                local_tris.append((tri_indices[0], tri_indices[2], tri_indices[1]))

            eval_obj.to_mesh_clear()

            num_verts = len(positions) - first_vertex
            num_tris = len(local_tris)
            if num_verts > 0 and num_tris > 0:
                triangles.extend(local_tris)
                mat_name = default_material
                if obj.material_slots and obj.material_slots[0].material:
                    mat_name = default_material or obj.material_slots[0].material.name
                iqm_meshes.append({
                    "name": obj.name,
                    "material": mat_name,
                    "first_vertex": first_vertex,
                    "num_vertices": num_verts,
                    "first_triangle": first_triangle,
                    "num_triangles": num_tris,
                })
    finally:
        arm_obj.data.pose_position = orig_pose_pos
        context.view_layer.update()

    if not iqm_meshes:
        raise RuntimeError("No valid triangles found to export.")

    return {
        "meshes": iqm_meshes,
        "positions": positions,
        "texcoords": texcoords,
        "normals": normals,
        "tangents": tangents,
        "blend_indices": blend_indices,
        "blend_weights": blend_weights,
        "colors": colors if has_any_colors else None,
        "triangles": triangles,
    }


def compute_triangle_adjacency(triangles):
    """
    Computes IQM triangle adjacency table: for each triangle's 3 edges
    (v0->v1, v1->v2, v2->v0), stores the index of the adjacent triangle
    sharing the reversed half-edge, or 0xFFFFFFFF if boundary.
    """
    edge_to_tri = {}
    for t_idx, (v0, v1, v2) in enumerate(triangles):
        edge_to_tri[(v0, v1)] = t_idx
        edge_to_tri[(v1, v2)] = t_idx
        edge_to_tri[(v2, v0)] = t_idx

    adjacency = []
    for v0, v1, v2 in triangles:
        a0 = edge_to_tri.get((v1, v0), 0xFFFFFFFF)
        a1 = edge_to_tri.get((v2, v1), 0xFFFFFFFF)
        a2 = edge_to_tri.get((v0, v2), 0xFFFFFFFF)
        adjacency.append((a0, a1, a2))
    return adjacency


# ---------------------------------------------------------------------------
# Animation Sequence & Marker Discovery
# ---------------------------------------------------------------------------

def clean_seq_name(raw_name):
    """
    Strips optional '_loop' suffix and returns (clean_name, is_loop_from_name).
    """
    name = raw_name.strip()
    is_loop = False
    if name.lower().endswith("_loop") and len(name) > 5:
        name = name[:-5]
        is_loop = True
    return name, is_loop


def discover_sequences(scene, arm_obj):
    """
    Discovers animation sequences from NLA tracks or bpy.data.actions.
    Each sequence dict contains:
      name, action, frame_start, frame_end, fps, loop, activity, order, events
    """
    scene_fps = float(scene.render.fps) / max(1e-6, float(scene.render.fps_base))
    sequences = []
    seen_names = set()

    actions_to_export = []
    if arm_obj.animation_data and arm_obj.animation_data.nla_tracks:
        for track in arm_obj.animation_data.nla_tracks:
            for strip in track.strips:
                if strip.action and strip.action not in actions_to_export:
                    actions_to_export.append(strip.action)

    for act in bpy.data.actions:
        if act not in actions_to_export:
            actions_to_export.append(act)

    def action_sort_key(act):
        order_val = act.get("order", 9999)
        try:
            order_val = int(order_val)
        except Exception:
            order_val = 9999
        return (order_val, act.name)

    actions_to_export.sort(key=action_sort_key)

    for act in actions_to_export:
        seq_name, loop_from_name = clean_seq_name(act.name)
        if not seq_name or seq_name in seen_names:
            continue

        if "loop" in act:
            is_loop = bool(act["loop"])
        else:
            is_loop = loop_from_name

        fps = float(act.get("fps", scene_fps))
        if fps <= 0:
            fps = scene_fps

        activity = str(act.get("activity", "")).strip()

        if "frame_start" in act and "frame_end" in act:
            f_start = int(round(float(act["frame_start"])))
            f_end = int(round(float(act["frame_end"])))
        else:
            fr = act.frame_range
            f_start = int(round(fr[0]))
            f_end = int(round(fr[1]))
        if f_end < f_start:
            f_end = f_start

        num_frames = f_end - f_start + 1

        events = []
        if hasattr(act, "pose_markers"):
            for pm in act.pose_markers:
                ev = parse_event_marker_string(pm.name)
                if ev:
                    ev_seq, ev_name, ev_params = ev
                    if ev_seq and ev_seq != seq_name:
                        continue
                    rel_frame = int(round(pm.frame)) - f_start
                    if rel_frame < 0 or rel_frame >= num_frames:
                        rel_frame = max(0, min(num_frames - 1, int(round(pm.frame))))
                    events.append((rel_frame, ev_name, ev_params))

        seen_names.add(seq_name)
        sequences.append({
            "name": seq_name,
            "action": act,
            "frame_start": f_start,
            "frame_end": f_end,
            "num_frames": num_frames,
            "fps": fps,
            "loop": is_loop,
            "activity": activity,
            "events": events,
        })

    if not sequences:
        sequences.append({
            "name": "idle",
            "action": None,
            "frame_start": scene.frame_start,
            "frame_end": scene.frame_start,
            "num_frames": 1,
            "fps": scene_fps,
            "loop": True,
            "activity": "",
            "events": [],
        })

    seq_by_name = {s["name"]: s for s in sequences}
    for tm in sorted(scene.timeline_markers, key=lambda m: m.frame):
        ev = parse_event_marker_string(tm.name)
        if not ev:
            continue
        ev_seq, ev_name, ev_params = ev
        if ev_seq and ev_seq in seq_by_name:
            target_seq = seq_by_name[ev_seq]
            f_val = int(round(tm.frame))
            if target_seq["frame_start"] <= f_val <= target_seq["frame_end"] and target_seq["frame_start"] > 0:
                rel_frame = f_val - target_seq["frame_start"]
            else:
                rel_frame = max(0, min(target_seq["num_frames"] - 1, f_val))
            item = (rel_frame, ev_name, ev_params)
            if item not in target_seq["events"]:
                target_seq["events"].append(item)
        else:
            f_val = int(round(tm.frame))
            matched = None
            for s in sequences:
                if s["frame_start"] <= f_val <= s["frame_end"]:
                    matched = s
                    break
            if not matched and sequences:
                matched = sequences[0]
            if matched:
                rel_frame = max(0, min(matched["num_frames"] - 1, f_val - matched["frame_start"]))
                item = (rel_frame, ev_name, ev_params)
                if item not in matched["events"]:
                    matched["events"].append(item)

    return sequences


def parse_event_marker_string(marker_name):
    """
    Parses marker strings of the form:
      - 'event:<event_name> [params...]' -> (None, event_name, params)
      - 'event:<seq_name>:<event_name> [params...]' -> (seq_name, event_name, params)
    Returns None if marker_name does not start with 'event:'.
    """
    s = marker_name.strip()
    if not s.lower().startswith("event:"):
        return None
    rest = s[6:].strip()
    if not rest:
        return None
    parts = rest.split(None, 1)
    head = parts[0]
    params = parts[1].strip() if len(parts) > 1 else ""
    if ":" in head:
        seq_name, ev_name = head.split(":", 1)
        return seq_name.strip(), ev_name.strip(), params
    return None, head.strip(), params


# ---------------------------------------------------------------------------
# Sampling Bone Poses & Frame Bounds
# ---------------------------------------------------------------------------

def sample_animations(context, scene, arm_obj, ordered_bones, parent_indices, bind_quats, bind_inv_matrices, mesh_data, sequences, scale_factor, axis_mat=None):
    """
    Evaluates every frame of every sequence on arm_obj, extracting local bone poses
    (10 channels per bone) and per-frame bounding boxes.
    """
    if axis_mat is None:
        axis_mat = get_forward_axis_matrix("-Y")

    if not arm_obj.animation_data:
        arm_obj.animation_data_create()

    orig_action = arm_obj.animation_data.action
    orig_frame = scene.frame_current
    orig_pose_pos = arm_obj.data.pose_position
    arm_obj.data.pose_position = "POSE"

    all_frames_poses = []
    all_frames_bounds = []
    iqm_anims = []

    positions = mesh_data["positions"]
    blend_indices = mesh_data["blend_indices"]
    blend_weights = mesh_data["blend_weights"]
    step = max(1, len(positions) // 64)
    sample_vert_indices = list(range(0, len(positions), step))

    try:
        for seq in sequences:
            first_frame_idx = len(all_frames_poses)
            act = seq["action"]
            for pb in arm_obj.pose.bones:
                pb.matrix_basis = Matrix.Identity(4)
            arm_obj.animation_data.action = act

            prev_quats = list(bind_quats)

            for f in range(seq["frame_start"], seq["frame_end"] + 1):
                scene.frame_set(f)
                context.view_layer.update()

                pose_bones_by_name = {pb.name: pb for pb in arm_obj.pose.bones}
                pose_arm_matrices = []
                frame_bone_channels = []

                for b_idx, bone in enumerate(ordered_bones):
                    pb = pose_bones_by_name[bone.name]
                    m_arm = axis_mat @ pb.matrix
                    pose_arm_matrices.append(m_arm)

                    p_idx = parent_indices[b_idx]
                    if p_idx < 0:
                        local_mat = m_arm
                    else:
                        local_mat = pose_arm_matrices[p_idx].inverted_safe() @ m_arm

                    channels, q = decompose_local_matrix(local_mat, scale_factor, prev_quats[b_idx])
                    prev_quats[b_idx] = q
                    frame_bone_channels.append(channels)

                all_frames_poses.append(frame_bone_channels)

                skin_mats = []
                pts = []
                for b_idx, m_arm in enumerate(pose_arm_matrices):
                    m_scaled = m_arm.copy()
                    m_scaled[0][3] *= scale_factor
                    m_scaled[1][3] *= scale_factor
                    m_scaled[2][3] *= scale_factor
                    pts.append((float(m_scaled[0][3]), float(m_scaled[1][3]), float(m_scaled[2][3])))
                    skin_mats.append(m_scaled @ bind_inv_matrices[b_idx])

                for vi in sample_vert_indices:
                    vx, vy, vz = positions[vi]
                    v_vec = Vector((vx, vy, vz))
                    bi = blend_indices[vi]
                    bw = blend_weights[vi]
                    sx, sy, sz = 0.0, 0.0, 0.0
                    for k in range(4):
                        wk = bw[k] / 255.0
                        if wk > 0.0:
                            tp = skin_mats[bi[k]] @ v_vec
                            sx += wk * tp.x
                            sy += wk * tp.y
                            sz += wk * tp.z
                    pts.append((float(sx), float(sy), float(sz)))

                if pts:
                    xs = [p[0] for p in pts]
                    ys = [p[1] for p in pts]
                    zs = [p[2] for p in pts]
                    bbmin = (min(xs), min(ys), min(zs))
                    bbmax = (max(xs), max(ys), max(zs))
                    xyrad = max(math.hypot(p[0], p[1]) for p in pts)
                    rad = max(math.sqrt(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]) for p in pts)
                else:
                    bbmin = (-1.0, -1.0, -1.0)
                    bbmax = (1.0, 1.0, 1.0)
                    xyrad = 1.0
                    rad = 1.0

                all_frames_bounds.append((
                    bbmin[0], bbmin[1], bbmin[2],
                    bbmax[0], bbmax[1], bbmax[2],
                    float(xyrad), float(rad)
                ))

            iqm_anims.append({
                "name": seq["name"],
                "first_frame": first_frame_idx,
                "num_frames": seq["num_frames"],
                "fps": float(seq["fps"]),
                "flags": IQM_LOOP if seq["loop"] else 0,
            })
    finally:
        arm_obj.animation_data.action = orig_action
        arm_obj.data.pose_position = orig_pose_pos
        scene.frame_set(orig_frame)
        context.view_layer.update()

    return iqm_anims, all_frames_poses, all_frames_bounds


def build_poses_and_frames_lump(num_bones, parent_indices, all_frames_poses):
    """
    Constructs IQM poses array (88 bytes/bone) and quantized uint16 frames stream.
    """
    num_frames = len(all_frames_poses)
    poses_meta = []
    num_framechannels = 0

    for b_idx in range(num_bones):
        mask = 0
        offsets = [0.0] * 10
        scales = [0.0] * 10
        for c in range(10):
            vals = [all_frames_poses[f][b_idx][c] for f in range(num_frames)]
            c_min = min(vals)
            c_max = max(vals)
            delta = c_max - c_min
            offsets[c] = float(c_min)
            if delta > 1e-6:
                mask |= (1 << c)
                scales[c] = float(delta / 65535.0)
                num_framechannels += 1
            else:
                scales[c] = 0.0
        poses_meta.append({
            "parent": parent_indices[b_idx],
            "mask": mask,
            "offsets": offsets,
            "scales": scales,
        })

    if num_frames > 0 and num_framechannels == 0 and num_bones > 0:
        poses_meta[0]["mask"] |= 1
        poses_meta[0]["scales"][0] = 0.0
        num_framechannels = 1

    frame_shorts = []
    for f in range(num_frames):
        for b_idx in range(num_bones):
            pm = poses_meta[b_idx]
            mask = pm["mask"]
            if not mask:
                continue
            offsets = pm["offsets"]
            scales = pm["scales"]
            ch_vals = all_frames_poses[f][b_idx]
            for c in range(10):
                if mask & (1 << c):
                    sc = scales[c]
                    if sc > 0.0:
                        q_val = int(math.floor((ch_vals[c] - offsets[c]) / sc + 0.5))
                        q_val = max(0, min(65535, q_val))
                    else:
                        q_val = 0
                    frame_shorts.append(q_val)

    return poses_meta, num_framechannels, frame_shorts


# ---------------------------------------------------------------------------
# ZSK Sidecar Metadata Extraction (Attachments, Hitboxes, Controllers, Ragdolls)
# ---------------------------------------------------------------------------

def collect_ragdoll_from_bone(bone_name, data_bone, pose_bone, scale_factor=1.0):
    """
    Extracts ragdoll specification from custom properties on a Blender Bone or PoseBone:
      - Individual custom properties:
        `zr_shape` ('capsule'|'sphere'|'box'), `zr_radius`, `zr_length`, `zr_mass`,
        `zr_swing`, `zr_twist_min`, `zr_twist_max`
      - Or shorthand string property `zr_ragdoll` / `ragdoll`:
        "<shape> <radius> <length> <mass> <swing_deg> <twist_min> <twist_max>"
    Returns a dict or None.
    """
    for src in (data_bone, pose_bone):
        if src is None:
            continue
        if "zr_shape" in src:
            shape = str(src["zr_shape"]).strip().lower()
            if shape not in ("capsule", "sphere", "box"):
                continue
            radius = float(src.get("zr_radius", 2.0)) * scale_factor
            length = float(src.get("zr_length", 0.0)) * scale_factor
            mass = float(src.get("zr_mass", 1.0))
            swing = float(src.get("zr_swing", 0.0))
            twist_min = float(src.get("zr_twist_min", 0.0))
            twist_max = float(src.get("zr_twist_max", 0.0))
            if twist_min > twist_max:
                twist_min, twist_max = twist_max, twist_min
            return {
                "bone": bone_name,
                "shape": shape,
                "radius": radius,
                "length": length,
                "mass": mass,
                "swing": swing,
                "twist_min": twist_min,
                "twist_max": twist_max,
            }
        for key in ("zr_ragdoll", "ragdoll"):
            if key in src:
                tokens = str(src[key]).split()
                if len(tokens) == 7 and tokens[0].lower() in ("capsule", "sphere", "box"):
                    shape = tokens[0].lower()
                    radius = float(tokens[1]) * scale_factor
                    length = float(tokens[2]) * scale_factor
                    mass = float(tokens[3])
                    swing = float(tokens[4])
                    twist_min = float(tokens[5])
                    twist_max = float(tokens[6])
                    if twist_min > twist_max:
                        twist_min, twist_max = twist_max, twist_min
                    return {
                        "bone": bone_name,
                        "shape": shape,
                        "radius": radius,
                        "length": length,
                        "mass": mass,
                        "swing": swing,
                        "twist_min": twist_min,
                        "twist_max": twist_max,
                    }
    return None


def collect_zsk_metadata(scene, arm_obj, bone_index_map, bind_matrices_scaled, sequences, iqm_meshes, scale_factor, axis_mat=None):
    """
    Extracts .zsk metadata from scene objects and armature/bone custom properties:
    - sequence <name> fps <f> [loop] [activity <ACT>]
    - event <seq> <frame> <name> [params...]
    - attachment <name> <bone> <ox> <oy> <oz>  (from Empty 'att_<name>')
    - hitbox <group> <bone> <minx> <miny> <minz> <maxx> <maxy> <maxz> (from Empty 'hb_<group>_<name>')
    - controller <idx> <bone> <axis> <min_deg> <max_deg> (from Armature custom props)
    - bodygroup / lod (from Armature custom props)
    - ragdoll <bone> <capsule|sphere|box> <radius> <length> <mass> <swing_deg> <twist_min> <twist_max>
      (from Bone custom properties `zr_shape`, `zr_radius`, `zr_length`, `zr_mass`, `zr_swing`, `zr_twist_min`, `zr_twist_max`)
    """
    if axis_mat is None:
        axis_mat = get_forward_axis_matrix("-Y")

    orig_pose_pos = arm_obj.data.pose_position
    arm_obj.data.pose_position = "REST"
    bpy.context.view_layer.update()

    arm_world_inv = arm_obj.matrix_world.inverted_safe()
    attachments = []
    hitboxes = []

    try:
        empties = sorted([o for o in scene.objects if o.type == "EMPTY"], key=lambda o: o.name)
        for emp in empties:
            name = emp.name.strip()
            bone_name = None
            if emp.parent == arm_obj and emp.parent_type == "BONE" and emp.parent_bone:
                bone_name = emp.parent_bone
            elif "bone" in emp and str(emp["bone"]) in bone_index_map:
                bone_name = str(emp["bone"])
            elif emp.parent and emp.parent.name in bone_index_map:
                bone_name = emp.parent.name

            if not bone_name or bone_name not in bone_index_map:
                continue

            b_idx = bone_index_map[bone_name]
            bone_bind_inv = bind_matrices_scaled[b_idx].inverted_safe()

            emp_arm = axis_mat @ (arm_world_inv @ emp.matrix_world)
            emp_scaled = emp_arm.copy()
            emp_scaled[0][3] *= scale_factor
            emp_scaled[1][3] *= scale_factor
            emp_scaled[2][3] *= scale_factor

            # 1) Attachment: att_<name>
            if name.lower().startswith("att_"):
                att_name = name[4:].strip() or name
                local_pos = bone_bind_inv @ Vector((emp_scaled[0][3], emp_scaled[1][3], emp_scaled[2][3]))
                attachments.append({
                    "name": att_name,
                    "bone": bone_name,
                    "offset": (float(local_pos.x), float(local_pos.y), float(local_pos.z)),
                })

            # 2) Hitbox: hb_<group>_<name>
            m_hb = re.match(r"^hb_(\d+)(?:_.*)?$", name, re.IGNORECASE)
            if m_hb:
                group_id = int(m_hb.group(1))
                emp_to_bone = bone_bind_inv @ emp_scaled
                if "mins" in emp and "maxs" in emp:
                    raw_mins = [float(x) * scale_factor for x in emp["mins"]]
                    raw_maxs = [float(x) * scale_factor for x in emp["maxs"]]
                    corners = [
                        emp_to_bone @ Vector((x, y, z))
                        for x in (raw_mins[0], raw_maxs[0])
                        for y in (raw_mins[1], raw_maxs[1])
                        for z in (raw_mins[2], raw_maxs[2])
                    ]
                else:
                    disp = float(getattr(emp, "empty_display_size", 1.0)) * scale_factor
                    corners = []
                    for sx in (-1.0, 1.0):
                        for sy in (-1.0, 1.0):
                            for sz in (-1.0, 1.0):
                                c_local = Vector((sx * disp, sy * disp, sz * disp))
                                corners.append(emp_to_bone @ c_local)
                mins = [
                    min(c.x for c in corners),
                    min(c.y for c in corners),
                    min(c.z for c in corners),
                ]
                maxs = [
                    max(c.x for c in corners),
                    max(c.y for c in corners),
                    max(c.z for c in corners),
                ]
                for i in range(3):
                    if mins[i] > maxs[i]:
                        mins[i], maxs[i] = maxs[i], mins[i]
                hitboxes.append({
                    "group": group_id,
                    "bone": bone_name,
                    "mins": tuple(mins),
                    "maxs": tuple(maxs),
                })
    finally:
        arm_obj.data.pose_position = orig_pose_pos
        bpy.context.view_layer.update()

    # 3) Controllers on Armature or Armature data custom properties
    controllers = {}
    sources = [arm_obj, arm_obj.data]
    for src in sources:
        for k in src.keys():
            if k.startswith("_"):
                continue
            m_ctl = re.match(r"^controller_([0-3])$", k, re.IGNORECASE)
            if m_ctl:
                idx = int(m_ctl.group(1))
                parsed = parse_controller_prop(idx, src[k], bone_index_map)
                if parsed:
                    controllers[idx] = parsed
            elif k.lower() == "controllers":
                val = src[k]
                if isinstance(val, (list, tuple)):
                    for item in val:
                        parsed = parse_controller_prop(None, item, bone_index_map)
                        if parsed:
                            controllers[parsed["index"]] = parsed
                elif isinstance(val, str):
                    for line in val.splitlines():
                        parsed = parse_controller_prop(None, line, bone_index_map)
                        if parsed:
                            controllers[parsed["index"]] = parsed

    for b in arm_obj.data.bones:
        if b.name in bone_index_map and "controller" in b:
            parsed = parse_controller_prop(None, f"{b.name} {b['controller']}", bone_index_map)
            if parsed:
                controllers[parsed["index"]] = parsed

    # 4) Bodygroups and LODs from custom properties
    bodygroups = []
    mesh_names_set = {m["name"] for m in iqm_meshes}
    for src in sources:
        for k in src.keys():
            if k.lower().startswith("bodygroup_"):
                bg_name = k[10:].strip()
                choices = [c for c in str(src[k]).split() if c in mesh_names_set]
                if bg_name and choices:
                    bodygroups.append((bg_name, choices))

    lods = []
    for src in sources:
        for lvl in (1, 2):
            key = f"lod_{lvl}"
            if key in src and str(src[key]).strip():
                lods.append((lvl, str(src[key]).strip()))

    # 5) Ragdolls from Bone custom properties (in topological bone order)
    ragdolls = []
    bones_by_idx = sorted(bone_index_map.items(), key=lambda kv: kv[1])
    pose_bones_map = {pb.name: pb for pb in arm_obj.pose.bones} if arm_obj.pose else {}
    for b_name, _ in bones_by_idx:
        db = arm_obj.data.bones.get(b_name)
        pb = pose_bones_map.get(b_name)
        rd = collect_ragdoll_from_bone(b_name, db, pb, scale_factor=scale_factor)
        if rd:
            ragdolls.append(rd)

    return {
        "sequences": sequences,
        "attachments": attachments,
        "hitboxes": hitboxes,
        "controllers": [controllers[i] for i in sorted(controllers.keys())],
        "bodygroups": bodygroups,
        "lods": lods,
        "ragdolls": ragdolls,
    }


def parse_controller_prop(default_idx, raw_val, bone_index_map):
    """
    Parses controller specification from string or dict:
      - 'neck yaw -45 45' (with default_idx)
      - '0 neck yaw -45 45'
      - {'index': 0, 'bone': 'neck', 'axis': 'yaw', 'min': -45, 'max': 45}
    """
    if isinstance(raw_val, dict):
        idx = int(raw_val.get("index", default_idx if default_idx is not None else 0))
        bone = str(raw_val.get("bone", ""))
        axis = str(raw_val.get("axis", "yaw")).lower()
        mn = float(raw_val.get("min", -45.0))
        mx = float(raw_val.get("max", 45.0))
    else:
        tokens = str(raw_val).replace(":", " ").replace(",", " ").split()
        if len(tokens) == 4 and default_idx is not None:
            idx = int(default_idx)
            bone, axis, mn, mx = tokens[0], tokens[1].lower(), float(tokens[2]), float(tokens[3])
        elif len(tokens) == 5:
            if tokens[0].isdigit():
                idx = int(tokens[0])
                bone, axis, mn, mx = tokens[1], tokens[2].lower(), float(tokens[3]), float(tokens[4])
            elif tokens[1].isdigit():
                bone = tokens[0]
                idx = int(tokens[1])
                axis, mn, mx = tokens[2].lower(), float(tokens[3]), float(tokens[4])
            else:
                return None
        else:
            return None

    if idx < 0 or idx > 3 or bone not in bone_index_map or axis not in ("pitch", "yaw", "roll"):
        return None
    if mn > mx:
        mn, mx = mx, mn
    return {"index": idx, "bone": bone, "axis": axis, "min": mn, "max": mx}


def format_zsk_text(zsk_meta):
    """
    Formats the .zsk text file strictly adhering to ZSKEL_SPEC.md, zero_skel.c, and Task Q ragdoll spec.
    """
    lines = [
        "// Zero Engine Skeletal Sidecar (.zsk) v1",
        "// Generated by zero_export_skel.py",
        "",
    ]

    def quote_if_needed(s):
        s = str(s)
        if any(c.isspace() for c in s) or "//" in s or '"' in s:
            escaped = s.replace("\\", "\\\\").replace('"', '\\"')
            return f'"{escaped}"'
        return s

    # Sequences
    for seq in zsk_meta["sequences"]:
        parts = ["sequence", quote_if_needed(seq["name"]), "fps", f"{seq['fps']:.4g}"]
        if seq["loop"]:
            parts.append("loop")
        if seq.get("activity"):
            parts.extend(["activity", quote_if_needed(seq["activity"])])
        lines.append(" ".join(parts))

    # Events
    has_events = False
    for seq in zsk_meta["sequences"]:
        for frame_idx, ev_name, ev_params in seq["events"]:
            if not has_events:
                lines.append("")
                has_events = True
            line = f"event {quote_if_needed(seq['name'])} {int(frame_idx)} {quote_if_needed(ev_name)}"
            if ev_params:
                line += f" {ev_params}"
            lines.append(line)

    # Attachments
    if zsk_meta["attachments"]:
        lines.append("")
        for att in zsk_meta["attachments"]:
            ox, oy, oz = att["offset"]
            lines.append(
                f"attachment {quote_if_needed(att['name'])} {quote_if_needed(att['bone'])} "
                f"{ox:.6f} {oy:.6f} {oz:.6f}"
            )

    # Hitboxes
    if zsk_meta["hitboxes"]:
        lines.append("")
        for hb in zsk_meta["hitboxes"]:
            mn = hb["mins"]
            mx = hb["maxs"]
            lines.append(
                f"hitbox {int(hb['group'])} {quote_if_needed(hb['bone'])} "
                f"{mn[0]:.6f} {mn[1]:.6f} {mn[2]:.6f} {mx[0]:.6f} {mx[1]:.6f} {mx[2]:.6f}"
            )

    # Controllers
    if zsk_meta["controllers"]:
        lines.append("")
        for ctl in zsk_meta["controllers"]:
            lines.append(
                f"controller {int(ctl['index'])} {quote_if_needed(ctl['bone'])} {ctl['axis']} "
                f"{ctl['min']:.4g} {ctl['max']:.4g}"
            )

    # Bodygroups
    if zsk_meta["bodygroups"]:
        lines.append("")
        for bg_name, choices in zsk_meta["bodygroups"]:
            choices_str = " ".join(quote_if_needed(c) for c in choices)
            lines.append(f"bodygroup {quote_if_needed(bg_name)} {choices_str}")

    # LODs
    if zsk_meta["lods"]:
        lines.append("")
        for lvl, path in zsk_meta["lods"]:
            lines.append(f"lod {int(lvl)} {quote_if_needed(path)}")

    # Ragdolls
    if zsk_meta.get("ragdolls"):
        lines.append("")
        for rd in zsk_meta["ragdolls"]:
            lines.append(
                f"ragdoll {quote_if_needed(rd['bone'])} {rd['shape']} "
                f"{rd['radius']:.4g} {rd['length']:.4g} {rd['mass']:.4g} "
                f"{rd['swing']:.4g} {rd['twist_min']:.4g} {rd['twist_max']:.4g}"
            )

    lines.append("")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# IQM v2 Binary Serializer
# ---------------------------------------------------------------------------

def write_iqm_v2_binary(filepath, joints_data, poses_meta, num_framechannels, frame_shorts,
                        all_frames_bounds, iqm_anims, mesh_data, include_adjacency=True):
    """
    Serializes all chunks into an aligned IQM v2 binary file matching zero_skel.c requirements.
    """
    str_table = IQMStringTable()

    mesh_records = []
    for m in mesh_data["meshes"]:
        mesh_records.append((
            str_table.add(m["name"]),
            str_table.add(m["material"]),
            m["first_vertex"],
            m["num_vertices"],
            m["first_triangle"],
            m["num_triangles"],
        ))

    joint_records = []
    for j in joints_data:
        joint_records.append((
            str_table.add(j["name"]),
            j["parent"],
            j["channels"],
        ))

    anim_records = []
    for a in iqm_anims:
        anim_records.append((
            str_table.add(a["name"]),
            a["first_frame"],
            a["num_frames"],
            a["fps"],
            a["flags"],
        ))

    buf = bytearray(124)

    def align4():
        pad = (4 - (len(buf) & 3)) & 3
        if pad:
            buf.extend(b"\x00" * pad)

    def append_chunk(raw_bytes):
        if not raw_bytes:
            return 0
        align4()
        ofs = len(buf)
        buf.extend(raw_bytes)
        return ofs

    # 1. Text table
    text_bytes = str_table.get_bytes()
    num_text = len(text_bytes)
    ofs_text = append_chunk(text_bytes)

    # 2. Meshes (24 bytes each)
    meshes_bin = bytearray()
    for name_ofs, mat_ofs, fv, nv, ft, nt in mesh_records:
        meshes_bin.extend(struct.pack("<6I", name_ofs, mat_ofs, fv, nv, ft, nt))
    num_meshes = len(mesh_records)
    ofs_meshes = append_chunk(meshes_bin)

    # 3. Vertex data buffers + VertexArray headers
    positions = mesh_data["positions"]
    texcoords = mesh_data["texcoords"]
    normals = mesh_data["normals"]
    tangents = mesh_data["tangents"]
    blend_indices = mesh_data["blend_indices"]
    blend_weights = mesh_data["blend_weights"]
    colors = mesh_data["colors"]
    num_vertices = len(positions)

    pos_bin = bytearray()
    for p in positions:
        pos_bin.extend(struct.pack("<3f", *p))
    ofs_pos = append_chunk(pos_bin)

    uv_bin = bytearray()
    for uv in texcoords:
        uv_bin.extend(struct.pack("<2f", *uv))
    ofs_uv = append_chunk(uv_bin)

    nrm_bin = bytearray()
    for n in normals:
        nrm_bin.extend(struct.pack("<3f", *n))
    ofs_nrm = append_chunk(nrm_bin)

    tan_bin = bytearray()
    for t in tangents:
        tan_bin.extend(struct.pack("<4f", *t))
    ofs_tan = append_chunk(tan_bin)

    bi_bin = bytearray()
    for bi in blend_indices:
        bi_bin.extend(struct.pack("<4B", *bi))
    ofs_bi = append_chunk(bi_bin)

    bw_bin = bytearray()
    for bw in blend_weights:
        bw_bin.extend(struct.pack("<4B", *bw))
    ofs_bw = append_chunk(bw_bin)

    va_list = [
        (IQM_POSITION,     0, IQM_FLOAT, 3, ofs_pos),
        (IQM_TEXCOORD,     0, IQM_FLOAT, 2, ofs_uv),
        (IQM_NORMAL,       0, IQM_FLOAT, 3, ofs_nrm),
        (IQM_TANGENT,      0, IQM_FLOAT, 4, ofs_tan),
        (IQM_BLENDINDEXES, 0, IQM_UBYTE, 4, ofs_bi),
        (IQM_BLENDWEIGHTS, 0, IQM_UBYTE, 4, ofs_bw),
    ]

    if colors is not None:
        col_bin = bytearray()
        for c in colors:
            col_bin.extend(struct.pack("<4B", *c))
        ofs_col = append_chunk(col_bin)
        va_list.append((IQM_COLOR, 0, IQM_UBYTE, 4, ofs_col))

    va_bin = bytearray()
    for va in va_list:
        va_bin.extend(struct.pack("<5I", *va))
    num_vertexarrays = len(va_list)
    ofs_vertexarrays = append_chunk(va_bin)

    # 4. Triangles & Adjacency
    triangles = mesh_data["triangles"]
    tri_bin = bytearray()
    for t in triangles:
        tri_bin.extend(struct.pack("<3I", *t))
    num_triangles = len(triangles)
    ofs_triangles = append_chunk(tri_bin)

    if include_adjacency and num_triangles > 0:
        adj_list = compute_triangle_adjacency(triangles)
        adj_bin = bytearray()
        for a in adj_list:
            adj_bin.extend(struct.pack("<3I", *a))
        ofs_adjacency = append_chunk(adj_bin)
    else:
        ofs_adjacency = 0

    # 5. Joints (48 bytes each)
    joints_bin = bytearray()
    for name_ofs, parent_idx, ch in joint_records:
        joints_bin.extend(struct.pack("<Ii10f", name_ofs, parent_idx, *ch))
    num_joints = len(joint_records)
    ofs_joints = append_chunk(joints_bin)

    # 6. Poses (88 bytes each)
    poses_bin = bytearray()
    for pm in poses_meta:
        poses_bin.extend(struct.pack("<iI10f10f", pm["parent"], pm["mask"], *pm["offsets"], *pm["scales"]))
    num_poses = len(poses_meta)
    ofs_poses = append_chunk(poses_bin)

    # 7. Anims (20 bytes each)
    anims_bin = bytearray()
    for name_ofs, ff, nf, fps, flags in anim_records:
        anims_bin.extend(struct.pack("<3IfI", name_ofs, ff, nf, fps, flags))
    num_anims = len(anim_records)
    ofs_anims = append_chunk(anims_bin)

    # 8. Frames (uint16 array) & Bounds (32 bytes per frame)
    num_frames = len(all_frames_bounds)
    if num_frames > 0 and num_framechannels > 0:
        frames_bin = struct.pack(f"<{len(frame_shorts)}H", *frame_shorts)
        ofs_frames = append_chunk(frames_bin)
    else:
        ofs_frames = 0

    if num_frames > 0:
        bounds_bin = bytearray()
        for bnd in all_frames_bounds:
            bounds_bin.extend(struct.pack("<8f", *bnd))
        ofs_bounds = append_chunk(bounds_bin)
    else:
        ofs_bounds = 0

    align4()
    filesize = len(buf)

    header_fields = [
        IQM_VERSION,        # 0: version
        filesize,           # 1: filesize
        0,                  # 2: flags
        num_text,           # 3: num_text
        ofs_text,           # 4: ofs_text
        num_meshes,         # 5: num_meshes
        ofs_meshes,         # 6: ofs_meshes
        num_vertexarrays,   # 7: num_vertexarrays
        num_vertices,       # 8: num_vertices
        ofs_vertexarrays,   # 9: ofs_vertexarrays
        num_triangles,      # 10: num_triangles
        ofs_triangles,      # 11: ofs_triangles
        ofs_adjacency,      # 12: ofs_adjacency
        num_joints,         # 13: num_joints
        ofs_joints,         # 14: ofs_joints
        num_poses,          # 15: num_poses
        ofs_poses,          # 16: ofs_poses
        num_anims,          # 17: num_anims
        ofs_anims,          # 18: ofs_anims
        num_frames,         # 19: num_frames
        num_framechannels,  # 20: num_framechannels
        ofs_frames,         # 21: ofs_frames
        ofs_bounds,         # 22: ofs_bounds
        0,                  # 23: num_comment
        0,                  # 24: ofs_comment
        0,                  # 25: num_extensions
        0,                  # 26: ofs_extensions
    ]
    buf[:124] = struct.pack("<16s27I", IQM_MAGIC, *header_fields)

    os.makedirs(os.path.dirname(os.path.abspath(filepath)), exist_ok=True)
    with open(filepath, "wb") as f:
        f.write(buf)

    return filesize


# ---------------------------------------------------------------------------
# High-Level Export Entrypoint
# ---------------------------------------------------------------------------

def export_zero_skeletal_model(context, out_iqm_path, scale_factor=1.0, write_zsk=True, write_skin=True, forward_axis="-Y"):
    """
    Main export pipeline:
    1. Finds Armature and skinned Mesh(es)
    2. Topologically sorts bones (parent < child) and extracts bind pose (with forward_axis -> Quake +X)
    3. Extracts triangulated mesh vertices, UVs, normals, tangents, and normalized 4-bone weights
    4. Discovers Actions/sequences and samples all animation frames + bounds
    5. Writes <out>.iqm, <out>.zsk (including ragdolls, bodygroups, etc.), and <out>.png
    """
    scene = context.scene
    out_iqm_path = os.path.abspath(out_iqm_path)
    out_dir = os.path.dirname(out_iqm_path)
    model_stem = os.path.splitext(os.path.basename(out_iqm_path))[0]
    os.makedirs(out_dir, exist_ok=True)

    axis_mat = get_forward_axis_matrix(forward_axis)

    arm_obj, mesh_objs = find_armature_and_meshes(scene)
    ordered_bones, bone_index_map, parent_indices = collect_sorted_bones(arm_obj)

    joints_data = []
    bind_quats = []
    bind_matrices_scaled = []
    bind_inv_matrices = []
    arm_bind_matrices = [axis_mat @ bone.matrix_local for bone in ordered_bones]

    for b_idx, bone in enumerate(ordered_bones):
        p_idx = parent_indices[b_idx]
        m_arm = arm_bind_matrices[b_idx]
        if p_idx < 0:
            local_mat = m_arm
        else:
            local_mat = arm_bind_matrices[p_idx].inverted_safe() @ m_arm

        channels, q = decompose_local_matrix(local_mat, scale_factor, None)
        bind_quats.append(q)
        joints_data.append({
            "name": bone.name,
            "parent": p_idx,
            "channels": channels,
        })

        m_scaled = m_arm.copy()
        m_scaled[0][3] *= scale_factor
        m_scaled[1][3] *= scale_factor
        m_scaled[2][3] *= scale_factor
        bind_matrices_scaled.append(m_scaled)
        bind_inv_matrices.append(m_scaled.inverted_safe())

    skin_png = None
    skin_warn = None
    if write_skin:
        skin_png, _, skin_warn = export_skin_texture(mesh_objs, out_dir, model_stem)
        if skin_warn:
            print(f"ZeroSkelExport Notice: {skin_warn}")

    mesh_data = extract_meshes_bind_pose(
        context, arm_obj, mesh_objs, bone_index_map, scale_factor,
        default_material=model_stem, axis_mat=axis_mat
    )

    sequences = discover_sequences(scene, arm_obj)
    iqm_anims, all_frames_poses, all_frames_bounds = sample_animations(
        context, scene, arm_obj, ordered_bones, parent_indices,
        bind_quats, bind_inv_matrices, mesh_data, sequences, scale_factor,
        axis_mat=axis_mat
    )

    poses_meta, num_framechannels, frame_shorts = build_poses_and_frames_lump(
        len(ordered_bones), parent_indices, all_frames_poses
    )

    filesize = write_iqm_v2_binary(
        out_iqm_path, joints_data, poses_meta, num_framechannels,
        frame_shorts, all_frames_bounds, iqm_anims, mesh_data
    )

    out_zsk_path = os.path.splitext(out_iqm_path)[0] + ".zsk"
    zsk_meta = None
    if write_zsk:
        zsk_meta = collect_zsk_metadata(
            scene, arm_obj, bone_index_map, bind_matrices_scaled,
            sequences, mesh_data["meshes"], scale_factor, axis_mat=axis_mat
        )
        zsk_text = format_zsk_text(zsk_meta)
        with open(out_zsk_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(zsk_text)

    summary = {
        "iqm_path": out_iqm_path,
        "zsk_path": out_zsk_path if write_zsk else None,
        "skin_path": os.path.join(out_dir, skin_png) if skin_png else None,
        "filesize": filesize,
        "forward_axis": str(forward_axis).upper(),
        "num_bones": len(ordered_bones),
        "num_meshes": len(mesh_data["meshes"]),
        "num_vertices": len(mesh_data["positions"]),
        "num_triangles": len(mesh_data["triangles"]),
        "num_sequences": len(iqm_anims),
        "num_frames": len(all_frames_poses),
        "zsk_meta": zsk_meta,
    }
    print(
        f"ZeroSkelExport SUCCESS: {summary['num_bones']} bones, {summary['num_vertices']} verts, "
        f"{summary['num_triangles']} tris, {summary['num_sequences']} anims ({summary['num_frames']} frames), "
        f"forward_axis={summary['forward_axis']} -> '{out_iqm_path}' ({filesize} bytes)"
    )
    return summary


# ---------------------------------------------------------------------------
# Blender UI Operator & Menu Registration
# ---------------------------------------------------------------------------

class EXPORT_SCENE_OT_zero_skel_model(Operator, ExportHelper):
    """Export Armature and Skinned Mesh(es) to Zero Engine IQM v2 (.iqm) and .zsk"""
    bl_idname = "export_scene.zero_skel_model"
    bl_label = "Export Zero Skeletal Model (.iqm)"
    bl_options = {"PRESET", "UNDO"}

    filename_ext = ".iqm"
    filter_glob: StringProperty(default="*.iqm", options={"HIDDEN"})

    forward_axis: EnumProperty(
        name="Forward Axis",
        description="Blender forward axis mapped to Quake +X forward (Up is +Z)",
        items=FORWARD_AXIS_ITEMS,
        default="-Y",
    )
    scale: FloatProperty(
        name="Scale",
        description="Scale factor applied to positions and translations",
        default=1.0,
        min=0.001,
        max=1000.0,
    )
    write_zsk: BoolProperty(
        name="Write .zsk Sidecar",
        description="Export sequences, events, attachments, hitboxes, controllers, and ragdolls to .zsk",
        default=True,
    )
    write_skin: BoolProperty(
        name="Export Skin Texture (.png)",
        description="Export material Base Color texture as PNG alongside the IQM",
        default=True,
    )

    def execute(self, context):
        try:
            export_zero_skeletal_model(
                context,
                out_iqm_path=self.filepath,
                scale_factor=self.scale,
                write_zsk=self.write_zsk,
                write_skin=self.write_skin,
                forward_axis=self.forward_axis,
            )
        except Exception as exc:
            self.report({"ERROR"}, f"ZeroSkelExport failed: {exc}")
            return {"CANCELLED"}
        return {"FINISHED"}


def menu_func_export(self, context):
    self.layout.operator(EXPORT_SCENE_OT_zero_skel_model.bl_idname, text="Export Zero Skeletal Model (.iqm)")


def register():
    bpy.utils.register_class(EXPORT_SCENE_OT_zero_skel_model)
    bpy.types.TOPBAR_MT_file_export.append(menu_func_export)


def unregister():
    bpy.types.TOPBAR_MT_file_export.remove(menu_func_export)
    bpy.utils.unregister_class(EXPORT_SCENE_OT_zero_skel_model)


# ---------------------------------------------------------------------------
# CLI Headless Entrypoint
# ---------------------------------------------------------------------------

def main_cli():
    argv = sys.argv
    if "--" in argv:
        cli_args = argv[argv.index("--") + 1:]
    else:
        cli_args = []

    parser = argparse.ArgumentParser(description="Zero Engine Blender -> IQM v2 + .zsk Exporter")
    parser.add_argument("--out", "-o", required=True, help="Output .iqm file path (e.g. models/x.iqm)")
    parser.add_argument(
        "--forward-axis",
        default="-Y",
        choices=["-Y", "+X", "+Y", "-X", "-y", "+x", "+y", "-x"],
        help="Blender forward axis mapped to Quake +X (default: -Y)",
    )
    parser.add_argument("--scale", type=float, default=1.0, help="Export scale factor (default: 1.0)")
    parser.add_argument("--no-zsk", action="store_true", help="Disable .zsk sidecar generation")
    parser.add_argument("--no-skin", action="store_true", help="Disable skin texture PNG export")
    args = parser.parse_args(cli_args)

    export_zero_skeletal_model(
        bpy.context,
        out_iqm_path=args.out,
        scale_factor=args.scale,
        write_zsk=not args.no_zsk,
        write_skin=not args.no_skin,
        forward_axis=args.forward_axis.upper(),
    )


if __name__ == "__main__":
    if "--" in sys.argv:
        main_cli()
    else:
        register()
