# Encaixa o chapéu (assets/casaco/black_leather_hat_high_poly.glb, Sketchfab) na cabeça do
# crash_dummy: junta as peças, reduz a malha, escala pela profundidade da cabeça, assenta a copa no
# topo dela, tira o que entra na cabeça e prende tudo no osso "head". Sai em assets/casaco/chapeu.glb.
# Uso: blender -b -P tools/casaco/chapeu.py -- <pasta do projeto>
import bpy, sys, os
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree

root = sys.argv[sys.argv.index("--") + 1]
SCALE = 0.17                      # copa (meia profundidade 0,62) ~ cabeça (0,09) + folga
HEAD_TOP, HEAD_Y = 1.686, 0.003   # topo e meio (frente-trás) da cabeça do boneco, Blender
MARGIN = 0.02

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
bpy.ops.import_scene.gltf(filepath=os.path.join(root, "crash_dummy.glb"))
dummy = [o for o in sc.objects if o.type == "MESH" and len(o.data.vertices) > 1000][0]
dm = dummy.data
vs = [dummy.matrix_world @ v.co for v in dm.vertices]
bvh = BVHTree.FromPolygons(vs, [tuple(p.vertices) for p in dm.polygons])
for o in list(sc.objects): bpy.data.objects.remove(o)

bpy.ops.import_scene.gltf(filepath=os.path.join(root, "assets/casaco/black_leather_hat_high_poly.glb"))
meshes = [o for o in sc.objects if o.type == "MESH"]
for o in meshes:
    mw = o.matrix_world.copy(); o.parent = None; o.data.transform(mw); o.matrix_world = Matrix.Identity(4)
for o in list(sc.objects):
    if o.type != "MESH": bpy.data.objects.remove(o)
bpy.ops.object.select_all(action="DESELECT")
for o in meshes: o.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]
bpy.ops.object.join()
hat = bpy.context.view_layer.objects.active
md = hat.modifiers.new("dec", "DECIMATE"); md.ratio = 0.06
bpy.ops.object.modifier_apply(modifier="dec")
top = max(v.co.z for v in hat.data.vertices)
hat.data.transform(Matrix.Translation((0, HEAD_Y, HEAD_TOP + MARGIN)) @ Matrix.Scale(SCALE, 4) @ Matrix.Translation((0, 0, -top)))
# empurra para fora da cabeça o que entrou nela
n = 0
for v in hat.data.vertices:
    loc, nrm, _, d = bvh.find_nearest(v.co, 0.1)
    if loc is not None and (v.co - loc).dot(nrm) < MARGIN:
        v.co = loc + nrm * MARGIN; n += 1
print("empurrados", n)

# osso da cabeça (Skeleton::makeCrashDummy, glTF -> Blender)
arm = bpy.data.armatures.new("chapeu_rig"); rig = bpy.data.objects.new("chapeu_rig", arm); sc.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
e = arm.edit_bones.new("head"); e.head = Vector((0, 0.02, 1.53)); e.tail = Vector((0, 0.0, 1.68))
bpy.ops.object.mode_set(mode="OBJECT")
g = hat.vertex_groups.new(name="head")
g.add(list(range(len(hat.data.vertices))), 1.0, "REPLACE")
hat.name = "chapeu"; hat.parent = rig
hat.modifiers.new("rig", "ARMATURE").object = rig
bpy.ops.object.select_all(action="SELECT")
bpy.ops.export_scene.gltf(filepath=os.path.join(root, "assets/casaco/chapeu.glb"), export_format="GLB",
                          export_apply=False, export_animations=False, export_skins=True)
print("OK chapeu", len(hat.data.vertices))
