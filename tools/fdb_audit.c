/*
 * fdb_audit.c - program `fdb-audit`: the independent read-only scanner
 * (Friend A, stops A4/A5). See fdb_audit.h, docs/FORMAT.md and
 * docs/THREAT_MODEL.md.
 *
 *   fdb-audit scan DIR [--fixture PATH.bin] [--chunk BYTES] [--quiet]
 *
 * Exit status: 0 PASS, 1 FAIL (findings listed with file and offset),
 * 2 INCOMPLETE or bad arguments. INCOMPLETE is never reported as PASS.
 * The fixture is the target vector's raw bytes (fdb-gen fixture); it is
 * outside the database folder and outside the audit's scope.
 *
 * Deliberately written WITHOUT the engine's format code: its own
 * little-endian readers, its own FNV-1a, its own length rules. If the
 * engine's writer and this parser disagree, the scan fails, which is the
 * point of an independent check ("the same offset bug should not hide
 * twice"). Read-only: files are opened only with fdb_path_open_input.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fdb_audit.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fdb_path.h"

#define AS_MAX_SMALL (1024ul * 1024ul * 1024ul) /* refuse to load a "small" file above 1 GiB */

/* ---------------- own byte helpers (independent of src/storage) ---------------- */
static uint64_t as_fnv(uint64_t h, const unsigned char *p, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
  return h;
}
#define AS_FNV0 1469598103934665603ULL
static uint32_t as_u32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t as_u64(const unsigned char *p) { return (uint64_t)as_u32(p) | ((uint64_t)as_u32(p + 4) << 32); }
static int as_all_zero(const unsigned char *p, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) if (p[i]) return 0;
  return 1;
}

static const char *kind_name(unsigned k) {
  switch (k) {
    case AK_SCOPE: return "scope";
    case AK_TMP: return "leftover-tmp";
    case AK_PENDING: return "pending-intent";
    case AK_STRUCT: return "structure";
    case AK_REVOKED: return "revoked-slot";
    case AK_ZEROED_RESIDUE: return "zeroed-residue";
    case AK_GRAPH: return "graph";
    case AK_PATTERN: return "pattern";
    case AK_EVENTS: return "events";
  }
  return "?";
}

typedef struct {
  const AuditOptions *opt;
  AuditReport *rep;
  int incomplete;
} Ctx;

static void finding(Ctx *c, unsigned kind, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  (void)vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  c->rep->findings++;
  c->rep->kinds |= kind;
  if (c->rep->first_finding[0] == '\0') (void)snprintf(c->rep->first_finding, sizeof c->rep->first_finding, "%s", buf);
  if (c->opt->verbose) printf("  FINDING [%s] %s\n", kind_name(kind), buf);
}

static void incomplete(Ctx *c, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  (void)vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  c->incomplete = 1;
  if (c->opt->verbose) printf("  INCOMPLETE %s\n", buf);
}

/* Open read-only and learn the length. 1 ok, 0 missing, -1 error. */
static int as_open(const char *dir, const char *name, FILE **f, uint64_t *len) {
  FdbStatus st;
  long end;
  *f = fdb_path_open_input(dir, name, &st);
  if (*f == NULL) return st == FDB_ERR_NOT_FOUND ? 0 : -1;
  if (fseek(*f, 0, SEEK_END) != 0 || (end = ftell(*f)) < 0 || fseek(*f, 0, SEEK_SET) != 0) {
    (void)fdb_path_close(*f);
    *f = NULL;
    return -1;
  }
  *len = (uint64_t)end;
  return 1;
}

/* Load a whole (small) file. 1 ok, 0 missing, -1 error. */
static int as_load(const char *dir, const char *name, unsigned char **buf, uint64_t *len) {
  FILE *f;
  int r = as_open(dir, name, &f, len);
  *buf = NULL;
  if (r != 1) return r;
  if (*len > AS_MAX_SMALL) { (void)fdb_path_close(f); return -1; }
  *buf = (unsigned char *)malloc((size_t)*len + 1);
  if (*buf == NULL || fread(*buf, 1, (size_t)*len, f) != (size_t)*len) {
    free(*buf);
    *buf = NULL;
    (void)fdb_path_close(f);
    return -1;
  }
  (void)fdb_path_close(f);
  return 1;
}

/* Check the common header and trailer of a loaded file. Returns 1 and the
 * generation, or 0 (finding already reported). */
static int as_header(Ctx *c, const char *name, const unsigned char *b, uint64_t len, const char *magic,
                     uint64_t *gen, uint64_t *digest) {
  if (len < 32) { finding(c, AK_STRUCT, "%s: only %llu bytes (needs header and trailer)", name, (unsigned long long)len); return 0; }
  if (memcmp(b, magic, 8) != 0) { finding(c, AK_STRUCT, "%s: wrong magic at offset 0", name); return 0; }
  if (as_u32(b + 8) != 1 || as_u32(b + 12) != 0) { finding(c, AK_STRUCT, "%s: unknown version or flags at offset 8", name); return 0; }
  if (as_fnv(AS_FNV0, b, (size_t)len - 8) != as_u64(b + len - 8)) {
    finding(c, AK_STRUCT, "%s: checksum mismatch (trailer at offset %llu)", name, (unsigned long long)(len - 8));
    return 0;
  }
  *gen = as_u64(b + 16);
  if (digest) *digest = as_u64(b + len - 8);
  return 1;
}

/* ---------------- folder listing (scope check) ---------------- */

static const char *const EXPECTED[] = {"FDB_MARKER", "meta.bin", "vectors.bin", "nodes.bin", "edges.bin", "events.bin"};
static const char *const DBNAMES[] = {"meta.bin", "vectors.bin", "nodes.bin", "edges.bin", "pending.bin", "events.bin", "payloads.bin"};

static int is_in(const char *name, const char *const *list, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) if (strcmp(name, list[i]) == 0) return 1;
  return 0;
}

static int is_tmp_of_db(const char *name) {
  size_t n = strlen(name), i;
  char base[64];
  if (n < 5 || n - 4 >= sizeof base || strcmp(name + n - 4, ".tmp") != 0) return 0;
  memcpy(base, name, n - 4);
  base[n - 4] = '\0';
  for (i = 0; i < sizeof DBNAMES / sizeof DBNAMES[0]; i++) if (strcmp(base, DBNAMES[i]) == 0) return 1;
  return 0;
}

#define AS_MAX_ENTRIES 256
typedef struct {
  char names[AS_MAX_ENTRIES][256];
  size_t n;
} EntryList;

static void list_folder(Ctx *c, const char *dir, EntryList *scan) {
  DIR *d = opendir(dir);
  struct dirent *e;
  scan->n = 0;
  if (d == NULL) { incomplete(c, "cannot list folder %s", dir); return; }
  while ((e = readdir(d)) != NULL) {
    const char *nm = e->d_name;
    char full[4352];
    struct stat st;
    int regular;
    if (strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0) continue;
    if (snprintf(full, sizeof full, "%s/%s", dir, nm) >= (int)sizeof full) { incomplete(c, "path too long"); continue; }
    regular = lstat(full, &st) == 0 && S_ISREG(st.st_mode);
    if (!regular) {
      finding(c, AK_SCOPE, "unexpected non-regular entry '%s' (folder, link or device)", nm);
      continue;
    }
    if (is_in(nm, EXPECTED, sizeof EXPECTED / sizeof EXPECTED[0])) {
      /* expected file */
    } else if (strcmp(nm, "pending.bin") == 0) {
      finding(c, AK_PENDING, "pending.bin present: a release delete was interrupted (run `fdb recover`)");
    } else if (is_tmp_of_db(nm)) {
      finding(c, AK_TMP, "leftover temporary file '%s' (may hold an old copy)", nm);
    } else {
      finding(c, AK_SCOPE, "unexpected file '%s'", nm);
    }
    if (strcmp(nm, "FDB_MARKER") != 0 && scan->n < AS_MAX_ENTRIES && strlen(nm) < 256) strcpy(scan->names[scan->n++], nm);
  }
  (void)closedir(d);
}

/* ---------------- structured checks ---------------- */

typedef struct {
  int ok;
  uint64_t gen, digest;
  uint32_t dim, M, n;
  uint64_t live, revoked, zeroed;
} Meta;

static void check_meta(Ctx *c, const char *dir, Meta *m) {
  unsigned char *b;
  uint64_t len;
  int r = as_load(dir, "meta.bin", &b, &len);
  memset(m, 0, sizeof *m);
  if (r == 0) { finding(c, AK_STRUCT, "meta.bin: missing"); return; }
  if (r < 0) { incomplete(c, "meta.bin: cannot be read"); return; }
  c->rep->files_inspected++;
  if (c->opt->verbose) printf("  file meta.bin %llu bytes\n", (unsigned long long)len);
  if (len != 96) finding(c, AK_STRUCT, "meta.bin: length %llu, expected 96", (unsigned long long)len);
  else if (as_header(c, "meta.bin", b, len, "FDB-META", &m->gen, &m->digest)) {
    m->dim = as_u32(b + 24);
    m->M = as_u32(b + 28);
    m->n = as_u32(b + 48);
    m->live = as_u64(b + 64);
    m->revoked = as_u64(b + 72);
    m->zeroed = as_u64(b + 80);
    if (m->dim == 0 || m->dim > 65536 || m->M < 2 || m->live + m->revoked + m->zeroed != m->n)
      finding(c, AK_STRUCT, "meta.bin: invalid dimension, M or counts");
    else
      m->ok = 1;
  }
  free(b);
}

typedef struct {
  int ok;
  uint64_t gen, digest;
  unsigned char *state; /* one per record */
  uint64_t *id;
} Nodes;

static void check_nodes(Ctx *c, const char *dir, const Meta *m, Nodes *nd) {
  unsigned char *b;
  uint64_t len, i;
  int r = as_load(dir, "nodes.bin", &b, &len);
  memset(nd, 0, sizeof *nd);
  if (r == 0) { finding(c, AK_STRUCT, "nodes.bin: missing"); return; }
  if (r < 0) { incomplete(c, "nodes.bin: cannot be read"); return; }
  c->rep->files_inspected++;
  if (c->opt->verbose) printf("  file nodes.bin %llu bytes\n", (unsigned long long)len);
  if (!m->ok) { free(b); return; }
  if (len != 40 + 24 * (uint64_t)m->n) {
    finding(c, AK_STRUCT, "nodes.bin: length %llu, expected %llu", (unsigned long long)len,
            (unsigned long long)(40 + 24 * (uint64_t)m->n));
    free(b);
    return;
  }
  if (!as_header(c, "nodes.bin", b, len, "FDB-NODE", &nd->gen, &nd->digest)) { free(b); return; }
  if (as_u32(b + 24) != m->n) { finding(c, AK_STRUCT, "nodes.bin: record count differs from meta.bin"); free(b); return; }
  nd->state = (unsigned char *)malloc((size_t)m->n + 1);
  nd->id = (uint64_t *)malloc((size_t)m->n * sizeof(uint64_t) + 1);
  if (!nd->state || !nd->id) { incomplete(c, "out of memory"); free(b); return; }
  for (i = 0; i < m->n; i++) {
    const unsigned char *rec = b + 32 + 24 * i;
    nd->id[i] = as_u64(rec);
    nd->state[i] = rec[20];
    if (as_u32(rec + 16) != i || rec[20] > 2) {
      finding(c, AK_STRUCT, "nodes.bin: record %llu at offset %llu has a wrong slot or state",
              (unsigned long long)i, (unsigned long long)(32 + 24 * i));
      free(b);
      return;
    }
    if (rec[20] == 0) c->rep->live++;
    else if (rec[20] == 1) c->rep->revoked++;
    else c->rep->zeroed++;
  }
  nd->ok = 1;
  free(b);
}

/* vectors.bin is streamed one slot at a time (it can be large). */
static void check_vectors(Ctx *c, const char *dir, const Meta *m, const Nodes *nd, uint64_t *gen, uint64_t *digest) {
  FILE *f;
  uint64_t len, i, expect, sb;
  unsigned char hdr[32], tr[8], *slot = NULL;
  uint64_t h = AS_FNV0;
  int r = as_open(dir, "vectors.bin", &f, &len);
  *gen = 0;
  if (r == 0) { finding(c, AK_STRUCT, "vectors.bin: missing"); return; }
  if (r < 0) { incomplete(c, "vectors.bin: cannot be read"); return; }
  c->rep->files_inspected++;
  if (c->opt->verbose) printf("  file vectors.bin %llu bytes\n", (unsigned long long)len);
  if (!m->ok || !nd->ok) { (void)fdb_path_close(f); return; }
  sb = (uint64_t)m->dim * 4;
  expect = 40 + (uint64_t)m->n * sb;
  if (len != expect) {
    finding(c, AK_STRUCT, "vectors.bin: length %llu, expected %llu (tail or truncation)", (unsigned long long)len,
            (unsigned long long)expect);
    (void)fdb_path_close(f);
    return;
  }
  if (fread(hdr, 1, 32, f) != 32) { incomplete(c, "vectors.bin: read error"); (void)fdb_path_close(f); return; }
  h = as_fnv(h, hdr, 32);
  if (memcmp(hdr, "FDB-VECS", 8) != 0 || as_u32(hdr + 8) != 1 || as_u32(hdr + 12) != 0 ||
      as_u32(hdr + 24) != m->dim || as_u32(hdr + 28) != m->n) {
    finding(c, AK_STRUCT, "vectors.bin: bad header, dimension or slot count");
    (void)fdb_path_close(f);
    return;
  }
  *gen = as_u64(hdr + 16);
  slot = (unsigned char *)malloc((size_t)sb);
  if (slot == NULL) { incomplete(c, "out of memory"); (void)fdb_path_close(f); return; }
  for (i = 0; i < m->n; i++) {
    uint64_t off = 32 + i * sb;
    if (fread(slot, 1, (size_t)sb, f) != (size_t)sb) { incomplete(c, "vectors.bin: read error"); break; }
    h = as_fnv(h, slot, (size_t)sb);
    if (nd->state[i] == 1) {
      c->rep->revoked_ranges_nonzero++;
      finding(c, AK_REVOKED, "record id %llu (slot %llu) is soft-deleted but its vector is still stored: vectors.bin offset %llu..%llu",
              (unsigned long long)nd->id[i], (unsigned long long)i, (unsigned long long)off,
              (unsigned long long)(off + sb - 1));
    } else if (nd->state[i] == 2 && !as_all_zero(slot, (size_t)sb)) {
      c->rep->revoked_ranges_nonzero++;
      finding(c, AK_ZEROED_RESIDUE, "record id %llu (slot %llu) is ZEROED but vectors.bin offset %llu..%llu is not all zero",
              (unsigned long long)nd->id[i], (unsigned long long)i, (unsigned long long)off,
              (unsigned long long)(off + sb - 1));
    }
  }
  free(slot);
  if (i == m->n) {
    if (fread(tr, 1, 8, f) != 8) incomplete(c, "vectors.bin: read error");
    else if (as_u64(tr) != h) finding(c, AK_STRUCT, "vectors.bin: checksum mismatch (trailer at offset %llu)", (unsigned long long)(len - 8));
    else *digest = h;
  }
  (void)fdb_path_close(f);
}

static void check_edges(Ctx *c, const char *dir, const Meta *m, const Nodes *nd, uint64_t *gen, uint64_t *digest) {
  unsigned char *b;
  uint64_t len, pos, total, seen = 0, u;
  int r = as_load(dir, "edges.bin", &b, &len);
  *gen = 0;
  if (r == 0) { finding(c, AK_STRUCT, "edges.bin: missing"); return; }
  if (r < 0) { incomplete(c, "edges.bin: cannot be read"); return; }
  c->rep->files_inspected++;
  if (c->opt->verbose) printf("  file edges.bin %llu bytes\n", (unsigned long long)len);
  if (!m->ok || !nd->ok || !as_header(c, "edges.bin", b, len, "FDB-EDGE", gen, digest)) { free(b); return; }
  total = as_u32(b + 28);
  if (as_u32(b + 24) != m->n || len != 40 + 4 * (uint64_t)m->n + 4 * total) {
    finding(c, AK_STRUCT, "edges.bin: record count or length does not match");
    free(b);
    return;
  }
  pos = 32;
  for (u = 0; u < m->n; u++) {
    uint32_t k, outlen = as_u32(b + pos);
    pos += 4;
    if (outlen > m->M || seen + outlen > total) {
      finding(c, AK_GRAPH, "edges.bin: record slot %llu has out-degree %u (M = %u)", (unsigned long long)u, outlen, m->M);
      break;
    }
    seen += outlen;
    for (k = 0; k < outlen; k++, pos += 4) {
      uint32_t t = as_u32(b + pos);
      if (t >= m->n) { finding(c, AK_GRAPH, "edges.bin offset %llu: edge %llu->%u out of range", (unsigned long long)pos, (unsigned long long)u, t); continue; }
      if (t == u) finding(c, AK_GRAPH, "edges.bin offset %llu: self-loop at slot %u", (unsigned long long)pos, t);
      if (nd->state[t] == 2 || nd->state[u] == 2)
        finding(c, AK_GRAPH, "edges.bin offset %llu: edge slot %llu -> slot %u touches a ZEROED record",
                (unsigned long long)pos, (unsigned long long)u, t);
    }
  }
  free(b);
}

static void check_events(Ctx *c, const char *dir, const Meta *m, uint64_t dv, uint64_t dn, uint64_t de) {
  unsigned char *b;
  uint64_t len, gen, j, cnt;
  int r = as_load(dir, "events.bin", &b, &len);
  if (r == 0) { c->rep->events_state = 0; return; }
  if (r < 0) { incomplete(c, "events.bin: cannot be read"); return; }
  c->rep->files_inspected++;
  if (c->opt->verbose) printf("  file events.bin %llu bytes\n", (unsigned long long)len);
  if (!as_header(c, "events.bin", b, len, "FDB-EVNT", &gen, NULL)) { c->rep->events_state = 3; free(b); return; }
  cnt = as_u32(b + 24);
  if (len != 40 + 92 * cnt) { finding(c, AK_EVENTS, "events.bin: length does not match %llu events", (unsigned long long)cnt); free(b); return; }
  for (j = 0; j < cnt; j++) {
    const unsigned char *e = b + 32 + 92 * j;
    if (as_u32(e) != 88 || as_u64(e + 4) != j) {
      finding(c, AK_EVENTS, "events.bin: event %llu has a wrong length or sequence (offset %llu)", (unsigned long long)j,
              (unsigned long long)(32 + 92 * j));
      free(b);
      return;
    }
  }
  c->rep->n_events = (uint32_t)cnt;
  if (cnt > 0 && m->ok) {
    const unsigned char *e = b + 32 + 92 * (cnt - 1);
    uint64_t eg = as_u64(e + 12);
    if (eg == m->gen) {
      if (as_u64(e + 60) == dv && as_u64(e + 68) == dn && as_u64(e + 76) == de && as_u64(e + 84) == m->digest)
        c->rep->events_state = 1;
      else {
        c->rep->events_state = 3;
        finding(c, AK_EVENTS, "the last logged delete (generation %llu) does not match the files' checksums", (unsigned long long)eg);
      }
    } else if (eg < m->gen) {
      c->rep->events_state = 2; /* a plain save came later: not a failure, just unlogged */
    } else {
      c->rep->events_state = 3;
      finding(c, AK_EVENTS, "events.bin mentions generation %llu, newer than the files (%llu)", (unsigned long long)eg,
              (unsigned long long)m->gen);
    }
  }
  free(b);
}

/* ---------------- pattern scan across chunk boundaries ---------------- */

static void pattern_file(Ctx *c, const char *dir, const char *name, const Meta *m, const Nodes *nd) {
  const unsigned char *pat = c->opt->fixture;
  size_t plen = c->opt->fixture_len, chunk = c->opt->chunk ? c->opt->chunk : 65536, keep = 0, got;
  unsigned char *buf;
  uint64_t base = 0, len;
  FILE *f;
  int r = as_open(dir, name, &f, &len);
  if (r != 1) {
    if (c->opt->verbose) printf("  pattern: '%s' not scanned (the path layer refuses to open it)\n", name);
    return;
  }
  buf = (unsigned char *)malloc(chunk + plen);
  if (buf == NULL) { incomplete(c, "out of memory"); (void)fdb_path_close(f); return; }
  while ((got = fread(buf + keep, 1, chunk, f)) > 0) {
    size_t total = keep + got, p;
    c->rep->bytes_scanned += got;
    for (p = 0; p + plen <= total; p++) {
      uint64_t off;
      int authorised = 0;
      if (buf[p] != pat[0] || memcmp(buf + p, pat, plen) != 0) continue;
      off = base + p;
      /* a match exactly on a LIVE record's own slot in vectors.bin is an
       * identical vector owned by another record: allowed, but listed */
      if (strcmp(name, "vectors.bin") == 0 && m->ok && nd->ok && off >= 32 && (off - 32) % plen == 0) {
        uint64_t s = (off - 32) / plen;
        if (s < m->n && nd->state[s] == 0) authorised = 1;
      }
      if (authorised) {
        c->rep->authorized_duplicates++;
        if (c->opt->verbose)
          printf("  duplicate: fixture equals LIVE record slot %llu in vectors.bin (offset %llu): another record, allowed\n",
                 (unsigned long long)((off - 32) / plen), (unsigned long long)off);
      } else {
        c->rep->unauthorized_matches++;
        finding(c, AK_PATTERN, "target bytes found in %s at offset %llu", name, (unsigned long long)off);
      }
    }
    /* keep the last plen-1 bytes so a match across two chunks is found once */
    keep = total < plen - 1 ? total : plen - 1;
    memmove(buf, buf + total - keep, keep);
    base += total - keep;
  }
  if (ferror(f)) incomplete(c, "%s: read error during pattern scan", name);
  free(buf);
  (void)fdb_path_close(f);
}

/* ---------------- entry point ---------------- */

int audit_scan(const char *dir, const AuditOptions *opt, AuditReport *rep) {
  Ctx c;
  EntryList *ents;
  Meta m;
  Nodes nd;
  uint64_t gv = 0, ge = 0, dv = 0, de = 0;
  size_t i;
  memset(rep, 0, sizeof *rep);
  memset(&nd, 0, sizeof nd);
  c.opt = opt;
  c.rep = rep;
  c.incomplete = 0;
  if (opt->verbose) {
    printf("fdb-audit scan %s\n", dir);
    printf("scope: Audit covers engine-owned logical files in this directory. The synthetic source\n"
           "       fixture remains outside the scope. No physical-device erasure claim.\n");
  }
  if (!fdb_path_has_marker(dir, FDB_DIR_DATABASE)) {
    incomplete(&c, "%s is not a ForgetDB database folder (no database FDB_MARKER)", dir);
    rep->result = AUDIT_INCOMPLETE;
    if (opt->verbose) printf("audit_result: INCOMPLETE\n");
    return rep->result;
  }
  if (opt->fixture != NULL) {
    if (opt->fixture_len == 0 || as_all_zero(opt->fixture, opt->fixture_len)) {
      incomplete(&c, "the fixture is empty or all zero bytes (it would match every erased slot)");
      rep->result = AUDIT_INCOMPLETE;
      if (opt->verbose) printf("audit_result: INCOMPLETE\n");
      return rep->result;
    }
  }
  ents = (EntryList *)malloc(sizeof *ents);
  if (ents == NULL) { rep->result = AUDIT_INCOMPLETE; return rep->result; }
  list_folder(&c, dir, ents);
  check_meta(&c, dir, &m);
  rep->generation = m.gen;
  rep->n_records = m.n;
  rep->dim = m.dim;
  check_nodes(&c, dir, &m, &nd);
  check_vectors(&c, dir, &m, &nd, &gv, &dv);
  check_edges(&c, dir, &m, &nd, &ge, &de);
  if (m.ok && nd.ok && (nd.gen != m.gen || (gv && gv != m.gen) || (ge && ge != m.gen)))
    finding(&c, AK_STRUCT, "generations differ: meta %llu, vectors %llu, nodes %llu, edges %llu (interrupted save)",
            (unsigned long long)m.gen, (unsigned long long)gv, (unsigned long long)nd.gen, (unsigned long long)ge);
  check_events(&c, dir, &m, dv, nd.digest, de);
  if (opt->fixture != NULL) {
    if (m.ok && opt->fixture_len != (size_t)m.dim * 4) {
      incomplete(&c, "fixture is %zu bytes but one record is %u bytes (dim %u * 4)", opt->fixture_len, m.dim * 4, m.dim);
    } else {
      for (i = 0; i < ents->n; i++) pattern_file(&c, dir, ents->names[i], &m, &nd);
    }
  }
  free(ents);
  free(nd.state);
  free(nd.id);
  rep->result = c.incomplete ? AUDIT_INCOMPLETE : (rep->findings ? AUDIT_FAIL : AUDIT_PASS);
  if (opt->verbose) {
    static const char *const ev[] = {"none", "MATCH (last logged delete = these files)",
                                     "UNLOGGED (saved after the last logged delete)", "MISMATCH"};
    printf("generation: %llu   records: %u (live %lu, revoked %lu, zeroed %lu)   dim: %u\n",
           (unsigned long long)rep->generation, rep->n_records, rep->live, rep->revoked, rep->zeroed, rep->dim);
    printf("files_inspected: %lu\n", rep->files_inspected);
    printf("revoked_ranges_nonzero: %lu\n", rep->revoked_ranges_nonzero);
    if (opt->fixture != NULL) {
      printf("pattern_bytes_scanned: %lu\n", rep->bytes_scanned);
      printf("unauthorized_pattern_matches: %lu\n", rep->unauthorized_matches);
      printf("authorized_duplicate_matches: %lu\n", rep->authorized_duplicates);
    } else {
      printf("pattern_scan: not run (no --fixture)\n");
    }
    printf("graph_invariant_status: %s\n", (rep->kinds & AK_GRAPH) ? "FAIL" : "PASS");
    printf("deletion_log: %u events, %s\n", rep->n_events, ev[rep->events_state]);
    printf("findings: %lu\n", rep->findings);
    printf("audit_result: %s\n", rep->result == AUDIT_PASS ? "PASS" : rep->result == AUDIT_FAIL ? "FAIL" : "INCOMPLETE");
  }
  return rep->result;
}

/* ---------------- the program (left out when a test compiles this file in) ---------------- */
#ifndef FDB_AUDIT_NO_MAIN

static int usage(void) {
  fputs("usage: fdb-audit scan DIR [--fixture PATH.bin] [--chunk BYTES] [--quiet]\n", stderr);
  return 2;
}

/* read the fixture through the read-only path API */
static unsigned char *load_fixture(const char *path, size_t *n) {
  char dir[4096], name[256];
  const char *slash = strrchr(path, '/');
  FdbStatus st;
  FILE *f;
  long len;
  unsigned char *b;
  if (slash == NULL) { strcpy(dir, "."); if (strlen(path) >= sizeof name) return NULL; strcpy(name, path); }
  else {
    size_t dn = (size_t)(slash - path);
    if (dn == 0 || dn >= sizeof dir || strlen(slash + 1) >= sizeof name) return NULL;
    memcpy(dir, path, dn);
    dir[dn] = '\0';
    strcpy(name, slash + 1);
  }
  f = fdb_path_open_input(dir, name, &st);
  if (f == NULL) return NULL;
  if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) <= 0 || len > 65536L * 4 || fseek(f, 0, SEEK_SET) != 0) {
    (void)fdb_path_close(f);
    return NULL;
  }
  b = (unsigned char *)malloc((size_t)len);
  if (b == NULL || fread(b, 1, (size_t)len, f) != (size_t)len) {
    free(b);
    (void)fdb_path_close(f);
    return NULL;
  }
  (void)fdb_path_close(f);
  *n = (size_t)len;
  return b;
}

int main(int argc, char **argv) {
  AuditOptions opt;
  AuditReport rep;
  unsigned char *fix = NULL;
  int i, r;
  if (argc < 3 || strcmp(argv[1], "scan") != 0) return usage();
  memset(&opt, 0, sizeof opt);
  opt.verbose = 1;
  for (i = 3; i < argc; i++) {
    if (strcmp(argv[i], "--fixture") == 0 && i + 1 < argc) {
      fix = load_fixture(argv[++i], &opt.fixture_len);
      if (fix == NULL) {
        fprintf(stderr, "fdb-audit: cannot read fixture %s\n", argv[i]);
        return 2;
      }
      opt.fixture = fix;
    } else if (strcmp(argv[i], "--chunk") == 0 && i + 1 < argc) {
      opt.chunk = (size_t)strtoul(argv[++i], NULL, 10);
      if (opt.chunk == 0) return usage();
    } else if (strcmp(argv[i], "--quiet") == 0) {
      opt.verbose = 0;
    } else {
      return usage();
    }
  }
  r = audit_scan(argv[2], &opt, &rep);
  if (!opt.verbose)
    printf("audit_result: %s (%lu findings)%s%s\n", r == AUDIT_PASS ? "PASS" : r == AUDIT_FAIL ? "FAIL" : "INCOMPLETE",
           rep.findings, rep.first_finding[0] ? ": " : "", rep.first_finding);
  free(fix);
  return r;
}

#endif /* FDB_AUDIT_NO_MAIN */
