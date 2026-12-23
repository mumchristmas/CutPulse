"""A presentation model of the ESP-Mosaico. Independent mesh in millimetres."""

import math
import os
import subprocess
from math import cos, pi, sin
from pathlib import Path

import bpy
from mathutils import Matrix, Quaternion, Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
ctx = bpy.context
s = ctx.scene
base = Path(__file__).resolve().parent
work = base.parents[1]
docs = work / "docs"
art = work / "evidence/showcase"
art.mkdir(parents=True, exist_ok=True)
cfg = os.environ
name = cfg.get("STEM", "trial")
screen = cfg.get("LCD", "load")


def rgba(h):
    return [
        ((v / 255 + 0.055) / 1.055) ** 2.4 if v > 10 else v / (255 * 12.92)
        for v in bytes.fromhex(h)
    ] + [1]


def mat(title, c, r=0.45, m=0, coat=0):
    b = bpy.data.materials.new(title)
    b.diffuse_color = rgba(c)
    b.use_nodes = True
    t = b.node_tree.nodes.get("Principled BSDF")
    for k, v in {
        "Base Color": b.diffuse_color,
        "Roughness": r,
        "Metallic": m,
        "Coat Weight": coat,
    }.items():
        t.inputs[k].default_value = v
    return b


body = mat("Porcelain white PC", "f3f4f5", 0.31, 0, 0.13)
glass = mat("Black bezel", "08090b", 0.21, 0, 0.20)
black = mat("Port", "090e11", 0.62)
socket = mat("Header", "101c23", 0.22, 0.28)
warm = mat("Vermilion", "ff510b", 0.29, 0, 0.19)
tungsten = mat("Anodized graphite", "23282b", 0.36, 0.65)
rim = mat("Polished edge", "505158", 0.18, 0.87)
brass = mat("Gold pads", "ffbd54", 0.27, 0.65)
rubber = mat("Rear", "232326", 0.5)
white = mat("Legend", "f0f2f5")


def tex(title, img, em=0):
    material = mat(title, "ffffff", 0.235 if em else 0.5, 0, 0.02)
    nt = material.node_tree
    ps = nt.nodes["Principled BSDF"]
    t = nt.nodes.new("ShaderNodeTexImage")
    t.image = bpy.data.images.load(str(img))
    t.image.pack()
    t.extension = "EXTEND"
    t.location = (-600, 180)
    if em:
        ps.inputs["Base Color"].default_value = rgba("010305")
        ps.inputs["Specular IOR Level"].default_value = 0.11
        ps.inputs["Emission Strength"].default_value = em
        nt.links.new(t.outputs["Color"], ps.inputs["Emission Color"])
    else:
        nt.links.new(t.outputs["Color"], ps.inputs["Base Color"])
    return material


# Local front, side and rear bases.
frames = {
    "f": ((1, 0, 0), (0, 1, 0), (0, 0, 1)),
    "b": ((-1, 0, 0), (0, 1, 0), (0, 0, -1)),
    "r": ((0, 1, 0), (0, 0, 1), (1, 0, 0)),
    "l": ((0, -1, 0), (0, 0, 1), (-1, 0, 0)),
    "u": ((1, 0, 0), (0, 0, -1), (0, 1, 0)),
    "d": ((1, 0, 0), (0, 0, 1), (0, -1, 0)),
}


def tile(title, material, side, x, y, z, w, h, d, r=0.08, b=0.02, n=5, sh=1.0):
    # Radius r in plan, rolled edge of radius b. The front cap gets planar UVs.
    R = Matrix(frames[side]).transposed()
    r = max(0.0001, min(r, w * 0.4999, h * 0.4999))
    b = min(b, d * 0.499, r * 0.99)
    rings = [(-d * 0.5, 0), (d * 0.5, 0)]
    if b:
        rings = []
        for i in range(5):
            t = (4 - i) * pi / 8
            rings.append((-d * 0.5 + b - b * sin(t), b - b * cos(t)))
        for i in range(5):
            t = i * pi / 8
            rings.append((d * 0.5 - b + b * sin(t), b - b * cos(t)))
    vs = []
    uv = []
    fs = []

    def power(x):
        return math.copysign(abs(x) ** sh, x)

    for height, k in rings:
        for j, (su, sv) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
            for i in range(n + 1):
                a = (j + i / n) * pi / 2
                u = su * (w * 0.5 - r) + (r - k) * power(cos(a))
                v = sv * (h * 0.5 - r) + (r - k) * power(sin(a))
                vs.append(R @ Vector((u, v, height)))
                uv.append((0.5 + u / w, 0.5 + v / h))
    M = 4 * (n + 1)
    fs = [list(reversed(range(M)))]
    for j in range(len(rings) - 1):
        for i in range(M):
            a, b = j * M + i, j * M + (i + 1) % M
            fs.append((a, b, b + M, a + M))
    fs.append(list(range(len(vs) - M, len(vs))))
    mesh = bpy.data.meshes.new(title)
    mesh.from_pydata(vs, [], fs)
    mesh.materials.append(material)
    layer = mesh.uv_layers.new(name="UVMap")
    for loop in mesh.loops:
        layer.data[loop.index].uv = uv[loop.vertex_index]
    for p in mesh.polygons:
        p.use_smooth = p.index != 0 and p.index != len(fs) - 1
    ob = bpy.data.objects.new(title, mesh)
    ctx.collection.objects.link(ob)
    ob.location = R @ Vector((x, y, z))
    return ob


def cut(obj, cutter):
    ctx.view_layer.objects.active = obj
    mod = obj.modifiers.new("Pocket", "BOOLEAN")
    mod.operation = "DIFFERENCE"
    mod.solver = "EXACT"
    mod.object = cutter
    bpy.ops.object.modifier_apply(modifier=mod.name)
    bpy.data.objects.remove(cutter, do_unlink=True)


case = tile("Mosaico   /   enclosure", body, "f", 0, 0, 0, 44.9, 44.9, 11.1, 2, 0.34, 16)
edges = []


def pocket(side, x, y, w, h, r, m=black, depth=1.2):
    edges.append(tile("Negative", body, side, x, y, 22.45, w, h, depth * 2, r, 0, 4))
    tile(
        "Socket",
        m,
        side,
        x,
        y,
        22.45 - depth * (0.63 if w < 1.5 else 0.94),
        w * 0.992,
        h * 0.992,
        depth * (0.70 if w < 1.5 else 0.14),
        r,
        0,
        3,
    )


for side in "rl":
    for row in (-0.78, -3.32):
        for i in range(10):
            pocket(side, (i - 4.5) * 2.54, row, 1.0, 1.0, 0.08, socket, 0.87)
    sidefile = "right" if side == "r" else "left"
    sheet = art / (sidefile + ".png")
    subprocess.run(
        [
            "rsvg-convert",
            "-w",
            "2694",
            "-h",
            "353",
            "-o",
            str(sheet),
            str(base / (sidefile + ".svg")),
        ],
        check=True,
    )
    label = tex(sidefile, sheet)
    tile(
        "I/O    /   " + sidefile, label, side, 0, 2.485, 22.473, 26.94, 3.53, 0.055, 0.04, 0.008, 3
    )
for i in range(7):
    pocket("u", (i - 4) * 2.54, 0, 1, 2.4, 0.41, black, 1)
    pocket("d", (i - 3) * 2.327, 1.65, 1, 1, 0.38, socket, 0.72)
pocket("u", 12.91, 0, 6.08, 6.08, 0.49, tungsten, 0.72)
tile("Power", warm, "u", 12.91, 0, 22.29, 5.92, 5.92, 0.52, 0.45, 0.12, 9)
for i in range(-2, 3):
    tile("Power ribs", warm, "u", 12.91 + 1.12 * i, 0, 22.54, 0.57, 5.54, 0.30, 0.21, 0.13, 5)
for x in (-10.23, 10.23):
    pocket("d", x, -1.63, 8.50, 2.56, 1.18, tungsten, 0.7)
    tile("Function key", body, "d", x, -1.63, 22.34, 8.23, 2.32, 0.58, 1.13, 0.17, 9)
    for i in range(-4, 5):
        tile(
            "Key grip",
            body,
            "d",
            x + 0.81 * i,
            -1.63,
            22.627,
            0.41,
            2.02 - (0.55 if abs(i) == 4 else 0),
            0.14,
            0.19,
            0.068,
            4,
        )
pocket("d", 0, -1.63, 9.14, 3.36, 1.54, black, 1.6)
tile("USB-C jacket", rim, "d", 0, -1.63, 22.0, 8.93, 3.23, 0.25, 1.56, 0.06, 12)
tile("Port shadow", black, "d", 0, -1.63, 22.094, 8.48, 2.79, 0.13, 1.32, 0.04, 12)
tile("Connector", warm, "d", 0, -1.63, 22.211, 6.64, 0.54, 0.15, 0.25, 0.065)
# Join cutters for one clean boolean on the shell.
for ob in ctx.scene.objects:
    ob.select_set(False)
for ob in edges:
    ob.select_set(True)
ctx.view_layer.objects.active = edges[0]
bpy.ops.object.join()
cut(case, ctx.view_layer.objects.active)
mod = case.modifiers.new("Edge highlights", "BEVEL")
mod.width = 0.036
mod.limit_method = "ANGLE"
mod.angle_limit = 0.80
mod.segments = 3
mod.harden_normals = True
tile("Glass seat", tungsten, "f", 0, 0, 5.56, 43.51, 43.51, 0.09, 4.82, 0.04, 32)
tile("TP glass", glass, "f", 0, 0, 5.65, 43.3, 43.3, 0.29, 4.72, 0.135, 36)
display = tex("AMOLED   /   " + screen, docs / (screen + ".png"), 1.27)
tile("AMOLED 480 x 480", display, "f", 0, 0, 5.805, 38.39, 38.39, 0.022, 7.44, 0, 40, 0.75)
tile("Backcover", rubber, "b", 0, 0, 5.598, 43.44, 43.44, 0.18, 1.5, 0.078, 14)
for x in (-19.16, 19.16):
    for y in (-15.9, 15.9):
        tile("Fastener", black, "b", x, y, 5.73, 3.82, 3.82, 0.32, 1.91, 0.13, 9)
        tile("Screw", tungsten, "b", x, y, 5.89, 3.25, 3.25, 0.35, 1.62, 0.17, 12)
        for w, h in [(2.3, 0.51), (0.51, 2.3)]:
            tile("Phillips", black, "b", x, y, 6.066, w, h, 0.022, 0.078, 0, 3)
tile("Pads", black, "b", 0, -15.40, 5.709, 18.7, 3.38, 0.16, 0.52, 0.076, 9)
for i in range(7):
    tile("Pogo", brass, "b", (i - 3) * 2.54, -15.4, 5.81, 2, 2.45, 0.1, 0.20, 0.04)


def label(title, x, y, height, m):
    txt = bpy.data.curves.new("Type", "FONT")
    txt.body = title
    txt.align_x = "CENTER"
    txt.align_y = "CENTER"
    txt.size = height
    txt.space_character = 1.03
    txt.materials.append(m)
    ob = bpy.data.objects.new("Mark", txt)
    ctx.collection.objects.link(ob)
    ob.location = (-x, y, -5.696)
    ob.rotation_euler.y = pi


label("ESP-MOSAICO", 0, 15.9, 2.13, white)
label("Powered by Espressif", 0, 14.20, 0.93, white)
for i, txt in enumerate(["GND", "BOOT", "RST", "RX", "TX", "5V", "GND"]):
    label(txt, (i - 3) * 2.54, -18.12, 0.78, white)
print("Model ready", flush=True)
if "EXPORT" in cfg:
    for ob in list(s.objects):
        if ob.type == "FONT":
            ctx.view_layer.objects.active = ob
            ob.select_set(True)
            bpy.ops.object.convert(target="MESH")
            ob.select_set(False)
    s.unit_settings.system = "METRIC"
    s.unit_settings.scale_length = 0.001
    # GLB length unit is metres. Keep mesh local coordinates in mm under a metric root.
    handle = bpy.data.objects.new("Mosaico", None)
    ctx.scene.collection.objects.link(handle)
    for obj in list(s.objects):
        if obj != handle:
            obj.parent = handle
    handle.scale = (0.001,) * 3
    handle.rotation_euler.x = pi / 2
    bpy.ops.export_scene.gltf(
        filepath=str(art / "Mosaico.glb"),
        export_format="GLB",
        export_apply=True,
        export_extras=False,
    )
    handle.rotation_euler.x = 0
    handle.scale = (1.0,) * 3


def aim(o, at=(0, 0, 0), roll=0):
    direction = Vector(at) - o.location
    o.rotation_mode = "QUATERNION"
    o.rotation_quaternion = direction.to_track_quat("-Z", "Y") @ Quaternion(
        Vector((0, 0, 1)), math.radians(roll)
    )


def boxlight(title, pos, dims, energy, col="ffffff", at=(0, 0, 0)):
    li = bpy.data.lights.new(title, "AREA")
    li.shape = "RECTANGLE"
    li.size = dims[0]
    li.size_y = dims[1]
    li.energy = energy
    li.color = rgba(col)[:3]
    obj = bpy.data.objects.new(title, li)
    ctx.collection.objects.link(obj)
    obj.location = pos
    aim(obj, at)


boxlight("Key", (-66, 15, 72), (50, 35), 48000, "fffaee")
boxlight("Strip", (-17, 45, 16), (43, 7), 15900, "ffffff")
boxlight("Rim", (35, -46, 24), (9, 54), 21200, "d9f0ff")
boxlight("Face", (53, 20, 22), (33, 40), 8500, "dceaff")
boxlight("Rear", (42, 38, -36), (12, 55), 24800, "bbe3ff")
world = bpy.data.worlds.new("Studio")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.17, 0.20, 0.25, 1)
world.node_tree.nodes["Background"].inputs["Strength"].default_value = 0.50
s.world = world
cam = bpy.data.cameras.new("Product")
co = bpy.data.objects.new("Product", cam)
ctx.collection.objects.link(co)
s.camera = co


def num(k, x):
    return float(cfg.get(k, x))


co.location = Vector((num("AX", 0.585), num("AY", 0.48), 1)).normalized() * num("DIST", 218)
nz = co.location.normalized()
nx = Vector((0, 1, 0)).cross(nz).normalized()
ny = nz.cross(nx)
co.rotation_mode = "QUATERNION"
co.rotation_quaternion = Matrix([nx, ny, nz]).transposed().to_quaternion() @ Quaternion(
    Vector((0, 0, 1)), math.radians(num("ROLL", -19))
)
cam.clip_end = 2000
cam.lens = num("LENS", 119)
s.render.engine = "CYCLES"
s.cycles.samples = int(num("SAMPLES", 8))
s.cycles.use_denoising = True
s.cycles.max_bounces = 5
s.render.resolution_x = int(num("WIDTH", 680))
s.render.resolution_y = s.render.resolution_x
s.render.resolution_percentage = 100
s.render.threads_mode = "FIXED"
s.render.threads = 7
s.render.film_transparent = True
s.render.image_settings.file_format = "PNG"
s.render.image_settings.color_mode = "RGBA"
s.render.filepath = str(art / (name + ".png"))
s.view_settings.view_transform = "Khronos PBR Neutral"
s.view_settings.exposure = num("EX", -0.28)
if "EXPORT" in cfg:
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=str(art / "Mosaico.blend"), compress=True)
bpy.ops.render.render(write_still=True)
