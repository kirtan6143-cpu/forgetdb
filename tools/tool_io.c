/* tool_io.c - small file helpers shared by the tools (Friend A, task A2). */
#include "tool_io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdb_path.h"

int tio_split(const char *path, char *dir, size_t dir_cap, char *name, size_t name_cap) {
  const char *slash = strrchr(path, '/');
  size_t dn, nn;
  if (slash == NULL) {
    if (dir_cap < 2 || strlen(path) + 1 > name_cap) return 0;
    strcpy(dir, ".");
    strcpy(name, path);
    return 1;
  }
  dn = (size_t)(slash - path);
  nn = strlen(slash + 1);
  if (dn == 0) return 0; /* "/name": a file directly under / is never used */
  if (dn + 1 > dir_cap || nn + 1 > name_cap) return 0;
  memcpy(dir, path, dn);
  dir[dn] = '\0';
  memcpy(name, slash + 1, nn + 1);
  return 1;
}

FdbStatus tio_prepare_output_dir(const char *dir) {
  if (fdb_path_has_marker(dir, FDB_DIR_OUTPUT)) return FDB_OK;
  if (fdb_path_has_marker(dir, FDB_DIR_DATABASE)) return FDB_ERR_PATH_REJECTED;
  if (fdb_path_create_dir(dir, FDB_DIR_OUTPUT) == FDB_OK) return FDB_OK;
  return fdb_path_mark_empty_dir(dir, FDB_DIR_OUTPUT);
}

void tio_put_f32(unsigned char *p, float v) {
  uint32_t u;
  memcpy(&u, &v, 4);
  p[0] = (unsigned char)u;
  p[1] = (unsigned char)(u >> 8);
  p[2] = (unsigned char)(u >> 16);
  p[3] = (unsigned char)(u >> 24);
}

static float get_f32(const unsigned char *p) {
  uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
  float v;
  memcpy(&v, &u, 4);
  return v;
}

static FILE *open_in(const char *path, FdbStatus *st, long *len) {
  char dir[4096], name[256];
  FILE *f;
  *st = FDB_ERR_BAD_ARG;
  if (!tio_split(path, dir, sizeof dir, name, sizeof name)) return NULL;
  f = fdb_path_open_input(dir, name, st);
  if (f == NULL) return NULL;
  if (fseek(f, 0, SEEK_END) != 0 || (*len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
    (void)fdb_path_close(f);
    *st = FDB_ERR_IO;
    return NULL;
  }
  return f;
}

FdbStatus tio_read_fvecs(const char *path, float **data, size_t *n, uint32_t *dim) {
  FdbStatus st;
  long len;
  FILE *f = open_in(path, &st, &len);
  unsigned char hdr[4], *rec = NULL;
  uint32_t d;
  size_t rec_bytes, count, i, j;
  *data = NULL;
  *n = 0;
  *dim = 0;
  if (f == NULL) return st;
  if (len < 4 || fread(hdr, 1, 4, f) != 4) { (void)fdb_path_close(f); return FDB_ERR_BAD_FORMAT; }
  d = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
  if (d == 0 || d > 65536u) { (void)fdb_path_close(f); return FDB_ERR_BAD_FORMAT; }
  rec_bytes = 4 + (size_t)d * 4;
  if ((size_t)len % rec_bytes != 0) { (void)fdb_path_close(f); return FDB_ERR_BAD_FORMAT; }
  count = (size_t)len / rec_bytes;
  if (fseek(f, 0, SEEK_SET) != 0) { (void)fdb_path_close(f); return FDB_ERR_IO; }
  *data = (float *)malloc(count * d * sizeof(float) + 1);
  rec = (unsigned char *)malloc(rec_bytes);
  if (*data == NULL || rec == NULL) {
    free(*data);
    free(rec);
    *data = NULL;
    (void)fdb_path_close(f);
    return FDB_ERR_OOM;
  }
  for (i = 0; i < count; i++) {
    if (fread(rec, 1, rec_bytes, f) != rec_bytes ||
        ((uint32_t)rec[0] | ((uint32_t)rec[1] << 8) | ((uint32_t)rec[2] << 16) | ((uint32_t)rec[3] << 24)) != d) {
      st = FDB_ERR_BAD_FORMAT;
      goto fail;
    }
    for (j = 0; j < d; j++) {
      float v = get_f32(rec + 4 + 4 * j);
      if (!isfinite(v)) { st = FDB_ERR_NONFINITE; goto fail; }
      (*data)[i * d + j] = v;
    }
  }
  free(rec);
  (void)fdb_path_close(f);
  *n = count;
  *dim = d;
  return FDB_OK;
fail:
  free(rec);
  free(*data);
  *data = NULL;
  (void)fdb_path_close(f);
  return st;
}

FdbStatus tio_write_fvecs(const char *dir, const char *name, const float *data, size_t n, uint32_t dim) {
  FdbStatus st;
  FILE *f = fdb_path_open_output(dir, name, "wb", &st);
  unsigned char b[4];
  size_t i, j;
  int err = 0;
  if (f == NULL) return st;
  for (i = 0; i < n && !err; i++) {
    b[0] = (unsigned char)dim; b[1] = (unsigned char)(dim >> 8);
    b[2] = (unsigned char)(dim >> 16); b[3] = (unsigned char)(dim >> 24);
    if (fwrite(b, 1, 4, f) != 4) err = 1;
    for (j = 0; j < dim && !err; j++) {
      tio_put_f32(b, data[i * dim + j]);
      if (fwrite(b, 1, 4, f) != 4) err = 1;
    }
  }
  st = fdb_path_close(f);
  return err ? FDB_ERR_IO : st;
}

FdbStatus tio_write_raw(const char *dir, const char *name, const void *p, size_t n) {
  FdbStatus st;
  FILE *f = fdb_path_open_output(dir, name, "wb", &st);
  int err;
  if (f == NULL) return st;
  err = n > 0 && fwrite(p, 1, n, f) != n;
  st = fdb_path_close(f);
  return err ? FDB_ERR_IO : st;
}

FdbStatus tio_file_fnv(const char *path, uint64_t *out) {
  FdbStatus st;
  long len;
  FILE *f = open_in(path, &st, &len);
  unsigned char buf[65536];
  size_t got, i;
  uint64_t h = 1469598103934665603ULL;
  if (f == NULL) return st;
  while ((got = fread(buf, 1, sizeof buf, f)) > 0)
    for (i = 0; i < got; i++) { h ^= buf[i]; h *= 1099511628211ULL; }
  st = ferror(f) ? FDB_ERR_IO : FDB_OK;
  (void)fdb_path_close(f);
  *out = h;
  return st;
}
