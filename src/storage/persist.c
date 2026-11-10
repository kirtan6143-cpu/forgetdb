/*
 * persist.c - fdb_save / fdb_open (Friend A). STUBS in Part 1.
 *
 * Rules you must keep (docs/ARCHITECTURE.md sections 5 and 9):
 *   - every file access goes through src/safety/fdb_path.h
 *     (fdb_path_open_db, fdb_path_replace_db_file, fdb_path_create_dir,
 *     fdb_path_mark_empty_dir); never call fopen/open/rename yourself;
 *   - only names from the allowlist (plus "<name>.tmp" for atomic replace);
 *   - create FDB_MARKER only for a new or empty directory (rule R6);
 *   - write vectors only through vs_encode_slot_le (vector_store.h) and
 *     load each saved node with fdbi_restore_node (fdb_internal.h), in saved
 *     order, then its edges with graph_add_edge; so the vector store stays
 *     the only place coordinates come from. (Do not call vs_append_le
 *     directly: it adds a slot with no node, map entry or counts.) See
 *     restore_copy() in tests/test_determinism.c for the whole pattern;
 *   - never fwrite a struct: explicit little-endian integers, range-check
 *     every length and offset against the real file length;
 *   - on any failure: clear *out, return an error, leak nothing.
 */
#include "persist.h"

FdbStatus fdb_save(Fdb *db, const char *dir) {
  (void)db;
  (void)dir;
  return FDB_ERR_UNIMPLEMENTED;
}

FdbStatus fdb_open(const char *dir, Fdb **out) {
  (void)dir;
  if (out != NULL) *out = NULL;
  return FDB_ERR_UNIMPLEMENTED;
}
