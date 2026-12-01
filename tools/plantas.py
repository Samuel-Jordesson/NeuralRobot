# Separa assets/scanned_plants_and_grass_free_download.glb (Sketchfab: várias plantas numa cena só) em uma
# planta por arquivo (assets/plantas/*.glb), para o pincel de folhagem: junta as malhas de cada material,
# separa as plantas pela proximidade das peças, reduz as pesadas, escala e põe cada uma no chão, no centro.
# Uso: blender -b -P tools/plantas.py -- <pasta do projeto>
import bpy, bmesh, sys, os, math
from mathutils import Matrix, Vector
root = sys.argv[sys.argv.index("--") + 1]
SCALE = 0.35          # o arquivo está grande demais (moita de 2 m de altura)
GAP = 0.35            # peças a menos disso (no arquivo) são da mesma planta
MAX_VERTS = 18000     # reduz as plantas pesadas até esse tanto
NAMES = {"Ground_Cover_Bunch": "moita", "Purple_Flower": "flor_roxa", "dandelion": "dente_de_leao",
         "Grass_Blades": "capim", "5_leaf_ground_plant": "folhagem", "Grass_Cloves": "trevo", "white_flower": "flor_branca"}
out = os.path.join(root, "assets/plantas")
for f in os.listdir(out):
    if f.endswith(".glb"): os.remove(os.path.join(out, f))

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=os.path.join(root, "assets/scanned_plants_and_grass_free_download.glb"))
sc = bpy.context.scene
meshes = [o for o in sc.objects if o.type == "MESH"]
for o in meshes:
    mw = o.matrix_world.copy(); o.parent = None; o.data.transform(mw); o.matrix_world = Matrix.Identity(4)
for o in list(sc.objects):
    if o.type != "MESH": bpy.data.objects.remove(o)

def mat_key(o):
    n = o.data.materials[0].name if o.data.materials else "x"
    for k in NAMES:
        if n.startswith(k): return k
    return n

groups = {}
for o in meshes: groups.setdefault(mat_key(o), []).append(o)
made = []
for key, objs in groups.items():
    # junta as malhas do material e separa as peças soltas
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs: o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if sum(len(o.data.vertices) for o in objs) > 20000:
        parts = objs  # plantas grandes: cada malha já é um pedaço de uma planta (separar folha por folha é lento demais)
    else:
        if len(objs) > 1: bpy.ops.object.join()
        bpy.ops.object.mode_set(mode="EDIT"); bpy.ops.mesh.separate(type="LOOSE"); bpy.ops.object.mode_set(mode="OBJECT")
        parts = [o for o in bpy.context.selected_objects]
    # agrupa as peças por proximidade (caixas no chão a menos de GAP)
    boxes = []
    for p in parts:
        xs = [v.co.x for v in p.data.vertices]; ys = [v.co.y for v in p.data.vertices]
        boxes.append([min(xs), min(ys), max(xs), max(ys)])
    gap = -0.3 if parts is objs else GAP  # plantas grandes: só junta malhas que se sobrepõem de verdade
    lab = list(range(len(parts)))
    def find(i):
        while lab[i] != i: lab[i] = lab[lab[i]]; i = lab[i]
        return i
    for i in range(len(parts)):
        for j in range(i + 1, len(parts)):
            a, b = boxes[i], boxes[j]
            if a[0] - gap < b[2] and b[0] - gap < a[2] and a[1] - gap < b[3] and b[1] - gap < a[3]:
                lab[find(i)] = find(j)
    clusters = {}
    for i, p in enumerate(parts): clusters.setdefault(find(i), []).append(p)
    cl = sorted(clusters.values(), key=lambda c: -sum(len(p.data.vertices) for p in c))
    n = 0
    for c in cl:
        nv = sum(len(p.data.vertices) for p in c)
        if nv < 40: continue
        bpy.ops.object.select_all(action="DESELECT")
        for p in c: p.select_set(True)
        bpy.context.view_layer.objects.active = c[0]
        if len(c) > 1: bpy.ops.object.join()
        o = bpy.context.view_layer.objects.active
        if nv > MAX_VERTS:  # folhas são cartões soltos: tira uma parte delas ao acaso (fica um pouco mais rala)
            import random
            random.seed(3)
            bm = bmesh.new(); bm.from_mesh(o.data)
            keep = MAX_VERTS / nv
            bmesh.ops.delete(bm, geom=[f for f in bm.faces if random.random() > keep], context="FACES")
            bm.to_mesh(o.data); bm.free()
        pts = [v.co for v in o.data.vertices]
        lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
        hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
        if max(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z) * SCALE < 0.06: o.select_set(False); continue
        o.data.transform(Matrix.Scale(SCALE, 4) @ Matrix.Translation(-Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z))))
        n += 1
        name = f"{NAMES.get(key, key)}_{n}"
        bpy.ops.object.select_all(action="DESELECT"); o.select_set(True)
        bpy.ops.export_scene.gltf(filepath=os.path.join(out, name + ".glb"), export_format="GLB", use_selection=True)
        d = (hi - lo) * SCALE
        made.append((name, len(o.data.vertices), round(d.x, 2), round(d.y, 2), round(d.z, 2)))
        if n >= 3: break
for m in made: print("PLANTA", *m)
