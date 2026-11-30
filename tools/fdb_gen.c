/*
 * fdb_gen.c - synthetic dataset generator, program `fdb-gen` (Friend A, A2).
 *
 * Everything is deterministic from the seed: the same command writes the
 * same bytes on every machine (splitmix64 random numbers, floats written
 * explicitly little-endian). Outputs go only into an OUTPUT folder
 * (data/, results/ or a folder this program creates and marks), never into
 * a database folder (rule R7). These files are test fixtures OUTSIDE the
 * engine's deletion boundary (docs/THREAT_MODEL.md section 3).
 *
 *   fdb-gen vec     --dim D --n N [--clusters C] [--spread S] [--seed X]
 *                   [--stream K] --out DIR --name NAME.fvecs
 *       clustered vectors: C centres uniform in [-10,10]^D, each point is a
 *       centre (round-robin) plus noise (sum of 12 uniforms - 6) * S.
 *       --stream picks an independent point set from the same centres
 *       (0 = data, 1 = tuning queries, 2 = evaluation queries).
 *   fdb-gen demo2d  [--seed X] --out DIR
 *       200 2-D points: 5 clusters of 36 plus a 20-point bridge between
 *       clusters 0 and 1 -> demo2d.fvecs, and demo2d_labels.txt.
 *   fdb-gen notes   [--dim D] --out DIR
 *       30 short synthetic notes as feature-hashed vectors (LEXICAL
 *       similarity: shared words, not meaning) -> notes.fvecs, notes.txt.
 *   fdb-gen fixture --in PATH.fvecs --index I --out DIR --name NAME.bin
 *       the raw little-endian float32 bytes of record I: the pattern that
 *       `fdb-audit scan --fixture` searches for.
 *   fdb-gen sum     PATH            FNV-1a 64 of a file (provenance)
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdb.h"
#include "tool_io.h"

static uint64_t rs;
static uint64_t next_u64(void) {
  uint64_t z = (rs += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}
static double uni(void) { return (double)(next_u64() >> 11) / 9007199254740992.0; }
static double noise(void) { /* approx. N(0,1): sum of 12 uniforms - 6, no libm needed */
  double s = 0;
  int i;
  for (i = 0; i < 12; i++) s += uni();
  return s - 6.0;
}

static const char *arg_str(int argc, char **argv, const char *key, const char *def) {
  int i;
  for (i = 2; i + 1 < argc; i++)
    if (strcmp(argv[i], key) == 0) return argv[i + 1];
  return def;
}
static int arg_u64(int argc, char **argv, const char *key, uint64_t def, uint64_t *out) {
  const char *s = arg_str(argc, argv, key, NULL);
  char *end;
  if (s == NULL) { *out = def; return 1; }
  *out = strtoull(s, &end, 10);
  return *s != '\0' && *end == '\0';
}

static int fail(const char *what, FdbStatus s) {
  fprintf(stderr, "fdb-gen: %s: %s\n", what, fdb_status_name(s));
  return 1;
}

static int cmd_vec(int argc, char **argv) {
  uint64_t dim, n, clusters, seed, stream, c, i, d;
  double spread = atof(arg_str(argc, argv, "--spread", "4.0"));
  const char *out = arg_str(argc, argv, "--out", NULL), *name = arg_str(argc, argv, "--name", NULL);
  float *centres, *data;
  FdbStatus s;
  if (!arg_u64(argc, argv, "--dim", 0, &dim) || !arg_u64(argc, argv, "--n", 0, &n) ||
      !arg_u64(argc, argv, "--clusters", 20, &clusters) || !arg_u64(argc, argv, "--seed", 1, &seed) ||
      !arg_u64(argc, argv, "--stream", 0, &stream) || dim == 0 || dim > 65536 || n == 0 ||
      n > 100000000ULL || clusters == 0 || !(spread >= 0) || out == NULL || name == NULL) {
    fprintf(stderr, "usage: fdb-gen vec --dim D --n N [--clusters C] [--spread S] [--seed X] [--stream K] --out DIR --name NAME.fvecs\n");
    return 2;
  }
  centres = (float *)malloc(clusters * dim * sizeof(float));
  data = (float *)malloc(n * dim * sizeof(float));
  if (!centres || !data) { free(centres); free(data); return fail("out of memory", FDB_ERR_OOM); }
  rs = seed;
  for (i = 0; i < clusters * dim; i++) centres[i] = (float)(uni() * 20.0 - 10.0);
  /* each stream has its own generator state, derived from seed and stream */
  rs = seed ^ (0xD1B54A32D192ED03ULL * (stream + 1));
  for (i = 0; i < n; i++) {
    c = (stream == 0) ? i % clusters : next_u64() % clusters;
    for (d = 0; d < dim; d++) data[i * dim + d] = (float)(centres[c * dim + d] + noise() * spread);
  }
  if ((s = tio_prepare_output_dir(out)) != FDB_OK) { free(centres); free(data); return fail(out, s); }
  s = tio_write_fvecs(out, name, data, (size_t)n, (uint32_t)dim);
  free(centres);
  free(data);
  if (s != FDB_OK) return fail(name, s);
  printf("fdb-gen: wrote %s/%s (%llu vectors, dim %llu, %llu clusters, spread %.3f, seed %llu, stream %llu)\n",
         out, name, (unsigned long long)n, (unsigned long long)dim, (unsigned long long)clusters, spread,
         (unsigned long long)seed, (unsigned long long)stream);
  return 0;
}

static int cmd_demo2d(int argc, char **argv) {
  enum { PER = 36, NC = 5, BRIDGE = 20, N = PER * NC + BRIDGE };
  static const float cx[NC] = {-6.0f, 6.0f, 0.0f, -6.0f, 6.0f}, cy[NC] = {-5.0f, -5.0f, 7.0f, 6.0f, 6.0f};
  float data[N * 2];
  char labels[N * 32], *p = labels;
  const char *out = arg_str(argc, argv, "--out", NULL);
  uint64_t seed;
  int i, c;
  FdbStatus s;
  if (!arg_u64(argc, argv, "--seed", 7, &seed) || out == NULL) {
    fprintf(stderr, "usage: fdb-gen demo2d [--seed X] --out DIR\n");
    return 2;
  }
  rs = seed;
  for (c = 0; c < NC; c++)
    for (i = 0; i < PER; i++) {
      int k = c * PER + i;
      data[2 * k] = (float)(cx[c] + noise() * 0.8);
      data[2 * k + 1] = (float)(cy[c] + noise() * 0.8);
      p += sprintf(p, "%d cluster%d\n", k + 1, c);
    }
  for (i = 0; i < BRIDGE; i++) { /* evenly along the segment from cluster 0 to 1 */
    int k = NC * PER + i;
    double t = (i + 1.0) / (BRIDGE + 1.0);
    data[2 * k] = (float)(cx[0] + t * (cx[1] - cx[0]) + noise() * 0.3);
    data[2 * k + 1] = (float)(cy[0] + t * (cy[1] - cy[0]) + noise() * 0.3);
    p += sprintf(p, "%d bridge\n", k + 1);
  }
  if ((s = tio_prepare_output_dir(out)) != FDB_OK) return fail(out, s);
  if ((s = tio_write_fvecs(out, "demo2d.fvecs", data, N, 2)) != FDB_OK) return fail("demo2d.fvecs", s);
  if ((s = tio_write_raw(out, "demo2d_labels.txt", labels, (size_t)(p - labels))) != FDB_OK)
    return fail("demo2d_labels.txt", s);
  printf("fdb-gen: wrote %s/demo2d.fvecs (%d points: 5 clusters of %d + %d bridge, seed %llu) and demo2d_labels.txt (line k = record id k)\n",
         out, N, PER, BRIDGE, (unsigned long long)seed);
  return 0;
}

static const char *const NOTES[] = {
    "buy milk eggs and bread", "buy bread and coffee beans", "call the dentist about the appointment",
    "dentist appointment moved to friday", "meeting with the design team on tuesday",
    "design review meeting notes", "pay the electricity bill", "electricity bill is due next week",
    "book train tickets to mysore", "train tickets booked for saturday", "return library books",
    "library books are overdue", "water the plants on the balcony", "repot the balcony plants",
    "submit the data structures assignment", "data structures lab on heaps and graphs",
    "revise graph search for the viva", "heap and hash table practice problems",
    "fix the bicycle brake", "bicycle tyre needs air", "birthday gift for amma",
    "order cake for the birthday", "renew the passport", "passport photos for renewal",
    "clean the laptop keyboard", "laptop battery replacement", "plan weekend trek to nandi hills",
    "trek gear checklist for the weekend", "send the project report to kirtan", "project report draft review"};
#define N_NOTES (sizeof NOTES / sizeof NOTES[0])

static int cmd_notes(int argc, char **argv) {
  uint64_t dim;
  const char *out = arg_str(argc, argv, "--out", NULL);
  float *data;
  char text[N_NOTES * 64], *p = text;
  size_t i;
  FdbStatus s;
  if (!arg_u64(argc, argv, "--dim", 64, &dim) || dim < 4 || dim > 4096 || out == NULL) {
    fprintf(stderr, "usage: fdb-gen notes [--dim D] --out DIR\n");
    return 2;
  }
  data = (float *)calloc(N_NOTES * dim, sizeof(float));
  if (data == NULL) return fail("out of memory", FDB_ERR_OOM);
  for (i = 0; i < N_NOTES; i++) {
    const char *w = NOTES[i];
    double norm = 0;
    size_t d;
    while (*w) { /* feature hashing: each word adds +-1 at a hashed index */
      uint64_t h = 1469598103934665603ULL;
      int len = 0;
      while (*w == ' ') w++;
      while (w[len] && w[len] != ' ') { h ^= (unsigned char)w[len]; h *= 1099511628211ULL; len++; }
      if (len > 0) data[i * dim + (h % dim)] += (h >> 63) ? -1.0f : 1.0f;
      w += len;
    }
    for (d = 0; d < dim; d++) norm += (double)data[i * dim + d] * data[i * dim + d];
    if (norm > 0)
      for (d = 0; d < dim; d++) data[i * dim + d] = (float)(data[i * dim + d] / sqrt(norm));
    p += sprintf(p, "%zu\t%s\n", i + 1, NOTES[i]);
  }
  if ((s = tio_prepare_output_dir(out)) != FDB_OK) { free(data); return fail(out, s); }
  s = tio_write_fvecs(out, "notes.fvecs", data, N_NOTES, (uint32_t)dim);
  free(data);
  if (s != FDB_OK) return fail("notes.fvecs", s);
  if ((s = tio_write_raw(out, "notes.txt", text, (size_t)(p - text))) != FDB_OK) return fail("notes.txt", s);
  printf("fdb-gen: wrote %s/notes.fvecs (%zu notes, dim %llu, lexical feature hashing) and notes.txt\n", out,
         (size_t)N_NOTES, (unsigned long long)dim);
  return 0;
}

static int cmd_fixture(int argc, char **argv) {
  const char *in = arg_str(argc, argv, "--in", NULL), *out = arg_str(argc, argv, "--out", NULL),
             *name = arg_str(argc, argv, "--name", NULL);
  uint64_t idx;
  float *data;
  size_t n, j;
  uint32_t dim;
  unsigned char *b;
  FdbStatus s;
  if (!arg_u64(argc, argv, "--index", 0, &idx) || in == NULL || out == NULL || name == NULL) {
    fprintf(stderr, "usage: fdb-gen fixture --in PATH.fvecs --index I --out DIR --name NAME.bin\n");
    return 2;
  }
  if ((s = tio_read_fvecs(in, &data, &n, &dim)) != FDB_OK) return fail(in, s);
  if (idx >= n) { free(data); fprintf(stderr, "fdb-gen: index %llu >= %zu records\n", (unsigned long long)idx, n); return 2; }
  b = (unsigned char *)malloc((size_t)dim * 4);
  if (b == NULL) { free(data); return fail("out of memory", FDB_ERR_OOM); }
  for (j = 0; j < dim; j++) tio_put_f32(b + 4 * j, data[idx * dim + j]);
  s = tio_prepare_output_dir(out);
  if (s == FDB_OK) s = tio_write_raw(out, name, b, (size_t)dim * 4);
  free(b);
  free(data);
  if (s != FDB_OK) return fail(name, s);
  printf("fdb-gen: wrote %s/%s (%u bytes: record index %llu of %s)\n", out, name, dim * 4,
         (unsigned long long)idx, in);
  return 0;
}

static int cmd_sum(int argc, char **argv) {
  uint64_t h;
  FdbStatus s;
  if (argc < 3) { fprintf(stderr, "usage: fdb-gen sum PATH\n"); return 2; }
  if ((s = tio_file_fnv(argv[2], &h)) != FDB_OK) return fail(argv[2], s);
  printf("%016llx  %s\n", (unsigned long long)h, argv[2]);
  return 0;
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "vec") == 0) return cmd_vec(argc, argv);
  if (argc >= 2 && strcmp(argv[1], "demo2d") == 0) return cmd_demo2d(argc, argv);
  if (argc >= 2 && strcmp(argv[1], "notes") == 0) return cmd_notes(argc, argv);
  if (argc >= 2 && strcmp(argv[1], "fixture") == 0) return cmd_fixture(argc, argv);
  if (argc >= 2 && strcmp(argv[1], "sum") == 0) return cmd_sum(argc, argv);
  fprintf(stderr, "usage: fdb-gen vec|demo2d|notes|fixture|sum ... (see the comment at the top of tools/fdb_gen.c)\n");
  return 2;
}
