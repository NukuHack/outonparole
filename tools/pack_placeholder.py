# writes build/assets.c with simple box models in the format src/pack.c reads.
# a stand-in for tools/pack.py when the blender sources in raw/ (and the car glbs) are not available.
import lzma, os, struct, sys
import numpy as np

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
import meshenc

BUILD = os.path.join(here, '..', 'build')
CLIP_Q, HIPS_Q, LC = 256, 1000, 3
PLAIN, TAIL, HEAD, GLASS, SIREN, PAINT = 0, 32, 64, 128, 192, 255     # car material codes (tools/carlook.py)
R_SKIN, R_SHIRT, R_PANTS, R_SHOES, R_HAIR, R_EYES = range(6)          # character regions (tools/prep_chars.py)

FACES = [((1, 0, 0), (0, 1, 0), (0, 0, 1)), ((-1, 0, 0), (0, 0, 1), (0, 1, 0)),
         ((0, 1, 0), (0, 0, 1), (1, 0, 0)), ((0, -1, 0), (1, 0, 0), (0, 0, 1)),
         ((0, 0, 1), (1, 0, 0), (0, 1, 0)), ((0, 0, -1), (0, 1, 0), (1, 0, 0))]


def box(c, s):
    # 24 vertices (flat normals), 12 counter-clockwise triangles
    c, h = np.asarray(c, float), np.asarray(s, float) / 2
    p, n, t = [], [], []
    for nrm, u, v in FACES:
        nrm, u, v = map(np.array, (nrm, u, v))
        k = len(p)
        for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            p.append(c + (nrm + a * u + b * v) * h)
            n.append(nrm)
        t += [[k, k + 1, k + 2], [k, k + 2, k + 3]]
    return np.array(p), np.array(t), np.array(n, float)


def cylinder_x(r, w, seg=14):
    # wheel: axle along x, centred on the origin
    p, n, t = [], [], []
    for s in range(seg):
        a0, a1 = 2 * np.pi * s / seg, 2 * np.pi * (s + 1) / seg
        k = len(p)
        for a in (a0, a1):
            for x in (-w / 2, w / 2):
                p.append((x, r * np.sin(a), r * np.cos(a)))
                n.append((0, np.sin(a), np.cos(a)))
        t += [[k, k + 2, k + 3], [k, k + 3, k + 1]]
    for side in (-1, 1):
        hub = len(p)
        p.append((side * w / 2, 0, 0)); n.append((side, 0, 0))
        ring = len(p)
        for s in range(seg):
            a = 2 * np.pi * s / seg
            p.append((side * w / 2, r * np.sin(a), r * np.cos(a))); n.append((side, 0, 0))
        for s in range(seg):
            tri = [hub, ring + s, ring + (s + 1) % seg]
            t.append(tri if side < 0 else tri[::-1])
    p, t, n = np.array(p, float), np.array(t), np.array(n, float)
    return fix_winding(p, t, n)


def fix_winding(p, t, n):
    # make each triangle's winding agree with its vertex normals
    fn = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]])
    flip = (fn * n[t].mean(1)).sum(1) < 0
    t = t.copy()
    t[flip] = t[flip][:, ::-1]
    return p, t, n


def join(parts):
    # parts: list of (p, t, n, per-vertex extras...)
    ps, ts, ns, ex, off = [], [], [], None, 0
    for part in parts:
        p, t, n, *rest = part
        ps.append(p); ts.append(t + off); ns.append(n)
        ex = [[] for _ in rest] if ex is None else ex
        for e, r in zip(ex, rest):
            e.append(np.broadcast_to(r, (len(p),) + np.shape(r)[-1:] if np.ndim(r) else (len(p),)))
        off += len(p)
    return [np.concatenate(ps), np.concatenate(ts), np.concatenate(ns)] + [np.concatenate(e) for e in ex]


def rgba(col, mat):
    return np.array([*np.round(np.array(col) * 255), mat], np.uint8)


def flat_mesh(parts):
    # parts: (centre, size, rgb, material) boxes, or ready (p, t, n, rgba) tuples
    built = [part if isinstance(part[0], np.ndarray) else (*box(part[0], part[1]), rgba(part[2], part[3]))
             for part in parts]
    return meshenc.mesh(*join(built))


# ---- cars: y up, +z forward, +x left, origin on the ground under the middle of the wheelbase
CARS = [  # name, length, width, body height, roof height, wheel radius, cabin length share, mass
    ('sedan', 4.6, 1.8, 0.75, 1.42, 0.33, 0.45, 1500), ('compact', 3.9, 1.7, 0.72, 1.42, 0.30, 0.50, 1200),
    ('hatchback', 4.1, 1.75, 0.74, 1.48, 0.31, 0.55, 1250), ('minivan', 4.9, 1.9, 0.85, 1.75, 0.33, 0.70, 1900),
    ('pickup', 5.3, 1.95, 0.95, 1.85, 0.38, 0.35, 2000), ('suv', 4.8, 1.95, 0.95, 1.80, 0.37, 0.60, 2000),
    ('wagon', 4.8, 1.8, 0.76, 1.50, 0.33, 0.65, 1600), ('offroad', 4.4, 1.9, 1.0, 1.90, 0.40, 0.55, 2100)]
BASE = {'cop': ('sedan', 1700), 'taxi': ('wagon', 1600)}


def car_blob(name, kind=None):
    _, L, W, bh, rh, r, cab, mass = next(c for c in CARS if c[0] == name)
    if kind:
        mass = BASE[kind][1]
    paint_col, paint_mat = ((0.07, 0.07, 0.08), PLAIN) if kind == 'cop' else \
        ((1.0, 0.76, 0.02), PLAIN) if kind == 'taxi' else ((1, 1, 1), PAINT)
    sill = r * 0.9
    cl = L * cab
    cz = -L * 0.08 if name != 'pickup' else L * 0.05
    parts = [((0, (sill + bh) / 2, 0), (W, bh - sill, L), paint_col, paint_mat),                 # lower body
             ((0, (bh + rh) / 2, cz), (W * 0.86, rh - bh, cl), (0.08, 0.13, 0.17), GLASS),     # cabin glass
             ((0, rh + 0.02, cz), (W * 0.88, 0.04, cl * 1.02), paint_col, paint_mat),          # roof, on top of the glass
             ((W * 0.33, bh - 0.12, L / 2 + 0.01), (0.3, 0.1, 0.03), (1, 1, 0.9), HEAD),
             ((-W * 0.33, bh - 0.12, L / 2 + 0.01), (0.3, 0.1, 0.03), (1, 1, 0.9), HEAD),
             ((W * 0.36, bh - 0.12, -L / 2 - 0.01), (0.25, 0.1, 0.03), (0.8, 0.05, 0.05), TAIL),
             ((-W * 0.36, bh - 0.12, -L / 2 - 0.01), (0.25, 0.1, 0.03), (0.8, 0.05, 0.05), TAIL)]
    if kind == 'cop':
        parts += [((0, (sill + bh) / 2 + 0.02, cz), (W + 0.02, bh - sill - 0.1, cl * 0.9), (0.98, 0.98, 0.99), PLAIN),  # white doors
                  ((0.24, rh + 0.08, cz), (0.42, 0.08, 0.24), (1.0, 0.08, 0.08), SIREN),
                  ((-0.24, rh + 0.08, cz), (0.42, 0.08, 0.24), (0.12, 0.25, 1.0), SIREN),
                  ((0, 0.5, L / 2 + 0.06), (0.95, 0.3, 0.1), (0.05, 0.05, 0.06), PLAIN)]
    if kind == 'taxi':
        parts += [((0, rh + 0.11, cz), (0.55, 0.14, 0.2), (1.0, 0.93, 0.62), PLAIN)]
    body = flat_mesh(parts)
    wz, wx, ww = L * 0.33, W / 2 - 0.12, 0.22
    wp = [(wx, r, wz), (-wx, r, wz), (wx, r, -wz), (-wx, r, -wz)]     # FL, FR, RL, RR (tools/prep_cars.py corner order)
    p, t, n = cylinder_x(r, ww)
    hub = n[:, 0] != 0                      # the two caps: grey rim; the tread stays dark
    col = np.where(hub[:, None], [148, 148, 153, 0], [18, 18, 19, 0]).astype(np.uint8)
    wheel = meshenc.mesh(p, t, n, col)
    seat = [0.36 * W / 1.9, 0.42 * bh, cz + cl * 0.1]
    head = struct.pack('<12f', *np.ravel(wp)) + struct.pack('<f3f3ff', r, W, rh, L, *seat, mass)
    return head + wheel + body


def cars_section():
    out = b''
    for name, *_ in CARS:
        out += car_blob(name)
    for kind in ('cop', 'taxi'):
        out += car_blob(BASE[kind][0], kind)
    return out


# ---- characters: 22 bones in the order of tools/prep_chars.py, identity bind rotations, standing pose
KEEP = ['pelvis', 'spine_01', 'spine_02', 'spine_03', 'neck_01', 'Head', 'clavicle_l', 'upperarm_l', 'lowerarm_l',
        'hand_l', 'clavicle_r', 'upperarm_r', 'lowerarm_r', 'hand_r', 'thigh_l', 'calf_l', 'foot_l', 'ball_l',
        'thigh_r', 'calf_r', 'foot_r', 'ball_r']
PARENT = [-1, 0, 1, 2, 3, 4, 3, 6, 7, 8, 3, 10, 11, 12, 0, 14, 15, 16, 0, 18, 19, 20]
LOCAL = {'pelvis': (0, 1.0, 0), 'spine_01': (0, 0.1, 0), 'spine_02': (0, 0.15, 0), 'spine_03': (0, 0.15, 0),
         'neck_01': (0, 0.12, 0), 'Head': (0, 0.1, 0),
         'clavicle_l': (0.05, 0.08, 0), 'upperarm_l': (0.15, 0, 0), 'lowerarm_l': (0, -0.3, 0), 'hand_l': (0, -0.27, 0),
         'thigh_l': (0.1, -0.05, 0), 'calf_l': (0, -0.45, 0), 'foot_l': (0, -0.42, 0), 'ball_l': (0, -0.03, 0.12)}
for k in list(LOCAL):
    if k.endswith('_l'):
        x, y, z = LOCAL[k]
        LOCAL[k[:-2] + '_r'] = (-x, y, z)
B = {n: i for i, n in enumerate(KEEP)}


def body_parts(female):
    sw = 0.9 if female else 1.0
    parts = [('pelvis', (0, 0.98, 0), (0.34 * sw, 0.18, 0.2), R_PANTS),
             ('spine_02', (0, 1.25, 0), (0.38 * sw, 0.4, 0.22), R_SHIRT),
             ('neck_01', (0, 1.54, 0), (0.09, 0.1, 0.09), R_SKIN),
             ('Head', (0, 1.72, 0), (0.19, 0.24, 0.22), R_SKIN),
             ('Head', (0.045, 1.75, 0.11), (0.035, 0.025, 0.01), R_EYES),
             ('Head', (-0.045, 1.75, 0.11), (0.035, 0.025, 0.01), R_EYES)]
    for s, side in ((1, 'l'), (-1, 'r')):
        x = 0.21 * sw
        parts += [(f'upperarm_{side}', (s * x, 1.33, 0), (0.09, 0.3, 0.09), R_SHIRT),
                  (f'lowerarm_{side}', (s * x, 1.05, 0), (0.08, 0.27, 0.08), R_SKIN),
                  (f'hand_{side}', (s * x, 0.86, 0), (0.06, 0.12, 0.08), R_SKIN),
                  (f'thigh_{side}', (s * 0.1, 0.72, 0), (0.14, 0.46, 0.15), R_PANTS),
                  (f'calf_{side}', (s * 0.1, 0.3, 0), (0.12, 0.42, 0.12), R_PANTS),
                  (f'foot_{side}', (s * 0.1, 0.045, 0.04), (0.11, 0.09, 0.24), R_SHOES)]
    return parts


HAIRS = [  # buzz, parted, long, buns, beard, cap (HAIR_* in src/game.h)
    [((0, 1.84, -0.005), (0.2, 0.03, 0.23))],
    [((0, 1.85, -0.01), (0.21, 0.06, 0.24)), ((0, 1.76, -0.11), (0.2, 0.14, 0.03))],
    [((0, 1.85, -0.01), (0.21, 0.06, 0.24)), ((0, 1.62, -0.12), (0.22, 0.4, 0.04))],
    [((0, 1.85, -0.01), (0.21, 0.06, 0.24)), ((0, 1.87, -0.14), (0.1, 0.1, 0.1))],
    [((0, 1.61, 0.08), (0.17, 0.07, 0.08))],
    [((0, 1.86, 0), (0.22, 0.07, 0.25)), ((0, 1.83, 0.15), (0.2, 0.02, 0.1))]]


def skinned(parts):
    built = []
    for bone, c, s, reg in parts:
        p, t, n = box(c, s)
        built.append((p, t, n, reg, 1.0, (B[bone], 0, 0, 0), (1.0, 0, 0, 0)))
    p, t, n, reg, ao, ids, w = join(built)
    return meshenc.mesh(p, t, n, skin=(reg, ao, ids, w))


def chars_section():
    b = struct.pack('<B', len(KEEP)) + np.array(PARENT, np.int8).tobytes()
    b += np.array([LOCAL[n] for n in KEEP], '<f4').tobytes()
    b += np.tile(np.array([0, 0, 0, 1], '<f4'), len(KEEP)).tobytes()
    b += bytes([B['Head'], B['hand_r'], B['hand_l'], B['pelvis'], B['spine_02']])
    for female in (False, True):
        b += skinned(body_parts(female))
    for hair in HAIRS:
        b += skinned([('Head', c, s, R_HAIR) for c, s in hair])
    return b


# ---- clips (A_* order in src/game.h): bind pose, with a leg and arm swing on the locomotion loops
CLIPS = ['Idle_Loop', 'Walk_Loop', 'Jog_Fwd_Loop', 'Sprint_Loop', 'Jump_Start', 'Jump_Loop', 'Jump_Land', 'Death01',
         'Driving_Loop', 'Hit_Chest', 'Hit_Head', 'Pistol_Idle_Loop', 'Pistol_Aim_Neutral', 'Pistol_Shoot',
         'Pistol_Reload', 'Punch_Jab', 'Punch_Cross', 'Crouch_Idle_Loop', 'Roll', 'Interact', 'Idle_Talking_Loop',
         'Crouch_Fwd_Loop']
SWING = {'Walk_Loop': 0.45, 'Jog_Fwd_Loop': 0.6, 'Sprint_Loop': 0.8, 'Crouch_Fwd_Loop': 0.35}


def qx(a):
    return np.stack([np.sin(a / 2), np.zeros_like(a), np.zeros_like(a), np.cos(a / 2)], -1)


def clip_blob(name):
    loop = name.endswith('_Loop')
    nf = 30 if name in SWING else 2
    rot = np.tile(np.array([0, 0, 0, 1.0]), (nf, len(KEEP), 1))
    if name in SWING:
        ph = 2 * np.pi * np.arange(nf) / (nf - 1)
        amp = SWING[name]
        for bone, sign in (('thigh_l', 1), ('thigh_r', -1), ('upperarm_l', -0.6), ('upperarm_r', 0.6)):
            rot[:, B[bone]] = qx(sign * amp * np.sin(ph))
    hips = np.tile(np.array(LOCAL['pelvis']), (nf, 1))      # legs stay straight, so the hips stay at standing height
    q = (np.round(rot[:, :, :3] * CLIP_Q).astype(np.int64) * (4096 // CLIP_Q)).transpose(1, 2, 0).reshape(-1, nf)
    h = (np.round(hips * HIPS_Q).astype(np.int64) * (1000 // HIPS_Q)).T
    return struct.pack('<HB', nf, int(loop)) + meshenc.planes(meshenc.delta16(q)) + meshenc.planes(meshenc.delta16(h))


def guns_section():
    metal, grip = (0.15, 0.15, 0.17), (0.25, 0.2, 0.15)
    guns = [  # pistol, smg, shotgun: barrel along +z from the grip
        [((0, 0.04, 0.06), (0.03, 0.04, 0.18), metal, 0), ((0, -0.03, 0), (0.028, 0.1, 0.04), grip, 0)],
        [((0, 0.04, 0.1), (0.04, 0.06, 0.32), metal, 0), ((0, -0.04, 0), (0.03, 0.1, 0.04), grip, 0),
         ((0, -0.04, 0.12), (0.025, 0.14, 0.03), metal, 0)],
        [((0, 0.04, 0.25), (0.04, 0.05, 0.7), metal, 0), ((0, 0.0, -0.18), (0.04, 0.09, 0.25), grip, 0)]]
    return b''.join(flat_mesh(g) for g in guns)


def heli_section():
    # origin = rotor hub, y up, nose +z
    dark, blue, glass = (0.09, 0.09, 0.10), (0.08, 0.16, 0.55), (0.05, 0.08, 0.12)
    body = flat_mesh([((0, -0.9, 0.3), (1.6, 1.2, 3.2), blue, 0), ((0, -0.8, 1.95), (1.4, 0.9, 0.3), glass, 0),
                      ((0, -0.7, -2.8), (0.3, 0.35, 3.0), dark, 0), ((0, -0.3, -4.2), (0.1, 0.9, 0.5), dark, 0),
                      ((0, -0.2, 0), (0.25, 0.4, 0.25), dark, 0),
                      ((0.7, -1.65, 0.3), (0.08, 0.08, 2.6), dark, 0), ((-0.7, -1.65, 0.3), (0.08, 0.08, 2.6), dark, 0)])
    blades = []
    for k in range(3):
        a = 2 * np.pi * k / 3
        p, t, n = box((0, 0, 2.6), (0.3, 0.05, 5.2))
        rm = np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]])
        blades.append((p @ rm.T, t, n @ rm.T, rgba(dark, 0)))
    rotor = flat_mesh(blades)
    return body + rotor


def c_array(blob):
    lines = ['// generated by tools/pack_placeholder.py', '', f'const int assets_blob_len = {len(blob)};',
             'const unsigned char assets_blob[] = {']
    for i in range(0, len(blob), 24):
        lines.append('    ' + ','.join(str(x) for x in blob[i:i + 24]) + ',')
    lines.append('};')
    return '\n'.join(lines) + '\n'


def lz(raw):
    f = [{'id': lzma.FILTER_LZMA1, 'preset': 9 | lzma.PRESET_EXTREME, 'lc': LC, 'lp': 0, 'pb': 0, 'dict_size': 1 << 22}]
    return bytes([LC]) + lzma.compress(raw, format=lzma.FORMAT_RAW, filters=f)


def main():
    secs = [cars_section(), chars_section(), guns_section(), b''.join(clip_blob(c) for c in CLIPS), heli_section()]
    blob = struct.pack('<I', len(secs)) + b''.join(struct.pack('<I', len(r)) for r in secs) + lz(b''.join(secs))
    os.makedirs(BUILD, exist_ok=True)
    open(os.path.join(BUILD, 'assets.c'), 'w').write(c_array(blob))
    print(f'placeholder assets: raw {sum(map(len, secs))} packed {len(blob)} bytes')


main()
