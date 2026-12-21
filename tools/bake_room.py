"""Builds the Parallax launcher's sunset room in Blender and bakes it.

Everything expensive (sunlight, sky light, bounce light, soft shadows, ambient
occlusion, procedural materials) is calculated here, once, with Cycles.
The launcher then only draws textured triangles.

Outputs (in assets/room/):
  room.bin  - camera + triangle meshes (see "File format" below)
  room.jpg  - baked atlas for the room (materials x lighting, tone-mapped)
  sky.jpg   - the view outside: sky, sun, hills, sea

Run with the Blender Python module (pip install bpy) or inside Blender:
  python tools/bake_room.py [--quick]

File format (little-endian):
  char[4] "PRLX", u32 version=1
  f32[3] camera position, f32[3] camera target, f32 vertical fov (degrees)
  u32 mesh count, then per mesh:
    u32 texture (0 = room.jpg, 1 = sky.jpg), u32 vertex count,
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
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets", "room")

ALBEDO_RES = 1024 if QUICK else 2048
LIGHT_RES = 512 if QUICK else 1024
LIGHT_SAMPLES = 32 if QUICK else 512
EXPOSURE = 1.0

# Camera (Blender coordinates: Z up, meters)
CAM_POS = Vector((-2.6, -3.9, 1.45))
CAM_TARGET = Vector((1.2, 3.0, 1.35))
CAM_FOV_DEG = 52.0

# Sun: low over the sea, a little left of the view's center.
SUN_ELEVATION = math.radians(7.0)
SUN_AZIMUTH = Vector((0.42, 1.0, 0.0)).normalized()  # direction toward the sun, flat
SUN_DIR = Vector((SUN_AZIMUTH.x * math.cos(SUN_ELEVATION),
                  SUN_AZIMUTH.y * math.cos(SUN_ELEVATION),
                  math.sin(SUN_ELEVATION)))

# The outside view is a big emissive plane at y = SKY_Y.
SKY_Y = 45.0
SKY_X = (-20.0, 55.0)
SKY_Z = (-12.0, 22.0)
SKY_RES = (2048, 928)
HORIZON_Z = CAM_POS.z


# ---------------------------------------------------------------------------
# Scene setup

def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = LIGHT_SAMPLES
    scene.cycles.max_bounces = 6
    scene.cycles.diffuse_bounces = 4
    scene.cycles.glossy_bounces = 0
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
    b.cylinder((-2.35, -0.6, 0), 0.18, 0.16, 0.03, "black", segments=20)
    b.cylinder((-2.35, -0.6, 0.03), 0.015, 0.015, 1.45, "black", segments=8)
    b.cylinder((-2.35, -0.6, 1.45), 0.26, 0.17, 0.32, "shade", segments=24, cap=False)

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
# The outside: one emissive plane with a painted sky (linear radiance).

def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def sky_radiance():
    w, h = SKY_RES
    xs = np.linspace(SKY_X[0], SKY_X[1], w)
    zs = np.linspace(SKY_Z[1], SKY_Z[0], h)  # row 0 = top
    X, Z = np.meshgrid(xs, zs)

    # Where the sun lands on the plane, seen from the camera.
    t = (SKY_Y - CAM_POS.y) / SUN_DIR.y
    sun_x = CAM_POS.x + SUN_DIR.x * t
    sun_z = CAM_POS.z + SUN_DIR.z * t

    up = np.clip((Z - HORIZON_Z) / 20.0, 0, 1)
    horizon = np.array([1.00, 0.42, 0.14]) * 2.6
    middle = np.array([0.85, 0.30, 0.40]) * 1.1
    top = np.array([0.16, 0.12, 0.34]) * 0.7
    a = smoothstep(0.0, 0.25, up)[..., None]
    b = smoothstep(0.2, 0.9, up)[..., None]
    sky = horizon * (1 - a) + middle * a
    sky = sky * (1 - b) + top * b

    d = np.sqrt((X - sun_x) ** 2 + ((Z - sun_z) * 1.15) ** 2)
    glow = np.exp(-d / 5.0)[..., None] * np.array([1.0, 0.55, 0.25]) * 3.0
    glow += np.exp(-d / 1.6)[..., None] * np.array([1.0, 0.7, 0.4]) * 5.0
    sky = sky + glow
    disk = smoothstep(1.15, 0.95, d)[..., None]
    sky = sky * (1 - disk) + np.array([1.0, 0.82, 0.55]) * 40.0 * disk

    # Soft cloud streaks
    rng = np.random.default_rng(7)
    clouds = np.zeros_like(X)
    for _ in range(9):
        cz = rng.uniform(HORIZON_Z + 2.5, HORIZON_Z + 14)
        cx = rng.uniform(SKY_X[0], SKY_X[1])
        length = rng.uniform(10, 26)
        thick = rng.uniform(0.18, 0.45)
        wobble = 0.35 * np.sin(X * rng.uniform(0.2, 0.5) + rng.uniform(0, 6))
        band = np.exp(-((Z - cz - wobble) / thick) ** 2) * np.exp(-((X - cx) / length) ** 2)
        clouds = np.maximum(clouds, band)
    lit = np.exp(-np.sqrt((X - sun_x) ** 2 + (Z - sun_z) ** 2) / 18.0)
    cloud_col = np.array([1.0, 0.45, 0.35])[None, None] * (0.6 + 2.5 * lit[..., None])
    sky = sky * (1 - 0.8 * clouds[..., None]) + cloud_col * 0.8 * clouds[..., None]

    # Sea below the horizon, with the sun's reflection
    below = Z < HORIZON_Z
    depth = np.clip((HORIZON_Z - Z) / 12.0, 0, 1)
    sea = (np.array([0.30, 0.12, 0.16]) * (1 - depth[..., None])
           + np.array([0.06, 0.03, 0.08]) * depth[..., None])
    ripples = 0.5 + 0.5 * np.sin(Z * 9.0 + np.sin(X * 0.7) * 2.0) * np.sin(X * 1.3 + Z * 2.0)
    path_w = 0.8 + 2.8 * depth
    path = np.exp(-((X - sun_x) / path_w) ** 2) * (0.25 + 0.75 * ripples ** 3)
    sea = sea + path[..., None] * np.array([1.0, 0.6, 0.3]) * 3.5 * (1 - 0.6 * depth[..., None])
    sky = np.where(below[..., None], sea, sky)

    # Hills on the left, in two layers of silhouette
    def ridge(seed, base, amp, scale):
        r = np.random.default_rng(seed)
        y = np.zeros_like(xs)
        for k in range(5):
            y += r.uniform(0.4, 1.0) / (k + 1) * np.sin(xs / scale * (k + 1) * 1.7 + r.uniform(0, 6))
        return base + amp * y

    fade = smoothstep(14.0, 2.0, xs)  # hills only left of the sun
    far_top = HORIZON_Z + 0.2 + (ridge(3, 1.6, 0.9, 7.0) - 0.2) * fade
    near_top = HORIZON_Z - 0.1 + (ridge(11, 1.0, 0.8, 4.0) + 0.1) * smoothstep(4.0, -6.0, xs)
    far = (Z < far_top[None, :]) & (Z > HORIZON_Z - 0.6)
    near = (Z < near_top[None, :]) & (Z > HORIZON_Z - 1.2)
    sky = np.where(far[..., None], np.array([0.33, 0.13, 0.20]) * 0.9, sky)
    sky = np.where(near[..., None], np.array([0.10, 0.04, 0.08]), sky)
    return sky.astype(np.float32)


def float_image(name, rgb):
    h, w, _ = rgb.shape
    img = bpy.data.images.new(name, w, h, float_buffer=True, alpha=False)
    rgba = np.concatenate([rgb, np.ones((h, w, 1), np.float32)], axis=2)
    img.pixels.foreach_set(rgba[::-1].ravel())  # Blender rows go bottom-up
    return img


def build_sky(sky_rgb):
    mesh = bpy.data.meshes.new("Sky")
    v = [(SKY_X[0], SKY_Y, SKY_Z[0]), (SKY_X[1], SKY_Y, SKY_Z[0]),
         (SKY_X[1], SKY_Y, SKY_Z[1]), (SKY_X[0], SKY_Y, SKY_Z[1])]
    mesh.from_pydata(v, [], [(0, 3, 2, 1)])  # faces the room (-y)
    uv = mesh.uv_layers.new(name="UVMap")
    for loop, (u, vv) in zip(uv.data, [(0, 0), (0, 1), (1, 1), (1, 0)]):
        loop.uv = (u, vv)
    obj = bpy.data.objects.new("Sky", mesh)
    bpy.context.scene.collection.objects.link(obj)
    obj.visible_shadow = False  # don't block the sun, which sits behind it

    mat = node_material("SkyMat")
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    nodes.clear()
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = float_image("SkyRadiance", sky_rgb)
    emit = nodes.new("ShaderNodeEmission")
    out = nodes.new("ShaderNodeOutputMaterial")
    links.new(tex.outputs["Color"], emit.inputs["Color"])
    links.new(emit.outputs["Emission"], out.inputs["Surface"])
    mesh.materials.append(mat)
    return obj


def build_lights():
    sun = bpy.data.lights.new("Sun", type="SUN")
    sun.energy = 5.0
    sun.color = (1.0, 0.56, 0.30)
    sun.angle = math.radians(1.2)
    obj = bpy.data.objects.new("Sun", sun)
    obj.rotation_euler = (-SUN_DIR).to_track_quat("-Z", "Y").to_euler()
    bpy.context.scene.collection.objects.link(obj)

    world = bpy.data.worlds.new("World")
    try:
        world.use_nodes = True
    except Exception:
        pass
    bg = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    bg.inputs["Color"].default_value = (0.20, 0.10, 0.16, 1)
    bg.inputs["Strength"].default_value = 1.0
    bpy.context.scene.world = world


# ---------------------------------------------------------------------------
# Baking

def unwrap(obj):
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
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


def bake(obj, kind, res, samples, passes):
    scene = bpy.context.scene
    scene.cycles.samples = samples
    img = bpy.data.images.new(kind, res, res, float_buffer=True, alpha=False)
    set_bake_target(obj, img)
    bk = scene.render.bake
    bk.margin = 6 if res <= 1024 else 10
    bk.use_pass_direct = "DIRECT" in passes
    bk.use_pass_indirect = "INDIRECT" in passes
    bk.use_pass_color = "COLOR" in passes
    for o in bpy.context.scene.objects:
        o.select_set(o == obj)
    bpy.context.view_layer.objects.active = obj
    print(f"baking {kind} at {res}x{res}, {samples} samples...", flush=True)
    bpy.ops.object.bake(type="DIFFUSE")
    px = np.empty(res * res * 4, np.float32)
    img.pixels.foreach_get(px)
    return px.reshape(res, res, 4)[::-1, :, :3]  # top row first


def upscale(img, factor):
    if factor == 1:
        return img
    big = np.repeat(np.repeat(img, factor, axis=0), factor, axis=1)
    # light blur to hide the blockiness
    k = np.array([1, 2, 1], np.float32) / 4
    for axis in (0, 1):
        big = (np.roll(big, 1, axis) * k[0] + big * k[1] + np.roll(big, -1, axis) * k[2])
    return big


def tonemap(rgb):
    x = rgb * EXPOSURE
    a, b, c, d, e = 2.51, 0.03, 2.43, 0.59, 0.14  # ACES approximation
    y = np.clip((x * (a * x + b)) / (x * (c * x + d) + e), 0, 1)
    return np.where(y <= 0.0031308, 12.92 * y, 1.055 * np.power(y, 1 / 2.4) - 0.055)


def save_jpeg(rgb_display, path, quality=90):
    h, w, _ = rgb_display.shape
    img = bpy.data.images.new(os.path.basename(path), w, h, alpha=False)
    rgba = np.concatenate([rgb_display, np.ones((h, w, 1), np.float32)], axis=2)
    img.pixels.foreach_set(rgba[::-1].astype(np.float32).ravel())
    img.filepath_raw = path
    img.file_format = "JPEG"
    scene = bpy.context.scene
    scene.render.image_settings.quality = quality
    img.save()


# ---------------------------------------------------------------------------
# Export

def to_d3d(v):
    return (v.x, v.z, v.y)  # Blender (Z-up, right-handed) -> D3D (Y-up, left-handed)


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


def export(room, sky, path):
    meshes = [(0, triangles(room)), (1, triangles(sky))]
    with open(path, "wb") as f:
        f.write(b"PRLX")
        f.write(struct.pack("<I", 1))
        f.write(struct.pack("<3f", *to_d3d(CAM_POS)))
        f.write(struct.pack("<3f", *to_d3d(CAM_TARGET)))
        f.write(struct.pack("<f", CAM_FOV_DEG))
        f.write(struct.pack("<I", len(meshes)))
        for tex, verts in meshes:
            f.write(struct.pack("<II", tex, len(verts)))
            f.write(np.array(verts, np.float32).tobytes())
    print(f"wrote {path}: {sum(len(v) for _, v in meshes) // 3} triangles")


def main():
    os.makedirs(OUT, exist_ok=True)
    reset_scene()
    materials = make_materials()
    room = build_room(materials)
    sky_rgb = sky_radiance()
    sky = build_sky(sky_rgb)
    build_lights()
    unwrap(room)

    albedo = bake(room, "Albedo", ALBEDO_RES, 4, {"COLOR"})
    light = bake(room, "Light", LIGHT_RES, LIGHT_SAMPLES, {"DIRECT", "INDIRECT"})
    final = albedo * upscale(light, ALBEDO_RES // LIGHT_RES)

    save_jpeg(tonemap(final), os.path.join(OUT, "room.jpg"))
    save_jpeg(tonemap(sky_rgb), os.path.join(OUT, "sky.jpg"))
    export(room, sky, os.path.join(OUT, "room.bin"))


if __name__ == "__main__":
    main()
