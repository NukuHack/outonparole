// writes build/assets.c: the model pack src/pack.c reads (five sections, stored or lzma-packed).
// box models, so the game builds without Blender or any model source packs.
// the real models come from the Blender step (./nob models), which writes the same file.
#include "common.h"
#include "meshenc.h"
#include "gen.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#ifndef WASM_SHA256
#define WASM_SHA256 "cfca2044b58ad407ba9753684e9a5bdea3de090aed38953cdf617c6674a76f10"
#endif
#ifndef WASM_PACK_FROM
#define WASM_PACK_FROM 454220
#define WASM_PACK_TO 683069
#endif

enum { CLIP_Q = 256, HIPS_Q = 1000, LC = 3 };
enum { PLAIN = 0, TAIL = 32, HEAD = 64, GLASS = 128, SIREN = 192, PAINT = 255 };   // car material codes
enum { R_SKIN, R_SHIRT, R_PANTS, R_SHOES, R_HAIR, R_EYES };                        // character regions

static void put_f32(Str *s, double v) { float f = (float)v; str_put(s, &f, 4); }

static void rgba_of(unsigned char out[4], double r, double g, double b, int mat)
{
    out[0] = (unsigned char)(int)rint(r * 255);
    out[1] = (unsigned char)(int)rint(g * 255);
    out[2] = (unsigned char)(int)rint(b * 255);
    out[3] = (unsigned char)mat;
}

// one flat box: centre, size, colour, material
static void part(Mesh *m, double cx, double cy, double cz, double sx, double sy, double sz,
                 double r, double g, double b, int mat)
{
    double c[3] = { cx, cy, cz }, s[3] = { sx, sy, sz };
    unsigned char col[4];
    rgba_of(col, r, g, b, mat);
    mesh_flat_box(m, c, s, col);
}

static void finish(Str *out, Mesh *m)
{
    mesh_encode(out, m);
    mesh_free(m);
}

// ---- cars: y up, +z forward, +x left, origin on the ground under the middle of the wheelbase
static const struct { const char *name; double L, W, bh, rh, r, cab; int mass; } CARS[] = {
    { "sedan", 4.6, 1.8, 0.75, 1.42, 0.33, 0.45, 1500 }, { "compact", 3.9, 1.7, 0.72, 1.42, 0.30, 0.50, 1200 },
    { "hatchback", 4.1, 1.75, 0.74, 1.48, 0.31, 0.55, 1250 }, { "minivan", 4.9, 1.9, 0.85, 1.75, 0.33, 0.70, 1900 },
    { "pickup", 5.3, 1.95, 0.95, 1.85, 0.38, 0.35, 2000 }, { "suv", 4.8, 1.95, 0.95, 1.80, 0.37, 0.60, 2000 },
    { "wagon", 4.8, 1.8, 0.76, 1.50, 0.33, 0.65, 1600 }, { "offroad", 4.4, 1.9, 1.0, 1.90, 0.40, 0.55, 2100 } };
enum { NCARS = 8, KIND_NONE = 0, KIND_COP = 1, KIND_TAXI = 2 };

// wheel: axle along x, centred on the origin; winding made to agree with the vertex normals
static void wheel_mesh(Str *out, double r, double w)
{
    enum { SEG = 14 };
    Mesh m = { 0 };
    int np = 4 * SEG + 2 * (1 + SEG), nt = 2 * SEG + 2 * SEG;
    m.p = xmalloc((size_t)np * 3 * sizeof(double));
    m.n = xmalloc((size_t)np * 3 * sizeof(double));
    m.t = xmalloc((size_t)nt * 3 * sizeof(int));
    m.rgba = xmalloc((size_t)np * 4);
    int *t = m.t;
    #define VERT(px, py, pz, nx, ny, nz) do { double *P = m.p + (size_t)m.nv * 3, *N = m.n + (size_t)m.nv * 3; \
        P[0] = (px); P[1] = (py); P[2] = (pz); N[0] = (nx); N[1] = (ny); N[2] = (nz); m.nv++; } while (0)
    #define TRI(a, b, c) do { *t++ = (a); *t++ = (b); *t++ = (c); m.nt++; } while (0)
    for (int s = 0; s < SEG; s++) {
        double a0 = 2 * M_PI * s / SEG, a1 = 2 * M_PI * (s + 1) / SEG, as[2] = { a0, a1 };
        int k = m.nv;
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 2; j++) {
                double x = j ? w / 2 : -w / 2;
                VERT(x, r * sin(as[i]), r * cos(as[i]), 0, sin(as[i]), cos(as[i]));
            }
        TRI(k, k + 2, k + 3);
        TRI(k, k + 3, k + 1);
    }
    for (int side = -1; side <= 1; side += 2) {
        int hub = m.nv;
        VERT(side * w / 2, 0, 0, side, 0, 0);
        int ring = m.nv;
        for (int s = 0; s < SEG; s++) {
            double a = 2 * M_PI * s / SEG;
            VERT(side * w / 2, r * sin(a), r * cos(a), side, 0, 0);
        }
        for (int s = 0; s < SEG; s++) {
            int b = ring + s, c = ring + (s + 1) % SEG;
            if (side < 0) TRI(hub, b, c); else TRI(c, b, hub);
        }
    }
    for (int f = 0; f < m.nt; f++) {
        int *tr = m.t + f * 3;
        double *p0 = m.p + tr[0] * 3, *p1 = m.p + tr[1] * 3, *p2 = m.p + tr[2] * 3;
        double u[3], v[3], fn[3], mean[3];
        for (int i = 0; i < 3; i++) { u[i] = p1[i] - p0[i]; v[i] = p2[i] - p0[i]; }
        fn[0] = u[1] * v[2] - u[2] * v[1];
        fn[1] = u[2] * v[0] - u[0] * v[2];
        fn[2] = u[0] * v[1] - u[1] * v[0];
        for (int i = 0; i < 3; i++) mean[i] = (m.n[tr[0] * 3 + i] + m.n[tr[1] * 3 + i] + m.n[tr[2] * 3 + i]) / 3;
        if (fn[0] * mean[0] + fn[1] * mean[1] + fn[2] * mean[2] < 0) { int x = tr[0]; tr[0] = tr[2]; tr[2] = x; }
    }
    for (int v = 0; v < m.nv; v++) {  // the two caps: grey rim; the tread stays dark
        static const unsigned char rim[4] = { 148, 148, 153, 0 }, tread[4] = { 18, 18, 19, 0 };
        memcpy(m.rgba + v * 4, m.n[v * 3] != 0 ? rim : tread, 4);
    }
    finish(out, &m);
    #undef VERT
    #undef TRI
}

static void car_blob(Str *out, int car, int kind)
{
    const char *name = CARS[car].name;
    double L = CARS[car].L, W = CARS[car].W, bh = CARS[car].bh, rh = CARS[car].rh, r = CARS[car].r, cab = CARS[car].cab;
    int mass = kind == KIND_COP ? 1700 : kind == KIND_TAXI ? 1600 : CARS[car].mass;
    double pc[3] = { 1, 1, 1 };
    int pm = PAINT;
    if (kind == KIND_COP) { pc[0] = 0.07; pc[1] = 0.07; pc[2] = 0.08; pm = PLAIN; }
    if (kind == KIND_TAXI) { pc[0] = 1.0; pc[1] = 0.76; pc[2] = 0.02; pm = PLAIN; }
    double sill = r * 0.9, cl = L * cab, cz = strcmp(name, "pickup") ? -L * 0.08 : L * 0.05;
    Mesh m = { 0 };
    part(&m, 0, (sill + bh) / 2, 0, W, bh - sill, L, pc[0], pc[1], pc[2], pm);                    // lower body
    part(&m, 0, (bh + rh) / 2, cz, W * 0.86, rh - bh, cl, 0.08, 0.13, 0.17, GLASS);               // cabin glass
    part(&m, 0, rh + 0.02, cz, W * 0.88, 0.04, cl * 1.02, pc[0], pc[1], pc[2], pm);               // roof, on top of the glass
    part(&m, W * 0.33, bh - 0.12, L / 2 + 0.01, 0.3, 0.1, 0.03, 1, 1, 0.9, HEAD);
    part(&m, -W * 0.33, bh - 0.12, L / 2 + 0.01, 0.3, 0.1, 0.03, 1, 1, 0.9, HEAD);
    part(&m, W * 0.36, bh - 0.12, -L / 2 - 0.01, 0.25, 0.1, 0.03, 0.8, 0.05, 0.05, TAIL);
    part(&m, -W * 0.36, bh - 0.12, -L / 2 - 0.01, 0.25, 0.1, 0.03, 0.8, 0.05, 0.05, TAIL);
    if (kind == KIND_COP) {
        part(&m, 0, (sill + bh) / 2 + 0.02, cz, W + 0.02, bh - sill - 0.1, cl * 0.9, 0.98, 0.98, 0.99, PLAIN);  // white doors
        part(&m, 0.24, rh + 0.08, cz, 0.42, 0.08, 0.24, 1.0, 0.08, 0.08, SIREN);
        part(&m, -0.24, rh + 0.08, cz, 0.42, 0.08, 0.24, 0.12, 0.25, 1.0, SIREN);
        part(&m, 0, 0.5, L / 2 + 0.06, 0.95, 0.3, 0.1, 0.05, 0.05, 0.06, PLAIN);
    }
    if (kind == KIND_TAXI) part(&m, 0, rh + 0.11, cz, 0.55, 0.14, 0.2, 1.0, 0.93, 0.62, PLAIN);
    double wz = L * 0.33, wx = W / 2 - 0.12;   // FL, FR, RL, RR (tools/blender/prep_cars.py corner order)
    double wp[12] = { wx, r, wz, -wx, r, wz, wx, r, -wz, -wx, r, -wz };
    for (int i = 0; i < 12; i++) put_f32(out, wp[i]);
    double head[8] = { r, W, rh, L, 0.36 * W / 1.9, 0.42 * bh, cz + cl * 0.1, mass };
    for (int i = 0; i < 8; i++) put_f32(out, head[i]);
    wheel_mesh(out, r, 0.22);
    finish(out, &m);
}

static void cars_section(Str *out)
{
    for (int i = 0; i < NCARS; i++) car_blob(out, i, KIND_NONE);
    car_blob(out, 0, KIND_COP);    // sedan
    car_blob(out, 6, KIND_TAXI);   // wagon
}

// ---- characters: 22 bones in the order of tools/prep_chars.py, identity bind rotations, standing pose
enum { NB = 22 };
enum { B_PELVIS, B_SPINE01, B_SPINE02, B_SPINE03, B_NECK, B_HEAD, B_CLAV_L, B_UPARM_L, B_LOARM_L, B_HAND_L,
       B_CLAV_R, B_UPARM_R, B_LOARM_R, B_HAND_R, B_THIGH_L, B_CALF_L, B_FOOT_L, B_BALL_L,
       B_THIGH_R, B_CALF_R, B_FOOT_R, B_BALL_R };
static const signed char PARENT[NB] = { -1, 0, 1, 2, 3, 4, 3, 6, 7, 8, 3, 10, 11, 12, 0, 14, 15, 16, 0, 18, 19, 20 };
static double LOCAL[NB][3] = {
    [B_PELVIS] = { 0, 1.0, 0 }, [B_SPINE01] = { 0, 0.1, 0 }, [B_SPINE02] = { 0, 0.15, 0 }, [B_SPINE03] = { 0, 0.15, 0 },
    [B_NECK] = { 0, 0.12, 0 }, [B_HEAD] = { 0, 0.1, 0 },
    [B_CLAV_L] = { 0.05, 0.08, 0 }, [B_UPARM_L] = { 0.15, 0, 0 }, [B_LOARM_L] = { 0, -0.3, 0 }, [B_HAND_L] = { 0, -0.27, 0 },
    [B_THIGH_L] = { 0.1, -0.05, 0 }, [B_CALF_L] = { 0, -0.45, 0 }, [B_FOOT_L] = { 0, -0.42, 0 }, [B_BALL_L] = { 0, -0.03, 0.12 } };

static void mirror_bones(void)
{
    static const int l[8] = { B_CLAV_L, B_UPARM_L, B_LOARM_L, B_HAND_L, B_THIGH_L, B_CALF_L, B_FOOT_L, B_BALL_L };
    for (int i = 0; i < 8; i++) {   // _r bone follows its _l bone in KEEP order: +4 or +4
        int r = l[i] + 4;
        LOCAL[r][0] = LOCAL[l[i]][0] == 0 ? 0 : -LOCAL[l[i]][0];   // an integer 0 mirrors to 0, never -0
        LOCAL[r][1] = LOCAL[l[i]][1];
        LOCAL[r][2] = LOCAL[l[i]][2];
    }
}

static void skin(Mesh *m, int bone, double cx, double cy, double cz, double sx, double sy, double sz, int region)
{
    double c[3] = { cx, cy, cz }, s[3] = { sx, sy, sz };
    mesh_skin_box(m, c, s, region, bone);
}

static void body_mesh(Str *out, int female)
{
    double sw = female ? 0.9 : 1.0;
    Mesh m = { 0 };
    skin(&m, B_PELVIS, 0, 0.98, 0, 0.34 * sw, 0.18, 0.2, R_PANTS);
    skin(&m, B_SPINE02, 0, 1.25, 0, 0.38 * sw, 0.4, 0.22, R_SHIRT);
    skin(&m, B_NECK, 0, 1.54, 0, 0.09, 0.1, 0.09, R_SKIN);
    skin(&m, B_HEAD, 0, 1.72, 0, 0.19, 0.24, 0.22, R_SKIN);
    skin(&m, B_HEAD, 0.045, 1.75, 0.11, 0.035, 0.025, 0.01, R_EYES);
    skin(&m, B_HEAD, -0.045, 1.75, 0.11, 0.035, 0.025, 0.01, R_EYES);
    for (int side = 0; side < 2; side++) {   // l then r
        double s = side ? -1 : 1, x = 0.21 * sw;
        int o = side ? 4 : 0;
        skin(&m, B_UPARM_L + o, s * x, 1.33, 0, 0.09, 0.3, 0.09, R_SHIRT);
        skin(&m, B_LOARM_L + o, s * x, 1.05, 0, 0.08, 0.27, 0.08, R_SKIN);
        skin(&m, B_HAND_L + o, s * x, 0.86, 0, 0.06, 0.12, 0.08, R_SKIN);
        skin(&m, B_THIGH_L + o, s * 0.1, 0.72, 0, 0.14, 0.46, 0.15, R_PANTS);
        skin(&m, B_CALF_L + o, s * 0.1, 0.3, 0, 0.12, 0.42, 0.12, R_PANTS);
        skin(&m, B_FOOT_L + o, s * 0.1, 0.045, 0.04, 0.11, 0.09, 0.24, R_SHOES);
    }
    finish(out, &m);
}

static void hair_mesh(Str *out, int style)   // buzz, parted, long, buns, beard, cap (HAIR_* in src/game.h)
{
    static const double H[6][2][6] = {
        { { 0, 1.84, -0.005, 0.2, 0.03, 0.23 } },
        { { 0, 1.85, -0.01, 0.21, 0.06, 0.24 }, { 0, 1.76, -0.11, 0.2, 0.14, 0.03 } },
        { { 0, 1.85, -0.01, 0.21, 0.06, 0.24 }, { 0, 1.62, -0.12, 0.22, 0.4, 0.04 } },
        { { 0, 1.85, -0.01, 0.21, 0.06, 0.24 }, { 0, 1.87, -0.14, 0.1, 0.1, 0.1 } },
        { { 0, 1.61, 0.08, 0.17, 0.07, 0.08 } },
        { { 0, 1.86, 0, 0.22, 0.07, 0.25 }, { 0, 1.83, 0.15, 0.2, 0.02, 0.1 } } };
    static const int count[6] = { 1, 2, 2, 2, 1, 2 };
    Mesh m = { 0 };
    for (int i = 0; i < count[style]; i++)
        skin(&m, B_HEAD, H[style][i][0], H[style][i][1], H[style][i][2], H[style][i][3], H[style][i][4], H[style][i][5], R_HAIR);
    finish(out, &m);
}

static void chars_section(Str *out)
{
    mirror_bones();
    char nb = NB;
    str_put(out, &nb, 1);
    str_put(out, PARENT, NB);
    for (int i = 0; i < NB; i++) for (int a = 0; a < 3; a++) put_f32(out, LOCAL[i][a]);
    for (int i = 0; i < NB; i++) { put_f32(out, 0); put_f32(out, 0); put_f32(out, 0); put_f32(out, 1); }
    const unsigned char ids[5] = { B_HEAD, B_HAND_R, B_HAND_L, B_PELVIS, B_SPINE02 };
    str_put(out, ids, 5);
    body_mesh(out, 0);
    body_mesh(out, 1);
    for (int i = 0; i < 6; i++) hair_mesh(out, i);
}

// ---- clips (A_* order in src/game.h): bind pose, with a leg and arm swing on the locomotion loops
static const char *const CLIPS[22] = { "Idle_Loop", "Walk_Loop", "Jog_Fwd_Loop", "Sprint_Loop", "Jump_Start", "Jump_Loop",
    "Jump_Land", "Death01", "Driving_Loop", "Hit_Chest", "Hit_Head", "Pistol_Idle_Loop", "Pistol_Aim_Neutral", "Pistol_Shoot",
    "Pistol_Reload", "Punch_Jab", "Punch_Cross", "Crouch_Idle_Loop", "Roll", "Interact", "Idle_Talking_Loop", "Crouch_Fwd_Loop" };

static double swing_of(const char *name)
{
    return !strcmp(name, "Walk_Loop") ? 0.45 : !strcmp(name, "Jog_Fwd_Loop") ? 0.6 :
           !strcmp(name, "Sprint_Loop") ? 0.8 : !strcmp(name, "Crouch_Fwd_Loop") ? 0.35 : 0;
}

static void clip_blob(Str *out, const char *name)
{
    size_t len = strlen(name);
    int loop = len >= 5 && !strcmp(name + len - 5, "_Loop");
    double amp = swing_of(name);
    int nf = amp ? 30 : 2;
    int64_t *q = xmalloc((size_t)NB * 3 * (size_t)nf * sizeof *q), h[3 * 30];
    memset(q, 0, (size_t)NB * 3 * (size_t)nf * sizeof *q);
    if (amp) {
        static const struct { int bone; double sign; } sw[4] = { { B_THIGH_L, 1 }, { B_THIGH_R, -1 }, { B_UPARM_L, -0.6 }, { B_UPARM_R, 0.6 } };
        for (int k = 0; k < nf; k++) {
            double ph = 2 * M_PI * k / (nf - 1);
            for (int i = 0; i < 4; i++) {
                double x = sin(sw[i].sign * amp * sin(ph) / 2);   // qx: the x part of a rotation about x
                q[((size_t)sw[i].bone * 3) * (size_t)nf + (size_t)k] = (int64_t)rint(x * CLIP_Q) * (4096 / CLIP_Q);
            }
        }
    }
    for (int a = 0; a < 3; a++)   // legs stay straight, so the hips stay at standing height
        for (int k = 0; k < nf; k++) h[a * nf + k] = (int64_t)rint(LOCAL[B_PELVIS][a] * HIPS_Q) * (1000 / HIPS_Q);
    unsigned char hd[3] = { (unsigned char)nf, (unsigned char)(nf >> 8), (unsigned char)loop };
    str_put(out, hd, 3);
    uint16_t *d = xmalloc((size_t)NB * 3 * (size_t)nf * 2);
    enc_delta16(d, q, (size_t)NB * 3, (size_t)nf);
    enc_planes16(out, d, (size_t)NB * 3 * (size_t)nf);
    enc_delta16(d, h, 3, (size_t)nf);
    enc_planes16(out, d, (size_t)3 * (size_t)nf);
    free(d);
    free(q);
}

static void guns_section(Str *out)
{
    // pistol, smg, shotgun: barrel along +z from the grip
    static const double metal[3] = { 0.15, 0.15, 0.17 }, grip[3] = { 0.25, 0.2, 0.15 };
    Mesh m = { 0 };
    part(&m, 0, 0.04, 0.06, 0.03, 0.04, 0.18, metal[0], metal[1], metal[2], 0);
    part(&m, 0, -0.03, 0, 0.028, 0.1, 0.04, grip[0], grip[1], grip[2], 0);
    finish(out, &m);
    part(&m, 0, 0.04, 0.1, 0.04, 0.06, 0.32, metal[0], metal[1], metal[2], 0);
    part(&m, 0, -0.04, 0, 0.03, 0.1, 0.04, grip[0], grip[1], grip[2], 0);
    part(&m, 0, -0.04, 0.12, 0.025, 0.14, 0.03, metal[0], metal[1], metal[2], 0);
    finish(out, &m);
    part(&m, 0, 0.04, 0.25, 0.04, 0.05, 0.7, metal[0], metal[1], metal[2], 0);
    part(&m, 0, 0.0, -0.18, 0.04, 0.09, 0.25, grip[0], grip[1], grip[2], 0);
    finish(out, &m);
}

static void heli_section(Str *out)
{
    // origin = rotor hub, y up, nose +z
    static const double dark[3] = { 0.09, 0.09, 0.10 }, blue[3] = { 0.08, 0.16, 0.55 }, glass[3] = { 0.05, 0.08, 0.12 };
    Mesh m = { 0 };
    part(&m, 0, -0.9, 0.3, 1.6, 1.2, 3.2, blue[0], blue[1], blue[2], 0);
    part(&m, 0, -0.8, 1.95, 1.4, 0.9, 0.3, glass[0], glass[1], glass[2], 0);
    part(&m, 0, -0.7, -2.8, 0.3, 0.35, 3.0, dark[0], dark[1], dark[2], 0);
    part(&m, 0, -0.3, -4.2, 0.1, 0.9, 0.5, dark[0], dark[1], dark[2], 0);
    part(&m, 0, -0.2, 0, 0.25, 0.4, 0.25, dark[0], dark[1], dark[2], 0);
    part(&m, 0.7, -1.65, 0.3, 0.08, 0.08, 2.6, dark[0], dark[1], dark[2], 0);
    part(&m, -0.7, -1.65, 0.3, 0.08, 0.08, 2.6, dark[0], dark[1], dark[2], 0);
    finish(out, &m);
    unsigned char col[4];
    rgba_of(col, dark[0], dark[1], dark[2], 0);
    for (int k = 0; k < 3; k++) {
        double a = 2 * M_PI * k / 3, c[3] = { 0, 0, 2.6 }, s[3] = { 0.3, 0.05, 5.2 };
        double rm[3][3] = { { cos(a), 0, sin(a) }, { 0, 1, 0 }, { -sin(a), 0, cos(a) } };
        mesh_flat_box_rot(&m, c, s, rm, col);
    }
    finish(out, &m);
}

// ---- output
static void put_u32(Str *s, uint32_t v)
{
    unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };
    str_put(s, b, 4);
}

static void write_c_array(const char *path, const unsigned char *blob, size_t n, const char *how)
{
    Str o = { 0 };
    str_printf(&o, "// generated by %s\n\nconst int assets_blob_len = %llu;\nconst unsigned char assets_blob[] = {\n", how, (unsigned long long)n);
    for (size_t i = 0; i < n; i += 24) {
        str_puts(&o, "    ");
        for (size_t j = i; j < i + 24 && j < n; j++) str_printf(&o, j > i ? ",%u" : "%u", blob[j]);
        str_puts(&o, ",\n");
    }
    str_puts(&o, "};\n");
    char *dir = xstrdup(path), *slash = strrchr(dir, '/');
    if (slash) { *slash = 0; make_dirs(dir); }
    free(dir);
    spit(path, o.p, o.len);
    free(o.p);
}

// ---- SHA-256, to check the browser binary before taking anything out of it
typedef struct { uint32_t h[8]; unsigned char buf[64]; uint64_t len; size_t fill; } Sha;
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(Sha *s, const unsigned char *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha256_hex(const unsigned char *d, size_t n, char hex[65])
{
    Sha s = { { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 }, { 0 }, (uint64_t)n * 8, 0 };
    size_t i = 0;
    for (; i + 64 <= n; i += 64) sha_block(&s, d + i);
    s.fill = n - i;
    memcpy(s.buf, d + i, s.fill);
    s.buf[s.fill++] = 0x80;
    if (s.fill > 56) { memset(s.buf + s.fill, 0, 64 - s.fill); sha_block(&s, s.buf); s.fill = 0; }
    memset(s.buf + s.fill, 0, 56 - s.fill);
    for (int k = 0; k < 8; k++) s.buf[56 + k] = (unsigned char)(s.len >> (56 - 8 * k));
    sha_block(&s, s.buf);
    for (int k = 0; k < 8; k++) snprintf(hex + k * 8, 9, "%08x", s.h[k]);
}

// gen import-wasm FILE.wasm [--out FILE]: the verified browser build embeds the same five-section lzma pack src/pack.c reads
int cmd_import_wasm(int argc, char **argv)
{
    if (argc < 1) die("usage: gen import-wasm FILE.wasm [--out FILE]");
    const char *out = argc >= 3 && !strcmp(argv[1], "--out") ? argv[2] : "build/assets.c";
    size_t n;
    unsigned char *data = slurp(argv[0], &n);
    char hex[65];
    sha256_hex(data, n, hex);
    if (strcmp(hex, WASM_SHA256)) die("%s does not match the verified browser build (sha256 %s)", argv[0], hex);
    size_t from = WASM_PACK_FROM < n ? WASM_PACK_FROM : n, to = WASM_PACK_TO < n ? WASM_PACK_TO : n;
    write_c_array(out, data + from, to - from, "tools/gen (import-wasm)");
    printf("imported %llu packed model bytes from %s\n", (unsigned long long)(to - from), argv[0]);
    return 0;
}

int cmd_placeholders(int argc, char **argv)
{
    const char *out = "build/assets.c";
    int lzma = 0;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--lzma")) lzma = 1;
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else die("usage: gen placeholders [--lzma] [--out FILE]");
    }
#ifndef HAVE_LZMA
    if (lzma) die("this gen was built without liblzma (./nob --pack=lzma builds it with)");
#endif
    Str sec[5] = { { 0 } };
    cars_section(&sec[0]);
    chars_section(&sec[1]);
    guns_section(&sec[2]);
    for (int i = 0; i < 22; i++) clip_blob(&sec[3], CLIPS[i]);
    heli_section(&sec[4]);
    Str blob = { 0 };
    put_u32(&blob, lzma ? 5 : 5u | 0x80000000u);   // top bit: sections stored as they are
    for (int i = 0; i < 5; i++) put_u32(&blob, (uint32_t)sec[i].len);
    Str raw = { 0 };
    for (int i = 0; i < 5; i++) str_put(&raw, sec[i].p, sec[i].len);
#ifdef HAVE_LZMA
    if (lzma) {
        unsigned char *z;
        size_t zn = lz_pack((const unsigned char *)raw.p, raw.len, LC, 1u << 22, &z);
        str_put(&blob, z, zn);
    } else
#endif
        str_put(&blob, raw.p, raw.len);
    write_c_array(out, (const unsigned char *)blob.p, blob.len, "tools/gen (placeholders)");
    printf("placeholder models: raw %llu, packed %llu bytes%s\n", (unsigned long long)raw.len, (unsigned long long)blob.len, lzma ? " (lzma)" : "");
    return 0;
}
