# Encaixa um casaco pronto (assets/casaco/1830s_frock_coat_unbuttoned.glb, Sketchfab, em cm) no
# crash_dummy: escala, empurra para fora do corpo o que entra nele e pesa cada vértice nos ossos
# do jogo (pesos suaves: o tronco segue a coluna, as mangas os braços e a saia o quadril e as
# coxas, para dobrar junto com as pernas). Sai em assets/casaco/casaco.glb.
# Uso: blender -b -P tools/casaco/ajustar.py -- <pasta do projeto>
import bpy, sys, os, math
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree

root = sys.argv[sys.argv.index("--") + 1]
SRC = os.path.join(root, "assets/casaco/1830s_frock_coat_unbuttoned.glb")
SCALE = 0.95          # o casaco foi feito para alguém de ~1,80 m; o boneco tem 1,69 m
MARGIN = 0.026        # folga mínima entre o pano e o corpo (m)

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene

# ---- corpo (alvo)
bpy.ops.import_scene.gltf(filepath=os.path.join(root, "crash_dummy.glb"))
dummy = [o for o in sc.objects if o.type == "MESH" and len(o.data.vertices) > 1000][0]
dg = bpy.context.evaluated_depsgraph_get()
dm = dummy.evaluated_get(dg).to_mesh()
dmw = dummy.matrix_world
verts = [dmw @ v.co for v in dm.vertices]
polys = [tuple(p.vertices) for p in dm.polygons]
bvh = BVHTree.FromPolygons(verts, polys)
for o in list(sc.objects): bpy.data.objects.remove(o)

# ---- casaco: transforma tudo para metros, já na escala do boneco
bpy.ops.import_scene.gltf(filepath=SRC)
coat = [o for o in sc.objects if o.type == "MESH"][0]
mw = coat.matrix_world.copy()
coat.parent = None
coat.data.transform(Matrix.Scale(0.01 * SCALE, 4) @ mw)
coat.matrix_world = Matrix.Identity(4)
for o in list(sc.objects):
    if o != coat: bpy.data.objects.remove(o)
me = coat.data
# solda as costuras (painéis separados com vértices na mesma posição), senão abrem ao ajustar
import bmesh
bm = bmesh.new(); bm.from_mesh(me)
r = bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.002)
bm.to_mesh(me); bm.free()
print("soldados", len(me.vertices))

# ---- tira de dentro do corpo (algumas passadas, suavizando o que foi empurrado)
import numpy as np
P = np.array([tuple(v.co) for v in me.vertices])
adj = [[] for _ in range(len(P))]
for e in me.edges:
    a, b = e.vertices; adj[a].append(b); adj[b].append(a)
moved = np.zeros(len(P), bool)
for it in range(4):
    for i in range(len(P)):
        v = Vector(P[i])
        loc, nrm, _, d = bvh.find_nearest(v, 0.25)
        if loc is None: continue
        side = (v - loc).dot(nrm)
        if side < MARGIN:
            P[i] = tuple(loc + nrm * MARGIN)
            moved[i] = True
    # suaviza só os vértices empurrados e os vizinhos (sem dente)
    for _ in range(2):
        Q = P.copy()
        for i in np.nonzero(moved)[0]:
            if adj[i]: Q[i] = P[i] * 0.5 + P[adj[i]].mean(0) * 0.5
        P = Q
print("empurrados", int(moved.sum()), "de", len(P))
for i, v in enumerate(me.vertices): v.co = Vector(P[i])

# ---- esqueleto do jogo (Skeleton::makeCrashDummy), glTF -> Blender
def G(x, y, z): return Vector((x, -z, y))
B = {
    "hips": ((0, .93, -.01), (0, 1.06, -.01)), "spine": ((0, 1.06, -.01), (0, 1.15, -.02)),
    "chest": ((0, 1.15, -.02), (0, 1.46, -.04)), "neck": ((0, 1.46, -.04), (0, 1.53, -.02)),
    "head": ((0, 1.53, -.02), (0, 1.68, 0)),
    "clavicle_l": ((.03, 1.4, -.07), (.17, 1.375, -.09)), "upperarm_l": ((.17, 1.375, -.09), (.345, 1.175, -.105)),
    "forearm_l": ((.345, 1.175, -.105), (.515, 1.045, -.005)), "hand_l": ((.515, 1.045, -.005), (.61, .9, .04)),
    "thigh_l": ((.1, .88, 0), (.13, .49, -.02)), "shin_l": ((.13, .49, -.02), (.165, .11, -.07)),
    "foot_l": ((.165, .11, -.07), (.17, .02, .11)),
}
for k in list(B):
    if k.endswith("_l"):
        h, t = B[k]; B[k[:-2] + "_r"] = ((-h[0], h[1], h[2]), (-t[0], t[1], t[2]))
parent = {"spine": "hips", "chest": "spine", "neck": "chest", "head": "neck"}
for s in "lr":
    parent.update({f"clavicle_{s}": "chest", f"upperarm_{s}": f"clavicle_{s}", f"forearm_{s}": f"upperarm_{s}",
                   f"hand_{s}": f"forearm_{s}", f"thigh_{s}": "hips", f"shin_{s}": f"thigh_{s}", f"foot_{s}": f"shin_{s}"})
BB = {k: (G(*h), G(*t)) for k, (h, t) in B.items()}
arm = bpy.data.armatures.new("casaco_rig"); rig = bpy.data.objects.new("casaco_rig", arm); sc.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
for k, (h, t) in BB.items():
    e = arm.edit_bones.new(k); e.head = h; e.tail = t
for k, p in parent.items(): arm.edit_bones[k].parent = arm.edit_bones[p]
bpy.ops.object.mode_set(mode="OBJECT")

def segdist(p, a, b):
    ab = b - a; t = max(0.0, min(1.0, (p - a).dot(ab) / max(ab.length_squared, 1e-9)))
    return (p - (a + ab * t)).length
def smooth(a, b, x):
    t = max(0.0, min(1.0, (x - a) / (b - a))); return t * t * (3 - 2 * t)

groups = {k: coat.vertex_groups.new(name=k) for k in BB}
WV = {}
torso = ["hips", "spine", "chest", "neck", "clavicle_l", "clavicle_r"]
for v in me.vertices:
    p = v.co
    x, z = p.x, p.z
    w = {}
    # parte do braço: longe do tronco e acima da cintura
    armw = smooth(0.17, 0.24, abs(x)) * smooth(0.9, 1.0, z)
    s = "l" if x > 0 else "r"
    if armw > 0:
        cands = [f"clavicle_{s}", f"upperarm_{s}", f"forearm_{s}", f"hand_{s}"]
        ds = {c: 1.0 / (segdist(p, *BB[c]) + 0.02) ** 6 for c in cands}
        t = sum(ds.values())
        for c, d in ds.items(): w[c] = w.get(c, 0) + armw * d / t
    rest = 1.0 - armw
    if rest > 0:
        if z > 0.95:  # tronco
            ds = {c: 1.0 / (segdist(p, *BB[c]) + 0.03) ** 5 for c in torso}
            t = sum(ds.values())
            for c, d in ds.items(): w[c] = w.get(c, 0) + rest * d / t
        else:  # saia: quadril + coxa do lado (mais embaixo, mais a coxa manda)
            down = smooth(0.95, 0.55, z)
            side = smooth(-0.06, 0.06, x)            # 0 = direita, 1 = esquerda
            back = smooth(0.02, 0.15, p.y)          # aba de trás segue menos as pernas
            leg = 0.6 * down * (1.0 - 0.45 * back)
            w["hips"] = w.get("hips", 0) + rest * (1 - leg)
            w["thigh_l"] = w.get("thigh_l", 0) + rest * leg * side
            w["thigh_r"] = w.get("thigh_r", 0) + rest * leg * (1 - side)
    top = sorted(w.items(), key=lambda kv: -kv[1])[:4]
    tot = sum(x for _, x in top)
    WV[v.index] = [(c, x / tot) for c, x in top if x / tot > 0.01]
    for c, x in WV[v.index]: groups[c].add([v.index], x, "REPLACE")

# ---- saia: vira pano simulado no jogo (assets/casaco/saia.txt); sai da malha presa aos ossos
CUT = 0.97
skirt = [p for p in me.polygons if max(me.vertices[i].co.z for i in p.vertices) < CUT]
uvl = me.uv_layers.active.data
used = {}
lines = []
tris = []
for p in skirt:
    ids = []
    for li in p.loop_indices:
        vi = me.loops[li].vertex_index
        key = (vi, tuple(round(c, 4) for c in uvl[li].uv))  # vértice + UV (costura de UV vira dois)
        if key not in used:
            used[key] = len(used)
            co = me.vertices[vi].co
            pin = smooth(0.80, 0.95, co.z)
            w = " ".join(f"{c} {x:.4f}" for c, x in WV[vi])
            lines.append(f"v {co.x:.5f} {co.z:.5f} {-co.y:.5f} {uvl[li].uv[0]:.5f} {1 - uvl[li].uv[1]:.5f} {pin:.3f} {vi} {w}")
        ids.append(used[key])
    for k in range(1, len(ids) - 1): tris.append((ids[0], ids[k], ids[k + 1]))
with open(os.path.join(root, "assets/casaco/saia.txt"), "w") as f:
    f.write("# saia do casaco: v x y z u v preso idVertice [osso peso]... (glTF, m) / f a b c\n")
    f.write("\n".join(lines) + "\n")
    f.write("\n".join(f"f {a} {b} {c}" for a, b, c in tris) + "\n")
print("saia", len(lines), "vertices", len(tris), "triangulos")
# textura de cor para o pano
for m in me.materials:
    for n in m.node_tree.nodes:
        if n.type == "TEX_IMAGE" and n.image and any(l.to_socket.name == "Base Color" for l in n.outputs[0].links):
            n.image.filepath_raw = os.path.join(root, "assets/casaco/casaco_cor.png"); n.image.file_format = "PNG"; n.image.save()
bm = bmesh.new(); bm.from_mesh(me)
bm.faces.ensure_lookup_table()
# a parte de cima fica com uma faixa por cima da saia (sem fresta na emenda)
bmesh.ops.delete(bm, geom=[bm.faces[p.index] for p in skirt if max(me.vertices[i].co.z for i in p.vertices) < CUT - 0.05], context="FACES_ONLY")
loose = [v for v in bm.verts if not v.link_faces]
bmesh.ops.delete(bm, geom=loose, context="VERTS")
bm.to_mesh(me); bm.free()

coat.name = "casaco"
for m in me.materials:  # painéis do pano com a face virada para dentro: desenha os dois lados
    m.use_backface_culling = False
coat.parent = rig
md = coat.modifiers.new("rig", "ARMATURE"); md.object = rig
bpy.ops.object.select_all(action="SELECT")
bpy.ops.export_scene.gltf(filepath=os.path.join(root, "assets/casaco/casaco.glb"), export_format="GLB",
                          export_apply=False, export_animations=False, export_skins=True)
print("OK casaco", len(me.vertices))
