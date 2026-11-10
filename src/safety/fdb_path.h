/*
 * fdb_path.h - the ONLY module allowed to open, create, rename, sync or
 * remove files and directories (rules R1 to R3, R6, R7 in
 * docs/ARCHITECTURE.md).
 *
 * Every other module, tool and test must go through these functions.
 * scripts/check_banned.sh fails the build if anyone else calls fopen,
 * open, rename, remove, unlink, rmdir, mkdir, system, popen, exec*, ...
 *
 * Names
 *   plain name  : only [A-Za-z0-9._-], no "..", does not start with '.' or
 *                 '-', 1 to 128 characters.
 *   DB name     : FDB_MARKER, meta.bin, vectors.bin, nodes.bin, edges.bin,
 *                 pending.bin, events.bin, payloads.bin, or one of those
 *                 (not FDB_MARKER) plus ".tmp" for atomic replace.
 *   output name : a plain name ending in .csv .fvecs .svg .txt or .bin that
 *                 is NOT a DB name (so an output can never overwrite
 *                 vectors.bin and friends).
 *   input name  : a DB name or an output name (read-only).
 *
 * Folders (the "dir" argument)
 *   - may be relative or absolute; the LAST component must not be a
 *     symbolic link and must not be "." or ".." (a bare "." is allowed);
 *     earlier components may be links (macOS /tmp is one) and are resolved
 *     with realpath;
 *   - the resolved folder must not be "/" or the user's home folder;
 *   - no folder directly under "/" (like /media) is ever created or marked;
 *   - writing needs a marker file FDB_MARKER whose content says what kind
 *     of folder it is: a DATABASE folder (engine files) or an OUTPUT folder
 *     (tool outputs such as CSV and SVG). The two never mix.
 *
 * Files
 *   - a symbolic link is never opened, removed or replaced;
 *   - a file with more than one hard link is never opened for writing.
 */
#ifndef FDB_PATH_H
#define FDB_PATH_H

#include <stdio.h>
#include "fdb.h"

#define FDB_MARKER_NAME "FDB_MARKER"
#define FDB_PATH_CAP 4096

typedef enum {
  FDB_DIR_DATABASE = 1,  /* holds the allowlisted engine files */
  FDB_DIR_OUTPUT = 2     /* holds tool outputs (data/, results/, test folders) */
} FdbDirKind;

/* Name checks: return 1 if allowed, 0 if not. */
int fdb_path_is_plain_name(const char *name);
int fdb_path_is_db_name(const char *name);
int fdb_path_is_output_name(const char *name);

/* Resolve and check a directory argument (rule R2). On success writes the
 * absolute path to out (cap bytes). FDB_ERR_PATH_REJECTED on any rule break. */
FdbStatus fdb_path_resolve_dir(const char *dir, char *out, size_t cap);

/* 1 if the directory passes R2 and holds a marker of this kind, else 0. */
int fdb_path_has_marker(const char *dir, FdbDirKind kind);

/* Open a database file. mode is one of "rb", "wb", "ab", "r+b".
 * Write modes need a DATABASE marker. On failure returns NULL and sets *st. */
FILE *fdb_path_open_db(const char *dir, const char *name, const char *mode,
                       FdbStatus *st);

/* Open an output file for writing ("wb" or "ab") in an OUTPUT folder (R7). */
FILE *fdb_path_open_output(const char *dir, const char *name, const char *mode,
                           FdbStatus *st);

/* Open an input file read-only. No marker needed. */
FILE *fdb_path_open_input(const char *dir, const char *name, FdbStatus *st);

/* Flush a FILE from this module and force it to disk (fsync). */
FdbStatus fdb_path_sync_file(FILE *f);

/* Close a FILE from this module; returns FDB_ERR_IO if flushing failed. */
FdbStatus fdb_path_close(FILE *f);

/* Remove one allowlisted DB file (never FDB_MARKER) from a DATABASE folder. */
FdbStatus fdb_path_remove_db_file(const char *dir, const char *name);

/* Atomic replace in a DATABASE folder: rename "<name>.tmp" over "<name>".
 * For durability call fdb_path_sync_file on the .tmp file before closing
 * it, and fdb_path_sync_dir after the replace. */
FdbStatus fdb_path_replace_db_file(const char *dir, const char *name);

/* Force a folder's entries (renames, new files) to disk. Returns
 * FDB_ERR_IO if the file system cannot do it (for example some network or
 * Windows-backed mounts such as /mnt/c): durability is then NOT known. */
FdbStatus fdb_path_sync_dir(const char *dir);

/* Create a NEW folder (must not exist) and put a marker of this kind in it.
 * The parent must exist, must not be a symbolic link, and must not be "/". */
FdbStatus fdb_path_create_dir(const char *dir, FdbDirKind kind);

/* Put a marker of this kind into an existing EMPTY folder (rule R6).
 * A folder already marked with the same kind is accepted; a folder marked
 * with the other kind is refused. */
FdbStatus fdb_path_mark_empty_dir(const char *dir, FdbDirKind kind);

#endif
