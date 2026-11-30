/*
 * fdb_audit.h - types of the independent read-only scanner `fdb-audit`
 * (tools/fdb_audit.c; Friend A, stops A4/A5). Scope and limits:
 * docs/THREAT_MODEL.md.
 *
 * Independence rule (ARCHITECTURE section 7): this code has its OWN parser
 * of docs/FORMAT.md. It never calls engine code to learn where copies are;
 * it only uses the safety layer to open files read-only
 * (fdb_path_open_input) and opendir/readdir to list the folder.
 * scripts/check_banned.sh checks it for writes (rule R4).
 *
 * Tests may not start programs (no exec), so tests/test_audit_faults.c,
 * tests/test_coordinator.c and fdb-bench compile the scanner in with
 *     #define FDB_AUDIT_NO_MAIN
 *     #include "fdb_audit.c"
 * and call audit_scan() directly. The program and the tests therefore run
 * exactly the same scanner code.
 */
#ifndef FDB_AUDIT_H
#define FDB_AUDIT_H

#include <stddef.h>
#include <stdint.h>

enum { AUDIT_PASS = 0, AUDIT_FAIL = 1, AUDIT_INCOMPLETE = 2 };

/* Which checker produced findings (bit mask in AuditReport.kinds). */
enum {
  AK_SCOPE = 1u << 0,          /* unexpected entry in the folder */
  AK_TMP = 1u << 1,            /* leftover <name>.tmp */
  AK_PENDING = 1u << 2,        /* pending.bin: interrupted release delete */
  AK_STRUCT = 1u << 3,         /* magic, version, checksum, length, generation */
  AK_REVOKED = 1u << 4,        /* soft-deleted record whose vector is still stored */
  AK_ZEROED_RESIDUE = 1u << 5, /* ZEROED slot that is not all zero */
  AK_GRAPH = 1u << 6,          /* edge touching a ZEROED record or out of range */
  AK_PATTERN = 1u << 7,        /* fixture bytes outside a LIVE record's own slot */
  AK_EVENTS = 1u << 8          /* deletion log damaged or not matching the files */
};

typedef struct {
  const unsigned char *fixture; /* optional pattern (dim * 4 bytes), may be NULL */
  size_t fixture_len;
  size_t chunk;                 /* read size for the pattern scan (0 = 65536) */
  int verbose;                  /* print the report to stdout */
} AuditOptions;

typedef struct {
  int result;                   /* AUDIT_PASS / AUDIT_FAIL / AUDIT_INCOMPLETE */
  unsigned kinds;               /* AK_* bits of every finding */
  unsigned long findings;
  uint64_t generation;          /* meta.bin's generation (0 if unreadable) */
  uint32_t n_records, dim;
  unsigned long live, revoked, zeroed;
  unsigned long revoked_ranges_nonzero; /* REVOKED slots + ZEROED slots with bytes */
  unsigned long unauthorized_matches;
  unsigned long authorized_duplicates;  /* fixture found in a LIVE record's slot */
  unsigned long files_inspected;
  unsigned long bytes_scanned;          /* pattern scan */
  uint32_t n_events;
  int events_state;   /* 0 no log, 1 last event matches these files,
                         2 files saved after the last event (unlogged save), 3 mismatch */
  char first_finding[256];
} AuditReport;

/* Scan one database folder. Returns rep->result. */
int audit_scan(const char *dir, const AuditOptions *opt, AuditReport *rep);

#endif
