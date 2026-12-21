"""Builds the Parallax launcher's sunset scene in Blender and bakes it.

Everything expensive is calculated here, once, with Cycles: sunlight, sky
light, bounce light, soft shadows, ambient occlusion, procedural materials,
distance haze, the sun's reflection on the sea, and the light shafts through
the window. The launcher then only draws textured triangles.

Outputs (in assets/room/):
  room.bin     - cameras + triangle meshes (see "File format" below)
  room.jpg     - room atlas (materials x lighting)
  outside.jpg  - hills and islands atlas
  sea.jpg      - the sea, baked as seen from the camera (sun reflection included)
  sky.jpg      - sky dome
  volume.jpg   - light shafts (haze lit by the sun), rendered from a wide camera;
                 the launcher projects it onto everything with that camera

Run with the Blender Python module (pip install bpy) or inside Blender:
  python tools/bake_room.py [--quick]

File format (little-endian):
  char[4] "PRLX", u32 version=2
  f32[3] camera position, f32[3] camera target, f32 vertical fov (degrees)
  f32 volume camera vertical fov (degrees), f32 volume camera aspect
      (the volume camera sits at the camera position and looks at the target)
  u32 mesh count, then per mesh:
    u32 texture (0 room, 1 outside, 2 sea, 3 sky), u32 vertex count,
    vertex count x (f32 x, y, z, u, v)   -- non-indexed triangles
  Coordinates are Y-up, left-handed (Direct3D). UV origin is top-left.
"""

import math
import os
import struct
import sys

import bpy  # must come before bmesh when using the pip bpy module
import bmesh
import numpy as np
from mathutils import Matrix, Vector

QUICK = "--quick" in sys.argv
ROOM_ONLY = "--room-only" in sys.argv  # re-bake just the room texture; keep the other files
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets", "room")

ALBEDO_RES = 1024 if QUICK else 2048
LIGHT_RES = 512 if QUICK else 1024
LIGHT_SAMPLES = 32 if QUICK else 512
OUTSIDE_RES = 512 if QUICK else 1024
OUTSIDE_SAMPLES = 16 if QUICK else 256
SEA_RES = (1024, 512) if QUICK else (2048, 1024)
SEA_SAMPLES = 16 if QUICK else 128
VOLUME_RES = (640, 320) if QUICK else (1280, 640)
VOLUME_SAMPLES = 32 if QUICK else 512
EXPOSURE = 1.0

# Camera (Blender coordinates: Z up, meters). The room's floor is at z = 0;
# the house stands on a hill, so the sea is well below.
CAM_POS = Vector((-2.6, -3.9, 1.45))
CAM_TARGET = Vector((-1.3, 3.0, 1.25))
CAM_FOV_DEG = 46.0
VOLUME_FOV_DEG = 72.0   # wider than the view, so parallax and wide windows stay covered
VOLUME_ASPECT = 2.0
SEA_Z = -7.0

# Sun: low over the sea, just above the top of the window as seen from the camera,
# so its light comes down through the window in shafts in front of the camera.
SUN_ELEVATION = math.radians(11.0)
SUN_AZIMUTH = math.radians(30.0)  # from +y toward +x
SUN_DIR = Vector((math.sin(SUN_AZIMUTH) * math.cos(SUN_ELEVATION),
                  math.cos(SUN_AZIMUTH) * math.cos(SUN_ELEVATION),
                  math.sin(SUN_ELEVATION)))
SUN_COLOR = (1.0, 0.40, 0.10)

# Sky dome: a patch of sphere around the camera, covering what the window shows.
DOME_RADIUS = 2800.0
DOME_AZ = (math.radians(-40), math.radians(85))
DOME_EL = (math.radians(-6), math.radians(45))
DOME_RES = (2048, 1024)

# Haze: far things fade toward this color (also the sky color at the horizon).
HAZE_COLOR = (1.0, 0.36, 0.10)
HAZE_STRENGTH = 1.1
HAZE_DISTANCE = 1500.0

# ---------------------------------------------------------------------------
# Scene setup

def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = LIGHT_SAMPLES
    scene.cycles.volume_bounces = 0
    scene.cycles.max_bounces = 6
    scene.cycles.diffuse_bounces = 4
    scene.cycles.glossy_bounces = 1
    scene.cycles.use_denoising = False
    return scene


def node_material(name):
    mat = bpy.data.materials.new(name)
    try:
        mat.use_nodes = True
    except Exception:
        pass
    return mat


def principled(name, color, builder=None):
    """A diffuse material. `builder(nodes, links, bsdf)` can add procedural texture."""
    mat = node_material(name)
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    bsdf = next(n for n in nodes if n.type == "BSDF_PRINCIPLED")
    bsdf.inputs["Base Color"].default_value = (*color, 1.0)
    bsdf.inputs["Roughness"].default_value = 1.0
    if builder:
        builder(nodes, links, bsdf)
    return mat


def coords(nodes):
    tc = nodes.new("ShaderNodeTexCoord")
    return tc.outputs["Object"]


def wood_floor(nodes, links, bsdf):
    brick = nodes.new("ShaderNodeTexBrick")
    brick.offset = 0.5
    brick.squash = 1.0
    brick.inputs["Color1"].default_value = (0.36, 0.20, 0.11, 1)
    brick.inputs["Color2"].default_value = (0.28, 0.15, 0.08, 1)
    brick.inputs["Mortar"].default_value = (0.12, 0.06, 0.035, 1)
    brick.inputs["Scale"].default_value = 1.0
    brick.inputs["Mortar Size"].default_value = 0.004
    brick.inputs["Brick Width"].default_value = 1.4
    brick.inputs["Row Height"].default_value = 0.18
    links.new(coords(nodes), brick.inputs["Vector"])
    grain = nodes.new("ShaderNodeTexNoise")
    grain.inputs["Scale"].default_value = 9.0
    grain.inputs["Detail"].default_value = 6.0
    mapping = nodes.new("ShaderNodeMapping")
    mapping.inputs["Scale"].default_value = (0.25, 4.0, 1.0)
    links.new(coords(nodes), mapping.inputs["Vector"])
    links.new(mapping.outputs["Vector"], grain.inputs["Vector"])
    mix = nodes.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    mix.blend_type = "MULTIPLY"
    mix.inputs["Factor"].default_value = 0.35
    links.new(brick.outputs["Color"], mix.inputs["A"])
    links.new(grain.outputs["Color"], mix.inputs["B"])
    links.new(mix.outputs["Result"], bsdf.inputs["Base Color"])


def subtle_noise(scale, amount):
    def build(nodes, links, bsdf):
        base = tuple(bsdf.inputs["Base Color"].default_value)
        noise = nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = scale
        noise.inputs["Detail"].default_value = 4.0
        links.new(coords(nodes), noise.inputs["Vector"])
        ramp = nodes.new("ShaderNodeMix")
        ramp.data_type = "RGBA"
        ramp.inputs["A"].default_value = tuple(c * (1 - amount) for c in base[:3]) + (1,)
        ramp.inputs["B"].default_value = tuple(min(1, c * (1 + amount)) for c in base[:3]) + (1,)
        links.new(noise.outputs["Fac"], ramp.inputs["Factor"])
        links.new(ramp.outputs["Result"], bsdf.inputs["Base Color"])
    return build


def striped_rug(nodes, links, bsdf):
    wave = nodes.new("ShaderNodeTexWave")
    wave.wave_type = "BANDS"
    wave.bands_direction = "X"
    wave.inputs["Scale"].default_value = 1.6
    wave.inputs["Distortion"].default_value = 0.0
    links.new(coords(nodes), wave.inputs["Vector"])
    ramp = nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.interpolation = "CONSTANT"
    ramp.color_ramp.elements[0].color = (0.55, 0.20, 0.14, 1)
    ramp.color_ramp.elements[1].position = 0.75
    ramp.color_ramp.elements[1].color = (0.80, 0.62, 0.42, 1)
    links.new(wave.outputs["Fac"], ramp.inputs["Fac"])
    links.new(ramp.outputs["Color"], bsdf.inputs["Base Color"])


def make_materials():
    m = {}
    m["floor"] = principled("Floor", (0.3, 0.17, 0.09), wood_floor)
    m["wall"] = principled("Wall", (0.72, 0.64, 0.56), subtle_noise(3.0, 0.05))
    m["ceiling"] = principled("Ceiling", (0.75, 0.70, 0.64))
    m["frame"] = principled("Frame", (0.05, 0.05, 0.055))
    m["sill"] = principled("Sill", (0.62, 0.58, 0.52))
    m["sofa"] = principled("Sofa", (0.05, 0.30, 0.30), subtle_noise(40.0, 0.12))
    m["cushion"] = principled("Cushion", (0.75, 0.45, 0.25), subtle_noise(40.0, 0.1))
    m["rug"] = principled("Rug", (0.6, 0.3, 0.2), striped_rug)
    m["walnut"] = principled("Walnut", (0.14, 0.075, 0.045), subtle_noise(12.0, 0.15))
    m["black"] = principled("Black", (0.03, 0.03, 0.03))
    m["shade"] = principled("Shade", (0.85, 0.78, 0.66))
    m["pot"] = principled("Pot", (0.55, 0.24, 0.13), subtle_noise(20.0, 0.1))
    m["leaf"] = principled("Leaf", (0.08, 0.22, 0.08), subtle_noise(10.0, 0.2))
    m["oak"] = principled("Oak", (0.45, 0.30, 0.17), subtle_noise(15.0, 0.1))
    m["book1"] = principled("Book1", (0.55, 0.12, 0.10))
    m["book2"] = principled("Book2", (0.10, 0.22, 0.40))
    m["book3"] = principled("Book3", (0.75, 0.65, 0.40))
    m["book4"] = principled("Book4", (0.15, 0.30, 0.18))
    return m


# ---------------------------------------------------------------------------
# Geometry: one bmesh for the whole room, one material slot per material.

class Builder:
    def __init__(self, materials):
        self.bm = bmesh.new()
        self.mats = list(materials.values())
        self.index = {name: i for i, name in enumerate(materials.keys())}

    def _finish(self, geom_faces, mat):
        for f in geom_faces:
            f.material_index = self.index[mat]

    def quad(self, a, b, c, d, mat):
        """A single-sided quad; corners counter-clockwise seen from the lit side."""
        vs = [self.bm.verts.new(v) for v in (a, b, c, d)]
        self._finish([self.bm.faces.new(vs)], mat)

    def box(self, lo, hi, mat, bevel=0.0, skip=()):
        """Axis-aligned box from corner lo to hi. skip: faces to leave out ('-x','+z',...)."""
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1.0)
        size = Vector(hi) - Vector(lo)
        center = (Vector(hi) + Vector(lo)) / 2
        bmesh.ops.scale(bm, vec=size, verts=bm.verts)
        if bevel > 0:
            bmesh.ops.bevel(bm, geom=list(bm.edges) + list(bm.verts), offset=bevel,
                            segments=2, profile=0.5, affect="EDGES", clamp_overlap=True)
        if skip:
            dead = []
            for f in bm.faces:
                n = f.normal
                for s in skip:
                    axis = "xyz".index(s[1])
                    if (n[axis] > 0.99 and s[0] == "+") or (n[axis] < -0.99 and s[0] == "-"):
                        dead.append(f)
            bmesh.ops.delete(bm, geom=list(set(dead)), context="FACES")
        bmesh.ops.translate(bm, vec=center, verts=bm.verts)
        self._merge(bm, mat)

    def cylinder(self, center, radius_bottom, radius_top, height, mat, segments=24, cap=True):
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=cap, cap_tris=False, segments=segments,
                              radius1=radius_bottom, radius2=radius_top, depth=height)
        bmesh.ops.translate(bm, vec=Vector(center) + Vector((0, 0, height / 2)), verts=bm.verts)
        self._merge(bm, mat)

    def blob(self, center, radii, mat, subdiv=2):
        bm = bmesh.new()
        bmesh.ops.create_icosphere(bm, subdivisions=subdiv, radius=1.0)
        bmesh.ops.scale(bm, vec=radii, verts=bm.verts)
        bmesh.ops.translate(bm, vec=center, verts=bm.verts)
        self._merge(bm, mat)

    def _merge(self, other, mat):
        mesh = bpy.data.meshes.new("tmp")
        other.to_mesh(mesh)
        other.free()
        start = len(self.bm.faces)
        self.bm.from_mesh(mesh)
        bpy.data.meshes.remove(mesh)
        self.bm.faces.ensure_lookup_table()
        self._finish(self.bm.faces[start:], mat)

    def to_object(self, name):
        mesh = bpy.data.meshes.new(name)
        self.bm.normal_update()
        self.bm.to_mesh(mesh)
        self.bm.free()
        for mat in self.mats:
            mesh.materials.append(mat)
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.scene.collection.objects.link(obj)
        return obj


def build_room(materials):
    b = Builder(materials)
    X0, X1, Y0, Y1, H = -4.0, 4.0, -5.0, 3.0, 3.2
    WX0, WX1, WZ0, WZ1 = -3.4, 3.4, 0.35, 2.75  # window opening
    T = 0.25  # wall thickness

    # Shell (single-sided, facing in)
    b.quad((X0, Y0, 0), (X1, Y0, 0), (X1, Y1, 0), (X0, Y1, 0), "floor")
    b.quad((X0, Y0, H), (X0, Y1, H), (X1, Y1, H), (X1, Y0, H), "ceiling")
    b.quad((X0, Y0, 0), (X0, Y1, 0), (X0, Y1, H), (X0, Y0, H), "wall")  # left  (x = X0)
    b.quad((X1, Y0, 0), (X1, Y0, H), (X1, Y1, H), (X1, Y1, 0), "wall")  # right (x = X1)
    b.quad((X0, Y0, 0), (X0, Y0, H), (X1, Y0, H), (X1, Y0, 0), "wall")  # back  (y = Y0)

    # Window wall (y = Y1 .. Y1 + T) around the opening
    b.box((X0, Y1, 0), (WX0, Y1 + T, H), "wall", skip=("+y",))
    b.box((WX1, Y1, 0), (X1, Y1 + T, H), "wall", skip=("+y",))
    b.box((WX0, Y1, 0), (WX1, Y1 + T, WZ0), "wall", skip=("+y",))
    b.box((WX0, Y1, WZ1), (WX1, Y1 + T, H), "wall", skip=("+y",))
    # Sill and frame
    b.box((WX0 - 0.05, Y1 - 0.12, WZ0 - 0.04), (WX1 + 0.05, Y1 + 0.05, WZ0), "sill", bevel=0.01)
    fy0, fy1 = Y1 + 0.10, Y1 + 0.17
    for x in (WX0, -1.7, 0.0, 1.7, WX1):
        b.box((x - 0.04, fy0, WZ0), (x + 0.04, fy1, WZ1), "frame")
    for z in (WZ0, 2.15, WZ1):
        b.box((WX0, fy0, z - 0.035), (WX1, fy1, z + 0.035), "frame")
    # Baseboards
    b.box((X0, Y0, 0), (X0 + 0.02, Y1, 0.09), "sill")
    b.box((X1 - 0.02, Y0, 0), (X1, Y1, 0.09), "sill")

    # Rug
    b.box((-1.9, -1.2, 0), (1.5, 1.9, 0.012), "rug")

    # Sofa, facing the window
    sx0, sx1, sy0, sy1 = -1.6, 0.9, -1.15, -0.25
    b.box((sx0, sy0, 0.08), (sx1, sy1, 0.42), "sofa", bevel=0.04)          # base
    b.box((sx0, sy0 - 0.05, 0.08), (sx1, sy0 + 0.22, 0.86), "sofa", bevel=0.05)  # back
    b.box((sx0 - 0.2, sy0 - 0.05, 0.08), (sx0, sy1, 0.62), "sofa", bevel=0.05)   # arms
    b.box((sx1, sy0 - 0.05, 0.08), (sx1 + 0.2, sy1, 0.62), "sofa", bevel=0.05)
    for x in (sx0 + 0.05, sx1 - 0.05):
        for y in (sy0 + 0.05, sy1 - 0.05):
            b.cylinder((x, y, 0), 0.03, 0.025, 0.08, "walnut", segments=10)
    b.box((sx0 + 0.15, sy0 + 0.25, 0.42), (sx0 + 0.65, sy0 + 0.40, 0.80), "cushion", bevel=0.06)
    b.box((sx1 - 0.6, sy0 + 0.25, 0.42), (sx1 - 0.12, sy0 + 0.40, 0.78), "cushion", bevel=0.06)

    # Coffee table
    tx0, tx1, ty0, ty1 = -0.9, 0.5, 0.45, 1.15
    b.box((tx0, ty0, 0.38), (tx1, ty1, 0.43), "walnut", bevel=0.01)
    for x in (tx0 + 0.08, tx1 - 0.08):
        for y in (ty0 + 0.08, ty1 - 0.08):
            b.box((x - 0.025, y - 0.025, 0), (x + 0.025, y + 0.025, 0.38), "walnut")
    b.box((-0.5, 0.65, 0.43), (-0.1, 0.92, 0.47), "book1", bevel=0.005)
    b.cylinder((0.25, 0.8, 0.43), 0.05, 0.045, 0.1, "pot", segments=16)

    # Floor lamp (left of the sofa)
    b.cylinder((-3.45, -1.6, 0), 0.18, 0.16, 0.03, "black", segments=20)
    b.cylinder((-3.45, -1.6, 0.03), 0.015, 0.015, 1.45, "black", segments=8)
    b.cylinder((-3.45, -1.6, 1.45), 0.26, 0.17, 0.32, "shade", segments=24, cap=False)

    # Plant in the window corner
    px, py = 3.25, 2.35
    b.cylinder((px, py, 0), 0.20, 0.27, 0.5, "pot", segments=20)
    b.cylinder((px, py, 0.5), 0.27, 0.28, 0.04, "pot", segments=20)
    leaves = [((0.0, 0.0, 1.05), (0.33, 0.33, 0.45)), ((-0.2, 0.1, 0.85), (0.28, 0.26, 0.3)),
              ((0.18, -0.15, 0.9), (0.26, 0.28, 0.32)), ((0.05, 0.12, 1.35), (0.22, 0.22, 0.28)),
              ((-0.12, -0.12, 1.25), (0.2, 0.22, 0.24))]
    for (dx, dy, dz), r in leaves:
        b.blob((px + dx, py + dy, dz), r, "leaf")
    b.cylinder((px, py, 0.54), 0.025, 0.02, 0.4, "walnut", segments=8)

    # Shelf with books on the right wall
    shx, shy0, shy1 = X1, -1.6, 0.6
    for z in (1.05, 1.55):
        b.box((shx - 0.28, shy0, z), (shx, shy1, z + 0.035), "oak", bevel=0.005)
        y = shy0 + 0.08
        i = 0
        while y < shy1 - 0.25:
            w = 0.035 + 0.02 * ((i * 7) % 3)
            hgt = 0.2 + 0.04 * ((i * 5) % 3)
            if (i * 3 + int(z * 10)) % 7 != 6:
                b.box((shx - 0.24, y, z + 0.035), (shx - 0.04, y + w, z + 0.035 + hgt),
                      "book" + str(1 + (i + int(z * 10)) % 4), bevel=0.003)
            y += w + 0.004
            i += 1
    b.cylinder((shx - 0.14, shy1 - 0.12, 1.585), 0.06, 0.07, 0.16, "pot", segments=14)

    # Low sideboard on the left wall
    b.box((X0, 0.4, 0), (X0 + 0.45, 2.2, 0.55), "walnut", bevel=0.01)
    b.box((X0 + 0.1, 1.5, 0.55), (X0 + 0.3, 1.8, 0.58), "book3", bevel=0.004)
    b.cylinder((X0 + 0.22, 0.85, 0.55), 0.07, 0.05, 0.28, "shade", segments=16)

    return b.to_object("Room")


# ---------------------------------------------------------------------------
# Small numpy helpers

def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def value_noise(x, y, seed, scale):
    """Smooth 2D value noise in -1..1 (x, y arrays in meters)."""
    rng = np.random.default_rng(seed)
    grid = rng.uniform(-1, 1, (257, 257))
    gx, gy = x / scale, y / scale
    ix, iy = np.floor(gx).astype(int), np.floor(gy).astype(int)
    fx, fy = gx - ix, gy - iy
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    ix, iy = ix % 256, iy % 256
    a, b = grid[ix, iy], grid[ix + 1, iy]
    c, d = grid[ix, iy + 1], grid[ix + 1, iy + 1]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def fbm(x, y, seed, scale, octaves=5):
    total, amp, norm = 0.0, 1.0, 0.0
    for i in range(octaves):
        total = total + amp * value_noise(x, y, seed + i, scale / (2 ** i))
        norm += amp
        amp *= 0.5
    return total / norm


def tonemap(rgb):
    x = rgb * EXPOSURE
    a, b, c, d, e = 2.51, 0.03, 2.43, 0.59, 0.14  # ACES approximation
    y = np.clip((x * (a * x + b)) / (x * (c * x + d) + e), 0, 1)
    return np.where(y <= 0.0031308, 12.92 * y, 1.055 * np.power(y, 1 / 2.4) - 0.055)


def float_image(name, rgb):
    h, w, _ = rgb.shape
    img = bpy.data.images.new(name, w, h, float_buffer=True, alpha=False)
    rgba = np.concatenate([rgb, np.ones((h, w, 1), np.float32)], axis=2)
    img.pixels.foreach_set(rgba[::-1].astype(np.float32).ravel())  # Blender rows go bottom-up
    return img


def save_jpeg(rgb_display, path, quality=90):
    h, w, _ = rgb_display.shape
    img = bpy.data.images.new(os.path.basename(path), w, h, alpha=False)
    rgba = np.concatenate([rgb_display, np.ones((h, w, 1), np.float32)], axis=2)
    img.pixels.foreach_set(rgba[::-1].astype(np.float32).ravel())
    img.filepath_raw = path
    img.file_format = "JPEG"
    bpy.context.scene.render.image_settings.quality = quality
    img.save()
    print("wrote", path)


# ---------------------------------------------------------------------------
# Outside: hills, islands, sea, sky dome

def hazy(name, color, roughness=1.0, builder=None):
    """A material that fades into HAZE_COLOR with distance from the camera (baked in)."""
    mat = node_material(name)
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    bsdf = next(n for n in nodes if n.type == "BSDF_PRINCIPLED")
    out = next(n for n in nodes if n.type == "OUTPUT_MATERIAL")
    bsdf.inputs["Base Color"].default_value = (*color, 1.0)
    bsdf.inputs["Roughness"].default_value = roughness
    if builder:
        builder(nodes, links, bsdf)

    dist = nodes.new("ShaderNodeVectorMath")
    dist.operation = "DISTANCE"
    links.new(coords(nodes), dist.inputs[0])
    dist.inputs[1].default_value = CAM_POS
    div = nodes.new("ShaderNodeMath")
    div.operation = "MULTIPLY"
    div.inputs[1].default_value = -1.0 / HAZE_DISTANCE
    links.new(dist.outputs["Value"], div.inputs[0])
    exp = nodes.new("ShaderNodeMath")
    exp.operation = "EXPONENT"
    links.new(div.outputs["Value"], exp.inputs[0])
    fac = nodes.new("ShaderNodeMath")
    fac.operation = "SUBTRACT"
    fac.inputs[0].default_value = 1.0
    links.new(exp.outputs["Value"], fac.inputs[1])

    emit = nodes.new("ShaderNodeEmission")
    emit.inputs["Color"].default_value = (*HAZE_COLOR, 1.0)
    emit.inputs["Strength"].default_value = HAZE_STRENGTH
    mix = nodes.new("ShaderNodeMixShader")
    links.new(fac.outputs["Value"], mix.inputs["Fac"])
    links.new(bsdf.outputs["BSDF"], mix.inputs[1])
    links.new(emit.outputs["Emission"], mix.inputs[2])
    links.new(mix.outputs["Shader"], out.inputs["Surface"])
    return mat


def sea_waves(nodes, links, bsdf):
    mapping = nodes.new("ShaderNodeMapping")
    mapping.inputs["Scale"].default_value = (0.35, 1.6, 1.0)  # waves run across the view
    links.new(coords(nodes), mapping.inputs["Vector"])
    noise = nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = 0.9
    noise.inputs["Detail"].default_value = 8.0
    noise.inputs["Roughness"].default_value = 0.6
    links.new(mapping.outputs["Vector"], noise.inputs["Vector"])
    bump = nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.35
    links.new(noise.outputs["Fac"], bump.inputs["Height"])
    links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])


def land_color(nodes, links, bsdf):
    noise = nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = 0.02
    noise.inputs["Detail"].default_value = 6.0
    links.new(coords(nodes), noise.inputs["Vector"])
    ramp = nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].position = 0.4
    ramp.color_ramp.elements[0].color = (0.10, 0.11, 0.05, 1)
    ramp.color_ramp.elements[1].position = 0.65
    ramp.color_ramp.elements[1].color = (0.20, 0.13, 0.07, 1)
    links.new(noise.outputs["Fac"], ramp.inputs["Fac"])
    links.new(ramp.outputs["Color"], bsdf.inputs["Base Color"])


def grid_bmesh(X, Y, Z, U=None, V=None, smooth=True):
    """A bmesh from 2D arrays of vertex positions, with optional UVs (0..1)."""
    bm = bmesh.new()
    rows, cols = X.shape
    verts = [[bm.verts.new((float(X[r, c]), float(Y[r, c]), float(Z[r, c]))) for c in range(cols)]
             for r in range(rows)]
    uv_layer = bm.loops.layers.uv.new("UVMap") if U is not None else None
    for r in range(rows - 1):
        for c in range(cols - 1):
            quad = [verts[r][c], verts[r][c + 1], verts[r + 1][c + 1], verts[r + 1][c]]
            f = bm.faces.new(quad)
            f.smooth = smooth
            if uv_layer is not None:
                for loop, (rr, cc) in zip(f.loops, [(r, c), (r, c + 1), (r + 1, c + 1), (r + 1, c)]):
                    loop[uv_layer].uv = (float(U[rr, cc]), float(V[rr, cc]))
    bm.normal_update()
    # Make faces point up (or toward the camera for the dome; flipped by the caller).
    for f in bm.faces:
        if f.normal.z < 0:
            f.normal_flip()
    return bm


def link_object(name, bm, materials):
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    for m in materials:
        mesh.materials.append(m)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def build_outside():
    mats = {"land": hazy("Land", (0.15, 0.12, 0.06), builder=land_color),
            "rock": hazy("Rock", (0.11, 0.085, 0.07))}
    b = Builder(mats)

    # A coastline of hills on the left, from 250 m to 1.8 km away.
    n = 72 if not QUICK else 40
    xs = np.linspace(-450, 520, n)
    ys = np.linspace(250, 1900, n)
    X, Y = np.meshgrid(xs, ys)
    slope = (X - CAM_POS.x) / (Y - CAM_POS.y)
    land = smoothstep(0.30, 0.05, slope)
    ridge = 0.55 + 0.45 * fbm(X, Y, 3, 600)
    Z = SEA_Z - 12 + land * (14 + 70 * ridge * smoothstep(250, 900, Y) + 22 * ridge)
    b._merge(grid_bmesh(X, Y, Z), "land")

    # Two rocky islands; the near one sits on the sun's path.
    rng = np.random.default_rng(5)
    for (cx, cy, r, h) in [(72.0, 175.0, 34.0, 7.0), (175.0, 390.0, 55.0, 12.0), (-28.0, 125.0, 12.0, 3.0)]:
        bm = bmesh.new()
        bmesh.ops.create_icosphere(bm, subdivisions=3, radius=1.0)
        for v in bm.verts:
            nx, ny = np.array(v.co.x * 2.5 + cx), np.array(v.co.y * 2.5 + cy)
            spread = 1 + 0.35 * float(value_noise(nx, ny, 9, 1.0))
            rough = 0.55 + 0.9 * max(0.0, float(fbm(nx * 3, ny * 3, 21, 1.0, 3)) + 0.3)
            v.co.x *= r * spread
            v.co.y *= r * spread * 0.55
            v.co.z = max(v.co.z, -0.3) ** 1.6 * h * rough if v.co.z > 0 else v.co.z * 2
        bmesh.ops.translate(bm, vec=(cx, cy, SEA_Z), verts=bm.verts)
        b._merge(bm, "rock")
    return b.to_object("Outside")


def sea_swell(X, Y, D):
    """Wave heights (meters): a few long swells plus choppy noise, fading with distance
    (far away the mesh is too coarse for waves, and they'd be invisible anyway)."""
    h = np.zeros_like(X)
    rng = np.random.default_rng(13)
    for i in range(5):
        ang = math.radians(rng.uniform(-35, 35))  # mostly rolling toward the shore
        wavelength = rng.uniform(14, 40)
        amp = rng.uniform(0.16, 0.40)
        k = 2 * math.pi / wavelength
        phase = (X * math.sin(ang) + Y * math.cos(ang)) * k + rng.uniform(0, 6.3)
        h += amp * (np.sin(phase) + 0.25 * np.sin(2 * phase + 1.0))
    h += 0.18 * fbm(X, Y, 31, 18.0, 4)
    return h * np.exp(-D / 650.0)


def build_sea():
    """Rows spaced geometrically with distance, so texels are spread evenly on screen."""
    rows, cols = (64, 32) if QUICK else (130, 64)
    d0, d1 = 25.0, 2700.0
    t = np.linspace(0, 1, rows)
    dist = d0 * (d1 / d0) ** t
    s = np.linspace(-0.5, 1.35, cols)
    D, Sl = np.meshgrid(dist, s, indexing="ij")
    X = CAM_POS.x + Sl * D
    Y = CAM_POS.y + D
    Z = SEA_Z + sea_swell(X, Y, D)
    U = np.broadcast_to(np.linspace(0, 1, cols)[None, :], X.shape)
    V = np.broadcast_to(t[:, None], X.shape)
    mat = hazy("Sea", (0.012, 0.02, 0.03), roughness=0.16, builder=sea_waves)
    return link_object("Sea", grid_bmesh(X, Y, Z, U, V), [mat])


def sky_radiance():
    """Sky dome texture over (azimuth, elevation); row 0 = top. Linear radiance."""
    w, h = DOME_RES
    az = np.linspace(DOME_AZ[0], DOME_AZ[1], w)
    el = np.linspace(DOME_EL[1], DOME_EL[0], h)
    A, E = np.meshgrid(az, el)
    dirs = np.stack([np.sin(A) * np.cos(E), np.cos(A) * np.cos(E), np.sin(E)], axis=-1)
    sun = np.array(SUN_DIR)
    ang = np.degrees(np.arccos(np.clip(dirs @ sun, -1, 1)))
    e = np.degrees(E)

    horizon = np.array(HAZE_COLOR) * HAZE_STRENGTH
    amber = np.array([1.0, 0.50, 0.16]) * 1.1
    dusk = np.array([0.62, 0.22, 0.14]) * 0.65
    top = np.array([0.20, 0.08, 0.10]) * 0.5
    t1 = smoothstep(0.0, 6.0, e)[..., None]
    t2 = smoothstep(5.0, 20.0, e)[..., None]
    t3 = smoothstep(18.0, 42.0, e)[..., None]
    sky = horizon * (1 - t1) + amber * t1
    sky = sky * (1 - t2) + dusk * t2
    sky = sky * (1 - t3) + top * t3

    sky = sky + np.exp(-ang / 7.0)[..., None] * np.array([1.0, 0.42, 0.10]) * 3.5
    sky = sky + np.exp(-ang / 1.8)[..., None] * np.array([1.0, 0.62, 0.28]) * 6.0
    disk = smoothstep(1.0, 0.8, ang)[..., None]
    sky = sky * (1 - disk) + np.array([1.0, 0.80, 0.50]) * 45.0 * disk

    # Thin cloud streaks, lit from below by the sun
    rng = np.random.default_rng(7)
    clouds = np.zeros_like(e)
    ad = np.degrees(A)
    for _ in range(11):
        ce = rng.uniform(2.5, 20)
        ca = rng.uniform(-30, 80)
        length = rng.uniform(8, 26)
        thick = rng.uniform(0.25, 0.8)
        wob = 0.5 * np.sin(ad * rng.uniform(0.15, 0.4) + rng.uniform(0, 6))
        band = np.exp(-((e - ce - wob) / thick) ** 2) * np.exp(-((ad - ca) / length) ** 2)
        clouds = np.maximum(clouds, band)
    lit = np.exp(-ang / 25.0)[..., None]
    cloud_col = np.array([1.0, 0.38, 0.12]) * (0.5 + 3.0 * lit)
    sky = sky * (1 - 0.85 * clouds[..., None]) + cloud_col * 0.85 * clouds[..., None]

    sky = np.where((e < 0)[..., None], horizon, sky)
    return sky.astype(np.float32)


def build_dome(sky_rgb):
    na, ne = (64, 32) if QUICK else (96, 48)
    az = np.linspace(DOME_AZ[0], DOME_AZ[1], na)
    el = np.linspace(DOME_EL[0], DOME_EL[1], ne)
    A, E = np.meshgrid(az, el, indexing="ij")
    X = CAM_POS.x + DOME_RADIUS * np.sin(A) * np.cos(E)
    Y = CAM_POS.y + DOME_RADIUS * np.cos(A) * np.cos(E)
    Z = CAM_POS.z + DOME_RADIUS * np.sin(E)
    U = (A - DOME_AZ[0]) / (DOME_AZ[1] - DOME_AZ[0])
    V = (E - DOME_EL[0]) / (DOME_EL[1] - DOME_EL[0])  # v = 0 at the bottom of the image
    bm = grid_bmesh(X, Y, Z, U, V)

    mat = node_material("SkyMat")
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    nodes.clear()
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = float_image("SkyRadiance", sky_rgb)
    emit = nodes.new("ShaderNodeEmission")
    out = nodes.new("ShaderNodeOutputMaterial")
    links.new(tex.outputs["Color"], emit.inputs["Color"])
    links.new(emit.outputs["Emission"], out.inputs["Surface"])
    obj = link_object("Sky", bm, [mat])
    obj.visible_shadow = False  # don't block the sun, which sits behind it
    return obj


def build_lights():
    sun = bpy.data.lights.new("Sun", type="SUN")
    sun.energy = 5.5
    sun.color = SUN_COLOR
    sun.angle = math.radians(1.0)
    obj = bpy.data.objects.new("Sun", sun)
    obj.rotation_euler = (-SUN_DIR).to_track_quat("-Z", "Y").to_euler()
    bpy.context.scene.collection.objects.link(obj)

    world = bpy.data.worlds.new("World")
    try:
        world.use_nodes = True
    except Exception:
        pass
    bg = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    bg.inputs["Color"].default_value = (0.30, 0.12, 0.06, 1)
    bg.inputs["Strength"].default_value = 0.6
    bpy.context.scene.world = world


def make_camera(name, fov_deg, aspect):
    cam = bpy.data.cameras.new(name)
    cam.sensor_fit = "VERTICAL"
    cam.angle_y = math.radians(fov_deg)
    cam.clip_start = 0.05
    cam.clip_end = 10000
    obj = bpy.data.objects.new(name, cam)
    obj.location = CAM_POS
    obj.rotation_euler = (CAM_TARGET - CAM_POS).to_track_quat("-Z", "Y").to_euler()
    bpy.context.scene.collection.objects.link(obj)
    return obj


def build_fog():
    """Thin haze filling the room, so the sunlight shows up as shafts."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(7.98, 8.2, 3.18), verts=bm.verts)
    bmesh.ops.translate(bm, vec=(0, -0.9, 1.6), verts=bm.verts)
    mat = node_material("Fog")
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    nodes.clear()
    vol = nodes.new("ShaderNodeVolumePrincipled")
    vol.inputs["Density"].default_value = 0.045
    vol.inputs["Anisotropy"].default_value = 0.45
    vol.inputs["Color"].default_value = (1.0, 0.92, 0.85, 1)
    out = nodes.new("ShaderNodeOutputMaterial")
    links.new(vol.outputs["Volume"], out.inputs["Volume"])
    return link_object("Fog", bm, [mat])


# ---------------------------------------------------------------------------
# Baking

def unwrap(obj):
    bpy.context.view_layer.objects.active = obj
    for o in bpy.context.scene.objects:
        o.select_set(o == obj)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.004,
                             area_weight=0.0, scale_to_bounds=True)
    bpy.ops.object.mode_set(mode="OBJECT")


def set_bake_target(obj, image):
    for mat in obj.data.materials:
        nodes = mat.node_tree.nodes
        node = nodes.get("BakeTarget") or nodes.new("ShaderNodeTexImage")
        node.name = "BakeTarget"
        node.image = image
        for n in nodes:
            n.select = False
        node.select = True
        nodes.active = node


def run_bake(obj, name, size, samples, kind, view_from="ABOVE_SURFACE", **passes):
    scene = bpy.context.scene
    scene.cycles.samples = samples
    w, h = size if isinstance(size, tuple) else (size, size)
    img = bpy.data.images.new(name, w, h, float_buffer=True, alpha=False)
    set_bake_target(obj, img)
    bk = scene.render.bake
    bk.margin = 8
    bk.view_from = view_from
    for key in ("direct", "indirect", "color", "diffuse", "glossy", "transmission", "emit"):
        setattr(bk, "use_pass_" + key, passes.get(key, False))
    for o in scene.objects:
        o.select_set(o == obj)
    bpy.context.view_layer.objects.active = obj
    print(f"baking {name} ({kind}) at {w}x{h}, {samples} samples...", flush=True)
    bpy.ops.object.bake(type=kind)
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    return px.reshape(h, w, 4)[::-1, :, :3]  # top row first


def shifted(img, dy, dx):
    return np.roll(np.roll(img, dy, axis=0), dx, axis=1)


def clean_lightmap(light):
    """Removes sampling noise from the baked room lighting, keeping shadow edges sharp.
    1) Fireflies: a texel much brighter than its neighbours is pulled down to them.
    2) Edge-aware smoothing: neighbours count only if their brightness is similar."""
    lum = lambda a: a @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    stack = np.stack([shifted(light, dy, dx) for dy in (-1, 0, 1) for dx in (-1, 0, 1)])
    median = np.median(stack, axis=0)
    del stack
    ratio = lum(light) / np.maximum(lum(median), 1e-4)
    light = np.where((ratio > 2.0)[..., None], median, light)

    l0 = lum(light)
    total = np.zeros_like(light)
    weight = np.zeros_like(l0)
    for dy in range(-3, 4):
        for dx in range(-3, 4):
            n = shifted(light, dy, dx)
            ln = lum(n)
            w = np.exp(-(dy * dy + dx * dx) / (2 * 2.0 ** 2))
            w = w * np.exp(-((ln - l0) / (0.12 * l0 + 0.01)) ** 2)
            total += n * w[..., None]
            weight += w
    return total / weight[..., None]


def upscale(img, factor):
    if factor == 1:
        return img
    big = np.repeat(np.repeat(img, factor, axis=0), factor, axis=1)
    k = (0.25, 0.5, 0.25)  # light blur to hide the blockiness
    for axis in (0, 1):
        big = np.roll(big, 1, axis) * k[0] + big * k[1] + np.roll(big, -1, axis) * k[2]
    return big


def gaussian_blur(img, sigma):
    """Separable Gaussian blur (edges clamped)."""
    r = int(math.ceil(sigma * 3))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    for axis in (0, 1):
        pad = [(0, 0)] * img.ndim
        pad[axis] = (r, r)
        p = np.pad(img, pad, mode="edge")
        n = img.shape[axis]
        img = sum(w * np.take(p, np.arange(i, i + n), axis=axis) for i, w in enumerate(k))
    return img


def render_view(camera, size, samples, path):
    scene = bpy.context.scene
    scene.camera = camera
    scene.cycles.samples = samples
    scene.render.resolution_x, scene.render.resolution_y = size
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "OPEN_EXR"
    scene.render.image_settings.color_depth = "32"
    scene.render.filepath = path
    scene.cycles.use_denoising = True
    try:
        scene.cycles.denoiser = "OPENIMAGEDENOISE"
    except Exception:
        pass
    print(f"rendering {os.path.basename(path)} at {size[0]}x{size[1]}...", flush=True)
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(path)
    w, h = img.size
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    bpy.data.images.remove(img)
    os.remove(path)
    return px.reshape(h, w, 4)[::-1, :, :3]


# ---------------------------------------------------------------------------
# Export

def to_d3d(v):
    return (v[0], v[2], v[1])  # Blender (Z-up, right-handed) -> D3D (Y-up, left-handed)


def triangles(obj):
    mesh = obj.data
    mesh.calc_loop_triangles()
    uv = mesh.uv_layers.active.data
    out = []
    for tri in mesh.loop_triangles:
        for li, vi in zip(tri.loops, tri.vertices):
            p = obj.matrix_world @ mesh.vertices[vi].co
            u, v = uv[li].uv
            out.append((*to_d3d(p), u, 1.0 - v))
    return out


def export(objects, path):
    meshes = [(tex, triangles(obj)) for tex, obj in objects]
    with open(path, "wb") as f:
        f.write(b"PRLX")
        f.write(struct.pack("<I", 2))
        f.write(struct.pack("<3f", *to_d3d(CAM_POS)))
        f.write(struct.pack("<3f", *to_d3d(CAM_TARGET)))
        f.write(struct.pack("<f", CAM_FOV_DEG))
        f.write(struct.pack("<2f", VOLUME_FOV_DEG, VOLUME_ASPECT))
        f.write(struct.pack("<I", len(meshes)))
        for tex, verts in meshes:
            f.write(struct.pack("<II", tex, len(verts)))
            f.write(np.array(verts, np.float32).tobytes())
    print(f"wrote {path}: {sum(len(v) for _, v in meshes) // 3} triangles")


def main():
    os.makedirs(OUT, exist_ok=True)
    tmp = os.path.join(OUT, "_tmp.exr")
    reset_scene()
    materials = make_materials()
    room = build_room(materials)
    outside = build_outside()
    sea = build_sea()
    sky_rgb = sky_radiance()
    dome = build_dome(sky_rgb)
    build_lights()
    view_cam = make_camera("ViewCam", CAM_FOV_DEG, 16 / 9)
    vol_cam = make_camera("VolumeCam", VOLUME_FOV_DEG, VOLUME_ASPECT)
    unwrap(room)
    unwrap(outside)

    # Room: crisp materials x smooth lighting
    albedo = run_bake(room, "Albedo", ALBEDO_RES, 4, "DIFFUSE", color=True)
    light = run_bake(room, "Light", LIGHT_RES, LIGHT_SAMPLES, "DIFFUSE", direct=True, indirect=True)
    light = clean_lightmap(light)
    save_jpeg(tonemap(albedo * upscale(light, ALBEDO_RES // LIGHT_RES)), os.path.join(OUT, "room.jpg"))

    if ROOM_ONLY:
        export([(0, room), (1, outside), (2, sea), (3, dome)], os.path.join(OUT, "room.bin"))
        return

    # Hills and islands: everything, haze included
    out_rgb = run_bake(outside, "Outside", OUTSIDE_RES, OUTSIDE_SAMPLES, "COMBINED",
                       direct=True, indirect=True, diffuse=True, emit=True)
    save_jpeg(tonemap(out_rgb), os.path.join(OUT, "outside.jpg"))

    # Sea: baked as seen from the camera, so the sun's reflection is in it
    bpy.context.scene.camera = view_cam
    sea_rgb = run_bake(sea, "SeaBake", SEA_RES, SEA_SAMPLES, "COMBINED", view_from="ACTIVE_CAMERA",
                       direct=True, indirect=True, diffuse=True, glossy=True, emit=True)
    save_jpeg(tonemap(sea_rgb), os.path.join(OUT, "sea.jpg"))

    save_jpeg(tonemap(sky_rgb), os.path.join(OUT, "sky.jpg"))

    # Light shafts: render with and without haze; the difference is the glow of the shafts.
    # Light shafts: render only the sunlit haze. Every surface turns black for this render,
    # but still casts shadows, so the window frame shows up as gaps between the shafts.
    preview = os.environ.get("BAKE_PREVIEW")
    if preview:
        build_fog()
        save_jpeg(tonemap(render_view(view_cam, (800, 450), 64, tmp)), preview)
    else:
        build_fog()
    black = node_material("Black")
    nodes = black.node_tree.nodes
    nodes.clear()
    diffuse = nodes.new("ShaderNodeBsdfDiffuse")
    diffuse.inputs["Color"].default_value = (0, 0, 0, 1)
    out = nodes.new("ShaderNodeOutputMaterial")
    black.node_tree.links.new(diffuse.outputs["BSDF"], out.inputs["Surface"])
    for obj in (room, outside, sea, dome):
        for i in range(len(obj.data.materials)):
            obj.data.materials[i] = black
    shafts = render_view(vol_cam, VOLUME_RES, VOLUME_SAMPLES, tmp)
    # The shafts are soft glows, so smoothing removes leftover sampling noise without
    # losing their shape.
    shafts = gaussian_blur(np.clip(shafts, 0, None), sigma=VOLUME_RES[0] / 640 * 2.0)
    save_jpeg(tonemap(shafts), os.path.join(OUT, "volume.jpg"), quality=92)

    export([(0, room), (1, outside), (2, sea), (3, dome)], os.path.join(OUT, "room.bin"))


if __name__ == "__main__":
    main()
