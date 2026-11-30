/*
 * persist.c - fdb_save / fdb_open and the file helpers shared with the
 * release delete in a folder (durable.c) and recovery (Friend A, task A3).
 *
 * Rules kept here (docs/ARCHITECTURE.md sections 5 and 9):
 *   - every file access goes through src/safety/fdb_path.h (via format.c);
 *   - only allowlisted names, plus "<name>.tmp" for atomic replace;
 *   - FDB_MARKER is created only for a new or empty folder (rule R6);
 *   - coordinates are written only through vs_encode_slot_le and loaded
 *     only through fdbi_restore_node, one slot at a time through a small
 *     buffer that is wiped afterwards (no second copy of the vectors);
 *   - no struct is ever fwritten; every length is checked against the real
 *     file length before anything is allocated (docs/FORMAT.md);
 *   - on any failure: *out is NULL, an error is returned, nothing leaks.
 */
#include "persist.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdb_alloc.h"
#include "fdb_path.h"
#include "fdb_wipe.h"
#include "format.h"
#include "graph.h"

#define META_LEN 96u
#define NODE_REC 24u
#define PEND_LEN 64u
#define EVENT_LEN 88u            /* event body; each event is 4 + 88 bytes */
#define EVENT_REC (4u + EVENT_LEN)

static const char *const MAIN_FILES[4] = {"vectors.bin", "nodes.bin", "edges.bin", "meta.bin"};

static void say(char *msg, size_t cap, const char *fmt, ...) {
  va_list ap;
  if (msg == NULL || cap == 0) return;
  va_start(ap, fmt);
  (void)vsnprintf(msg, cap, fmt, ap);
  va_end(ap);
}

static unsigned long long ull(uint64_t x) { return (unsigned long long)x; }

/* ======================= folders and small queries ======================= */

FdbStatus persist_prepare_dir(const char *dir) {
  FdbStatus s;
  if (fdb_path_has_marker(dir, FDB_DIR_DATABASE)) return FDB_OK;
  if (fdb_path_has_marker(dir, FDB_DIR_OUTPUT)) return FDB_ERR_PATH_REJECTED; /* kinds never mix */
  s = fdb_path_create_dir(dir, FDB_DIR_DATABASE);     /* a new folder */
  if (s == FDB_OK) return FDB_OK;
  return fdb_path_mark_empty_dir(dir, FDB_DIR_DATABASE); /* or an existing empty one */
}

int persist_file_exists(const char *dir, const char *name) {
  FdbStatus st;
  FILE *f = fdb_path_open_db(dir, name, "rb", &st);
  if (f != NULL) {
    (void)fdb_path_close(f);
    return 1;
  }
  /* only "definitely absent" counts as absent: a planted symlink or an
   * unreadable entry with this name is treated as present (fail closed) */
  return st != FDB_ERR_NOT_FOUND;
}

void persist_remove_leftover_tmp(const char *dir) {
  static const char *const all[6] = {"vectors.bin", "nodes.bin", "edges.bin", "meta.bin", "pending.bin", "events.bin"};
  char tmp[64];
  int k;
  for (k = 0; k < 6; k++) {
    (void)fmt_tmp_name(all[k], tmp, sizeof tmp);
    if (persist_file_exists(dir, tmp)) (void)fdb_path_remove_db_file(dir, tmp);
  }
}

uint64_t persist_disk_generation(const char *dir) {
  FmtReader r;
  uint64_t g = 0;
  if (fmt_reader_open(&r, dir, "meta.bin") != FDB_OK) return 0;
  if (fmt_r_header(&r, FMT_MAGIC_META, &g) != FDB_OK) g = 0;
  fmt_reader_close(&r);
  return g;
}

/* =============================== writing =============================== */

FdbStatus persist_write_all(const Fdb *db, const char *dir, uint64_t gen, PersistDigests *dg) {
  FmtWriter w[4];
  int state[4] = {0, 0, 0, 0}; /* 0 nothing, 1 open, 2 finished .tmp */
  uint64_t dig[4] = {0, 0, 0, 0};
  size_t sb = vs_slot_bytes(&db->vs);
  unsigned char *slot = NULL;
  uint64_t total_edges = 0;
  uint32_t u, i;
  int k;
  FdbStatus s = FDB_OK;

  for (u = 0; u < db->n_nodes; u++) total_edges += db->nodes[u].out.len;
  if (total_edges > UINT32_MAX) return FDB_ERR_BAD_FORMAT; /* cannot be stored in format v1 */
  slot = (unsigned char *)fdb_malloc(sb ? sb : 1);
  if (slot == NULL) return FDB_ERR_OOM;

  /* 1. vectors.bin: the only file with coordinates, one slot at a time */
  if ((s = fmt_writer_open(&w[0], dir, MAIN_FILES[0])) != FDB_OK) goto fail;
  state[0] = 1;
  fmt_w_header(&w[0], FMT_MAGIC_VECS, gen);
  fmt_w_u32(&w[0], db->opt.dim);
  fmt_w_u32(&w[0], db->n_nodes);
  for (u = 0; u < db->n_nodes; u++) {
    if ((s = vs_encode_slot_le(&db->vs, db->nodes[u].slot, slot)) != FDB_OK) goto fail;
    fmt_w_bytes(&w[0], slot, sb);
  }
  if ((s = fmt_writer_finish(&w[0], &dig[0])) != FDB_OK) { state[0] = 0; goto fail; }
  state[0] = 2;

  /* 2. nodes.bin */
  if ((s = fmt_writer_open(&w[1], dir, MAIN_FILES[1])) != FDB_OK) goto fail;
  state[1] = 1;
  fmt_w_header(&w[1], FMT_MAGIC_NODE, gen);
  fmt_w_u32(&w[1], db->n_nodes);
  fmt_w_u32(&w[1], 0);
  for (u = 0; u < db->n_nodes; u++) {
    unsigned char rec[NODE_REC];
    memset(rec, 0, sizeof rec);
    fmt_put_u64(rec, db->nodes[u].id);
    fmt_put_u64(rec + 8, db->nodes[u].insertion_seq);
    fmt_put_u32(rec + 16, db->nodes[u].slot);
    rec[20] = (unsigned char)db->nodes[u].state;
    fmt_w_bytes(&w[1], rec, sizeof rec);
  }
  if ((s = fmt_writer_finish(&w[1], &dig[1])) != FDB_OK) { state[1] = 0; goto fail; }
  state[1] = 2;

  /* 3. edges.bin: outgoing lists only, in memory order */
  if ((s = fmt_writer_open(&w[2], dir, MAIN_FILES[2])) != FDB_OK) goto fail;
  state[2] = 1;
  fmt_w_header(&w[2], FMT_MAGIC_EDGE, gen);
  fmt_w_u32(&w[2], db->n_nodes);
  fmt_w_u32(&w[2], (uint32_t)total_edges);
  for (u = 0; u < db->n_nodes; u++) {
    const FdbIdxList *o = &db->nodes[u].out;
    fmt_w_u32(&w[2], o->len);
    for (i = 0; i < o->len; i++) fmt_w_u32(&w[2], o->items[i]);
  }
  if ((s = fmt_writer_finish(&w[2], &dig[2])) != FDB_OK) { state[2] = 0; goto fail; }
  state[2] = 2;

  /* 4. meta.bin (renamed last: it is the commit point of a generation) */
  if ((s = fmt_writer_open(&w[3], dir, MAIN_FILES[3])) != FDB_OK) goto fail;
  state[3] = 1;
  fmt_w_header(&w[3], FMT_MAGIC_META, gen);
  fmt_w_u32(&w[3], db->opt.dim);
  fmt_w_u32(&w[3], db->opt.M);
  fmt_w_u32(&w[3], db->opt.ef_construction);
  fmt_w_u32(&w[3], db->opt.ef_search);
  fmt_w_u64(&w[3], db->opt.seed);
  fmt_w_u32(&w[3], db->n_nodes);
  fmt_w_u32(&w[3], 0);
  fmt_w_u64(&w[3], db->next_seq);
  fmt_w_u64(&w[3], db->live_count);
  fmt_w_u64(&w[3], db->revoked_count);
  fmt_w_u64(&w[3], db->zeroed_count);
  if ((s = fmt_writer_finish(&w[3], &dig[3])) != FDB_OK) { state[3] = 0; goto fail; }
  state[3] = 2;

  fdb_wipe(slot, sb);
  free(slot);
  slot = NULL;

  /* 5. the renames: nothing allocates from here on */
  for (k = 0; k < 4; k++)
    if ((s = fdb_path_replace_db_file(dir, MAIN_FILES[k])) != FDB_OK) return s;
  if ((s = fdb_path_sync_dir(dir)) != FDB_OK) return s;
  if (dg != NULL) {
    dg->vectors = dig[0];
    dg->nodes = dig[1];
    dg->edges = dig[2];
    dg->meta = dig[3];
  }
  return FDB_OK;

fail:
  for (k = 0; k < 4; k++) {
    if (state[k] == 1) fmt_writer_abort(&w[k]);
    else if (state[k] == 2) (void)fdb_path_remove_db_file(dir, w[k].tmp);
  }
  if (slot != NULL) {
    fdb_wipe(slot, sb);
    free(slot);
  }
  return s;
}

/* =============================== loading =============================== */

typedef struct {
  uint32_t dim, M, efc, efs, n, reserved;
  uint64_t seed, next_seq, live, revoked, zeroed, gen;
} MetaRec;

static FdbStatus open_required(FmtReader *r, const char *dir, const char *name, char *msg, size_t cap) {
  FdbStatus s = fmt_reader_open(r, dir, name);
  if (s == FDB_ERR_NOT_FOUND) {
    say(msg, cap, "%s: missing", name);
    return FDB_ERR_BAD_FORMAT;
  }
  if (s != FDB_OK) say(msg, cap, "%s: cannot open (%s)", name, fdb_status_name(s));
  return s;
}

static FdbStatus read_meta(const char *dir, MetaRec *m, char *msg, size_t cap) {
  FmtReader r;
  FdbStatus s = open_required(&r, dir, "meta.bin", msg, cap);
  if (s != FDB_OK) return s;
  if (r.len != META_LEN) {
    say(msg, cap, "meta.bin: length %llu, expected %u", ull(r.len), META_LEN);
    fmt_reader_close(&r);
    return FDB_ERR_BAD_FORMAT;
  }
  if (fmt_r_header(&r, FMT_MAGIC_META, &m->gen) != FDB_OK || !fmt_r_u32(&r, &m->dim) ||
      !fmt_r_u32(&r, &m->M) || !fmt_r_u32(&r, &m->efc) || !fmt_r_u32(&r, &m->efs) ||
      !fmt_r_u64(&r, &m->seed) || !fmt_r_u32(&r, &m->n) || !fmt_r_u32(&r, &m->reserved) ||
      !fmt_r_u64(&r, &m->next_seq) || !fmt_r_u64(&r, &m->live) || !fmt_r_u64(&r, &m->revoked) ||
      !fmt_r_u64(&r, &m->zeroed)) {
    say(msg, cap, "meta.bin: bad header (magic, version or flags)");
    fmt_reader_close(&r);
    return FDB_ERR_BAD_FORMAT;
  }
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) {
    say(msg, cap, "meta.bin: checksum mismatch");
    return s;
  }
  if (m->reserved != 0 || m->live + m->revoked + m->zeroed != (uint64_t)m->n ||
      m->live > m->n || m->revoked > m->n || m->zeroed > m->n) {
    say(msg, cap, "meta.bin: counts do not add up (n %u, live %llu, revoked %llu, zeroed %llu)", m->n,
        ull(m->live), ull(m->revoked), ull(m->zeroed));
    return FDB_ERR_BAD_FORMAT;
  }
  return FDB_OK;
}

FdbStatus persist_read_shape(const char *dir, uint32_t *n, uint32_t *dim) {
  MetaRec m;
  FdbStatus s = read_meta(dir, &m, NULL, 0);
  if (s != FDB_OK) return s;
  *n = m.n;
  *dim = m.dim;
  return FDB_OK;
}

static FdbStatus load_fail(FdbStatus s) { return s == FDB_ERR_OOM ? FDB_ERR_OOM : FDB_ERR_BAD_FORMAT; }

FdbStatus persist_load(const char *dir, unsigned flags, uint32_t zero_slot, Fdb **out, uint64_t *gen_out,
                       char *msg, size_t cap) {
  int recover = (flags & PERSIST_RECOVER) != 0;
  MetaRec m;
  FmtReader r;
  FdbOptions o;
  Fdb *db = NULL;
  FdbId *ids = NULL;
  uint64_t *seqs = NULL;
  unsigned char *states = NULL, *slot = NULL;
  size_t sb = 0;
  uint64_t g_vec = 0, g_node = 0, g_edge = 0, expect;
  uint32_t u, n2, dim2, reserved, total, seen = 0;
  FdbStatus s;
  char rep[256];

  memset(&r, 0, sizeof r);
  if (msg != NULL && cap > 0) msg[0] = '\0';
  *out = NULL;
  if (gen_out != NULL) *gen_out = 0;
  if (!recover && persist_file_exists(dir, "pending.bin")) {
    say(msg, cap, "pending.bin present: a release delete was interrupted; run `fdb recover`");
    return FDB_ERR_DIRTY_STATE;
  }

  /* ---- meta.bin ---- */
  if ((s = read_meta(dir, &m, msg, cap)) != FDB_OK) return s;

  /* ---- nodes.bin (IDs, sequence numbers, states: no coordinates) ---- */
  if ((s = open_required(&r, dir, "nodes.bin", msg, cap)) != FDB_OK) return s;
  if (r.len != 40u + (uint64_t)NODE_REC * m.n) {
    say(msg, cap, "nodes.bin: length %llu, expected %llu for %u records", ull(r.len),
        ull(40u + (uint64_t)NODE_REC * m.n), m.n);
    s = FDB_ERR_BAD_FORMAT;
    goto fail;
  }
  if (fmt_r_header(&r, FMT_MAGIC_NODE, &g_node) != FDB_OK || !fmt_r_u32(&r, &n2) ||
      !fmt_r_u32(&r, &reserved) || n2 != m.n || reserved != 0) {
    say(msg, cap, "nodes.bin: bad header or record count");
    s = FDB_ERR_BAD_FORMAT;
    goto fail;
  }
  /* the length check above proves these counts are backed by real bytes */
  ids = (FdbId *)fdb_malloc((size_t)m.n * sizeof *ids + 1);
  seqs = (uint64_t *)fdb_malloc((size_t)m.n * sizeof *seqs + 1);
  states = (unsigned char *)fdb_malloc((size_t)m.n + 1);
  if (!ids || !seqs || !states) { s = FDB_ERR_OOM; goto fail; }
  for (u = 0; u < m.n; u++) {
    unsigned char rec[NODE_REC];
    if (!fmt_r_bytes(&r, rec, sizeof rec)) { s = FDB_ERR_BAD_FORMAT; goto fail; }
    ids[u] = fmt_get_u64(rec);
    seqs[u] = fmt_get_u64(rec + 8);
    states[u] = rec[20];
    if (fmt_get_u32(rec + 16) != u || rec[21] || rec[22] || rec[23] || rec[20] > FDB_NODE_ZEROED) {
      say(msg, cap, "nodes.bin: record %u has a wrong slot, state or reserved byte", u);
      s = FDB_ERR_BAD_FORMAT;
      goto fail;
    }
  }
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) {
    say(msg, cap, "nodes.bin: checksum mismatch");
    goto fail;
  }

  /* ---- options (fdb_create checks their ranges) ---- */
  memset(&o, 0, sizeof o);
  o.dim = m.dim;
  o.M = m.M;
  o.ef_construction = m.efc;
  o.ef_search = m.efs;
  o.seed = m.seed;
  if ((s = fdb_create(&o, &db)) != FDB_OK) {
    if (s != FDB_ERR_OOM) say(msg, cap, "meta.bin: invalid options (%s)", fdb_status_name(s));
    s = load_fail(s);
    goto fail;
  }

  /* ---- vectors.bin, restored node by node through a one-slot buffer ---- */
  sb = vs_slot_bytes(&db->vs);
  if ((s = open_required(&r, dir, "vectors.bin", msg, cap)) != FDB_OK) goto fail;
  expect = 40u + (uint64_t)m.n * (uint64_t)sb;
  if (r.len != expect) {
    say(msg, cap, "vectors.bin: length %llu, expected %llu", ull(r.len), ull(expect));
    s = FDB_ERR_BAD_FORMAT;
    goto fail;
  }
  if (fmt_r_header(&r, FMT_MAGIC_VECS, &g_vec) != FDB_OK || !fmt_r_u32(&r, &dim2) ||
      !fmt_r_u32(&r, &n2) || dim2 != m.dim || n2 != m.n) {
    say(msg, cap, "vectors.bin: bad header, dimension or slot count");
    s = FDB_ERR_BAD_FORMAT;
    goto fail;
  }
  slot = (unsigned char *)fdb_malloc(sb);
  if (slot == NULL) { s = FDB_ERR_OOM; goto fail; }
  for (u = 0; u < m.n; u++) {
    FdbNodeState st = (FdbNodeState)states[u];
    int forced = recover && u == zero_slot;
    if (!fmt_r_bytes(&r, slot, sb)) { s = FDB_ERR_BAD_FORMAT; goto fail; }
    if (forced) st = FDB_NODE_ZEROED; /* recovery: the target is erased whatever the file says */
    if (st == FDB_NODE_ZEROED && !forced && !fdb_is_zero(slot, sb)) {
      say(msg, cap, "vectors.bin: ZEROED slot %u holds nonzero bytes at offset %llu", u,
          ull(32u + (uint64_t)u * sb));
      s = FDB_ERR_BAD_FORMAT;
      goto fail;
    }
    s = fdbi_restore_node(db, ids[u], seqs[u], st, st == FDB_NODE_ZEROED ? NULL : slot);
    if (s != FDB_OK) {
      if (s != FDB_ERR_OOM)
        say(msg, cap, "record %u (id %llu) refused: %s", u, ull(ids[u]), fdb_status_name(s));
      s = load_fail(s);
      goto fail;
    }
  }
  fdb_wipe(slot, sb);
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) {
    say(msg, cap, "vectors.bin: checksum mismatch");
    goto fail;
  }

  /* ---- edges.bin (recovery rebuilds the graph instead) ---- */
  if (!recover) {
    if ((s = open_required(&r, dir, "edges.bin", msg, cap)) != FDB_OK) goto fail;
    if (fmt_r_header(&r, FMT_MAGIC_EDGE, &g_edge) != FDB_OK || !fmt_r_u32(&r, &n2) ||
        !fmt_r_u32(&r, &total) || n2 != m.n ||
        r.len != 40u + 4u * (uint64_t)m.n + 4u * (uint64_t)total) {
      say(msg, cap, "edges.bin: bad header or length");
      s = FDB_ERR_BAD_FORMAT;
      goto fail;
    }
    for (u = 0; u < m.n; u++) {
      uint32_t len, i, t;
      if (!fmt_r_u32(&r, &len) || len > m.M || (uint64_t)seen + len > total) {
        say(msg, cap, "edges.bin: node %u has a bad out-degree", u);
        s = FDB_ERR_BAD_FORMAT;
        goto fail;
      }
      seen += len;
      for (i = 0; i < len; i++) {
        if (!fmt_r_u32(&r, &t) || t >= m.n) {
          say(msg, cap, "edges.bin: node %u has an edge out of range", u);
          s = FDB_ERR_BAD_FORMAT;
          goto fail;
        }
        s = graph_add_edge(db, u, t); /* refuses self-loops, duplicates, ZEROED endpoints */
        if (s != FDB_OK) {
          if (s != FDB_ERR_OOM) say(msg, cap, "edges.bin: edge %u->%u refused (%s)", u, t, fdb_status_name(s));
          s = load_fail(s);
          goto fail;
        }
      }
    }
    if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) {
      say(msg, cap, "edges.bin: checksum mismatch or trailing bytes");
      goto fail;
    }
    if (g_vec != m.gen || g_node != m.gen || g_edge != m.gen) {
      say(msg, cap, "generations differ (meta %llu, vectors %llu, nodes %llu, edges %llu): interrupted save",
          ull(m.gen), ull(g_vec), ull(g_node), ull(g_edge));
      s = FDB_ERR_BAD_FORMAT;
      goto fail;
    }
    if (db->live_count != m.live || db->revoked_count != m.revoked || db->zeroed_count != m.zeroed) {
      say(msg, cap, "meta.bin: counts disagree with nodes.bin");
      s = FDB_ERR_BAD_FORMAT;
      goto fail;
    }
  }
  if (m.next_seq < db->next_seq) {
    say(msg, cap, "meta.bin: next_seq %llu is below the last insertion sequence", ull(m.next_seq));
    s = FDB_ERR_BAD_FORMAT;
    goto fail;
  }
  db->next_seq = m.next_seq;
  if (fdb_check_invariants(db, rep, sizeof rep) != FDB_OK) {
    char *nl = strchr(rep, '\n');
    if (nl) *nl = '\0';
    say(msg, cap, "invariants fail after load: %s", rep);
    s = FDB_ERR_BAD_FORMAT;
    goto fail;
  }
  if (gen_out != NULL) { /* the newest generation seen (recovery writes a newer one) */
    *gen_out = m.gen;
    if (recover && g_vec > *gen_out) *gen_out = g_vec;
    if (recover && g_node > *gen_out) *gen_out = g_node;
  }

  free(ids);
  free(seqs);
  free(states);
  free(slot);
  *out = db;
  return FDB_OK;

fail:
  fmt_reader_close(&r);
  if (slot != NULL) {
    fdb_wipe(slot, sb);
    free(slot);
  }
  free(ids);
  free(seqs);
  free(states);
  fdb_close(db);
  return s;
}

/* ======================= the coordinator's own scan ======================= */

FdbStatus persist_verify(const Fdb *db, const char *dir, uint64_t gen, char *msg, size_t cap) {
  FmtReader r;
  MetaRec m;
  unsigned char *slot = NULL, *want = NULL;
  size_t sb = vs_slot_bytes(&db->vs);
  uint64_t g = 0;
  uint32_t u, n2, d2, total;
  int k;
  FdbStatus s;

  memset(&r, 0, sizeof r);
  if (msg != NULL && cap > 0) msg[0] = '\0';
  /* no leftover temporary copies of any file */
  {
    static const char *const all[6] = {"vectors.bin", "nodes.bin", "edges.bin", "meta.bin",
                                       "pending.bin", "events.bin"};
    char tmp[64];
    for (k = 0; k < 6; k++) {
      (void)fmt_tmp_name(all[k], tmp, sizeof tmp);
      if (persist_file_exists(dir, tmp)) {
        say(msg, cap, "leftover temporary file %s", tmp);
        return FDB_ERR_AUDIT_FAIL;
      }
    }
  }
  if ((s = read_meta(dir, &m, msg, cap)) != FDB_OK) return s;
  if (m.gen != gen || m.n != db->n_nodes || m.dim != db->opt.dim) {
    say(msg, cap, "meta.bin: generation %llu or size does not match what was written", ull(m.gen));
    return FDB_ERR_AUDIT_FAIL;
  }
  slot = (unsigned char *)fdb_malloc(sb);
  want = (unsigned char *)fdb_malloc(sb);
  if (!slot || !want) { s = FDB_ERR_OOM; goto done; }

  /* vectors.bin: ZEROED slots are zero, every other slot equals memory */
  if ((s = open_required(&r, dir, "vectors.bin", msg, cap)) != FDB_OK) goto done;
  if (r.len != 40u + (uint64_t)db->n_nodes * sb || fmt_r_header(&r, FMT_MAGIC_VECS, &g) != FDB_OK ||
      !fmt_r_u32(&r, &d2) || !fmt_r_u32(&r, &n2) || g != gen || d2 != db->opt.dim || n2 != db->n_nodes) {
    say(msg, cap, "vectors.bin: header, length or generation does not match");
    s = FDB_ERR_AUDIT_FAIL;
    goto done;
  }
  for (u = 0; u < db->n_nodes; u++) {
    if (!fmt_r_bytes(&r, slot, sb)) { s = FDB_ERR_AUDIT_FAIL; goto done; }
    if (db->nodes[u].state == FDB_NODE_ZEROED) {
      if (!fdb_is_zero(slot, sb)) {
        say(msg, cap, "vectors.bin: ZEROED slot %u is not zero at offset %llu", u, ull(32u + (uint64_t)u * sb));
        s = FDB_ERR_AUDIT_FAIL;
        goto done;
      }
    } else {
      if (vs_encode_slot_le(&db->vs, u, want) != FDB_OK || memcmp(slot, want, sb) != 0) {
        say(msg, cap, "vectors.bin: slot %u differs from memory", u);
        s = FDB_ERR_AUDIT_FAIL;
        goto done;
      }
    }
  }
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) { say(msg, cap, "vectors.bin: checksum"); goto done; }

  /* nodes.bin: same records and states as memory */
  if ((s = open_required(&r, dir, "nodes.bin", msg, cap)) != FDB_OK) goto done;
  if (r.len != 40u + (uint64_t)NODE_REC * db->n_nodes || fmt_r_header(&r, FMT_MAGIC_NODE, &g) != FDB_OK ||
      !fmt_r_u32(&r, &n2) || !fmt_r_u32(&r, &d2) || g != gen || n2 != db->n_nodes) {
    say(msg, cap, "nodes.bin: header, length or generation does not match");
    s = FDB_ERR_AUDIT_FAIL;
    goto done;
  }
  for (u = 0; u < db->n_nodes; u++) {
    unsigned char rec[NODE_REC];
    if (!fmt_r_bytes(&r, rec, sizeof rec) || fmt_get_u64(rec) != db->nodes[u].id ||
        rec[20] != (unsigned char)db->nodes[u].state || fmt_get_u32(rec + 16) != u) {
      say(msg, cap, "nodes.bin: record %u does not match memory", u);
      s = FDB_ERR_AUDIT_FAIL;
      goto done;
    }
  }
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) { say(msg, cap, "nodes.bin: checksum"); goto done; }

  /* edges.bin: same lists, no edge touches a ZEROED node */
  if ((s = open_required(&r, dir, "edges.bin", msg, cap)) != FDB_OK) goto done;
  if (fmt_r_header(&r, FMT_MAGIC_EDGE, &g) != FDB_OK || !fmt_r_u32(&r, &n2) || !fmt_r_u32(&r, &total) ||
      g != gen || n2 != db->n_nodes || r.len != 40u + 4u * (uint64_t)n2 + 4u * (uint64_t)total) {
    say(msg, cap, "edges.bin: header, length or generation does not match");
    s = FDB_ERR_AUDIT_FAIL;
    goto done;
  }
  for (u = 0; u < db->n_nodes; u++) {
    uint32_t len, i, t;
    const FdbIdxList *o = &db->nodes[u].out;
    if (!fmt_r_u32(&r, &len) || len != o->len) { s = FDB_ERR_AUDIT_FAIL; break; }
    for (i = 0; i < len; i++) {
      if (!fmt_r_u32(&r, &t) || t != o->items[i] || t >= db->n_nodes ||
          db->nodes[t].state == FDB_NODE_ZEROED || db->nodes[u].state == FDB_NODE_ZEROED) {
        s = FDB_ERR_AUDIT_FAIL;
        break;
      }
    }
    if (s != FDB_OK) break;
  }
  if (s != FDB_OK) {
    say(msg, cap, "edges.bin: node %u's list differs from memory or touches a ZEROED node", u);
    goto done;
  }
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) say(msg, cap, "edges.bin: checksum");

done:
  fmt_reader_close(&r);
  if (slot) { fdb_wipe(slot, sb); free(slot); }
  if (want) { fdb_wipe(want, sb); free(want); }
  return s;
}

/* =============================== pending.bin =============================== */

FdbStatus pending_write(const char *dir, const PendingIntent *p) {
  FmtWriter w;
  FdbStatus s;
  if ((s = fmt_writer_open(&w, dir, "pending.bin")) != FDB_OK) return s;
  fmt_w_header(&w, FMT_MAGIC_PEND, p->new_generation);
  fmt_w_u64(&w, p->target_id);
  fmt_w_u32(&w, p->target_slot);
  fmt_w_u32(&w, p->mode);
  fmt_w_u64(&w, p->base_generation);
  fmt_w_u64(&w, 0);
  if ((s = fmt_writer_finish(&w, NULL)) != FDB_OK) return s;
  if ((s = fdb_path_replace_db_file(dir, "pending.bin")) != FDB_OK) return s;
  return fdb_path_sync_dir(dir);
}

FdbStatus pending_read(const char *dir, PendingIntent *p) {
  FmtReader r;
  uint64_t reserved;
  FdbStatus s = fmt_reader_open(&r, dir, "pending.bin");
  if (s != FDB_OK) return s;
  if (r.len != PEND_LEN || fmt_r_header(&r, FMT_MAGIC_PEND, &p->new_generation) != FDB_OK ||
      !fmt_r_u64(&r, &p->target_id) || !fmt_r_u32(&r, &p->target_slot) || !fmt_r_u32(&r, &p->mode) ||
      !fmt_r_u64(&r, &p->base_generation) || !fmt_r_u64(&r, &reserved)) {
    fmt_reader_close(&r);
    return FDB_ERR_BAD_FORMAT;
  }
  if ((s = fmt_reader_finish(&r, NULL)) != FDB_OK) return s;
  if (reserved != 0 || (p->mode != FDB_DEL_REPAIR && p->mode != FDB_DEL_REBUILD)) return FDB_ERR_BAD_FORMAT;
  return FDB_OK;
}

FdbStatus pending_clear(const char *dir) {
  FdbStatus s = fdb_path_remove_db_file(dir, "pending.bin");
  if (s != FDB_OK) return s;
  return fdb_path_sync_dir(dir);
}

/* =============================== events.bin =============================== */

/* Reads all existing events as raw records (EVENT_REC bytes each). */
static FdbStatus events_load(const char *dir, unsigned char **raw, uint32_t *n) {
  FmtReader r;
  uint32_t cnt, reserved, j;
  FdbStatus s = fmt_reader_open(&r, dir, "events.bin");
  *raw = NULL;
  *n = 0;
  if (s == FDB_ERR_NOT_FOUND) return FDB_OK; /* no events yet */
  if (s != FDB_OK) return s;
  if (fmt_r_header(&r, FMT_MAGIC_EVNT, NULL) != FDB_OK || !fmt_r_u32(&r, &cnt) ||
      !fmt_r_u32(&r, &reserved) || reserved != 0 ||
      r.len != 40u + (uint64_t)EVENT_REC * cnt) {
    fmt_reader_close(&r);
    return FDB_ERR_BAD_FORMAT;
  }
  *raw = (unsigned char *)fdb_malloc((size_t)EVENT_REC * cnt + 1);
  if (*raw == NULL) {
    fmt_reader_close(&r);
    return FDB_ERR_OOM;
  }
  if (!fmt_r_bytes(&r, *raw, (size_t)EVENT_REC * cnt)) {
    fmt_reader_close(&r);
    s = FDB_ERR_BAD_FORMAT;
  } else {
    s = fmt_reader_finish(&r, NULL);
  }
  for (j = 0; s == FDB_OK && j < cnt; j++) {
    const unsigned char *e = *raw + (size_t)EVENT_REC * j;
    if (fmt_get_u32(e) != EVENT_LEN || fmt_get_u64(e + 4) != j) s = FDB_ERR_BAD_FORMAT;
  }
  if (s != FDB_OK) {
    free(*raw);
    *raw = NULL;
    return s;
  }
  *n = cnt;
  return FDB_OK;
}

FdbStatus events_count(const char *dir, uint32_t *n) {
  unsigned char *raw;
  FdbStatus s = events_load(dir, &raw, n);
  free(raw);
  return s;
}

FdbStatus events_append(const char *dir, FdbEvent *ev) {
  unsigned char *raw = NULL;
  uint32_t n = 0;
  FmtWriter w;
  FdbStatus s = events_load(dir, &raw, &n);
  if (s != FDB_OK) return s;
  ev->sequence = n;
  if ((s = fmt_writer_open(&w, dir, "events.bin")) != FDB_OK) {
    free(raw);
    return s;
  }
  fmt_w_header(&w, FMT_MAGIC_EVNT, ev->generation);
  fmt_w_u32(&w, n + 1);
  fmt_w_u32(&w, 0);
  fmt_w_bytes(&w, raw, (size_t)EVENT_REC * n);
  free(raw);
  fmt_w_u32(&w, EVENT_LEN);
  fmt_w_u64(&w, ev->sequence);
  fmt_w_u64(&w, ev->generation);
  fmt_w_u32(&w, ev->mode);
  fmt_w_u32(&w, ev->outcome);
  fmt_w_u64(&w, ev->live_before);
  fmt_w_u64(&w, ev->live_after);
  fmt_w_u64(&w, ev->zeroed_after);
  fmt_w_u64(&w, ev->scrubbed_bytes);
  fmt_w_u64(&w, ev->dg.vectors);
  fmt_w_u64(&w, ev->dg.nodes);
  fmt_w_u64(&w, ev->dg.edges);
  fmt_w_u64(&w, ev->dg.meta);
  if ((s = fmt_writer_finish(&w, NULL)) != FDB_OK) return s;
  if ((s = fdb_path_replace_db_file(dir, "events.bin")) != FDB_OK) return s;
  return fdb_path_sync_dir(dir);
}

/* =============================== public API =============================== */

FdbStatus fdb_save(Fdb *db, const char *dir) {
  uint64_t gen;
  FdbStatus s;
  if (db == NULL || dir == NULL) return FDB_ERR_BAD_ARG;
  if ((s = persist_prepare_dir(dir)) != FDB_OK) return s;
  /* never overwrite a folder that is waiting for recovery */
  if (persist_file_exists(dir, "pending.bin")) return FDB_ERR_DIRTY_STATE;
  persist_remove_leftover_tmp(dir);
  /* never persist a structure that is already broken */
  if ((s = fdb_check_invariants(db, NULL, 0)) != FDB_OK) return s;
  /* the handle does not remember a folder: the next generation is one more
   * than what the folder holds (1 for a new folder) */
  gen = persist_disk_generation(dir);
  if (gen == UINT64_MAX) return FDB_ERR_BAD_FORMAT;
  return persist_write_all(db, dir, gen + 1, NULL);
}

FdbStatus fdb_open(const char *dir, Fdb **out) {
  if (out != NULL) *out = NULL;
  if (dir == NULL || out == NULL) return FDB_ERR_BAD_ARG;
  if (!fdb_path_has_marker(dir, FDB_DIR_DATABASE)) return FDB_ERR_PATH_REJECTED;
  return persist_load(dir, 0, 0, out, NULL, NULL, 0);
}
