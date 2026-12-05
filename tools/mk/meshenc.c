#include "meshenc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void *grow(void *p, size_t have, size_t add, size_t item)
{
    return xrealloc(p, (have + add) * item);
}

int mesh_box(Mesh *m, const double c[3], const double s[3])
{
    static const int faces[6][3][3] = {
        { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } },  { { -1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } },
        { { 0, 1, 0 }, { 0, 0, 1 }, { 1, 0, 0 } },  { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },
        { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 } },  { { 0, 0, -1 }, { 0, 1, 0 }, { 1, 0, 0 } } };
    static const int corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    int first = m->nv;
    m->p = grow(m->p, (size_t)m->nv * 3, 72, sizeof(double));
    m->n = grow(m->n, (size_t)m->nv * 3, 72, sizeof(double));
    m->t = grow(m->t, (size_t)m->nt * 3, 36, sizeof(int));
    double h[3] = { s[0] / 2, s[1] / 2, s[2] / 2 };
    for (int f = 0; f < 6; f++) {
        int k = m->nv;
        for (int q = 0; q < 4; q++) {
            for (int i = 0; i < 3; i++) {
                int e = faces[f][0][i] + corner[q][0] * faces[f][1][i] + corner[q][1] * faces[f][2][i];
                m->p[(size_t)m->nv * 3 + i] = c[i] + (double)e * h[i];
                m->n[(size_t)m->nv * 3 + i] = faces[f][0][i];
            }
            m->nv++;
        }
        int *t = m->t + (size_t)m->nt * 3;
        t[0] = k; t[1] = k + 1; t[2] = k + 2;
        t[3] = k; t[4] = k + 2; t[5] = k + 3;
        m->nt += 2;
    }
    return first;
}

static void attr_alloc(Mesh *m, int first)
{
    int add = m->nv - first;
    if (m->skinned) {
        m->reg = grow(m->reg, (size_t)first, (size_t)add, 1);
        m->ao = grow(m->ao, (size_t)first, (size_t)add, sizeof(double));
        m->ids = grow(m->ids, (size_t)first * 4, (size_t)add * 4, 1);
        m->w = grow(m->w, (size_t)first * 4, (size_t)add * 4, sizeof(double));
    } else {
        m->rgba = grow(m->rgba, (size_t)first * 4, (size_t)add * 4, 1);
    }
}

void mesh_flat_box(Mesh *m, const double c[3], const double s[3], const unsigned char rgba[4])
{
    int first = mesh_box(m, c, s);
    attr_alloc(m, first);
    for (int v = first; v < m->nv; v++) memcpy(m->rgba + (size_t)v * 4, rgba, 4);
}

void mesh_flat_box_rot(Mesh *m, const double c[3], const double s[3], const double rm[3][3], const unsigned char rgba[4])
{
    int first = mesh_box(m, c, s);
    for (int v = first; v < m->nv; v++) {
        double *vec[2] = { m->p + (size_t)v * 3, m->n + (size_t)v * 3 };
        for (int k = 0; k < 2; k++) {
            double o[3];
            for (int i = 0; i < 3; i++) o[i] = vec[k][0] * rm[i][0] + vec[k][1] * rm[i][1] + vec[k][2] * rm[i][2];
            memcpy(vec[k], o, sizeof o);
        }
    }
    attr_alloc(m, first);
    for (int v = first; v < m->nv; v++) memcpy(m->rgba + (size_t)v * 4, rgba, 4);
}

void mesh_skin_box(Mesh *m, const double c[3], const double s[3], int region, int bone)
{
    m->skinned = 1;
    int first = mesh_box(m, c, s);
    attr_alloc(m, first);
    for (int v = first; v < m->nv; v++) {
        m->reg[v] = (unsigned char)region;
        m->ao[v] = 1.0;
        unsigned char ids[4] = { (unsigned char)bone, 0, 0, 0 };
        memcpy(m->ids + (size_t)v * 4, ids, 4);
        double w[4] = { 1.0, 0, 0, 0 };
        memcpy(m->w + (size_t)v * 4, w, sizeof w);
    }
}

void mesh_free(Mesh *m)
{
    free(m->p); free(m->n); free(m->t); free(m->rgba); free(m->reg); free(m->ao); free(m->ids); free(m->w);
    memset(m, 0, sizeof *m);
}

void enc_planes16(Str *out, const uint16_t *a, size_t n)
{
    for (size_t i = 0; i < n; i++) { char b = (char)(a[i] & 0xFF); str_put(out, &b, 1); }
    for (size_t i = 0; i < n; i++) { char b = (char)(a[i] >> 8); str_put(out, &b, 1); }
}

void enc_delta16(uint16_t *out, const int64_t *a, size_t rows, size_t cols)
{
    for (size_t r = 0; r < rows; r++)
        for (size_t c = 0; c < cols; c++)
            out[r * cols + c] = (uint16_t)((a[r * cols + c] - (c ? a[r * cols + c - 1] : 0)) & 0xFFFF);
}

static void planes_i64(Str *out, const int64_t *v, size_t n)
{
    uint16_t *a = xmalloc(n * 2 + 2);
    for (size_t i = 0; i < n; i++) a[i] = (uint16_t)(v[i] & 0xFFFF);
    // numpy takes `& 0xFF` and `>> 8` of the full int64, then truncates to a byte: same bytes as the 16-bit split
    enc_planes16(out, a, n);
    free(a);
}

void mesh_encode(Str *out, const Mesh *m)
{
    // first_use: drop unused vertices, number the rest in order of first appearance
    int *remap = xmalloc((size_t)m->nv * sizeof(int)), *order = xmalloc((size_t)m->nv * sizeof(int)), n = 0;
    for (int i = 0; i < m->nv; i++) remap[i] = -1;
    int *t = xmalloc((size_t)m->nt * 3 * sizeof(int));
    for (int i = 0; i < m->nt * 3; i++) {
        int v = m->t[i];
        if (remap[v] < 0) { remap[v] = n; order[n++] = v; }
        t[i] = remap[v];
    }
    double lo[3], hi[3], sc[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = hi[a] = m->p[(size_t)order[0] * 3 + a];
        for (int i = 1; i < n; i++) {
            double v = m->p[(size_t)order[i] * 3 + a];
            if (v < lo[a]) lo[a] = v;
            if (v > hi[a]) hi[a] = v;
        }
        double span = hi[a] - lo[a];
        sc[a] = (span > 1e-6 ? span : 1e-6) / 1023;
    }
    // header <HHB6f
    unsigned char head[29];
    head[0] = (unsigned char)n; head[1] = (unsigned char)(n >> 8);
    head[2] = (unsigned char)m->nt; head[3] = (unsigned char)(m->nt >> 8);
    head[4] = (unsigned char)(m->skinned ? 1 : 0);
    float f[6];
    for (int a = 0; a < 3; a++) { f[a] = (float)lo[a]; f[3 + a] = (float)sc[a]; }
    memcpy(head + 5, f, 24);  // little-endian hosts only: the generated blobs are defined that way
    str_put(out, head, 29);

    int64_t (*q)[3] = xmalloc((size_t)n * sizeof *q);
    for (int i = 0; i < n; i++)
        for (int a = 0; a < 3; a++) q[i][a] = (int64_t)rint((m->p[(size_t)order[i] * 3 + a] - lo[a]) / sc[a]);
    // vertices split by normal share positions: ref = distance back to the first vertex at the same spot (0 = new spot)
    int64_t *ref = xmalloc((size_t)n * sizeof *ref);
    int *spot = xmalloc((size_t)n * sizeof(int)), nspot = 0;  // spot[k] = first vertex at the k-th distinct position
    for (int i = 0; i < n; i++) {
        int found = -1;
        for (int k = 0; k < nspot && found < 0; k++)
            if (q[spot[k]][0] == q[i][0] && q[spot[k]][1] == q[i][1] && q[spot[k]][2] == q[i][2]) found = spot[k];
        ref[i] = found >= 0 ? i - found : 0;
        if (found < 0) spot[nspot++] = i;
    }
    planes_i64(out, ref, (size_t)n);
    for (int a = 0; a < 3; a++) {
        int64_t *col = xmalloc((size_t)nspot * sizeof *col + 8);
        uint16_t *d = xmalloc((size_t)nspot * 2 + 2);
        for (int i = 0; i < nspot; i++) col[i] = q[spot[i]][a];
        enc_delta16(d, col, 1, (size_t)nspot);
        enc_planes16(out, d, (size_t)nspot);
        free(col);
        free(d);
    }
    for (int a = 0; a < 3; a++)
        for (int i = 0; i < n; i++) {
            signed char b = (signed char)(rint(m->n[(size_t)order[i] * 3 + a] * 31) * 4);
            str_put(out, &b, 1);
        }
    if (!m->skinned) {
        for (int c = 0; c < 4; c++)
            for (int i = 0; i < n; i++) {
                int col = m->rgba[(size_t)order[i] * 4 + c];
                if (c < 3) { col = (col + 2) / 4 * 4; if (col > 255) col = 255; }
                char b = (char)col;
                str_put(out, &b, 1);
            }
    } else {
        for (int i = 0; i < n; i++) str_put(out, &m->reg[order[i]], 1);
        for (int i = 0; i < n; i++) { char b = (char)(int)rint(m->ao[order[i]] * 255); str_put(out, &b, 1); }
        for (int c = 0; c < 4; c++)
            for (int i = 0; i < n; i++) str_put(out, &m->ids[(size_t)order[i] * 4 + c], 1);
        int64_t *wq = xmalloc((size_t)n * 4 * sizeof *wq);
        for (int i = 0; i < n; i++) {
            int64_t sum = 0;
            for (int c = 0; c < 4; c++) sum += wq[i * 4 + c] = (int64_t)rint(m->w[(size_t)order[i] * 4 + c] * 255);
            wq[i * 4] += 255 - sum;
        }
        for (int c = 0; c < 4; c++)
            for (int i = 0; i < n; i++) { char b = (char)(wq[i * 4 + c] & 0xFF); str_put(out, &b, 1); }
        free(wq);
    }
    int64_t hw = -1, *codes = xmalloc((size_t)m->nt * 3 * sizeof *codes + 8);
    for (int i = 0; i < m->nt * 3; i++) {
        codes[i] = hw + 1 - t[i];
        if (t[i] > hw) hw = t[i];
    }
    planes_i64(out, codes, (size_t)m->nt * 3);
    free(codes); free(q); free(ref); free(spot); free(remap); free(order); free(t);
}
