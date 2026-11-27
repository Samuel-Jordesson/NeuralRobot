# Gera assets/casaco/casaco.glb (parte de cima do casaco: tronco, gola e mangas) e
# assets/casaco/pano.png (textura verde gasta com rasgos, usada também nas abas simuladas).
# Uso: blender -b -P tools/casaco/casaco.py -- <pasta do projeto>
# O casaco é medido em cima do crash_dummy.glb (raios saindo dos ossos) e pesado nos ossos
# do esqueleto do jogo (nomes iguais aos de Skeleton::makeCrashDummy).
import bpy, bmesh, sys, math, random, os
from mathutils import Vector
from mathutils.bvhtree import BVHTree
import numpy as np

root = sys.argv[sys.argv.index("--") + 1]
random.seed(7)
rng = np.random.default_rng(7)

# ---------------- textura ----------------
S = 1024
yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
def noise(scale, oct=4):
    out = np.zeros((S, S), np.float32); amp = 1.0; tot = 0
    for o in range(oct):
        n = int(scale * 2 ** o) + 1
        g = rng.random((n + 1, n + 1)).astype(np.float32)
        fx = xx / S * n; fy = yy / S * n
        x0 = fx.astype(int); y0 = fy.astype(int); tx = fx - x0; ty = fy - y0
        tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty)
        a = g[y0, x0] * (1 - tx) + g[y0, x0 + 1] * tx
        b = g[y0 + 1, x0] * (1 - tx) + g[y0 + 1, x0 + 1] * tx
        out += (a * (1 - ty) + b * ty) * amp; tot += amp; amp *= 0.5
    return out / tot
weave = 0.9 + 0.1 * ((xx.astype(int) // 2 + yy.astype(int) // 2) % 2)
grime = noise(6); blot = noise(3, 3)
base = np.array([0.27, 0.31, 0.23], np.float32)
col = base[None, None, :] * (0.75 + 0.5 * grime[..., None]) * weave[..., None]
col = col * (1 - 0.35 * np.clip((blot[..., None] - 0.55) * 4, 0, 1))            # manchas escuras
col = col + np.array([0.06, 0.05, 0.02]) * np.clip((grime[..., None] - 0.6) * 4, 0, 1)  # desbotado
alpha = np.ones((S, S), np.float32)
# rasgos: buracos irregulares com borda queimada/desfiada
edge = np.zeros((S, S), np.float32)
tear = noise(22, 3)
for _ in range(7):
    cx, cy = rng.random() * S, 0.25 * S + rng.random() * 0.75 * S
    r = 5 + rng.random() * 10
    d = np.sqrt((xx - cx) ** 2 + ((yy - cy) * 0.7) ** 2) / r + (tear - 0.5) * 0.9
    alpha[d < 1.0] = 0.0
    edge = np.maximum(edge, np.clip(1.6 - d, 0, 1))
# barra de baixo desfiada (v alto = embaixo)
hem = S - (20 + 40 * noise(14, 3)[0] + 30 * (rng.random(S) ** 6))
alpha[yy > hem[None, :]] = 0.0
edge = np.maximum(edge, np.clip(1 - (hem[None, :] - yy) / 30, 0, 1))
col = col * (1 - 0.45 * edge[..., None])
img = np.concatenate([np.clip(col, 0, 1), alpha[..., None]], axis=2)
im = bpy.data.images.new("pano", S, S, alpha=True)
im.pixels = img[::-1].reshape(-1).tolist()
im.filepath_raw = os.path.join(root, "assets/casaco/pano.png"); im.file_format = "PNG"; im.save()
# a malha do tronco usa uma versão sem a barra desfiada (só os buracos)
alpha2 = np.ones((S, S), np.float32); alpha2[(alpha < 0.5) & (yy < S * 0.85)] = 0
img2 = np.concatenate([np.clip(col, 0, 1), alpha2[..., None]], axis=2)

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
im2 = bpy.data.images.new("pano_corpo", S, S, alpha=True)
im2.pixels = img2[::-1].reshape(-1).tolist()
im2.filepath_raw = os.path.join(root, "build/_pano_corpo.png"); im2.file_format = "PNG"; im2.save()

# ---------------- alvo (boneco) ----------------
bpy.ops.import_scene.gltf(filepath=os.path.join(root, "crash_dummy.glb"))
dummy = [o for o in sc.objects if o.type == "MESH" and len(o.data.vertices) > 1000][0]
dg = bpy.context.evaluated_depsgraph_get()
bvh = BVHTree.FromObject(dummy, dg)
dmw = dummy.matrix_world.copy()
for o in list(sc.objects): bpy.data.objects.remove(o)

def G(x, y, z): return Vector((x, -z, y))  # glTF (Y cima, +Z frente) -> Blender
def hit(o, d):  # raio no espaço do Blender; bvh está no espaço local do boneco
    inv = dmw.inverted()
    lo = inv @ o; ld = (inv.to_3x3() @ d).normalized()
    r = bvh.ray_cast(lo, ld, 1.0)
    if r[0] is None: return None
    return (dmw @ r[0] - o).length

B = {  # osso: (cabeça, ponta) em glTF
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

bm = bmesh.new()
uvl = bm.loops.layers.uv.new("UV")
dl = bm.verts.layers.deform.verify()
gid = {k: i for i, k in enumerate(BB)}
def weigh(v, cands, power=6.0):
    ds = [(segdist(v.co, *BB[c]) + 0.01, c) for c in cands]
    ws = [(1.0 / d ** power, c) for d, c in ds]
    tot = sum(w for w, _ in ws)
    ws = sorted(ws, reverse=True)[:4]
    s4 = sum(w for w, _ in ws)
    for w, c in ws:
        if w / s4 > 0.02: v[dl][gid[c]] = w / s4

def grid(rows, closed, cands, uv):  # rows: lista de listas de Vector (mesmo tamanho)
    vs = [[bm.verts.new(p) for p in r] for r in rows]
    for r in vs:
        for v in r: weigh(v, cands)
    n = len(rows[0])
    for j in range(len(rows) - 1):
        for i in range(n if closed else n - 1):
            i2 = (i + 1) % n
            q = (vs[j][i], vs[j][i2], vs[j + 1][i2], vs[j + 1][i])
            if q[0] is None: continue
            try: f = bm.faces.new(q)
            except ValueError: continue
            for lp, (a, b) in zip(f.loops, ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))):
                lp[uvl].uv = uv(a, b)
    return vs

# ---- tronco: anéis medidos de dentro para fora; abertura na frente (gola em V)
TH = 0.02
NA = 40
ys = [0.9 + k * 0.03 for k in range(0, 21)]  # 0,90 .. 1,50
def gap(y):  # meio-ângulo da abertura da frente
    return 0.42 if y < 1.1 else 0.42 + (y - 1.1) / 0.4 * 0.55
H = []
for y in ys:
    g = gap(y); hr = []
    for i in range(NA + 1):
        th = g + (2 * math.pi - 2 * g) * i / NA
        d = Vector((math.sin(th), -math.cos(th), 0))
        h = hit(G(0, y, -0.02), d)
        hr.append(min(max(h if h is not None else 0.15, 0.09), 0.2))
    H.append(hr)
H = np.array(H)
for _ in range(6):  # suaviza em volta e entre as fileiras (tira os degraus dos vãos do boneco)
    H[:, 1:-1] = (H[:, :-2] + H[:, 1:-1] * 2 + H[:, 2:]) / 4
    H[1:-1, :] = (H[:-2, :] + H[1:-1, :] * 2 + H[2:, :]) / 4
rows = []
for j, y in enumerate(ys):
    g = gap(y); r = []
    for i in range(NA + 1):
        th = g + (2 * math.pi - 2 * g) * i / NA
        d = Vector((math.sin(th), -math.cos(th), 0))
        loose = TH + 0.01 * max(0.0, (1.1 - y) / 0.2) + 0.006 * max(0.0, -math.cos(th))
        r.append(G(0, y, -0.02) + d * (H[j, i] + loose))
    rows.append(r)
# ombros: puxa a última fileira para o pescoço (gola alta)
top = []
for i, p in enumerate(rows[-1]):
    th = gap(ys[-1]) + (2 * math.pi - 2 * gap(ys[-1])) * i / NA
    q = p.lerp(G(0, 1.5, -0.03), 0.55); q.z = max(q.z, G(0, 1.53, 0).z)
    top.append(q)
rows.append(top)
coll = [p.lerp(G(0, 1.47, -0.04), 0.35) + Vector((0, 0, 0.06)) + (p - G(0, 1.5, -0.03)).normalized() * 0.015 for p in top]
rows.append(coll)
torso_c = ["hips", "spine", "chest", "neck", "clavicle_l", "clavicle_r", "upperarm_l", "upperarm_r"]
fold = [c + (c - G(0, 1.5, -0.03)).normalized() * 0.05 - Vector((0, 0, 0.07)) for c in coll]
rows.append(fold)
grid(rows, False, torso_c, lambda a, b: (a / NA, 0.85 - b * 0.04))
# lapelas: abas dobradas para fora ao longo da abertura, mais largas em cima
for side in (0, 1):
    lr = []
    for j, y in enumerate(ys):
        if y < 1.08: continue
        i0, i1 = (0, 3) if side == 0 else (NA, NA - 3)
        e = rows[j][i0]
        along = (rows[j][i1] - e).normalized()
        radial = (e - G(0, y, -0.02)); radial.z = 0; radial.normalize()
        w = 0.015 + 0.075 * min(1.0, (y - 1.08) / 0.36)
        lr.append([e + radial * 0.004, e + along * w + radial * 0.014])
    grid(lr, False, ["chest", "spine", "clavicle_l" if side == 0 else "clavicle_r"], lambda a, b: (0.02 + a * 0.05, 0.5 + b * 0.02))


# ---- mangas
for s in "lr":
    a, e = BB[f"upperarm_{s}"]; _, w = BB[f"forearm_{s}"]
    path = []
    NS = 14
    start = a.lerp(BB[f"clavicle_{s}"][0], 0.35)
    for k in range(NS + 1):
        t = k / NS
        p = start.lerp(e, t * 2) if t < 0.5 else e.lerp(w + (w - e).normalized() * 0.02, (t - 0.5) * 2)
        path.append(p)
    rows = []
    NR = 16
    for k, p in enumerate(path):
        fwd = (path[min(k + 1, NS)] - path[max(k - 1, 0)]).normalized()
        side = fwd.cross(Vector((0, 0, 1))).normalized()
        up = side.cross(fwd).normalized()
        r = []
        for i in range(NR):
            ang = 2 * math.pi * i / NR
            d = side * math.cos(ang) + up * math.sin(ang)
            h = hit(p, d)
            if h is None or h > 0.14: h = 0.055
            cuff = 1.0 + 0.08 * max(0.0, (k / NS - 0.8) / 0.2)
            r.append(p + d * (max(h, 0.04) * cuff + TH * (1.3 if k < 3 else 1.0)))
        rows.append(r)
    grid(rows, True, [f"clavicle_{s}", f"upperarm_{s}", f"forearm_{s}", "chest"],
         lambda a, b: (a / NR * 0.3, b / NS * 0.7))

me = bpy.data.meshes.new("casaco"); bm.to_mesh(me); bm.free()
body = bpy.data.objects.new("casaco", me); sc.collection.objects.link(body)
for k in gid: body.vertex_groups.new(name=k)
for p in me.polygons: p.use_smooth = True
m = bpy.data.materials.new("casaco_pano"); m.use_nodes = True; m.use_backface_culling = False
nt = m.node_tree; bsdf = nt.nodes["Principled BSDF"]
tx = nt.nodes.new("ShaderNodeTexImage"); tx.image = im2
nt.links.new(tx.outputs["Color"], bsdf.inputs["Base Color"]); nt.links.new(tx.outputs["Alpha"], bsdf.inputs["Alpha"])
bsdf.inputs["Roughness"].default_value = 0.95
m.blend_method = "CLIP" if hasattr(m, "blend_method") else None
me.materials.append(m)
body.parent = rig
md = body.modifiers.new("rig", "ARMATURE"); md.object = rig
bpy.ops.object.select_all(action="SELECT")
bpy.ops.export_scene.gltf(filepath=os.path.join(root, "assets/casaco/casaco.glb"), export_format="GLB",
                          export_apply=False, export_animations=False, export_skins=True)
print("OK casaco", len(me.vertices))
