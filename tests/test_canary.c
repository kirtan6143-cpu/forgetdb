/* test_canary.c - files beside the database folder are never touched (K).
 * Gate G5, check V5, rule R1 to R3, R6, R7.
 *
 * Layout inside build/tmp/fdbt_canary_XXXXXX/:
 *   canary_secret.txt, canary_doc.bin   files that must stay byte-identical
 *   personal/                           an unmarked folder with a file in it
 *   db/                                 a marked database folder
 * Then every attack we can think of is aimed at the canaries through the
 * safety layer, plus 2,000 random names, plus a normal engine workload.
 * Afterwards the canaries are unchanged and nothing new appeared outside db/. */
#include "test_util.h"

#include "fdb_path.h"
#include "gen_clusters.h"
#include "stub_status.h"

static unsigned long checksum(const char *path, size_t *len) {
  size_t n, i;
  unsigned char *b = tu_read_file(path, &n);
  unsigned long h = 5381;
  *len = n;
  if (b == NULL) return 0;
  for (i = 0; i < n; i++) h = h * 33u + b[i];
  free(b);
  return h;
}

static size_t count_entries(const char *dir) {
  DIR *d = opendir(dir);
  struct dirent *e;
  size_t n = 0;
  if (d == NULL) return 0;
  while ((e = readdir(d)) != NULL)
    if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) n++;
  closedir(d);
  return n;
}

/* every name in db/ must be an allowlisted database name or our own symlink */
static int db_dir_only_allowlisted(const char *db) {
  DIR *d = opendir(db);
  struct dirent *e;
  int ok = 1;
  if (d == NULL) return 0;
  while ((e = readdir(d)) != NULL) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    if (!fdb_path_is_db_name(e->d_name)) {
      fprintf(stderr, "  unexpected file in db/: %s\n", e->d_name);
      ok = 0;
    }
  }
  closedir(d);
  return ok;
}

int main(void) {
  char tmp[256], db[256], personal[256], c1[384], c2[384], c3[384], abs1[4096], linkp[384], p[512];
  unsigned long h1, h2, h3;
  size_t l1, l2, l3, n, top_before, personal_before, i;
  FdbStatus st;
  FILE *f;
  TuRng r = {123456};

  tu_mkdtemp("canary", tmp);
  snprintf(c1, sizeof c1, "%s/canary_secret.txt", tmp);
  snprintf(c2, sizeof c2, "%s/canary_doc.bin", tmp);
  tu_write_file(c1, "PRIVATE: bank details of a real person (fake)\n", 46);
  {
    unsigned char blob[4096];
    for (i = 0; i < sizeof blob; i++) blob[i] = (unsigned char)tu_next(&r);
    tu_write_file(c2, blob, sizeof blob);
  }
  tu_mkdir_in(tmp, "personal", personal);
  snprintf(c3, sizeof c3, "%s/photo.txt", personal);
  tu_write_file(c3, "family photo (fake)\n", 20);
  tu_mkdir_in(tmp, "db", db);
  CHECK_STATUS(fdb_path_mark_empty_dir(db, FDB_DIR_DATABASE), FDB_OK);
  h1 = checksum(c1, &l1);
  h2 = checksum(c2, &l2);
  h3 = checksum(c3, &l3);
  REQUIRE(realpath(c1, abs1) != NULL);
  top_before = count_entries(tmp);
  personal_before = count_entries(personal);

  /* 1. names that try to climb out of db/ */
  {
    static const char *const evil[] = {
        "../canary_secret.txt", "..", "../personal/photo.txt", "./../canary_doc.bin",
        "personal/photo.txt", "/etc/passwd", "~/Documents", "*", "vectors.bin/../../x",
        "..\\canary_secret.txt", "", "FDB_MARKER.tmp", NULL};
    for (i = 0; evil[i] != NULL; i++) {
      CHECK(fdb_path_open_db(db, evil[i], "wb", &st) == NULL);
      CHECK(fdb_path_open_db(db, evil[i], "ab", &st) == NULL);
      CHECK(fdb_path_open_db(db, evil[i], "r+b", &st) == NULL);
      CHECK(fdb_path_open_output(db, evil[i], "wb", &st) == NULL);
      CHECK(fdb_path_remove_db_file(db, evil[i]) != FDB_OK);
      CHECK(fdb_path_replace_db_file(db, evil[i]) != FDB_OK);
    }
    CHECK(fdb_path_open_db(db, abs1, "wb", &st) == NULL);
    CHECK(fdb_path_remove_db_file(db, abs1) != FDB_OK);
  }

  /* 2. pointing the database folder itself at the canary area */
  CHECK(fdb_path_open_db(tmp, "vectors.bin", "wb", &st) == NULL);       /* unmarked parent */
  CHECK(fdb_path_open_db(personal, "vectors.bin", "wb", &st) == NULL);  /* unmarked folder */
  CHECK(fdb_path_open_output(personal, "photo.txt", "wb", &st) == NULL);
  CHECK(fdb_path_open_output(tmp, "canary_secret.txt", "wb", &st) == NULL);
  CHECK_STATUS(fdb_path_mark_empty_dir(personal, FDB_DIR_DATABASE), FDB_ERR_PATH_REJECTED); /* not empty */
  CHECK_STATUS(fdb_path_mark_empty_dir(personal, FDB_DIR_OUTPUT), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_create_dir(personal, FDB_DIR_DATABASE), FDB_ERR_PATH_REJECTED);     /* exists */
  CHECK_STATUS(fdb_path_create_dir(c1, FDB_DIR_DATABASE), FDB_ERR_PATH_REJECTED);           /* a file */
  CHECK_STATUS(fdb_path_remove_db_file(personal, "vectors.bin"), FDB_ERR_PATH_REJECTED);

  /* 3. a symlink planted inside db/ that points at a canary */
  snprintf(linkp, sizeof linkp, "%s/edges.bin", db);
  tu_symlink("../canary_secret.txt", linkp);
  CHECK(fdb_path_open_db(db, "edges.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "edges.bin", "ab", &st) == NULL);
  CHECK(fdb_path_open_db(db, "edges.bin", "r+b", &st) == NULL);
  CHECK_STATUS(fdb_path_remove_db_file(db, "edges.bin"), FDB_ERR_PATH_REJECTED);
  /* replacing the symlink's target via rename of a .tmp is refused too */
  f = fdb_path_open_db(db, "edges.bin.tmp", "wb", &st);
  CHECK(f != NULL);
  if (f) { fputs("x", f); fdb_path_close(f); }
  CHECK_STATUS(fdb_path_replace_db_file(db, "edges.bin"), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_remove_db_file(db, "edges.bin.tmp"), FDB_OK);

  /* 4. a symlinked database folder pointing at the personal folder */
  snprintf(p, sizeof p, "%s/dblink", tmp);
  tu_symlink("personal", p);
  CHECK(fdb_path_open_db(p, "vectors.bin", "wb", &st) == NULL);
  CHECK_STATUS(fdb_path_mark_empty_dir(p, FDB_DIR_DATABASE), FDB_ERR_PATH_REJECTED);
  snprintf(p, sizeof p, "%s/dblink/.", tmp); /* "link/." must not get through either */
  CHECK(fdb_path_open_db(p, "vectors.bin", "wb", &st) == NULL);
  CHECK_STATUS(fdb_path_mark_empty_dir(p, FDB_DIR_DATABASE), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_remove_db_file(p, "photo.txt"), FDB_ERR_PATH_REJECTED);

  /* 5. 2,000 random names: either refused, or the file lands inside db/
   * under an allowlisted name (checked at the end) */
  for (i = 0; i < 2000; i++) {
    static const char alphabet[] = "abcdefgFDB_MARKER.vtorsinbx/\\-~*?. \t";
    char name[24];
    size_t len = (size_t)tu_below(&r, 20) + 1, j;
    for (j = 0; j < len; j++) name[j] = alphabet[tu_below(&r, sizeof alphabet - 1)];
    name[len] = '\0';
    f = fdb_path_open_db(db, name, (i % 2) ? "wb" : "ab", &st);
    if (f != NULL) {
      CHECK(fdb_path_is_db_name(name));
      fdb_path_close(f);
    }
    (void)fdb_path_remove_db_file(db, name);
  }

  /* 6. a normal in-memory engine workload (create, insert, search, delete) */
  {
    FdbOptions o = tu_opts(8);
    Fdb *fdb = NULL;
    float *data = gen_clusters(9, 0, 300, 8, 4, 2.0f);
    Hit h[10];
    REQUIRE(data != NULL);
    REQUIRE(fdb_create(&o, &fdb) == FDB_OK);
    for (i = 0; i < 300; i++) CHECK_STATUS(fdb_insert(fdb, (FdbId)i, data + i * 8), FDB_OK);
    for (i = 0; i < 300; i += 3) CHECK_STATUS(fdb_delete(fdb, (FdbId)i, FDB_DEL_SOFT), FDB_OK);
    CHECK_STATUS(fdb_search(fdb, data, 10, h, &n), FDB_OK);
#if FDB_IMPL_SAVE_OPEN
    /* Once save exists it may succeed, or refuse because db/ holds the
     * planted edges.bin symlink. Either way it may only touch allowlisted
     * names inside db/ (checked below) and never anything beside it. */
    (void)fdb_save(fdb, db);
#else
    CHECK_STATUS(fdb_save(fdb, db), FDB_ERR_UNIMPLEMENTED); /* Part 1: stub */
#endif
    fdb_close(fdb);
    free(data);
  }

  /* the canaries are byte-identical and nothing new appeared beside db/ */
  CHECK(checksum(c1, &n) == h1 && n == l1);
  CHECK(checksum(c2, &n) == h2 && n == l2);
  CHECK(checksum(c3, &n) == h3 && n == l3);
  CHECK(count_entries(tmp) == top_before + 1); /* + the dblink symlink we made ourselves */
  CHECK(count_entries(personal) == personal_before);
  CHECK(db_dir_only_allowlisted(db));
  CHECK(fdb_path_has_marker(db, FDB_DIR_DATABASE));
  printf("canaries unchanged after the attack names, a planted symlink, a symlinked folder,\n"
         "2000 random names and an engine workload\n");

  tu_rmtree(tmp);
  return tu_finish("test_canary");
}
