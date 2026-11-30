/*
 * stub_status.h - which Part 2 functions are still stubs (used by
 * test_stubs and test_canary).
 *
 * When you finish one, change its 0 to 1 in the same commit. test_stubs then
 * stops expecting FDB_ERR_UNIMPLEMENTED from it, and your own tests
 * (test_persist, test_rebuild, ...) take over. Every combination of these
 * flags compiles cleanly (checked at handoff with -D overrides).
 */
#ifndef FDB_STUB_STATUS_H
#define FDB_STUB_STATUS_H

#ifndef FDB_IMPL_SAVE_OPEN
#define FDB_IMPL_SAVE_OPEN     1  /* Friend A: fdb_save, fdb_open (persist.c)        */
#endif
#ifndef FDB_IMPL_SCRUB_SLOT
#define FDB_IMPL_SCRUB_SLOT    0  /* Friend A: fdb_scrub_slot (delete.c)             */
#endif
#ifndef FDB_IMPL_COORDINATOR
#define FDB_IMPL_COORDINATOR   0  /* Friend A: fdb_delete REPAIR/REBUILD (delete.c)  */
#endif
#ifndef FDB_IMPL_REPAIR
#define FDB_IMPL_REPAIR        1  /* Friend B: fdb_repair_delete (repair.c)          */
#endif
#ifndef FDB_IMPL_REBUILD
#define FDB_IMPL_REBUILD       1  /* Friend B: fdb_rebuild_live (rebuild.c)          */
#endif

#endif
