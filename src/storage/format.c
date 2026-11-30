/* format.c - byte-level helpers for the on-disk format (Friend A, task A3).
 * See format.h and docs/FORMAT.md. */
#include "format.h"

#include <string.h>

#include "fdb_path.h"

uint64_t fmt_fnv(uint64_t h, const void *p, size_t n) {
  const unsigned char *b = (const unsigned char *)p;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= b[i];
    h *= 1099511628211ULL;
  }
  return h;
}

void fmt_put_u32(unsigned char *p, uint32_t v) {
  int i;
  for (i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i));
}

void fmt_put_u64(unsigned char *p, uint64_t v) {
  int i;
  for (i = 0; i < 8; i++) p[i] = (unsigned char)(v >> (8 * i));
}

uint32_t fmt_get_u32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t fmt_get_u64(const unsigned char *p) {
  return (uint64_t)fmt_get_u32(p) | ((uint64_t)fmt_get_u32(p + 4) << 32);
}

int fmt_tmp_name(const char *name, char *out, size_t cap) {
  size_t n = strlen(name);
  if (n + 5 > cap) return 0;
  memcpy(out, name, n);
  memcpy(out + n, ".tmp", 5);
  return 1;
}

/* ---------------- writer ---------------- */

FdbStatus fmt_writer_open(FmtWriter *w, const char *dir, const char *name) {
  FdbStatus st;
  size_t n = strlen(dir);
  memset(w, 0, sizeof *w);
  w->h = FMT_FNV_INIT;
  if (n + 1 > sizeof w->dir || !fmt_tmp_name(name, w->tmp, sizeof w->tmp)) return FDB_ERR_BAD_ARG;
  memcpy(w->dir, dir, n + 1);
  w->f = fdb_path_open_db(dir, w->tmp, "wb", &st);
  if (w->f == NULL) return st;
  return FDB_OK;
}

void fmt_w_bytes(FmtWriter *w, const void *p, size_t n) {
  if (w->err || n == 0) return;
  if (fwrite(p, 1, n, w->f) != n) {
    w->err = 1;
    return;
  }
  w->h = fmt_fnv(w->h, p, n);
}

void fmt_w_u32(FmtWriter *w, uint32_t v) {
  unsigned char b[4];
  fmt_put_u32(b, v);
  fmt_w_bytes(w, b, 4);
}

void fmt_w_u64(FmtWriter *w, uint64_t v) {
  unsigned char b[8];
  fmt_put_u64(b, v);
  fmt_w_bytes(w, b, 8);
}

void fmt_w_header(FmtWriter *w, const char *magic, uint64_t generation) {
  fmt_w_bytes(w, magic, 8);
  fmt_w_u32(w, FMT_VERSION);
  fmt_w_u32(w, 0); /* flags */
  fmt_w_u64(w, generation);
}

void fmt_writer_abort(FmtWriter *w) {
  if (w->f != NULL) (void)fdb_path_close(w->f);
  w->f = NULL;
  /* the partial .tmp may hold vector bytes: do not leave it behind */
  if (w->tmp[0] != '\0') (void)fdb_path_remove_db_file(w->dir, w->tmp);
}

FdbStatus fmt_writer_finish(FmtWriter *w, uint64_t *digest) {
  unsigned char b[8];
  FdbStatus st;
  uint64_t h = w->h;
  fmt_put_u64(b, h);
  if (!w->err && fwrite(b, 1, 8, w->f) != 8) w->err = 1;
  if (w->err) {
    fmt_writer_abort(w);
    return FDB_ERR_IO;
  }
  st = fdb_path_sync_file(w->f);
  if (st != FDB_OK) {
    fmt_writer_abort(w);
    return st;
  }
  st = fdb_path_close(w->f);
  w->f = NULL;
  if (st != FDB_OK) {
    fmt_writer_abort(w);
    return st;
  }
  if (digest != NULL) *digest = h;
  return FDB_OK;
}

/* ---------------- reader ---------------- */

FdbStatus fmt_reader_open(FmtReader *r, const char *dir, const char *name) {
  FdbStatus st;
  long end;
  memset(r, 0, sizeof *r);
  r->h = FMT_FNV_INIT;
  r->f = fdb_path_open_db(dir, name, "rb", &st);
  if (r->f == NULL) return st;
  if (fseek(r->f, 0, SEEK_END) != 0 || (end = ftell(r->f)) < 0 || fseek(r->f, 0, SEEK_SET) != 0) {
    fmt_reader_close(r);
    return FDB_ERR_IO;
  }
  r->len = (uint64_t)end;
  return FDB_OK;
}

int fmt_r_bytes(FmtReader *r, void *p, size_t n) {
  if (r->err) return 0;
  /* never read into (or past) the trailer */
  if (r->len < FMT_TRAILER || (uint64_t)n > r->len - FMT_TRAILER - r->pos) {
    r->err = 1;
    return 0;
  }
  if (n == 0) return 1;
  if (fread(p, 1, n, r->f) != n) {
    r->err = 1;
    return 0;
  }
  r->h = fmt_fnv(r->h, p, n);
  r->pos += n;
  return 1;
}

int fmt_r_u32(FmtReader *r, uint32_t *v) {
  unsigned char b[4];
  if (!fmt_r_bytes(r, b, 4)) return 0;
  *v = fmt_get_u32(b);
  return 1;
}

int fmt_r_u64(FmtReader *r, uint64_t *v) {
  unsigned char b[8];
  if (!fmt_r_bytes(r, b, 8)) return 0;
  *v = fmt_get_u64(b);
  return 1;
}

FdbStatus fmt_r_header(FmtReader *r, const char *magic, uint64_t *generation) {
  unsigned char m[8];
  uint32_t version, flags;
  uint64_t g;
  if (r->len < FMT_HEADER + FMT_TRAILER) return FDB_ERR_BAD_FORMAT;
  if (!fmt_r_bytes(r, m, 8) || !fmt_r_u32(r, &version) || !fmt_r_u32(r, &flags) || !fmt_r_u64(r, &g))
    return FDB_ERR_BAD_FORMAT;
  if (memcmp(m, magic, 8) != 0 || version != FMT_VERSION || flags != 0) return FDB_ERR_BAD_FORMAT;
  if (generation != NULL) *generation = g;
  return FDB_OK;
}

FdbStatus fmt_reader_finish(FmtReader *r, uint64_t *digest) {
  unsigned char b[8];
  FdbStatus st = FDB_OK;
  if (r->err || r->len < FMT_TRAILER || r->pos != r->len - FMT_TRAILER) st = FDB_ERR_BAD_FORMAT;
  else if (fread(b, 1, 8, r->f) != 8) st = FDB_ERR_IO;
  else if (fmt_get_u64(b) != r->h) st = FDB_ERR_BAD_FORMAT;
  if (st == FDB_OK && digest != NULL) *digest = r->h;
  fmt_reader_close(r);
  return st;
}

void fmt_reader_close(FmtReader *r) {
  if (r->f != NULL) (void)fdb_path_close(r->f);
  r->f = NULL;
}
