/*
 * fdb_svg.c - program `fdb-svg`: a picture of the graph before and after
 * a release-mode delete (Friend B, stop B6, stretch).
 *
 *   fdb-svg --data PATH.fvecs --delete ID[,ID,...] [--mode repair|rebuild]
 *           --out DIR --name NAME.svg [--M 16] [--efc 100] [--efs 64]
 *
 * Only for 2-D data (e.g. fdb-gen demo2d). Record i of the file gets ID
 * i + 1, as `fdb build` does. Everything happens in memory (no database
 * folder): build the graph, remember its edges, delete the records with
 * the chosen mode through fdb_delete, and draw two panels side by side:
 *
 *   left  "before": every record and every edge of the fresh build; the
 *                   records about to be deleted are circled in red
 *   right "after":  the surviving records; edges kept are grey, edges the
 *                   repair (or rebuild) ADDED are orange, edges that
 *                   DISAPPEARED are dashed light red; each deleted record is
 *                   a red cross at its old position
 *
 * The cross is drawn from the INPUT FILE's coordinates, not from the
 * engine: after the delete the engine no longer has them (the slot is
 * zeroed), which is the point of the picture.
 *
 * The picture shows edges as straight lines; the graph is directed, so a
 * pair u->v and v->u is drawn once. It prints the edge counts too, so the
 * "repair changes few edges, rebuild changes many" story has numbers.
 * Written through fdb_path_open_output into an OUTPUT folder (rule R7).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdb.h"
#include "fdb_internal.h"
#include "fdb_path.h"
#include "tool_io.h"

#define PANEL 520.0   /* panel size in SVG units */
#define MARGIN 30.0
#define MAX_DEL 64

static const char *arg(int argc, char **argv, const char *key, const char *def) {
  int i;
  for (i = 1; i + 1 < argc; i++)
    if (strcmp(argv[i], key) == 0) return argv[i + 1];
  return def;
}

static int usage(void) {
  fputs("usage: fdb-svg --data PATH.fvecs --delete ID[,ID,...] [--mode repair|rebuild]\n"
        "               --out DIR --name NAME.svg [--M 16] [--efc 100] [--efs 64]\n", stderr);
  return 2;
}

/* an edge set as an n*n bit matrix would be too big for large n; the demo
 * set is small, so a sorted array of (u << 32 | v) keys is enough */
static int key_cmp(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

static uint64_t *edge_keys(const Fdb *db, size_t *n) {
  size_t total = 0, k = 0;
  uint32_t u, i;
  uint64_t *keys;
  for (u = 0; u < db->n_nodes; u++) total += db->nodes[u].out.len;
  keys = (uint64_t *)malloc(total * sizeof *keys + 1);
  if (keys == NULL) return NULL;
  for (u = 0; u < db->n_nodes; u++)
    for (i = 0; i < db->nodes[u].out.len; i++) keys[k++] = ((uint64_t)u << 32) | db->nodes[u].out.items[i];
  qsort(keys, total, sizeof *keys, key_cmp);
  *n = total;
  return keys;
}

static int has_key(const uint64_t *keys, size_t n, uint64_t key) {
  return bsearch(&key, keys, n, sizeof *keys, key_cmp) != NULL;
}

typedef struct {
  float minx, maxx, miny, maxy;
} Box;

static double sx(const Box *b, double x, double off) {
  double w = b->maxx - b->minx;
  return off + MARGIN + (w > 0 ? (x - b->minx) / w : 0.5) * (PANEL - 2 * MARGIN);
}
static double sy(const Box *b, double y) { /* SVG y grows downwards */
  double h = b->maxy - b->miny;
  return 60.0 + MARGIN + (h > 0 ? (b->maxy - y) / h : 0.5) * (PANEL - 2 * MARGIN);
}

/* draw u-v once per unordered pair: skip v->u when u->v exists and u > v */
static int draw_this(const uint64_t *keys, size_t n, uint32_t u, uint32_t v) {
  return !(u > v && has_key(keys, n, ((uint64_t)v << 32) | u));
}

int main(int argc, char **argv) {
  const char *dpath = arg(argc, argv, "--data", NULL), *dels = arg(argc, argv, "--delete", NULL);
  const char *mode_s = arg(argc, argv, "--mode", "repair"), *out = arg(argc, argv, "--out", NULL);
  const char *name = arg(argc, argv, "--name", NULL);
  FdbDeleteMode mode;
  FdbOptions o;
  Fdb *db = NULL;
  float *data = NULL;
  size_t n, nb = 0, na = 0, i, added = 0, removed = 0, kept = 0;
  uint32_t dim, u, del_node[MAX_DEL];
  FdbId del_id[MAX_DEL];
  int n_del = 0, rc = 1;
  uint64_t *before = NULL, *after = NULL;
  unsigned char *dead = NULL;
  Box b;
  FILE *f = NULL;
  FdbStatus s;
  char list[512], *tok;

  if (!dpath || !dels || !out || !name) return usage();
  if (strcmp(mode_s, "repair") == 0) mode = FDB_DEL_REPAIR;
  else if (strcmp(mode_s, "rebuild") == 0) mode = FDB_DEL_REBUILD;
  else return usage();
  if ((s = tio_read_fvecs(dpath, &data, &n, &dim)) != FDB_OK) {
    fprintf(stderr, "fdb-svg: %s: %s\n", dpath, fdb_status_name(s));
    return 1;
  }
  if (dim != 2) {
    fprintf(stderr, "fdb-svg: the picture needs 2-D data (this file has dim %u); try fdb-gen demo2d\n", dim);
    free(data);
    return 2;
  }
  if (strlen(dels) >= sizeof list) { free(data); return usage(); }
  strcpy(list, dels);
  for (tok = strtok(list, ","); tok && n_del < MAX_DEL; tok = strtok(NULL, ",")) {
    char *end;
    unsigned long long id = strtoull(tok, &end, 10);
    if (*tok == '\0' || *end != '\0' || id == 0 || id > n) {
      fprintf(stderr, "fdb-svg: bad ID '%s' (IDs are 1..%zu)\n", tok, n);
      free(data);
      return 2;
    }
    del_id[n_del] = (FdbId)id;
    del_node[n_del] = (uint32_t)(id - 1);
    n_del++;
  }

  /* build the graph exactly as `fdb build` does */
  memset(&o, 0, sizeof o);
  o.dim = 2;
  o.M = (uint32_t)strtoul(arg(argc, argv, "--M", "16"), NULL, 10);
  o.ef_construction = (uint32_t)strtoul(arg(argc, argv, "--efc", "100"), NULL, 10);
  o.ef_search = (uint32_t)strtoul(arg(argc, argv, "--efs", "64"), NULL, 10);
  if ((s = fdb_create(&o, &db)) != FDB_OK) { fprintf(stderr, "fdb-svg: create: %s\n", fdb_status_name(s)); goto done; }
  for (i = 0; i < n; i++)
    if ((s = fdb_insert(db, (FdbId)(i + 1), data + 2 * i)) != FDB_OK) {
      fprintf(stderr, "fdb-svg: insert: %s\n", fdb_status_name(s));
      goto done;
    }
  if ((before = edge_keys(db, &nb)) == NULL) goto done;

  /* the deletes, through the real coordinator */
  for (i = 0; i < (size_t)n_del; i++)
    if ((s = fdb_delete(db, del_id[i], mode)) != FDB_OK) {
      fprintf(stderr, "fdb-svg: delete %llu: %s\n", (unsigned long long)del_id[i], fdb_status_name(s));
      goto done;
    }
  if ((after = edge_keys(db, &na)) == NULL) goto done;
  dead = (unsigned char *)calloc(n, 1);
  if (dead == NULL) goto done;
  for (i = 0; i < (size_t)n_del; i++) dead[del_node[i]] = 1;

  /* bounding box of the input points (both panels use the same scale) */
  b.minx = b.maxx = data[0];
  b.miny = b.maxy = data[1];
  for (i = 0; i < n; i++) {
    if (data[2 * i] < b.minx) b.minx = data[2 * i];
    if (data[2 * i] > b.maxx) b.maxx = data[2 * i];
    if (data[2 * i + 1] < b.miny) b.miny = data[2 * i + 1];
    if (data[2 * i + 1] > b.maxy) b.maxy = data[2 * i + 1];
  }

  for (i = 0; i < nb; i++) {
    if (has_key(after, na, before[i])) kept++;
    else removed++;
  }
  for (i = 0; i < na; i++)
    if (!has_key(before, nb, after[i])) added++;

  if ((s = tio_prepare_output_dir(out)) != FDB_OK) { fprintf(stderr, "fdb-svg: %s: %s\n", out, fdb_status_name(s)); goto done; }
  f = fdb_path_open_output(out, name, "wb", &s);
  if (f == NULL) { fprintf(stderr, "fdb-svg: %s/%s: %s\n", out, name, fdb_status_name(s)); goto done; }

  fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %.0f %.0f\" font-family=\"sans-serif\">\n",
          2 * PANEL + 20, PANEL + 150);
  fprintf(f, "<rect width=\"100%%\" height=\"100%%\" fill=\"#ffffff\"/>\n");
  fprintf(f, "<text x=\"20\" y=\"30\" font-size=\"18\" font-weight=\"bold\">ForgetDB: the graph before and after a %s delete of %d record%s</text>\n",
          mode_s, n_del, n_del == 1 ? "" : "s");
  fprintf(f, "<text x=\"20\" y=\"50\" font-size=\"12\" fill=\"#555\">%zu records, M %u, efC %u (single-layer proximity graph). "
             "Edges are directed; a pair u-&gt;v and v-&gt;u is drawn as one line.</text>\n",
          n, o.M, o.ef_construction);

  /* left panel: before */
  fprintf(f, "<g><rect x=\"0\" y=\"60\" width=\"%.0f\" height=\"%.0f\" fill=\"none\" stroke=\"#ccc\"/>\n", PANEL, PANEL);
  fprintf(f, "<text x=\"10\" y=\"80\" font-size=\"14\" font-weight=\"bold\">Before</text>\n");
  for (i = 0; i < nb; i++) {
    uint32_t a = (uint32_t)(before[i] >> 32), c = (uint32_t)before[i];
    if (!draw_this(before, nb, a, c)) continue;
    fprintf(f, "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#b8b8b8\" stroke-width=\"0.6\"/>\n",
            sx(&b, data[2 * a], 0), sy(&b, data[2 * a + 1]), sx(&b, data[2 * c], 0), sy(&b, data[2 * c + 1]));
  }
  for (u = 0; u < n; u++)
    fprintf(f, "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"2.6\" fill=\"#2f5d8a\"/>\n", sx(&b, data[2 * u], 0), sy(&b, data[2 * u + 1]));
  for (i = 0; i < (size_t)n_del; i++)
    fprintf(f, "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"7\" fill=\"none\" stroke=\"#d62728\" stroke-width=\"2\"/>\n",
            sx(&b, data[2 * del_node[i]], 0), sy(&b, data[2 * del_node[i] + 1]));
  fprintf(f, "</g>\n");

  /* right panel: after */
  {
    double off = PANEL + 20;
    fprintf(f, "<g><rect x=\"%.0f\" y=\"60\" width=\"%.0f\" height=\"%.0f\" fill=\"none\" stroke=\"#ccc\"/>\n", off, PANEL, PANEL);
    fprintf(f, "<text x=\"%.0f\" y=\"80\" font-size=\"14\" font-weight=\"bold\">After (%s)</text>\n", off + 10, mode_s);
    /* disappeared edges first, underneath */
    for (i = 0; i < nb; i++) {
      uint32_t a = (uint32_t)(before[i] >> 32), c = (uint32_t)before[i];
      if (has_key(after, na, before[i]) || !draw_this(before, nb, a, c)) continue;
      fprintf(f, "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#f2a0a0\" stroke-width=\"0.9\" stroke-dasharray=\"3,3\"/>\n",
              sx(&b, data[2 * a], off), sy(&b, data[2 * a + 1]), sx(&b, data[2 * c], off), sy(&b, data[2 * c + 1]));
    }
    for (i = 0; i < na; i++) {
      uint32_t a = (uint32_t)(after[i] >> 32), c = (uint32_t)after[i];
      int is_new = !has_key(before, nb, after[i]);
      if (!draw_this(after, na, a, c)) continue;
      fprintf(f, "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" stroke-width=\"%s\"/>\n",
              sx(&b, data[2 * a], off), sy(&b, data[2 * a + 1]), sx(&b, data[2 * c], off), sy(&b, data[2 * c + 1]),
              is_new ? "#ff7f0e" : "#b8b8b8", is_new ? "2.2" : "0.6");
    }
    for (u = 0; u < n; u++)
      if (!dead[u])
        fprintf(f, "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"2.6\" fill=\"#2f5d8a\"/>\n", sx(&b, data[2 * u], off), sy(&b, data[2 * u + 1]));
    for (i = 0; i < (size_t)n_del; i++) {
      double x = sx(&b, data[2 * del_node[i]], off), y = sy(&b, data[2 * del_node[i] + 1]);
      fprintf(f, "<path d=\"M%.1f %.1f L%.1f %.1f M%.1f %.1f L%.1f %.1f\" stroke=\"#d62728\" stroke-width=\"2.5\"/>\n",
              x - 6, y - 6, x + 6, y + 6, x - 6, y + 6, x + 6, y - 6);
    }
    fprintf(f, "</g>\n");
  }

  /* legend and counts */
  {
    double y = PANEL + 85;
    fprintf(f, "<g font-size=\"13\">\n");
    fprintf(f, "<circle cx=\"25\" cy=\"%.0f\" r=\"7\" fill=\"none\" stroke=\"#d62728\" stroke-width=\"2\"/><text x=\"40\" y=\"%.0f\">record to delete</text>\n", y, y + 4);
    fprintf(f, "<path d=\"M190 %.0f L202 %.0f M190 %.0f L202 %.0f\" stroke=\"#d62728\" stroke-width=\"2.5\"/><text x=\"212\" y=\"%.0f\">deleted (drawn from the input file: the engine no longer has it)</text>\n",
            y - 6, y + 6, y + 6, y - 6, y + 4);
    fprintf(f, "<line x1=\"18\" y1=\"%.0f\" x2=\"38\" y2=\"%.0f\" stroke=\"#b8b8b8\" stroke-width=\"1.5\"/><text x=\"45\" y=\"%.0f\">edge kept (%zu)</text>\n",
            y + 25, y + 25, y + 29, kept);
    fprintf(f, "<line x1=\"190\" y1=\"%.0f\" x2=\"210\" y2=\"%.0f\" stroke=\"#ff7f0e\" stroke-width=\"2.5\"/><text x=\"217\" y=\"%.0f\">edge added by %s (%zu)</text>\n",
            y + 25, y + 25, y + 29, mode_s, added);
    fprintf(f, "<line x1=\"470\" y1=\"%.0f\" x2=\"490\" y2=\"%.0f\" stroke=\"#f2a0a0\" stroke-width=\"1.5\" stroke-dasharray=\"3,3\"/><text x=\"497\" y=\"%.0f\">edge removed (%zu)</text>\n",
            y + 25, y + 25, y + 29, removed);
    fprintf(f, "<text x=\"18\" y=\"%.0f\" fill=\"#555\">Counts are directed edges: %zu before, %zu after. Deleted ID%s:", y + 54, nb, na,
            n_del == 1 ? "" : "s");
    for (i = 0; i < (size_t)n_del; i++) fprintf(f, " %llu", (unsigned long long)del_id[i]);
    fprintf(f, ".</text>\n</g>\n</svg>\n");
  }
  if (ferror(f)) { fprintf(stderr, "fdb-svg: write error\n"); goto done; }
  s = fdb_path_close(f);
  f = NULL;
  if (s != FDB_OK) { fprintf(stderr, "fdb-svg: close: %s\n", fdb_status_name(s)); goto done; }
  printf("fdb-svg: wrote %s/%s (%s, %d deleted): directed edges before %zu, after %zu; kept %zu, added %zu, removed %zu\n",
         out, name, mode_s, n_del, nb, na, kept, added, removed);
  rc = 0;

done:
  if (f) (void)fdb_path_close(f);
  fdb_close(db);
  free(data);
  free(before);
  free(after);
  free(dead);
  return rc;
}
