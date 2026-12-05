// the mesh codec behind src/pack.c's loader: quantised positions, normals, colours / skin weights and a
// delta-coded index list, every array split into low and high byte planes so lzma sees runs.
#ifndef MK_MESHENC_H
#define MK_MESHENC_H
#include "common.h"

typedef struct {
    int nv, nt, skinned;
    double *p, *n;           // nv * 3 each
    int *t;                  // nt * 3
    unsigned char *rgba;     // nv * 4 (flat meshes)
    unsigned char *reg;      // nv        (skinned: region)
    double *ao;              // nv
    unsigned char *ids;      // nv * 4    (bone ids)
    double *w;               // nv * 4    (bone weights)
} Mesh;

// appends an axis-aligned box (24 vertices with flat normals, 12 triangles); returns the first new vertex
int mesh_box(Mesh *m, const double c[3], const double s[3]);
void mesh_flat_box(Mesh *m, const double c[3], const double s[3], const unsigned char rgba[4]);
void mesh_skin_box(Mesh *m, const double c[3], const double s[3], int region, int bone);
// like mesh_flat_box, with the box turned by `rm` (positions and normals: v @ rm.T) first
void mesh_flat_box_rot(Mesh *m, const double c[3], const double s[3], const double rm[3][3], const unsigned char rgba[4]);

void mesh_encode(Str *out, const Mesh *m);
void mesh_free(Mesh *m);

// numpy-compatible helpers used by the clip encoder
void enc_planes16(Str *out, const uint16_t *a, size_t n);                  // low bytes, then high bytes
void enc_delta16(uint16_t *out, const int64_t *a, size_t rows, size_t cols);  // np.diff(prepend=0) along rows, & 0xFFFF
#endif
