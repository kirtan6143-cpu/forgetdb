/* tool_io.h - small file helpers shared by the tools (Friend A, task A2).
 *
 * Everything goes through src/safety/fdb_path.h: inputs are opened
 * read-only with fdb_path_open_input, outputs only with
 * fdb_path_open_output into an OUTPUT folder (rule R7). fdb-audit does
 * NOT include this header (it would bring write functions into R4's scope).
 *
 * .fvecs format (as used by the TexMex corpus and Faiss's demo): each record
 * is a little-endian int32 dimension followed by that many little-endian
 * IEEE-754 float32 values. */
#ifndef FDB_TOOL_IO_H
#define FDB_TOOL_IO_H

#include <stddef.h>
#include <stdint.h>

#include "fdb.h"

/* Split "a/b/c.fvecs" into dir "a/b" and name "c.fvecs" ("x" -> "." and "x").
 * Returns 0 if a part does not fit (dir_cap / name_cap bytes). */
int tio_split(const char *path, char *dir, size_t dir_cap, char *name, size_t name_cap);

/* Make dir an OUTPUT folder: already one, a new folder, or an empty one. */
FdbStatus tio_prepare_output_dir(const char *dir);

/* Read a whole .fvecs file. *data is malloc'd n*dim floats (caller frees).
 * Every record must have the same dimension and finite values. */
FdbStatus tio_read_fvecs(const char *path, float **data, size_t *n, uint32_t *dim);

/* Write n vectors as .fvecs into an OUTPUT folder. */
FdbStatus tio_write_fvecs(const char *dir, const char *name, const float *data, size_t n, uint32_t dim);

/* Write raw bytes into an OUTPUT folder (e.g. a pattern-scan fixture). */
FdbStatus tio_write_raw(const char *dir, const char *name, const void *p, size_t n);

/* FNV-1a 64 of a whole input file (provenance column in CSV rows). */
FdbStatus tio_file_fnv(const char *path, uint64_t *out);

/* Encode one float as little-endian binary32. */
void tio_put_f32(unsigned char *p, float v);

#endif
