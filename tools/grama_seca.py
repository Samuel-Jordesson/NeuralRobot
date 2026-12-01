# Prepara assets/grass_patches.glb (Sketchfab, em cm) para o pincel de folhagem: aplica as transformações,
# escala para metros (~0,7 m de altura), centraliza no chão e salva em assets/grama_seca.glb.
# Uso: blender -b -P tools/grama_seca.py -- <pasta do projeto>
import bpy, sys, os
from mathutils import Matrix, Vector
root = sys.argv[sys.argv.index("--") + 1]
HEIGHT = 0.7
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=os.path.join(root, "assets/grass_patches.glb"))
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
for o in meshes:
    mw = o.matrix_world.copy(); o.parent = None; o.data.transform(mw); o.matrix_world = Matrix.Identity(4)
for o in list(bpy.context.scene.objects):
    if o.type != "MESH": bpy.data.objects.remove(o)
pts = [v.co for o in meshes for v in o.data.vertices]
lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
s = HEIGHT / (hi.z - lo.z)
c = Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z))
for o in meshes: o.data.transform(Matrix.Scale(s, 4) @ Matrix.Translation(-c))
bpy.ops.export_scene.gltf(filepath=os.path.join(root, "assets/grama_seca.glb"), export_format="GLB")
print("OK grama", [round(x * s, 2) for x in (hi - lo)])
