/*
 * format.h - byte-level helpers for the on-disk format (Friend A, task A3).
 * Layout of every file: docs/FORMAT.md.
 *
 * Every integer is written byte by byte in little-endian order (never a C
 * struct), and every file ends with an FNV-1a 64 checksum of all bytes
 * before it. Readers know the file length before they read anything, so
 * every count can be checked against the real length before allocating.
 * All file access goes through src/safety/fdb_path.h.
 */
#ifndef FDB_FORMAT_H
#define FDB_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "fdb.h"

#define FMT_VERSION 1u
#define FMT_HEADER 24u   /* magic[8] u32 version u32 flags u64 generation */
#define FMT_TRAILER 8u   /* u64 FNV-1a 64 of everything before it */
#define FMT_FNV_INIT 1469598103934665603ULL

#define FMT_MAGIC_META "FDB-META"
#define FMT_MAGIC_VECS "FDB-VECS"
#define FMT_MAGIC_NODE "FDB-NODE"
#define FMT_MAGIC_EDGE "FDB-EDGE"
#define FMT_MAGIC_PEND "FDB-PEND"
#define FMT_MAGIC_EVNT "FDB-EVNT"

uint64_t fmt_fnv(uint64_t h, const void *p, size_t n);
void fmt_put_u32(unsigned char *p, uint32_t v);
void fmt_put_u64(unsigned char *p, uint64_t v);
uint32_t fmt_get_u32(const unsigned char *p);
uint64_t fmt_get_u64(const unsigned char *p);

/* "<name>.tmp" into out (cap bytes); 0 if it does not fit. */
int fmt_tmp_name(const char *name, char *out, size_t cap);

/* ---- streaming writer: writes "<name>.tmp", hashing as it goes ---- */
typedef struct {
  FILE *f;
  uint64_t h;
  int err;                 /* sticky: any failed write sets it */
  char dir[4096];
  char tmp[64];
} FmtWriter;

/* Open "<name>.tmp" for writing in a DATABASE folder. */
FdbStatus fmt_writer_open(FmtWriter *w, const char *dir, const char *name);
void fmt_w_bytes(FmtWriter *w, const void *p, size_t n);
void fmt_w_u32(FmtWriter *w, uint32_t v);
void fmt_w_u64(FmtWriter *w, uint64_t v);
void fmt_w_header(FmtWriter *w, const char *magic, uint64_t generation);
/* Append the checksum, flush, fsync and close the .tmp file. *digest gets
 * the checksum value (FNV-1a 64 of the content). Does NOT rename it. On
 * failure the .tmp file is removed. */
FdbStatus fmt_writer_finish(FmtWriter *w, uint64_t *digest);
/* Give up: close and remove the .tmp file (it may hold partial vector bytes). */
void fmt_writer_abort(FmtWriter *w);

/* ---- streaming reader with length and checksum checks ---- */
typedef struct {
  FILE *f;
  uint64_t h;
  uint64_t len;            /* real file length in bytes */
  uint64_t pos;            /* bytes consumed so far (excluding the trailer) */
  int err;
} FmtReader;

/* Open a database file read-only and learn its length. Returns
 * FDB_ERR_NOT_FOUND if the file does not exist. */
FdbStatus fmt_reader_open(FmtReader *r, const char *dir, const char *name);
/* Read n content bytes (never into the trailer). 1 on success. */
int fmt_r_bytes(FmtReader *r, void *p, size_t n);
int fmt_r_u32(FmtReader *r, uint32_t *v);
int fmt_r_u64(FmtReader *r, uint64_t *v);
/* Read and check the 24-byte header (magic, version 1, flags 0). */
FdbStatus fmt_r_header(FmtReader *r, const char *magic, uint64_t *generation);
/* All content consumed? Then read the trailer and compare the checksum.
 * *digest (may be NULL) gets the checksum. Closes the file either way. */
FdbStatus fmt_reader_finish(FmtReader *r, uint64_t *digest);
void fmt_reader_close(FmtReader *r);

#endif
