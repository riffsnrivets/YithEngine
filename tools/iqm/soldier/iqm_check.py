# -*- coding: utf-8 -*-
"""
Zero Engine IQM v2 + .zsk Standalone Validator (iqm_check.py)
Part of Quake Zero / Zero Engine project (Task I & Task Q).

Independently parses and validates an IQM v2 binary file and its optional .zsk sidecar:
- Header magic, version (2), filesize, 4-byte aligned offsets, and chunk bounds
- Vertex arrays, finite float checks, blend index bounds (< num_joints), and weight sums (== 255, ~1.0)
- Bone hierarchy (parent == -1 or 0 <= parent < bone_index), unique names, unit quaternions, invertible bind matrices
- Pose channel masks, num_framechannels, frame stream decoding, frame bounds, and animation frame ranges
- .zsk syntax and cross-reference validation against IQM bone names, sequence names, frame counts, and mesh names
- Task Q: .zsk 'ragdoll' validation:
    ragdoll <bone> <capsule|sphere|box> <radius> <length> <mass> <swing_deg> <twist_min> <twist_max>
  Checks bone existence, sensible parameter ranges, nearest ragdoll ancestor resolution,
  total mass, and whether capsule/box dimensions & volume closely match the skinned mesh geometry.

Usage:
  python iqm_check.py path/to/model.iqm [--zsk path/to/model.zsk] [--json]
"""

import os
import sys
import math
import json
import struct
import argparse


IQM_MAGIC = b"INTERQUAKEMODEL\x00"
ZSKEL_MAX_BONES = 128
ZSKEL_MAX_SEQUENCES = 256
ZSKEL_MAX_MESHES = 256
ZSKEL_MAX_ARRAYS = 32
ZSKEL_NAME = 96

FORMAT_BYTES = {
    0: 1,  # BYTE
    1: 1,  # UBYTE
    2: 2,  # SHORT
    3: 2,  # USHORT
    4: 4,  # INT
    5: 4,  # UINT
    6: 2,  # HALF
    7: 4,  # FLOAT
    8: 8,  # DOUBLE
}

STD_ARRAY_SPECS = {
    0: ("POSITION",     7, 3),
    1: ("TEXCOORD",     7, 2),
    2: ("NORMAL",       7, 3),
    3: ("TANGENT",      7, 4),
    4: ("BLENDINDEXES", 1, 4),
    5: ("BLENDWEIGHTS", 1, 4),
    6: ("COLOR",        1, 4),
}


def mat34_from_pose(pos, quat, scale):
    x, y, z, w = quat
    sx, sy, sz = scale
    m = [
        [(1.0 - 2.0 * (y * y + z * z)) * sx, (2.0 * (x * y - z * w)) * sy,       (2.0 * (x * z + y * w)) * sz,       pos[0]],
        [(2.0 * (x * y + z * w)) * sx,       (1.0 - 2.0 * (x * x + z * z)) * sy, (2.0 * (y * z - x * w)) * sz,       pos[1]],
        [(2.0 * (x * z - y * w)) * sx,       (2.0 * (y * z + x * w)) * sx,       (1.0 - 2.0 * (x * x + y * y)) * sz, pos[2]],
    ]
    return m


def mat34_mul(a, b):
    out = [[0.0] * 4 for _ in range(3)]
    for i in range(3):
        for j in range(4):
            v = a[i][3] if j == 3 else 0.0
            for k in range(3):
                v += a[i][k] * b[k][j]
            out[i][j] = v
    return out


def mat34_det(m):
    return (
        m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
        - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
        + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])
    )


def shape_volume(shape: str, radius: float, length: float) -> float:
    """Analytical volume in cubic units for capsule, sphere, or box."""
    if shape == "capsule":
        return math.pi * (radius ** 2) * length + (4.0 / 3.0) * math.pi * (radius ** 3)
    elif shape == "sphere":
        return (4.0 / 3.0) * math.pi * (radius ** 3)
    elif shape == "box":
        return (2.0 * radius) * (2.0 * radius) * (length + 2.0 * radius)
    return 0.0


def tokenize_zsk_line(line):
    """
    Tokenizes a .zsk line matching zero_skel.c rules:
    - '//' starts a comment outside quotes
    - Quotes support \" and \\ escapes
    """
    tokens = []
    i = 0
    n = len(line)
    while i < n:
        while i < n and line[i].isspace():
            i += 1
        if i >= n or line[i:i+2] == "//":
            break
        if line[i] == '"':
            i += 1
            buf = []
            while i < n and line[i] != '"':
                if line[i] == "\\" and i + 1 < n and line[i + 1] in ('"', "\\"):
                    i += 1
                buf.append(line[i])
                i += 1
            if i >= n or line[i] != '"':
                raise ValueError("Unterminated quoted string")
            i += 1
            if i < n and not line[i].isspace() and line[i:i+2] != "//":
                raise ValueError("Unexpected character immediately after closing quote")
            tokens.append("".join(buf))
        else:
            start = i
            while i < n and not line[i].isspace() and line[i:i+2] != "//":
                i += 1
            tokens.append(line[start:i])
    return tokens


def validate_iqm_and_zsk(iqm_path, zsk_path=None):
    """
    Validates an IQM v2 file and its optional .zsk sidecar.
    Returns a report dictionary with 'ok' (bool), 'errors' (list), 'warnings' (list), and 'stats' (dict).
    """
    errors = []
    warnings = []
    stats = {}

    def err(msg):
        errors.append(msg)

    if not os.path.isfile(iqm_path):
        return {"ok": False, "errors": [f"IQM file not found: {iqm_path}"], "warnings": [], "stats": {}}

    with open(iqm_path, "rb") as f:
        b = f.read()

    file_len = len(b)
    stats["file_size"] = file_len

    if file_len < 124:
        return {"ok": False, "errors": [f"File too small for IQM header ({file_len} < 124 bytes)"], "warnings": [], "stats": stats}

    magic = b[:16]
    if magic != IQM_MAGIC:
        err(f"Invalid IQM magic: {magic!r}")

    h = struct.unpack("<27I", b[16:124])
    version, filesize, flags = h[0], h[1], h[2]
    num_text, ofs_text = h[3], h[4]
    num_meshes, ofs_meshes = h[5], h[6]
    num_vertexarrays, num_vertices, ofs_vertexarrays = h[7], h[8], h[9]
    num_triangles, ofs_triangles, ofs_adjacency = h[10], h[11], h[12]
    num_joints, ofs_joints = h[13], h[14]
    num_poses, ofs_poses = h[15], h[16]
    num_anims, ofs_anims = h[17], h[18]
    num_frames, num_framechannels, ofs_frames, ofs_bounds = h[19], h[20], h[21], h[22]
    num_comment, ofs_comment = h[23], h[24]
    num_extensions, ofs_extensions = h[25], h[26]

    stats.update({
        "version": version,
        "header_filesize": filesize,
        "num_meshes": num_meshes,
        "num_vertices": num_vertices,
        "num_triangles": num_triangles,
        "num_joints": num_joints,
        "num_poses": num_poses,
        "num_anims": num_anims,
        "num_frames": num_frames,
        "num_framechannels": num_framechannels,
    })

    if version != 2:
        err(f"Expected IQM version 2, got {version}")
    if filesize != file_len:
        err(f"Header filesize ({filesize}) does not match actual file length ({file_len})")

    def check_span(name, off, count, stride):
        if count == 0:
            if off != 0:
                err(f"{name}: count is 0 but offset is non-zero ({off})")
            return False
        if off < 124:
            err(f"{name}: offset ({off}) overlaps header (< 124)")
            return False
        if (off & 3) != 0:
            err(f"{name}: offset ({off}) is not 4-byte aligned")
            return False
        if off + count * stride > file_len:
            err(f"{name}: span [{off}..{off + count * stride}) exceeds file size ({file_len})")
            return False
        return True

    ok_text = check_span("text", ofs_text, num_text, 1)
    ok_meshes = check_span("meshes", ofs_meshes, num_meshes, 24)
    ok_va = check_span("vertexarrays", ofs_vertexarrays, num_vertexarrays, 20)
    ok_tris = check_span("triangles", ofs_triangles, num_triangles, 12)
    if ofs_adjacency != 0:
        check_span("adjacency", ofs_adjacency, num_triangles, 12)
    ok_joints = check_span("joints", ofs_joints, num_joints, 48)
    ok_poses = check_span("poses", ofs_poses, num_poses, 88)
    ok_anims = check_span("anims", ofs_anims, num_anims, 20)
    ok_frames = check_span("frames", ofs_frames, num_frames * num_framechannels, 2)
    if ofs_bounds != 0:
        ok_bounds = check_span("bounds", ofs_bounds, num_frames, 32)
    else:
        ok_bounds = False
    check_span("comment", ofs_comment, num_comment, 1)

    if ok_text:
        if b[ofs_text] != 0:
            err("Text table must start with a leading NUL byte (offset 0 = empty string)")

    def read_str(str_ofs, context_label):
        if not ok_text or str_ofs >= num_text:
            err(f"{context_label}: string offset {str_ofs} out of range (num_text={num_text})")
            return ""
        start = ofs_text + str_ofs
        end = b.find(b"\x00", start, ofs_text + num_text)
        if end < 0:
            err(f"{context_label}: unterminated string at offset {str_ofs}")
            return ""
        s = b[start:end].decode("utf-8", errors="replace")
        if (end - start) >= ZSKEL_NAME:
            err(f"{context_label}: string '{s}' exceeds ZSKEL_NAME ({ZSKEL_NAME})")
        return s

    # 1. Validate Joints & Hierarchy
    if num_joints == 0 or num_joints > ZSKEL_MAX_BONES:
        err(f"Invalid num_joints: {num_joints} (expected 1..{ZSKEL_MAX_BONES})")

    joint_names = []
    joint_parents = []
    bind_global = []

    if ok_joints:
        seen_bones = set()
        for i in range(num_joints):
            p = ofs_joints + i * 48
            name_ofs, parent = struct.unpack("<Ii", b[p:p + 8])
            ch = struct.unpack("<10f", b[p + 8:p + 48])
            jname = read_str(name_ofs, f"joint[{i}]")
            if not jname:
                err(f"joint[{i}] has empty name")
            elif jname in seen_bones:
                err(f"Duplicate bone name: '{jname}'")
            seen_bones.add(jname)
            joint_names.append(jname)
            joint_parents.append(parent)

            # Check parent < i topological order
            if parent != -1 and not (0 <= parent < i):
                err(f"Bone hierarchy violation at joint[{i}] ('{jname}'): parent={parent} must be -1 or < {i}")

            if not all(math.isfinite(x) for x in ch):
                err(f"joint[{i}] ('{jname}') has non-finite bind channel values")
            else:
                pos = ch[0:3]
                quat = ch[3:7]
                sca = ch[7:10]
                qnorm = math.sqrt(sum(c * c for c in quat))
                if abs(qnorm - 1.0) > 1e-3:
                    err(f"joint[{i}] ('{jname}') bind quaternion is not unit length (norm={qnorm:.6f})")
                if qnorm > 1e-12:
                    quat = tuple(c / qnorm for c in quat)
                local_m = mat34_from_pose(pos, quat, sca)
                if parent < 0 or parent >= len(bind_global):
                    gm = local_m
                else:
                    gm = mat34_mul(bind_global[parent], local_m)
                bind_global.append(gm)
                det = mat34_det(gm)
                if not math.isfinite(det) or abs(det) < 1e-10:
                    err(f"joint[{i}] ('{jname}') global bind matrix is singular (det={det})")

    stats["bones"] = joint_names

    # 2. Validate Poses & Frame Channels
    if num_poses and num_poses != num_joints:
        err(f"num_poses ({num_poses}) != num_joints ({num_joints})")
    if num_frames and num_poses != num_joints:
        err(f"num_frames ({num_frames}) > 0 requires num_poses == num_joints")

    poses_info = []
    if ok_poses:
        counted_channels = 0
        for i in range(num_poses):
            p = ofs_poses + i * 88
            parent, mask = struct.unpack("<iI", b[p:p + 8])
            offsets = struct.unpack("<10f", b[p + 8:p + 48])
            scales = struct.unpack("<10f", b[p + 48:p + 88])
            if i < len(joint_parents) and parent != joint_parents[i]:
                err(f"pose[{i}].parent ({parent}) != joint[{i}].parent ({joint_parents[i]})")
            if mask > 0x3FF:
                err(f"pose[{i}].channelmask (0x{mask:x}) exceeds 10-bit mask 0x3FF")
            if not all(math.isfinite(x) for x in offsets) or not all(math.isfinite(x) for x in scales):
                err(f"pose[{i}] has non-finite offset/scale values")
            for bit in range(10):
                if mask & (1 << bit):
                    counted_channels += 1
            poses_info.append((parent, mask, offsets, scales))

        if counted_channels != num_framechannels:
            err(f"Sum of pose channelmask bits ({counted_channels}) != header num_framechannels ({num_framechannels})")

    # Decode frames to verify every frame pose is finite and has valid quaternion
    if ok_frames and ok_poses and num_frames > 0:
        ch_cursor = 0
        for f_idx in range(num_frames):
            for b_idx in range(num_poses):
                _, mask, offsets, scales = poses_info[b_idx]
                vals = [0.0] * 10
                for c in range(10):
                    v = offsets[c]
                    if mask & (1 << c):
                        u_ofs = ofs_frames + 2 * ch_cursor
                        ch_cursor += 1
                        u_val = struct.unpack("<H", b[u_ofs:u_ofs + 2])[0]
                        v += u_val * scales[c]
                    vals[c] = v
                if not all(math.isfinite(x) for x in vals):
                    err(f"Non-finite decoded pose at frame {f_idx}, bone {b_idx}")
                    break
                qlen2 = sum(vals[3 + k] ** 2 for k in range(4))
                if qlen2 < 1e-12:
                    err(f"Zero quaternion decoded at frame {f_idx}, bone {b_idx}")
                    break

    # 3. Validate Animations
    anim_map = {}
    if ok_anims:
        for i in range(num_anims):
            p = ofs_anims + i * 20
            name_ofs, ff, nf, fps, aflags = struct.unpack("<3IfI", b[p:p + 20])
            aname = read_str(name_ofs, f"anim[{i}]")
            if not aname:
                err(f"anim[{i}] has empty name")
            elif aname in anim_map:
                err(f"Duplicate animation name: '{aname}'")
            if nf == 0 or ff + nf > num_frames:
                err(f"anim[{i}] ('{aname}') frame range [{ff}..{ff + nf}) out of bounds (num_frames={num_frames})")
            if not math.isfinite(fps) or fps <= 0.0:
                err(f"anim[{i}] ('{aname}') has invalid fps={fps}")
            anim_map[aname] = {
                "index": i,
                "first_frame": ff,
                "num_frames": nf,
                "fps": fps,
                "loop": bool(aflags & 1),
            }
    stats["sequences"] = anim_map

    # 4. Validate Bounds
    if ok_bounds:
        for i in range(num_frames):
            p = ofs_bounds + i * 32
            vals = struct.unpack("<8f", b[p:p + 32])
            if not all(math.isfinite(x) for x in vals):
                err(f"bounds[{i}] has non-finite values")
            elif vals[0] > vals[3] or vals[1] > vals[4] or vals[2] > vals[5]:
                err(f"bounds[{i}] has bbmin > bbmax: {vals[:3]} > {vals[3:6]}")
            elif vals[6] < 0.0 or vals[7] < 0.0:
                err(f"bounds[{i}] has negative radius: xy={vals[6]}, r={vals[7]}")

    # 5. Validate Meshes & Triangles
    mesh_names = []
    mesh_list = []
    tris_flat = struct.unpack_from(f"<{num_triangles * 3}I", b, ofs_triangles) if (ok_tris and num_triangles > 0) else ()
    if ok_meshes:
        for i in range(num_meshes):
            p = ofs_meshes + i * 24
            name_ofs, mat_ofs, fv, nv, ft, nt = struct.unpack("<6I", b[p:p + 24])
            mname = read_str(name_ofs, f"mesh[{i}].name")
            matname = read_str(mat_ofs, f"mesh[{i}].material")
            mesh_names.append(mname)
            mesh_list.append({
                "name": mname,
                "material": matname,
                "first_vertex": fv,
                "num_vertices": nv,
                "first_triangle": ft,
                "num_triangles": nt,
            })
            if fv + nv > num_vertices:
                err(f"mesh[{i}] ('{mname}') vertex range [{fv}..{fv + nv}) exceeds num_vertices ({num_vertices})")
            if ft + nt > num_triangles:
                err(f"mesh[{i}] ('{mname}') triangle range [{ft}..{ft + nt}) exceeds num_triangles ({num_triangles})")
            elif ok_tris:
                for t in range(ft, ft + nt):
                    tp = ofs_triangles + t * 12
                    v0, v1, v2 = struct.unpack("<3I", b[tp:tp + 12])
                    for vk in (v0, v1, v2):
                        if vk < fv or vk >= fv + nv:
                            err(f"mesh[{i}] ('{mname}') triangle {t} vertex {vk} outside mesh range [{fv}..{fv + nv})")
                            break
    stats["meshes"] = mesh_names

    # 6. Validate Vertex Arrays & Weights
    present_types = set()
    vertex_positions = []
    blend_indices_raw = ()
    blend_weights_raw = ()
    if ok_va:
        for i in range(num_vertexarrays):
            p = ofs_vertexarrays + i * 20
            vtype, vflags, vfmt, vsize, vofs = struct.unpack("<5I", b[p:p + 20])
            if vfmt not in FORMAT_BYTES:
                err(f"vertexarray[{i}] has invalid format {vfmt}")
                continue
            elem_bytes = FORMAT_BYTES[vfmt]
            if not check_span(f"vertexarray[{i}]_data", vofs, num_vertices * vsize, elem_bytes):
                continue

            if vtype in STD_ARRAY_SPECS:
                tname, exp_fmt, exp_size = STD_ARRAY_SPECS[vtype]
                if vtype in present_types:
                    err(f"Duplicate standard vertexarray type {tname} ({vtype})")
                present_types.add(vtype)
                if vfmt != exp_fmt or vsize != exp_size:
                    err(f"vertexarray {tname} has (format={vfmt}, size={vsize}), expected ({exp_fmt}, {exp_size})")

            if vfmt == 7:  # FLOAT
                floats = struct.unpack_from(f"<{num_vertices * vsize}f", b, vofs)
                if not all(math.isfinite(x) for x in floats):
                    err(f"vertexarray[{i}] contains non-finite float values")
                elif vtype == 0 and vsize == 3:
                    vertex_positions = [
                        (floats[v * 3], floats[v * 3 + 1], floats[v * 3 + 2])
                        for v in range(num_vertices)
                    ]

            if vtype == 4:  # BLENDINDEXES
                blend_indices_raw = struct.unpack_from(f"<{num_vertices * 4}B", b, vofs)
                bad_idx = [idx for idx in blend_indices_raw if idx >= num_joints]
                if bad_idx:
                    err(f"BLENDINDEXES contains bone index >= num_joints ({num_joints}): e.g. {bad_idx[0]}")

            if vtype == 5:  # BLENDWEIGHTS
                blend_weights_raw = struct.unpack_from(f"<{num_vertices * 4}B", b, vofs)
                bad_sums = 0
                min_sum = 255
                max_sum = 255
                for v_idx in range(num_vertices):
                    w4 = blend_weights_raw[v_idx * 4:(v_idx + 1) * 4]
                    s = sum(w4)
                    min_sum = min(min_sum, s)
                    max_sum = max(max_sum, s)
                    if s != 255:
                        bad_sums += 1
                stats["weight_sum_min"] = min_sum
                stats["weight_sum_max"] = max_sum
                stats["weight_sum_normalized_range"] = (round(min_sum / 255.0, 6), round(max_sum / 255.0, 6))
                if bad_sums > 0:
                    err(f"BLENDWEIGHTS: {bad_sums}/{num_vertices} vertices do not sum to 255 (range {min_sum}..{max_sum})")

    if num_vertices > 0:
        for req_type, req_name in ((0, "POSITION"), (4, "BLENDINDEXES"), (5, "BLENDWEIGHTS")):
            if req_type not in present_types:
                err(f"Missing required vertex array: {req_name}")

    vertex_blend = []
    if blend_indices_raw and blend_weights_raw:
        for v_idx in range(num_vertices):
            base = v_idx * 4
            pairs = []
            for k in range(4):
                bw = blend_weights_raw[base + k]
                if bw > 0:
                    pairs.append((blend_indices_raw[base + k], bw / 255.0))
            vertex_blend.append(pairs)

    mesh_geom_info = {
        "joint_names": joint_names,
        "joint_parents": joint_parents,
        "bind_global": bind_global,
        "meshes": mesh_list,
        "triangles": tris_flat,
        "vertex_positions": vertex_positions,
        "vertex_blend": vertex_blend,
    }

    # 7. Validate .zsk Sidecar if present/provided
    if zsk_path is None:
        candidate = os.path.splitext(iqm_path)[0] + ".zsk"
        if os.path.isfile(candidate):
            zsk_path = candidate

    if zsk_path is not None:
        if not os.path.isfile(zsk_path):
            err(f"ZSK sidecar file not found: {zsk_path}")
        else:
            with open(zsk_path, "r", encoding="utf-8") as f:
                zsk_text = f.read()
            bone_bind_map = {
                joint_names[i]: bind_global[i]
                for i in range(min(len(joint_names), len(bind_global)))
            }
            zsk_stats = validate_zsk_content(
                zsk_text, set(joint_names), anim_map, set(mesh_names), err, bone_bind_map, mesh_geom_info
            )
            stats["zsk"] = zsk_stats

    return {
        "ok": len(errors) == 0,
        "errors": errors,
        "warnings": warnings,
        "stats": stats,
    }


def validate_zsk_content(zsk_text, bone_names_set, anim_map, mesh_names_set, err_fn, bone_bind_map=None, mesh_geom_info=None):
    """
    Validates .zsk directives and cross-references with IQM bones, sequences, meshes, and ragdoll capsules.
    """
    zsk_summary = {
        "sequences": [],
        "events": [],
        "attachments": [],
        "hitboxes": [],
        "controllers": [],
        "bodygroups": [],
        "lods": [],
        "ragdolls": [],
        "ragdoll_summary": None,
    }
    seen_attachments = set()
    seen_bodygroups = set()
    seen_ragdolls = set()

    for line_no, raw_line in enumerate(zsk_text.splitlines(), start=1):
        try:
            tok = tokenize_zsk_line(raw_line)
        except ValueError as exc:
            err_fn(f".zsk:{line_no}: syntax error: {exc}")
            continue
        if not tok:
            continue

        cmd = tok[0]
        if cmd == "sequence":
            if len(tok) < 4 or tok[2] != "fps":
                err_fn(f".zsk:{line_no}: invalid 'sequence' syntax")
                continue
            seq_name = tok[1]
            if seq_name not in anim_map:
                err_fn(f".zsk:{line_no}: sequence '{seq_name}' not found in IQM animations")
            try:
                fps = float(tok[3])
                if not math.isfinite(fps) or fps <= 0:
                    err_fn(f".zsk:{line_no}: sequence '{seq_name}' has invalid fps {tok[3]}")
            except ValueError:
                err_fn(f".zsk:{line_no}: sequence '{seq_name}' non-numeric fps '{tok[3]}'")
                fps = 0.0

            loop = False
            activity = ""
            i = 4
            while i < len(tok):
                if tok[i] == "loop":
                    loop = True
                    i += 1
                elif tok[i] == "activity" and i + 1 < len(tok):
                    activity = tok[i + 1]
                    i += 2
                else:
                    err_fn(f".zsk:{line_no}: unexpected token '{tok[i]}' in sequence directive")
                    i += 1
            zsk_summary["sequences"].append({"name": seq_name, "fps": fps, "loop": loop, "activity": activity})

        elif cmd == "event":
            if len(tok) < 4:
                err_fn(f".zsk:{line_no}: 'event' requires at least <seq> <frame> <name>")
                continue
            seq_name, frame_str, ev_name = tok[1], tok[2], tok[3]
            params = " ".join(tok[4:])
            if seq_name not in anim_map:
                err_fn(f".zsk:{line_no}: event references unknown sequence '{seq_name}'")
            try:
                frame_idx = int(frame_str)
                if frame_idx < 0:
                    err_fn(f".zsk:{line_no}: event frame must be >= 0, got {frame_idx}")
                elif seq_name in anim_map and frame_idx >= anim_map[seq_name]["num_frames"]:
                    err_fn(
                        f".zsk:{line_no}: event frame {frame_idx} out of range for sequence '{seq_name}' "
                        f"(num_frames={anim_map[seq_name]['num_frames']})"
                    )
            except ValueError:
                err_fn(f".zsk:{line_no}: invalid event frame '{frame_str}'")
                frame_idx = -1
            zsk_summary["events"].append({"sequence": seq_name, "frame": frame_idx, "name": ev_name, "params": params})

        elif cmd == "attachment":
            if len(tok) != 6:
                err_fn(f".zsk:{line_no}: 'attachment' requires 5 arguments: <name> <bone> <ox> <oy> <oz>")
                continue
            att_name, bone_name = tok[1], tok[2]
            if att_name in seen_attachments:
                err_fn(f".zsk:{line_no}: duplicate attachment name '{att_name}'")
            seen_attachments.add(att_name)
            if bone_name not in bone_names_set:
                err_fn(f".zsk:{line_no}: attachment '{att_name}' references unknown bone '{bone_name}'")
            try:
                ofs = tuple(float(x) for x in tok[3:6])
                if not all(math.isfinite(x) for x in ofs):
                    err_fn(f".zsk:{line_no}: attachment '{att_name}' has non-finite offset")
            except ValueError:
                err_fn(f".zsk:{line_no}: attachment '{att_name}' has non-numeric offset")
                ofs = (0.0, 0.0, 0.0)
            model_pos = None
            if bone_bind_map and bone_name in bone_bind_map and all(math.isfinite(x) for x in ofs):
                m = bone_bind_map[bone_name]
                mx = m[0][0] * ofs[0] + m[0][1] * ofs[1] + m[0][2] * ofs[2] + m[0][3]
                my = m[1][0] * ofs[0] + m[1][1] * ofs[1] + m[1][2] * ofs[2] + m[1][3]
                mz = m[2][0] * ofs[0] + m[2][1] * ofs[1] + m[2][2] * ofs[2] + m[2][3]
                model_pos = (round(mx, 4), round(my, 4), round(mz, 4))
                if att_name.lower() in ("muzzle", "eyes") and mx <= 0.0:
                    err_fn(
                        f".zsk:{line_no}: attachment '{att_name}' model_pos=({mx:.3f}, {my:.3f}, {mz:.3f}) "
                        f"is not in front of the model (expected Quake +X > 0)"
                    )
            zsk_summary["attachments"].append({
                "name": att_name,
                "bone": bone_name,
                "offset": ofs,
                "model_pos": model_pos,
            })

        elif cmd == "hitbox":
            if len(tok) != 9:
                err_fn(f".zsk:{line_no}: 'hitbox' requires 8 arguments: <group> <bone> <minx..z> <maxx..z>")
                continue
            bone_name = tok[2]
            if bone_name not in bone_names_set:
                err_fn(f".zsk:{line_no}: hitbox references unknown bone '{bone_name}'")
            try:
                grp = int(tok[1])
                mins = tuple(float(x) for x in tok[3:6])
                maxs = tuple(float(x) for x in tok[6:9])
                for k in range(3):
                    if mins[k] > maxs[k]:
                        err_fn(f".zsk:{line_no}: hitbox on '{bone_name}' has mins[{k}] > maxs[{k}] ({mins[k]} > {maxs[k]})")
            except ValueError:
                err_fn(f".zsk:{line_no}: hitbox has non-numeric parameters")
                grp, mins, maxs = 0, (0, 0, 0), (0, 0, 0)
            model_center = None
            if bone_bind_map and bone_name in bone_bind_map:
                m = bone_bind_map[bone_name]
                cx = 0.5 * (mins[0] + maxs[0])
                cy = 0.5 * (mins[1] + maxs[1])
                cz = 0.5 * (mins[2] + maxs[2])
                wx = m[0][0] * cx + m[0][1] * cy + m[0][2] * cz + m[0][3]
                wy = m[1][0] * cx + m[1][1] * cy + m[1][2] * cz + m[1][3]
                wz = m[2][0] * cx + m[2][1] * cy + m[2][2] * cz + m[2][3]
                model_center = (round(wx, 4), round(wy, 4), round(wz, 4))
            zsk_summary["hitboxes"].append({
                "group": grp,
                "bone": bone_name,
                "mins": mins,
                "maxs": maxs,
                "model_center": model_center,
            })

        elif cmd == "controller":
            if len(tok) != 6:
                err_fn(f".zsk:{line_no}: 'controller' requires 5 arguments: <idx 0..3> <bone> <axis> <min> <max>")
                continue
            bone_name, axis = tok[2], tok[3]
            if bone_name not in bone_names_set:
                err_fn(f".zsk:{line_no}: controller references unknown bone '{bone_name}'")
            if axis not in ("pitch", "yaw", "roll"):
                err_fn(f".zsk:{line_no}: controller axis must be pitch|yaw|roll, got '{axis}'")
            try:
                c_idx = int(tok[1])
                if not (0 <= c_idx <= 3):
                    err_fn(f".zsk:{line_no}: controller index must be 0..3, got {c_idx}")
                mn, mx = float(tok[4]), float(tok[5])
                if mn > mx:
                    err_fn(f".zsk:{line_no}: controller min_deg ({mn}) > max_deg ({mx})")
            except ValueError:
                err_fn(f".zsk:{line_no}: controller has non-numeric values")
                c_idx, mn, mx = 0, 0.0, 0.0
            zsk_summary["controllers"].append({"index": c_idx, "bone": bone_name, "axis": axis, "min": mn, "max": mx})

        elif cmd == "bodygroup":
            if len(tok) < 3:
                err_fn(f".zsk:{line_no}: 'bodygroup' requires <name> <mesh1> [...]")
                continue
            bg_name = tok[1]
            if bg_name in seen_bodygroups:
                err_fn(f".zsk:{line_no}: duplicate bodygroup '{bg_name}'")
            seen_bodygroups.add(bg_name)
            for mname in tok[2:]:
                if mname != "blank" and mname not in mesh_names_set:
                    err_fn(f".zsk:{line_no}: bodygroup '{bg_name}' references unknown mesh '{mname}'")
            zsk_summary["bodygroups"].append({"name": bg_name, "meshes": tok[2:]})

        elif cmd == "lod":
            if len(tok) != 3:
                err_fn(f".zsk:{line_no}: 'lod' requires <level 1|2> <file.iqm>")
                continue
            try:
                lvl = int(tok[1])
                if lvl not in (1, 2):
                    err_fn(f".zsk:{line_no}: lod level must be 1 or 2, got {lvl}")
            except ValueError:
                err_fn(f".zsk:{line_no}: non-integer lod level '{tok[1]}'")
                lvl = 0
            zsk_summary["lods"].append({"level": lvl, "path": tok[2]})

        elif cmd == "ragdoll":
            if len(tok) != 9:
                err_fn(
                    f".zsk:{line_no}: 'ragdoll' requires 8 arguments: "
                    f"<bone> <capsule|sphere|box> <radius> <length> <mass> <swing_deg> <twist_min> <twist_max>"
                )
                continue
            bone_name, shape = tok[1], tok[2]
            if bone_name in seen_ragdolls:
                err_fn(f".zsk:{line_no}: duplicate ragdoll entry for bone '{bone_name}'")
            seen_ragdolls.add(bone_name)
            if bone_name not in bone_names_set:
                err_fn(f".zsk:{line_no}: ragdoll references unknown bone '{bone_name}'")
            if shape not in ("capsule", "sphere", "box"):
                err_fn(f".zsk:{line_no}: ragdoll on '{bone_name}' has invalid shape '{shape}' (expected capsule|sphere|box)")
            try:
                radius, length, mass, swing_deg, twist_min, twist_max = (float(x) for x in tok[3:9])
                if not all(math.isfinite(x) for x in (radius, length, mass, swing_deg, twist_min, twist_max)):
                    err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' has non-finite numeric values")
                if radius <= 0.0 or radius > 50.0:
                    err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' radius {radius} out of sensible range (0..50)")
                if length < 0.0 or length > 100.0:
                    err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' length {length} out of sensible range (0..100)")
                if shape == "sphere" and length > 1e-4:
                    err_fn(f".zsk:{line_no}: ragdoll sphere '{bone_name}' must have length 0 (got {length})")
                if mass <= 0.0 or mass > 100.0:
                    err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' mass {mass} out of sensible range (0..100)")
                if swing_deg < 0.0 or swing_deg > 180.0:
                    err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' swing_deg {swing_deg} out of range (0..180)")
                if twist_min < -180.0 or twist_max > 180.0 or twist_min > twist_max:
                    err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' twist range [{twist_min}, {twist_max}] invalid")
            except ValueError:
                err_fn(f".zsk:{line_no}: ragdoll '{bone_name}' has non-numeric values")
                radius, length, mass, swing_deg, twist_min, twist_max = 1.0, 1.0, 1.0, 0.0, 0.0, 0.0

            zsk_summary["ragdolls"].append({
                "bone": bone_name,
                "shape": shape,
                "radius": radius,
                "length": length,
                "mass": mass,
                "swing_deg": swing_deg,
                "twist_min": twist_min,
                "twist_max": twist_max,
                "volume": round(shape_volume(shape, radius, length), 2),
            })

        else:
            err_fn(f".zsk:{line_no}: unknown command '{cmd}'")

    # Cross-validate ragdoll hierarchy, total mass, and capsule-vs-mesh volume/extent fit
    if zsk_summary["ragdolls"] and mesh_geom_info:
        ragdolls = zsk_summary["ragdolls"]
        joint_names = mesh_geom_info["joint_names"]
        joint_parents = mesh_geom_info["joint_parents"]
        bind_global = mesh_geom_info["bind_global"]
        name_to_idx = {n: i for i, n in enumerate(joint_names)}
        ragdoll_idx_map = {name_to_idx[r["bone"]]: r for r in ragdolls if r["bone"] in name_to_idx}

        roots = []
        for r in ragdolls:
            if r["bone"] not in name_to_idx:
                continue
            b_idx = name_to_idx[r["bone"]]
            p = joint_parents[b_idx]
            while p >= 0 and p not in ragdoll_idx_map:
                p = joint_parents[p]
            if p < 0:
                r["ragdoll_parent"] = None
                roots.append(r["bone"])
                if abs(r["swing_deg"]) > 1e-4 or abs(r["twist_min"]) > 1e-4 or abs(r["twist_max"]) > 1e-4:
                    err_fn(
                        f"ragdoll root bone '{r['bone']}' must have swing=0 and twist=0..0 "
                        f"(got swing={r['swing_deg']}, twist={r['twist_min']}..{r['twist_max']})"
                    )
            else:
                r["ragdoll_parent"] = joint_names[p]

        if len(roots) != 1:
            err_fn(f"ragdoll hierarchy must have exactly 1 root bone, found {len(roots)}: {roots}")

        total_mass = sum(r["mass"] for r in ragdolls)
        if total_mass < 20.0 or total_mass > 200.0:
            err_fn(f"ragdoll total mass ({total_mass:.2f} kg) outside realistic humanoid range (20..200 kg)")

        total_ragdoll_vol = sum(r["volume"] for r in ragdolls)

        # Compute closed mesh volume (using first active option of each bodygroup so mutually exclusive meshes aren't double-counted)
        excluded_meshes = set()
        for bg in zsk_summary["bodygroups"]:
            if len(bg["meshes"]) > 1:
                for extra_m in bg["meshes"][1:]:
                    excluded_meshes.add(extra_m)

        mesh_vol = 0.0
        verts = mesh_geom_info["vertex_positions"]
        tris = mesh_geom_info["triangles"]
        for m in mesh_geom_info["meshes"]:
            if m["name"] in excluded_meshes:
                continue
            ft = m["first_triangle"]
            nt = m["num_triangles"]
            for t in range(ft, ft + nt):
                i0, i1, i2 = tris[t * 3], tris[t * 3 + 1], tris[t * 3 + 2]
                v0, v1, v2 = verts[i0], verts[i1], verts[i2]
                cx = v1[1] * v2[2] - v1[2] * v2[1]
                cy = v1[2] * v2[0] - v1[0] * v2[2]
                cz = v1[0] * v2[1] - v1[1] * v2[0]
                mesh_vol += (v0[0] * cx + v0[1] * cy + v0[2] * cz) / 6.0
        mesh_vol = abs(mesh_vol)

        vol_ratio = (total_ragdoll_vol / mesh_vol) if mesh_vol > 1e-3 else 1.0
        if vol_ratio < 0.35 or vol_ratio > 2.50:
            err_fn(
                f"ragdoll total capsule volume ({total_ragdoll_vol:.1f}) does not closely match "
                f"skinned mesh volume ({mesh_vol:.1f}), ratio={vol_ratio:.2f} (expected 0.35..2.50)"
            )

        # Map each skeleton bone to its nearest ragdoll ancestor (or self) and check per-capsule extent fit
        bone_to_ragdoll = {}
        for j_idx in range(len(joint_names)):
            curr = j_idx
            while curr >= 0 and curr not in ragdoll_idx_map:
                curr = joint_parents[curr]
            if curr >= 0:
                bone_to_ragdoll[j_idx] = ragdoll_idx_map[curr]["bone"]

        ragdoll_verts = {r["bone"]: [] for r in ragdolls}
        weapon_idx = name_to_idx.get("weapon_r", -1)
        for v_idx, pairs in enumerate(mesh_geom_info["vertex_blend"]):
            if not pairs:
                continue
            dom_bone, _ = max(pairs, key=lambda x: x[1])
            if dom_bone == weapon_idx:
                continue
            r_name = bone_to_ragdoll.get(dom_bone)
            if r_name in ragdoll_verts:
                ragdoll_verts[r_name].append(verts[v_idx])

        for r in ragdolls:
            if r["bone"] not in name_to_idx:
                continue
            pts = ragdoll_verts.get(r["bone"], [])
            if not pts:
                err_fn(f"ragdoll bone '{r['bone']}' has no associated skinned mesh vertices")
                continue
            b_idx = name_to_idx[r["bone"]]
            gm = bind_global[b_idx]
            bx, by, bz = gm[0][3], gm[1][3], gm[2][3]
            max_dist = max(math.sqrt((p[0] - bx) ** 2 + (p[1] - by) ** 2 + (p[2] - bz) ** 2) for p in pts)
            cap_reach = r["length"] + 2.0 * r["radius"]
            if cap_reach < 0.25 * max_dist or cap_reach > 3.5 * max_dist:
                err_fn(
                    f"ragdoll '{r['bone']}' capsule extent (L+2r={cap_reach:.2f}) poorly matches "
                    f"skinned vertex extent ({max_dist:.2f})"
                )

        zsk_summary["ragdoll_summary"] = {
            "count": len(ragdolls),
            "root": roots[0] if roots else None,
            "total_mass_kg": round(total_mass, 2),
            "total_ragdoll_volume": round(total_ragdoll_vol, 1),
            "mesh_volume": round(mesh_vol, 1),
            "volume_ratio": round(vol_ratio, 3),
        }

    return zsk_summary


# Backward-compatible aliases so scripts calling validate_iqm / validate_zsk also work
def validate_iqm(iqm_path: str) -> dict:
    rep = validate_iqm_and_zsk(iqm_path)
    if not rep["ok"]:
        raise RuntimeError("; ".join(rep["errors"]))
    return rep["stats"]


def main():
    parser = argparse.ArgumentParser(description="Validate Zero Engine IQM v2 (.iqm) and sidecar (.zsk)")
    parser.add_argument("iqm", help="Path to .iqm file")
    parser.add_argument("--zsk", help="Optional explicit path to .zsk file (auto-detected if omitted)")
    parser.add_argument("--json", action="store_true", help="Output validation report as JSON")
    args = parser.parse_args()

    report = validate_iqm_and_zsk(args.iqm, args.zsk)
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        st = report["stats"]
        print(f"=== IQM v2 + ZSK Validation: {os.path.basename(args.iqm)} ===")
        print(
            f"  Version: {st.get('version')} | Size: {st.get('file_size')} bytes | "
            f"Meshes: {st.get('num_meshes')} ({', '.join(st.get('meshes', []))}) | "
            f"Verts: {st.get('num_vertices')} | Tris: {st.get('num_triangles')}"
        )
        print(
            f"  Bones: {st.get('num_joints')} | Sequences: {st.get('num_anims')} | "
            f"Total Frames: {st.get('num_frames')} | Frame Channels: {st.get('num_framechannels')}"
        )
        if "weight_sum_normalized_range" in st:
            print(f"  Vertex Weight Sum Range: {st['weight_sum_min']}..{st['weight_sum_max']} / 255 {st['weight_sum_normalized_range']}")
        if "zsk" in st:
            z = st["zsk"]
            print(
                f"  ZSK Sidecar: {len(z['sequences'])} sequences, {len(z['events'])} events, "
                f"{len(z['attachments'])} attachments, {len(z['hitboxes'])} hitboxes, "
                f"{len(z['controllers'])} controllers, {len(z['bodygroups'])} bodygroups, "
                f"{len(z['ragdolls'])} ragdoll parts"
            )
            for att in z["attachments"]:
                mp = att.get("model_pos")
                if mp is not None:
                    print(f"    Attachment '{att['name']}' (bone '{att['bone']}'): model_pos=({mp[0]:.2f}, {mp[1]:.2f}, {mp[2]:.2f})")
            if z.get("ragdoll_summary"):
                rs = z["ragdoll_summary"]
                print(
                    f"    Ragdoll Summary: {rs['count']} parts (root='{rs['root']}'), "
                    f"total_mass={rs['total_mass_kg']:.1f} kg, "
                    f"V_ragdoll={rs['total_ragdoll_volume']:.1f} vs V_mesh={rs['mesh_volume']:.1f} "
                    f"(ratio={rs['volume_ratio']:.2f})"
                )
        if report["ok"]:
            print("RESULT: PASS (0 errors)")
        else:
            print(f"RESULT: FAIL ({len(report['errors'])} errors):")
            for e in report["errors"]:
                print(f"  [ERROR] {e}")

    sys.exit(0 if report["ok"] else 1)


if __name__ == "__main__":
    main()
