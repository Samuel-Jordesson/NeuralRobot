# Captura de movimento a partir de um vídeo (MediaPipe): corpo, mãos (dedos) e cabeça.
#
#   python video_mocap.py VIDEO MODELOS SAIDA.txt
#
# MODELOS = pasta com pose_landmarker_heavy.task, hand_landmarker.task e face_landmarker.task
# (https://storage.googleapis.com/mediapipe-models/...). A saída vai para o jogo:
#   ./ga --mocap-video SAIDA.txt anims/NOME.anim
#
# O que este passo arruma antes de ir para o jogo:
#  - eixos da câmera -> espaço do personagem (+X esquerda dele, +Y cima, +Z frente)
#  - câmera torta (celular de baixo para cima): o tronco médio vira vertical e de frente
#  - cada mão detectada vai para o pulso certo (pela posição na imagem), buracos curtos são
#    preenchidos e a confiança entra/sai devagar (sem estalo quando a mão some)
#  - suavização sem atraso (gaussiana para os dois lados no tempo), mais forte em ponto escondido
import sys, json
import numpy as np

LOOK_DOWN = -9.0  # graus: rosto médio (negativo = um pouco para cima, câmera abaixo do rosto)


def detect(video, models):
    import cv2, mediapipe as mp
    from mediapipe.tasks.python import vision as V, BaseOptions as B
    mk = lambda f: B(model_asset_path=f'{models}/{f}')
    pose = V.PoseLandmarker.create_from_options(V.PoseLandmarkerOptions(
        base_options=mk('pose_landmarker_heavy.task'), running_mode=V.RunningMode.VIDEO,
        min_pose_detection_confidence=0.3, min_tracking_confidence=0.3))
    hand = V.HandLandmarker.create_from_options(V.HandLandmarkerOptions(
        base_options=mk('hand_landmarker.task'), running_mode=V.RunningMode.VIDEO, num_hands=2,
        min_hand_detection_confidence=0.3, min_tracking_confidence=0.3))
    face = V.FaceLandmarker.create_from_options(V.FaceLandmarkerOptions(
        base_options=mk('face_landmarker.task'), running_mode=V.RunningMode.VIDEO,
        output_facial_transformation_matrixes=True, num_faces=1))
    cap = cv2.VideoCapture(video)
    fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
    frames, i = [], 0
    total = int(cap.get(7)) or 0
    while True:
        ok, img = cap.read()
        if not ok:
            break
        ts = int(i * 1000 / fps)
        i += 1
        im = mp.Image(image_format=mp.ImageFormat.SRGB, data=cv2.cvtColor(img, cv2.COLOR_BGR2RGB))
        f = {'t': ts / 1000.0, 'hands': []}
        r = pose.detect_for_video(im, ts)
        if r.pose_world_landmarks:
            f['pose'] = [[p.x, p.y, p.z, p.visibility] for p in r.pose_world_landmarks[0]]
            f['pose2d'] = [[p.x, p.y, p.z] for p in r.pose_landmarks[0]]
        r = hand.detect_for_video(im, ts)
        for k in range(len(r.hand_landmarks)):
            f['hands'].append({'img': [[p.x, p.y, p.z] for p in r.hand_landmarks[k]],
                               'world': [[p.x, p.y, p.z] for p in r.hand_world_landmarks[k]]})
        r = face.detect_for_video(im, ts)
        if r.facial_transformation_matrixes:
            f['head'] = np.array(r.facial_transformation_matrixes[0])[:3, :3].tolist()
        frames.append(f)
        if i % 5 == 0:
            print(f'PROG {i} {total}', flush=True)
    aspect = cap.get(3) / max(1.0, cap.get(4))
    cap.release()
    for d in (pose, hand, face):
        d.close()
    return fps, frames, aspect


def gauss(a, sigma, w=None):
    """Suaviza no tempo (eixo 0) sem atraso; w = peso por quadro (0 = ignora o quadro)."""
    n = len(a)
    if w is None:
        w = np.ones(n)
    r = int(3 * sigma) + 1
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    shp = (-1,) + (1,) * (a.ndim - 1)
    num = np.zeros_like(a, dtype=float)
    den = np.zeros(n)
    for o, kv in zip(range(-r, r + 1), k):
        idx = np.clip(np.arange(n) + o, 0, n - 1)
        num += kv * w[idx].reshape(shp) * a[idx]
        den += kv * w[idx]
    return num / np.maximum(den, 1e-9).reshape(shp)


def rot_between(a, b):
    a = a / np.linalg.norm(a); b = b / np.linalg.norm(b)
    v = np.cross(a, b); c = float(np.dot(a, b))
    if c > 0.999999:
        return np.eye(3)
    vx = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + vx + vx @ vx / (1 + c)


def quat_from_mat(m):
    t = np.trace(m)
    if t > 0:
        s = np.sqrt(t + 1) * 2
        return np.array([(m[2, 1] - m[1, 2]) / s, (m[0, 2] - m[2, 0]) / s, (m[1, 0] - m[0, 1]) / s, 0.25 * s])
    i = int(np.argmax([m[0, 0], m[1, 1], m[2, 2]]))
    j, k = (i + 1) % 3, (i + 2) % 3
    s = np.sqrt(1 + m[i, i] - m[j, j] - m[k, k]) * 2
    q = np.zeros(4)
    q[i] = 0.25 * s
    q[j] = (m[j, i] + m[i, j]) / s
    q[k] = (m[k, i] + m[i, k]) / s
    q[3] = (m[k, j] - m[j, k]) / s
    return q


ARM_CHAINS = [(11, 13), (13, 15), (15, 17), (15, 19), (15, 21), (12, 14), (14, 16), (16, 18), (16, 20), (16, 22)]
# pernas também: coxa, canela, calcanhar e ponta do pé (a imagem acerta o ângulo, o 3D a profundidade)
LEG_CHAINS = [(23, 25), (25, 27), (27, 29), (27, 31), (24, 26), (26, 28), (28, 30), (28, 32)]
# ossos com comprimento fixo (mediana do vídeo todo): sem braço/perna esticando e encolhendo
BONES = [(11, 13), (13, 15), (12, 14), (14, 16), (23, 25), (25, 27), (24, 26), (26, 28), (27, 29), (27, 31), (28, 30), (28, 32)]


CALIB = {}  # comprimento de cada osso medido na calibração (pose T no começo do vídeo)
TRIM = 0.0  # segundos cortados do começo (a calibração não entra na animação)


def angle(a, b):
    return np.degrees(np.arccos(np.clip(np.dot(a, b) / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-9), -1, 1)))


def calibrate(fps, frames):
    """Pose T no começo: braços abertos e retos, perpendiculares ao tronco (vale com a câmera girando
    em volta, porque só usa ângulos e distâncias). Mede o tamanho de cada osso olhando de vários
    lados (o melhor quadro de cada osso) e corta esse trecho da animação."""
    global CALIB, TRIM
    tpose = []
    for f in frames[: int(fps * 30)]:
        if 'pose' not in f:
            tpose.append(False); continue
        a = np.array(f['pose'])[:, :3]
        torso = (a[11] + a[12]) / 2 - (a[23] + a[24]) / 2
        ok = True
        for s, e, w in ((11, 13, 15), (12, 14, 16)):
            ok &= abs(angle(a[w] - a[s], torso) - 90) < 25 and angle(a[e] - a[s], a[w] - a[e]) < 30
        tpose.append(bool(ok))
    # trecho do começo: começa nos primeiros 3 s e dura ao menos 1 s (com tolerância a falhas curtas)
    start = next((i for i, t in enumerate(tpose[: int(fps * 3)]) if t), None)
    if start is None:
        return frames
    end, miss = start, 0
    for i in range(start, len(tpose)):
        if tpose[i]:
            end, miss = i, 0
        else:
            miss += 1
            if miss > fps * 0.4:
                break
    if (end - start) < fps * 1.0:
        return frames
    win = frames[start:end + 1]
    for a, b in BONES + [(11, 12), (23, 24), (11, 23), (12, 24)]:
        ls, ws = [], []
        for f in win:
            if 'pose' in f:
                q = np.array(f['pose'])
                ls.append(np.linalg.norm(q[b, :3] - q[a, :3])); ws.append(min(q[a, 3], q[b, 3]))
        ls, ws = np.array(ls), np.array(ws)
        best = ls[ws >= np.quantile(ws, 0.5)] if len(ls) else ls
        if len(best):
            CALIB[(a, b)] = float(np.median(best))
    # simetria: os dois lados do corpo têm o mesmo tamanho (média dos dois, o lado mais visto pesa igual)
    for (a, b), (c, d) in (((11, 13), (12, 14)), ((13, 15), (14, 16)), ((23, 25), (24, 26)), ((25, 27), (26, 28))):
        if (a, b) in CALIB and (c, d) in CALIB:
            m = (CALIB[(a, b)] + CALIB[(c, d)]) / 2
            CALIB[(a, b)] = CALIB[(c, d)] = m
    cut = min(len(frames) - 2, end + int(fps * 0.3))
    TRIM = frames[cut]['t']
    out = [dict(f, t=f['t'] - TRIM) for f in frames[cut:]]
    print(f'CALIB {len(CALIB)} ossos medidos em {len(win)} quadros, cortados {TRIM:.2f} s', flush=True)
    return out


# corrente do corpo, da raiz para a ponta: (pai, filho)
CHAIN = [(11, 13), (13, 15), (15, 17), (15, 19), (15, 21), (12, 14), (14, 16), (16, 18), (16, 20), (16, 22),
         (23, 25), (25, 27), (27, 29), (27, 31), (24, 26), (26, 28), (28, 30), (28, 32)]
MIRROR = {11: 12, 13: 14, 15: 16, 17: 18, 19: 20, 21: 22, 23: 24, 25: 26, 27: 28, 29: 30, 31: 32}
MIRROR.update({v: k for k, v in list(MIRROR.items())})


def infer_hidden(P, vis, fps):
    """Partes que a câmera não viu (atrás do corpo, fora do quadro): em vez do chute cru do detector,
    pensa como um animador.
      - escondido por pouco tempo: a direção do osso vai suave do último quadro bem visto ao próximo
      - escondido por muito tempo: aproxima do outro lado do corpo espelhado (quem anda balança os
        dois braços parecido), ou de uma pose relaxada (braço caído, perna embaixo do quadril)
    Devolve quantos quadros/ossos foram deduzidos."""
    n = len(P)
    D = {(a, b): P[:, b] - P[:, a] for a, b in CHAIN}
    good = {(a, b): (vis[:, b] > 0.6) & (vis[:, a] > 0.4) for a, b in CHAIN}
    rest = {(11, 13): [0, -1, 0], (13, 15): [0, -1, 0.15], (12, 14): [0, -1, 0], (14, 16): [0, -1, 0.15],
            (23, 25): [0, -1, 0.05], (25, 27): [0, -1, -0.05], (24, 26): [0, -1, 0.05], (26, 28): [0, -1, -0.05]}
    guessed = 0
    for a, b in CHAIN:
        g = good[(a, b)]
        if g.all() or not g.any():
            continue
        d = D[(a, b)]
        L = np.median(np.linalg.norm(d[g], axis=1))
        idx = np.nonzero(g)[0]
        for i in range(n):
            if g[i]:
                continue
            prv = idx[idx < i]; nxt = idx[idx > i]
            p = prv[-1] if len(prv) else None
            q = nxt[0] if len(nxt) else None
            u = lambda v: v / (np.linalg.norm(v) + 1e-9)
            if p is not None and q is not None:
                t = (i - p) / (q - p)
                est = u(u(d[p]) * (1 - t) + u(d[q]) * t)
                far = min(i - p, q - i) / fps
            else:
                est = u(d[p if p is not None else q])
                far = abs(i - (p if p is not None else q)) / fps
            # muito tempo sem ver: puxa para o outro lado espelhado (se visto) ou para a pose relaxada
            k = np.clip((far - 0.4) / 0.8, 0, 1)
            if k > 0:
                ma, mb = MIRROR.get(a, a), MIRROR.get(b, b)
                if (ma, mb) in good and good[(ma, mb)][i]:
                    m = D[(ma, mb)][i].copy(); m[0] = -m[0]; prior = u(m)
                elif (a, b) in rest:
                    prior = u(np.array(rest[(a, b)], dtype=float))
                else:
                    prior = est
                est = u(est * (1 - k) + prior * k)
            d[i] = est * L
            guessed += 1
    for a, b in CHAIN:  # remonta as posições da raiz para a ponta
        P[:, b] = P[:, a] + D[(a, b)]
    # joelho nunca dobra para trás: fica à frente da linha quadril-tornozelo (+Z = frente)
    for h, kn, an in ((23, 25, 27), (24, 26, 28)):
        H, K, A = P[:, h], P[:, kn], P[:, an]
        ax = (A - H) / (np.linalg.norm(A - H, axis=1, keepdims=True) + 1e-9)
        off = (K - H) - ax * np.sum((K - H) * ax, axis=1, keepdims=True)
        fwd = np.array([0.0, 0.0, 1.0])
        fwd = fwd - ax * (ax @ fwd)[:, None]
        fwd /= np.linalg.norm(fwd, axis=1, keepdims=True) + 1e-9
        back = np.sum(off * fwd, axis=1)
        bad = back < -0.01
        shift = np.where(bad[:, None], -2 * back[:, None] * fwd, 0)
        P[:, kn] += shift  # o tornozelo fica onde está: só o joelho vira para a frente
    return guessed


def fix_lengths(P, vis):
    kids = {}
    for c, e in set(ARM_CHAINS + LEG_CHAINS):
        kids.setdefault(c, []).append(e)

    def subtree(j):
        out = [j]
        for k in kids.get(j, []):
            out += subtree(k)
        return out
    for a, b in BONES:  # da raiz para a ponta
        L = np.linalg.norm(P[:, b] - P[:, a], axis=1)
        good = vis[:, b] > 0.5
        ref = CALIB.get((a, b)) or (np.median(L[good]) if good.sum() > 5 else np.median(L))
        sub = subtree(b)
        d = P[:, b] - P[:, a]
        l = np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-6)
        delta = d / l * ref - d
        P[:, sub] += delta[:, None, :]
    return P


def arms_from_image(world, img, vis=None):
    """Braços: o ângulo na imagem é exato (é o que a câmera viu); o 3D do MediaPipe erra a
    profundidade com a câmera de baixo. Cada osso do braço fica com a direção da imagem no plano
    da tela e a profundidade (e o comprimento) do 3D."""
    out = world.copy()
    for a, b in ARM_CHAINS + LEG_CHAINS:
        if vis is not None and (a, b) in LEG_CHAINS and min(vis[a], vis[b]) < 0.6:
            out[b] = out[a] + (world[b] - world[a])  # perna mal vista: fica com o 3D
            continue
        w = world[b] - world[a]
        u = img[b] - img[a]
        lxy = np.hypot(w[0], w[1])
        if np.linalg.norm(u) > 1e-6:
            d = np.array([*(u / np.linalg.norm(u) * lxy), w[2]])
        else:
            d = w
        out[b] = out[a] + d
    return out


def process(fps, frames, aspect):
    global ASPECT
    ASPECT = aspect
    n = len(frames)
    C = np.diag([1.0, -1.0, -1.0])  # câmera (x direita da imagem, y baixo, z longe) -> personagem
    P = np.zeros((n, 33, 3)); vis = np.zeros((n, 33)); P2 = np.zeros((n, 33, 2)); has = np.zeros(n)
    for i, f in enumerate(frames):
        if 'pose' in f:
            a = np.array(f['pose'])
            P[i] = arms_from_image(a[:, :3], np.array(f['pose2d'])[:, :2] * np.array([ASPECT, 1.0]), a[:, 3]) @ C.T
            vis[i] = a[:, 3]; P2[i] = np.array(f['pose2d'])[:, :2]; has[i] = 1
    # quadros sem pose: repete o vizinho
    for i in range(n):
        if not has[i]:
            j = min(range(n), key=lambda j: abs(j - i) if has[j] else 1e9)
            P[i], vis[i], P2[i] = P[j], vis[j] * 0, P2[j]

    # câmera torta: tronco médio na vertical e ombros na horizontal (de frente para +Z)
    up = np.mean((P[:, 11] + P[:, 12]) / 2 - (P[:, 23] + P[:, 24]) / 2, axis=0)
    R = rot_between(up, np.array([0.0, 1.0, 0.0]))
    side = np.mean(P[:, 11] - P[:, 12], axis=0) @ R.T
    side[1] = 0
    R = rot_between(side, np.array([1.0, 0.0, 0.0])) @ R
    # o quadril escondido (fora da imagem) puxa o tronco para trás; o rosto diz o resto: quem olha
    # para o celular olha um pouco para baixo. Inclina tudo até o rosto ficar quase na horizontal.
    fw = []
    for f in frames:
        if 'head' in f:
            fw.append(R @ np.array(f['head']) @ np.array([0.0, 0.0, 1.0]))
    if fw:
        pitch = np.degrees(np.arcsin(np.clip(np.mean(fw, axis=0)[1], -1, 1)))  # + = olhando para cima
        a = np.radians(np.clip(pitch - LOOK_DOWN, 0.0, 25.0))
        R = np.array([[1, 0, 0], [0, np.cos(a), -np.sin(a)], [0, np.sin(a), np.cos(a)]]) @ R
    P = P @ R.T

    # partes escondidas: deduz como um animador faria (antes de suavizar)
    global GUESSED
    GUESSED = infer_hidden(P, vis, fps) / max(1, n * len(CHAIN))
    # suavização: ponto bem visto quase cru, ponto escondido bem mais suave
    out = np.zeros_like(P)
    for j in range(33):
        fine = gauss(P[:, j], 1.2, 0.05 + vis[:, j])
        rough = gauss(P[:, j], 4.0, 0.05 + vis[:, j])
        k = np.clip((vis[:, j] - 0.3) / 0.5, 0, 1)[:, None]
        out[:, j] = fine * k + rough * (1 - k)
    P = fix_lengths(out, vis)
    global QUALITY, P2D, VIS
    QUALITY = (float(has.mean()), float(np.mean(vis[:, [11, 12, 13, 14, 15, 16, 23, 24, 25, 26, 27, 28]])))
    P2D, VIS = P2, vis

    # mãos: cada detecção vai para o pulso mais perto na imagem (15 = esquerdo, 16 = direito)
    Hw = np.zeros((2, n, 21, 3)); Hv = np.zeros((2, n))
    for i, f in enumerate(frames):
        cands = []
        for h in f['hands']:
            w0 = np.array(h['img'][0][:2])
            for s, lm in ((0, 15), (1, 16)):
                cands.append((np.linalg.norm(w0 - P2[i, lm]), s, h))
        sides, hands = set(), set()
        for d, s, h in sorted(cands, key=lambda c: c[0]):
            if d > 0.18 or s in sides or id(h) in hands:
                continue
            sides.add(s); hands.add(id(h))
            Hw[s, i] = np.array(h['world']) @ C.T @ R.T
            Hv[s, i] = 1.0
    for s in range(2):
        idx = np.nonzero(Hv[s])[0]
        if len(idx) == 0:
            continue
        # buracos curtos (até 0,25 s): interpola entre as detecções vizinhas
        for a, b in zip(idx[:-1], idx[1:]):
            if 1 < b - a <= int(0.25 * fps):
                for i in range(a + 1, b):
                    u = (i - a) / (b - a)
                    Hw[s, i] = Hw[s, a] * (1 - u) + Hw[s, b] * u
                    Hv[s, i] = 1.0
        filled = Hv[s].copy()
        for i in range(n):  # fora das detecções: repete a mais próxima (o peso vai a zero)
            if not filled[i]:
                j = idx[np.argmin(np.abs(idx - i))]
                Hw[s, i] = Hw[s, j]
        Hw[s] = gauss(Hw[s], 1.5, 0.02 + filled)
        Hv[s] = np.clip(gauss(filled, 0.08 * fps), 0, 1)

    # cabeça: matriz do rosto -> quaternion no espaço do personagem (mesma correção da câmera)
    Q = np.zeros((n, 4)); Qv = np.zeros(n)
    F = np.diag([1.0, 1.0, 1.0])  # rosto: x direita da imagem, y cima, z para a câmera = nosso espaço
    for i, f in enumerate(frames):
        if 'head' in f:
            Q[i] = quat_from_mat(R @ F @ np.array(f['head']) @ F.T); Qv[i] = 1
    for i in range(1, n):
        if np.dot(Q[i], Q[i - 1]) < 0:
            Q[i] = -Q[i]
    Q = gauss(Q, 2.0, 0.02 + Qv)
    Q /= np.maximum(np.linalg.norm(Q, axis=1, keepdims=True), 1e-9)
    Qv = np.clip(gauss(Qv, 0.1 * fps), 0, 1)
    return P, Hw, Hv, Q, Qv


def main():
    video, models, out = sys.argv[1:4]
    import os
    cache = out + '.deteccao.json'  # detecção é a parte lenta: refazer só o processamento é rápido
    if os.path.exists(cache) and os.path.getmtime(cache) > os.path.getmtime(video):
        fps, frames, aspect = json.load(open(cache))
    else:
        fps, frames, aspect = detect(video, models)
        json.dump([fps, frames, aspect], open(cache, 'w'))
    frames = calibrate(fps, frames)
    P, Hw, Hv, Q, Qv = process(fps, frames, aspect)
    with open(out, 'w') as o:
        o.write(f'# mocap de video (GA): {video}\nfps {fps:g}\nframes {len(frames)}\n')
        for i, f in enumerate(frames):
            o.write(f"f {f['t']:.5f}\n")
            o.write('p ' + ' '.join(f'{v:.5f}' for v in P[i].ravel()) + '\n')
            for s in range(2):
                o.write(f'h {s} {Hv[s, i]:.3f} ' + ' '.join(f'{v:.5f}' for v in Hw[s, i].ravel()) + '\n')
            o.write(f'q {Qv[i]:.3f} ' + ' '.join(f'{v:.5f}' for v in Q[i]) + '\n')
    with open(out + '.2d', 'w') as o:  # o que a IA viu na imagem (para conferir em cima do vídeo)
        o.write(f'{fps:g} {len(frames)} {TRIM:.4f}\n')
        for i in range(len(frames)):
            o.write(' '.join(f'{P2D[i, j, 0]:.4f} {P2D[i, j, 1]:.4f} {VIS[i, j]:.2f}' for j in range(33)) + '\n')
    print(f'QUAL {QUALITY[0]:.3f} {QUALITY[1]:.3f} {GUESSED:.3f} {len(CALIB)}', flush=True)
    print(f'{len(frames)} quadros, mãos: esq {int((Hv[0] > 0.5).sum())} dir {int((Hv[1] > 0.5).sum())}')


if __name__ == '__main__':
    main()
