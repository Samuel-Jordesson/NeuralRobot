# Gera assets/robo/robo.glb: robô pesado (mech) em peças rígidas presas a um esqueleto.
# Uso: blender -b -P tools/robo/robo.py -- <saida.glb>
# Blender: Z para cima, o robô olha para -Y, lado esquerdo dele = +X.
import bpy, bmesh, sys, math
from mathutils import Vector, Matrix

out = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene

def mat(name, col, metal=0.0, rough=0.5, emit=None, strength=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*col, 1)
    b.inputs["Metallic"].default_value = metal
    b.inputs["Roughness"].default_value = rough
    if emit:
        b.inputs["Emission Color"].default_value = (*emit, 1)
        b.inputs["Emission Strength"].default_value = strength
    return m

M = {
    "metal": mat("rb_metal", (0.10, 0.105, 0.11), 0.85, 0.42),
    "dark":  mat("rb_dark", (0.035, 0.037, 0.04), 0.6, 0.55),
    "verde": mat("rb_verde", (0.115, 0.15, 0.085), 0.25, 0.6),
    "branco": mat("rb_branco", (0.62, 0.62, 0.58), 0.1, 0.55),
    "laranja": mat("rb_laranja", (0.95, 0.32, 0.03), 0.1, 0.4, (1.0, 0.35, 0.02), 2.0),
    "olho": mat("rb_olho", (0.2, 0.8, 1.0), 0.0, 0.2, (0.25, 0.85, 1.0), 12.0),
}

# ---------------- esqueleto ----------------
J = {}
def S(x, y, z): return Vector((x, y, z))
J["hips"] = S(0, 0.0, 1.02); J["spine"] = S(0, 0.0, 1.22); J["chest"] = S(0, -0.02, 1.52)
J["neck"] = S(0, -0.18, 2.02); J["head"] = S(0, -0.24, 2.12); J["headtop"] = S(0, -0.22, 2.45)
for s, sx in (("L", 1), ("R", -1)):
    J["clav" + s] = S(0.16 * sx, -0.05, 1.86)
    J["uarm" + s] = S(0.66 * sx, -0.02, 1.86)
    J["farm" + s] = S(0.80 * sx, 0.04, 1.30)
    J["hand" + s] = S(0.84 * sx, -0.06, 0.80)
    J["fa" + s] = S(0.86 * sx, -0.10, 0.66)
    J["fb" + s] = S(0.865 * sx, -0.11, 0.58)
    J["fc" + s] = S(0.87 * sx, -0.11, 0.51)
    J["fd" + s] = S(0.87 * sx, -0.11, 0.45)
    J["th" + s] = S(0.76 * sx, -0.16, 0.74)
    J["thd" + s] = S(0.77 * sx, -0.22, 0.64)
    J["thigh" + s] = S(0.24 * sx, 0.0, 0.98)
    J["shin" + s] = S(0.29 * sx, -0.06, 0.55)
    J["foot" + s] = S(0.30 * sx, 0.02, 0.13)
    J["toe" + s] = S(0.30 * sx, -0.26, 0.05)
    J["toed" + s] = S(0.30 * sx, -0.38, 0.05)

arm_data = bpy.data.armatures.new("rb_rig")
rig = bpy.data.objects.new("rb_rig", arm_data)
sc.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
eb = arm_data.edit_bones
def bone(name, a, b, parent=None):
    e = eb.new(name); e.head = J[a]; e.tail = J[b]
    if parent: e.parent = eb[parent]; e.use_connect = False
bone("rb_hips", "hips", "spine")
bone("rb_spine", "spine", "chest", "rb_hips")
bone("rb_spine3", "chest", "neck", "rb_spine")
bone("rb_neck", "neck", "head", "rb_spine3")
bone("rb_head", "head", "headtop", "rb_neck")
for s, w in (("L", "left"), ("R", "right")):
    bone(f"rb_{w}_clavicle", "clav" + s, "uarm" + s, "rb_spine3")
    bone(f"rb_{w}_upperarm", "uarm" + s, "farm" + s, f"rb_{w}_clavicle")
    bone(f"rb_{w}_forearm", "farm" + s, "hand" + s, f"rb_{w}_upperarm")
    bone(f"rb_{w}_hand", "hand" + s, "fa" + s, f"rb_{w}_forearm")
    bone(f"rb_{w}_finger_a", "fa" + s, "fb" + s, f"rb_{w}_hand")
    bone(f"rb_{w}_finger_b", "fb" + s, "fc" + s, f"rb_{w}_finger_a")
    bone(f"rb_{w}_finger_c", "fc" + s, "fd" + s, f"rb_{w}_finger_b")
    bone(f"rb_{w}_thumb", "th" + s, "thd" + s, f"rb_{w}_hand")
    bone(f"rb_{w}_thigh", "thigh" + s, "shin" + s, "rb_hips")
    bone(f"rb_{w}_calf", "shin" + s, "foot" + s, f"rb_{w}_thigh")
    bone(f"rb_{w}_foot", "foot" + s, "toe" + s, f"rb_{w}_calf")
    bone(f"rb_{w}_toe", "toe" + s, "toed" + s, f"rb_{w}_foot")
bpy.ops.object.mode_set(mode="OBJECT")

# ---------------- peças ----------------
parts = []
def finish(o, bname, m, bev):
    o.data.materials.append(M[m])
    if bev > 0:
        md = o.modifiers.new("bev", "BEVEL"); md.width = bev; md.segments = 2; md.limit_method = "ANGLE"
        md.harden_normals = True
    vg = o.vertex_groups.new(name=bname)
    vg.add(list(range(len(o.data.vertices))), 1.0, "REPLACE")
    parts.append(o)
    return o

def box(bname, c, size, m="metal", bev=0.03, rot=(0, 0, 0), taper=None):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co.x *= size[0]; v.co.y *= size[1]; v.co.z *= size[2]
        if taper and v.co.z < 0:  # base mais estreita/larga
            v.co.x *= taper[0]; v.co.y *= taper[1]
    me = bpy.data.meshes.new(bname); bm.to_mesh(me); bm.free()
    o = bpy.data.objects.new(bname, me); sc.collection.objects.link(o)
    o.rotation_euler = rot; o.location = c
    return finish(o, bname, m, bev)

def cyl(bname, c, r, depth, m="dark", axis="X", bev=0.01, verts=16):
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=verts, radius1=r, radius2=r, depth=depth)
    me = bpy.data.meshes.new(bname); bm.to_mesh(me); bm.free()
    o = bpy.data.objects.new(bname, me); sc.collection.objects.link(o)
    o.rotation_euler = {"X": (0, math.pi / 2, 0), "Y": (math.pi / 2, 0, 0), "Z": (0, 0, 0)}[axis]
    o.location = c
    return finish(o, bname, m, bev)

def seg(bname, a, b, r, m="dark", verts=10):  # cilindro entre dois pontos (mangueiras, pistões)
    a, b = Vector(a), Vector(b)
    d = b - a
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=verts, radius1=r, radius2=r, depth=d.length)
    me = bpy.data.meshes.new(bname); bm.to_mesh(me); bm.free()
    o = bpy.data.objects.new(bname, me); sc.collection.objects.link(o)
    o.rotation_mode = "QUATERNION"
    o.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(d.normalized())
    o.location = (a + b) / 2
    return finish(o, bname, m, 0.0)

def mid(a, b, t=0.5): return J[a].lerp(J[b], t)

# quadril e cintura
box("rb_hips", (0, 0.0, 1.0), (0.62, 0.42, 0.22), "metal", 0.04)
box("rb_hips", (0, -0.2, 0.98), (0.34, 0.06, 0.18), "verde", 0.02)
cyl("rb_hips", (0, 0.0, 1.0), 0.09, 0.78, "dark")
box("rb_spine", (0, 0.0, 1.27), (0.46, 0.38, 0.26), "dark", 0.03)
for i in range(3):
    box("rb_spine", (0, -0.17, 1.17 + i * 0.07), (0.38 - i * 0.03, 0.06, 0.05), "metal", 0.01)

# tronco (peito largo, ombreiras, mochila)
box("rb_spine3", (0, 0.0, 1.66), (0.92, 0.62, 0.56), "metal", 0.06, taper=(0.75, 0.85))
box("rb_spine3", (0, -0.33, 1.72), (0.34, 0.08, 0.34), "verde", 0.03)
box("rb_spine3", (0, -0.36, 1.78), (0.22, 0.04, 0.12), "verde", 0.015)
for sx in (1, -1):
    box("rb_spine3", (0.3 * sx, -0.31, 1.76), (0.24, 0.07, 0.3), "branco", 0.025, rot=(0, 0, -0.15 * sx))
    box("rb_spine3", (0.3 * sx, -0.355, 1.86), (0.2, 0.012, 0.035), "laranja", 0.0, rot=(0, 0.35 * sx, -0.15 * sx))
    box("rb_spine3", (0.3 * sx, -0.355, 1.81), (0.2, 0.012, 0.035), "laranja", 0.0, rot=(0, 0.35 * sx, -0.15 * sx))
    box("rb_spine3", (0.2 * sx, -0.3, 1.48), (0.22, 0.06, 0.16), "verde", 0.02)
    seg("rb_spine3", (0.12 * sx, -0.3, 1.42), (0.34 * sx, -0.1, 1.28), 0.025)
    seg("rb_spine3", (0.36 * sx, -0.15, 1.95), (0.55 * sx, -0.05, 1.8), 0.03)
    cyl("rb_spine3", (0.36 * sx, -0.34, 1.55), 0.035, 0.03, "dark", "Y")
# mochila / gerador
box("rb_spine3", (0, 0.4, 1.78), (0.78, 0.3, 0.5), "dark", 0.05)
box("rb_spine3", (0, 0.42, 2.06), (0.86, 0.26, 0.18), "verde", 0.04)
for sx in (1, -1):
    cyl("rb_spine3", (0.28 * sx, 0.56, 1.75), 0.11, 0.42, "metal", "Z")
    seg("rb_spine3", (0.12 * sx, 0.58, 2.2), (0.12 * sx, 0.56, 2.48), 0.008, "dark", 6)  # antenas
box("rb_spine3", (0, 0.58, 1.66), (0.18, 0.04, 0.05), "laranja", 0.0)
# gola / proteção do pescoço
box("rb_spine3", (0, -0.08, 1.98), (0.42, 0.36, 0.14), "dark", 0.03)

# cabeça pequena e afundada com visor
box("rb_head", (0, -0.24, 2.22), (0.3, 0.32, 0.24), "metal", 0.04, taper=(1.1, 1.0))
box("rb_head", (0, -0.26, 2.37), (0.27, 0.27, 0.07), "verde", 0.02)
box("rb_head", (0, -0.405, 2.24), (0.22, 0.02, 0.05), "dark", 0.006)
box("rb_head", (0.05, -0.418, 2.245), (0.07, 0.01, 0.026), "olho", 0.0)
box("rb_head", (-0.05, -0.418, 2.245), (0.07, 0.01, 0.026), "olho", 0.0)
box("rb_head", (0, -0.39, 2.12), (0.2, 0.06, 0.07), "dark", 0.015)
for sx in (1, -1):
    cyl("rb_head", (0.17 * sx, -0.22, 2.2), 0.06, 0.05, "dark", "X")
    seg("rb_head", (0.15 * sx, -0.14, 2.32), (0.15 * sx, -0.12, 2.55), 0.007, "dark", 6)
cyl("rb_neck", (0, -0.2, 2.06), 0.09, 0.1, "dark", "Z")

for s, w, sx in (("L", "left", 1), ("R", "right", -1)):
    # ombro: ombreira grande
    cyl(f"rb_{w}_clavicle", (0.44 * sx, -0.03, 1.9), 0.17, 0.2, "dark", "X")
    box(f"rb_{w}_upperarm", (0.7 * sx, -0.02, 1.98), (0.48, 0.52, 0.36), "metal", 0.07)
    box(f"rb_{w}_upperarm", (0.72 * sx, -0.02, 2.17), (0.42, 0.46, 0.06), "dark", 0.02)
    box(f"rb_{w}_upperarm", (0.95 * sx, -0.02, 1.98), (0.03, 0.3, 0.2), "verde", 0.01)
    box(f"rb_{w}_upperarm", (0.86 * sx, -0.28, 2.02), (0.18, 0.012, 0.03), "laranja", 0.0, rot=(0, 0.5 * sx, 0))
    # braço
    c = mid("uarm" + s, "farm" + s, 0.55)
    box(f"rb_{w}_upperarm", c, (0.3, 0.3, 0.5), "dark", 0.04)
    box(f"rb_{w}_upperarm", c + Vector((0.04 * sx, -0.02, 0.03)), (0.26, 0.33, 0.28), "metal", 0.05)
    seg(f"rb_{w}_upperarm", c + Vector((-0.1 * sx, -0.17, 0.2)), c + Vector((-0.05 * sx, -0.15, -0.28)), 0.028, "metal")
    cyl(f"rb_{w}_forearm", J["farm" + s], 0.14, 0.32, "dark", "X")
    # antebraço enorme (estilo gorila)
    c = mid("farm" + s, "hand" + s, 0.5)
    box(f"rb_{w}_forearm", c, (0.42, 0.46, 0.52), "metal", 0.07, taper=(0.85, 0.85))
    box(f"rb_{w}_forearm", c + Vector((0.0, -0.24, 0.04)), (0.3, 0.04, 0.3), "verde", 0.02)
    box(f"rb_{w}_forearm", c + Vector((0.22 * sx, 0.0, -0.02)), (0.04, 0.3, 0.34), "branco", 0.015)
    box(f"rb_{w}_forearm", c + Vector((0.0, -0.262, -0.14)), (0.22, 0.01, 0.04), "laranja", 0.0)
    for k in range(3):
        box(f"rb_{w}_forearm", c + Vector((0, 0, -0.29 + 0.0 * k)) + Vector((0, 0, -k * 0.0)), (0.36, 0.4, 0.05), "dark", 0.01)
    # mão / punho
    box(f"rb_{w}_hand", mid("hand" + s, "fa" + s, 0.45), (0.3, 0.3, 0.22), "metal", 0.04)
    box(f"rb_{w}_hand", mid("hand" + s, "fa" + s, 0.45) + Vector((0.0, -0.155, 0.0)), (0.18, 0.02, 0.06), "laranja", 0.0)
    for fb, nx, size in (("finger_a", ("fa", "fb"), 0.12), ("finger_b", ("fb", "fc"), 0.1), ("finger_c", ("fc", "fd"), 0.09)):
        cc = mid(nx[0] + s, nx[1] + s)
        box(f"rb_{w}_{fb}", cc, (0.28, 0.24, size), "dark" if fb != "finger_b" else "metal", 0.02)
    box(f"rb_{w}_thumb", mid("th" + s, "thd" + s), (0.1, 0.12, 0.16), "dark", 0.02)

    # pernas curtas e grossas
    c = mid("thigh" + s, "shin" + s, 0.5)
    box(f"rb_{w}_thigh", c, (0.32, 0.36, 0.42), "dark", 0.04)
    box(f"rb_{w}_thigh", c + Vector((0.03 * sx, -0.13, 0.03)), (0.3, 0.16, 0.36), "verde", 0.04)
    box(f"rb_{w}_thigh", c + Vector((0.18 * sx, 0.0, 0.02)), (0.06, 0.3, 0.3), "metal", 0.02)
    box(f"rb_{w}_thigh", c + Vector((0.02 * sx, -0.22, -0.02)), (0.2, 0.02, 0.18), "branco", 0.01)
    cyl(f"rb_{w}_calf", J["shin" + s], 0.13, 0.36, "dark", "X")
    box(f"rb_{w}_calf", J["shin" + s] + Vector((0, -0.16, 0.02)), (0.22, 0.08, 0.2), "branco", 0.03)
    c = mid("shin" + s, "foot" + s, 0.52)
    box(f"rb_{w}_calf", c, (0.32, 0.36, 0.42), "metal", 0.05, taper=(1.12, 1.15))
    box(f"rb_{w}_calf", c + Vector((0, -0.2, 0.0)), (0.26, 0.05, 0.3), "verde", 0.03)
    box(f"rb_{w}_calf", c + Vector((0, -0.23, -0.1)), (0.16, 0.012, 0.03), "laranja", 0.0)
    seg(f"rb_{w}_calf", c + Vector((0.12 * sx, 0.18, 0.2)), c + Vector((0.1 * sx, 0.16, -0.18)), 0.025, "metal")
    # pé
    box(f"rb_{w}_foot", J["foot" + s] + Vector((0, -0.04, -0.04)), (0.36, 0.4, 0.2), "dark", 0.04)
    box(f"rb_{w}_foot", J["foot" + s] + Vector((0, 0.0, 0.05)), (0.26, 0.26, 0.12), "metal", 0.03)
    box(f"rb_{w}_toe", J["toe" + s] + Vector((0, -0.07, 0.0)), (0.38, 0.22, 0.12), "metal", 0.03)
    box(f"rb_{w}_toe", J["toe" + s] + Vector((0, -0.05, -0.04)), (0.4, 0.26, 0.04), "dark", 0.01)

# junta tudo numa malha só com armature
bpy.ops.object.select_all(action="DESELECT")
for o in parts:
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    for md in list(o.modifiers):
        bpy.ops.object.modifier_apply(modifier=md.name)
bpy.context.view_layer.objects.active = parts[0]
bpy.ops.object.join()
body = bpy.context.view_layer.objects.active
body.name = "rb_body"
for p in body.data.polygons: p.use_smooth = False
body.parent = rig
am = body.modifiers.new("rig", "ARMATURE"); am.object = rig

bpy.ops.object.select_all(action="SELECT")
bpy.ops.export_scene.gltf(filepath=out, export_format="GLB", use_selection=False, export_apply=False,
                          export_animations=False, export_skins=True)
print("OK", out, len(body.data.polygons), "faces")
