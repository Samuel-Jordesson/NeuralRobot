# Braço robótico simples (azul claro) no lugar do braço direito do boneco.
# Juntas = esferas, braço/antebraço/falanges = cilindros, palma = caixa arredondada.
# Ossos com os nomes do Skeleton::makeCrashDummy (pesos 100% em cada peça).
# blender -b -P tools/braco/braco.py -- <raiz>
import bpy, bmesh, sys, os
from mathutils import Vector, Matrix

root = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene

def G(x, y, z):  # glTF/jogo -> Blender
    return Vector((x, -z, y))

# juntas do boneco (bind, espaço do jogo)
J = {
    "upperarm_r": ((-0.170, 1.375, -0.090), (-0.345, 1.175, -0.105)),
    "forearm_r": ((-0.345, 1.175, -0.105), (-0.515, 1.045, -0.005)),
    "hand_r": ((-0.515, 1.045, -0.005), (-0.570697, 0.959989, 0.021383)),
    "fingers1_r": ((-0.570697, 0.959989, 0.021383), (-0.590323, 0.930033, 0.030679)),
    "fingers2_r": ((-0.590323, 0.930033, 0.030679), (-0.606767, 0.904935, 0.038469)),
    "fingers3_r": ((-0.606767, 0.904935, 0.038469), (-0.634350, 0.862834, 0.051534)),
    "thumb_r": ((-0.525516, 1.012615, 0.027644), (-0.548082, 0.935700, 0.110257)),
}
P = {k: (G(*a), G(*b)) for k, (a, b) in J.items()}

mat = bpy.data.materials.new("braco_azul")
mat.use_nodes = True
bsdf = mat.node_tree.nodes["Principled BSDF"]
bsdf.inputs["Base Color"].default_value = (0.55, 0.72, 0.95, 1.0)
bsdf.inputs["Roughness"].default_value = 0.35
bsdf.inputs["Metallic"].default_value = 0.2

pieces = []  # (objeto, osso)

def sphere(c, r, bone):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=20, ring_count=12, radius=r, location=c)
    o = bpy.context.object; pieces.append((o, bone)); return o

def cyl(a, b, r, bone, r2=None):
    d = b - a; L = d.length
    bpy.ops.mesh.primitive_cone_add(vertices=16, radius1=r, radius2=r2 if r2 else r, depth=L, location=(a + b) / 2)
    o = bpy.context.object
    o.rotation_mode = "QUATERNION"
    o.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(d.normalized())
    pieces.append((o, bone)); return o

sh, el = P["upperarm_r"]
wr = P["forearm_r"][1]
sphere(sh, 0.058, "upperarm_r")
cyl(sh, el, 0.042, "upperarm_r", 0.036)
sphere(el, 0.046, "forearm_r")
cyl(el, wr, 0.036, "forearm_r", 0.03)
sphere(wr, 0.034, "hand_r")

# mão: eixo dos dedos, abertura lateral (perpendicular ao eixo, próxima de Z do jogo = frente)
hd = (P["hand_r"][1] - P["hand_r"][0]).normalized()
side = G(0, 0, 1); side = (side - hd * side.dot(hd)).normalized()
palmN = hd.cross(side).normalized()
k0 = P["hand_r"][1]
palm_c = (wr + k0) / 2
bpy.ops.mesh.primitive_cube_add(size=1, location=palm_c)
o = bpy.context.object
o.rotation_mode = "QUATERNION"
o.rotation_quaternion = Matrix((side, hd, palmN)).transposed().to_quaternion()
o.scale = (0.085, (k0 - wr).length + 0.01, 0.03)
bm = o.modifiers.new("bev", "BEVEL"); bm.width = 0.008; bm.segments = 2
pieces.append((o, "hand_r"))

# 4 dedos seguindo a corrente fingers1..3 (deslocados para o lado), 1 polegar
chain = ["fingers1_r", "fingers2_r", "fingers3_r"]
for i, off in enumerate((-0.03, -0.01, 0.01, 0.03)):
    s = side * off
    shrink = 0.85 if abs(off) > 0.02 else 1.0
    for bn in chain:
        a, b = P[bn]
        a2 = a + s; b2 = a2 + (b - a) * shrink
        sphere(a2, 0.0105, bn)
        cyl(a2, b2, 0.0085, bn)
    sphere(a2 + (b - a) * shrink, 0.009, chain[-1])
ta, tb = P["thumb_r"]
mid = ta + (tb - ta) * 0.5
sphere(ta, 0.013, "thumb_r"); cyl(ta, mid, 0.01, "thumb_r")
sphere(mid, 0.011, "thumb_r"); cyl(mid, tb, 0.009, "thumb_r"); sphere(tb, 0.009, "thumb_r")

# aplica transformações e junta, com grupo de vértices por osso
for o, bone in pieces:
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.select_all(action="DESELECT"); o.select_set(True)
    for m in list(o.modifiers):
        bpy.ops.object.modifier_apply(modifier=m.name)
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    bpy.ops.object.shade_smooth()
    g = o.vertex_groups.new(name=bone)
    g.add(list(range(len(o.data.vertices))), 1.0, "REPLACE")
    o.data.materials.append(mat)
bpy.ops.object.select_all(action="DESELECT")
for o, _ in pieces: o.select_set(True)
bpy.context.view_layer.objects.active = pieces[0][0]
bpy.ops.object.join()
mesh = bpy.context.object; mesh.name = "braco"

arm = bpy.data.armatures.new("braco_rig"); rig = bpy.data.objects.new("braco_rig", arm); sc.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
for bn, (a, b) in P.items():
    e = arm.edit_bones.new(bn); e.head = a; e.tail = b
bpy.ops.object.mode_set(mode="OBJECT")
mesh.parent = rig
mesh.modifiers.new("rig", "ARMATURE").object = rig
bpy.ops.object.select_all(action="SELECT")
bpy.ops.export_scene.gltf(filepath=os.path.join(root, "assets/braco/braco.glb"), export_format="GLB",
                          export_apply=False, export_animations=False, export_skins=True)
print("OK braco", len(mesh.data.vertices))
