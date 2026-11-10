/* test_path_guard.c - the safety layer refuses every bad path (K).
 * Covers rules R1, R2, R6, R7 of docs/ARCHITECTURE.md section 9, including
 * the holes found in the independent review: "link/." folders, folders
 * created directly under "/", hard-linked files, outputs named like engine
 * files, database and output folders mixed up, and an unset $HOME. */
#include "test_util.h"

#include <pwd.h>

#include "fdb_path.h"

#define DBK FDB_DIR_DATABASE
#define OUTK FDB_DIR_OUTPUT

static void test_names(void) {
  /* plain names */
  CHECK(fdb_path_is_plain_name("vectors.bin"));
  CHECK(fdb_path_is_plain_name("run_01-a.csv"));
  CHECK(!fdb_path_is_plain_name(NULL));
  CHECK(!fdb_path_is_plain_name(""));
  CHECK(!fdb_path_is_plain_name(".."));
  CHECK(!fdb_path_is_plain_name("."));
  CHECK(!fdb_path_is_plain_name("a/b"));
  CHECK(!fdb_path_is_plain_name("/etc/passwd"));
  CHECK(!fdb_path_is_plain_name("../vectors.bin"));
  CHECK(!fdb_path_is_plain_name("a..b"));
  CHECK(!fdb_path_is_plain_name(".hidden"));
  CHECK(!fdb_path_is_plain_name("-rf"));
  CHECK(!fdb_path_is_plain_name("a b"));
  CHECK(!fdb_path_is_plain_name("a\\b"));
  CHECK(!fdb_path_is_plain_name("~"));
  CHECK(!fdb_path_is_plain_name("x\n"));
  {
    char longname[200];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = '\0';
    CHECK(!fdb_path_is_plain_name(longname));
  }
  /* database allowlist */
  CHECK(fdb_path_is_db_name("FDB_MARKER"));
  CHECK(fdb_path_is_db_name("meta.bin"));
  CHECK(fdb_path_is_db_name("vectors.bin"));
  CHECK(fdb_path_is_db_name("nodes.bin"));
  CHECK(fdb_path_is_db_name("edges.bin"));
  CHECK(fdb_path_is_db_name("pending.bin"));
  CHECK(fdb_path_is_db_name("events.bin"));
  CHECK(fdb_path_is_db_name("payloads.bin"));
  CHECK(fdb_path_is_db_name("vectors.bin.tmp"));
  CHECK(!fdb_path_is_db_name("FDB_MARKER.tmp"));
  CHECK(!fdb_path_is_db_name("vectors.bin.tmp.tmp"));
  CHECK(!fdb_path_is_db_name("other.bin"));
  CHECK(!fdb_path_is_db_name("notes.txt"));
  /* output names: allowed extensions, never an engine file name */
  CHECK(fdb_path_is_output_name("bench.csv"));
  CHECK(fdb_path_is_output_name("set.fvecs"));
  CHECK(fdb_path_is_output_name("graph.svg"));
  CHECK(fdb_path_is_output_name("log.txt"));
  CHECK(fdb_path_is_output_name("raw.bin"));
  CHECK(!fdb_path_is_output_name("vectors.bin"));
  CHECK(!fdb_path_is_output_name("meta.bin"));
  CHECK(!fdb_path_is_output_name("FDB_MARKER"));
  CHECK(!fdb_path_is_output_name("csv"));
  CHECK(!fdb_path_is_output_name("run.sh"));
  CHECK(!fdb_path_is_output_name("evil.exe"));
  CHECK(!fdb_path_is_output_name("a.csv/b"));
}

static void test_dirs(const char *tmp) {
  char res[FDB_PATH_CAP], sub[256], link[384], file[384], with_slash[512], fake_home[256];
  const char *old_home = getenv("HOME");
  char saved_home[FDB_PATH_CAP];
  struct passwd *pw;

  CHECK_STATUS(fdb_path_resolve_dir(tmp, res, sizeof res), FDB_OK);
  CHECK(res[0] == '/');
  snprintf(with_slash, sizeof with_slash, "%s/", tmp);
  CHECK_STATUS(fdb_path_resolve_dir(with_slash, res, sizeof res), FDB_OK);
  CHECK_STATUS(fdb_path_resolve_dir(".", res, sizeof res), FDB_OK); /* the repo root */

  CHECK_STATUS(fdb_path_resolve_dir("/", res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir("//", res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir("/.", res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir("", res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir(NULL, res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir("..", res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir("build/tmp/does_not_exist_xyz", res, sizeof res),
               FDB_ERR_PATH_REJECTED);

  /* a symlink to a folder is refused: plain, with "/", with "/." and "/./" */
  tu_mkdir_in(tmp, "real", sub);
  snprintf(link, sizeof link, "%s/link", tmp);
  tu_symlink("real", link);
  CHECK_STATUS(fdb_path_resolve_dir(link, res, sizeof res), FDB_ERR_PATH_REJECTED);
  snprintf(with_slash, sizeof with_slash, "%s/", link);
  CHECK_STATUS(fdb_path_resolve_dir(with_slash, res, sizeof res), FDB_ERR_PATH_REJECTED);
  snprintf(with_slash, sizeof with_slash, "%s/.", link);
  CHECK_STATUS(fdb_path_resolve_dir(with_slash, res, sizeof res), FDB_ERR_PATH_REJECTED);
  snprintf(with_slash, sizeof with_slash, "%s/./", link);
  CHECK_STATUS(fdb_path_resolve_dir(with_slash, res, sizeof res), FDB_ERR_PATH_REJECTED);
  snprintf(with_slash, sizeof with_slash, "%s/real/..", tmp);
  CHECK_STATUS(fdb_path_resolve_dir(with_slash, res, sizeof res), FDB_ERR_PATH_REJECTED);
  /* and nothing can be marked or written through "link/." */
  snprintf(with_slash, sizeof with_slash, "%s/.", link);
  CHECK_STATUS(fdb_path_mark_empty_dir(with_slash, DBK), FDB_ERR_PATH_REJECTED);
  {
    char p[600];
    snprintf(p, sizeof p, "%s/FDB_MARKER", sub);
    CHECK(!tu_exists(p));
  }

  /* a regular file is not a folder */
  snprintf(file, sizeof file, "%s/plain.txt", tmp);
  tu_write_file(file, "x", 1);
  CHECK_STATUS(fdb_path_resolve_dir(file, res, sizeof res), FDB_ERR_PATH_REJECTED);

  /* $HOME itself is refused */
  if (old_home != NULL) snprintf(saved_home, sizeof saved_home, "%s", old_home);
  tu_mkdir_in(tmp, "fakehome", fake_home);
  REQUIRE(setenv("HOME", fake_home, 1) == 0);
  CHECK_STATUS(fdb_path_resolve_dir(fake_home, res, sizeof res), FDB_ERR_PATH_REJECTED);
  /* with $HOME unset, the home folder from the password database is still refused */
  REQUIRE(unsetenv("HOME") == 0);
  pw = getpwuid(getuid());
  if (pw != NULL && pw->pw_dir != NULL && tu_exists(pw->pw_dir))
    CHECK_STATUS(fdb_path_resolve_dir(pw->pw_dir, res, sizeof res), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_resolve_dir(fake_home, res, sizeof res), FDB_OK); /* no longer home */
  if (old_home != NULL) REQUIRE(setenv("HOME", saved_home, 1) == 0);
}

static void test_marker_and_open(const char *tmp) {
  char db[256], other[256], outside[300], linkp[300], p[300], hard[300];
  FdbStatus st;
  FILE *f;
  unsigned char *bytes;
  size_t n;

  tu_mkdir_in(tmp, "db", db);
  /* no marker: every write is refused, reads of missing files say NOT_FOUND */
  CHECK(!fdb_path_has_marker(db, DBK));
  CHECK(fdb_path_open_db(db, "vectors.bin", "wb", &st) == NULL);
  CHECK(st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_input(db, "vectors.bin", &st) == NULL);
  CHECK(st == FDB_ERR_NOT_FOUND);

  /* mark the empty folder, then writes of allowlisted names work */
  CHECK_STATUS(fdb_path_mark_empty_dir(db, (FdbDirKind)7), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_path_mark_empty_dir(db, DBK), FDB_OK);
  CHECK(fdb_path_has_marker(db, DBK));
  CHECK(!fdb_path_has_marker(db, OUTK));
  CHECK_STATUS(fdb_path_mark_empty_dir(db, DBK), FDB_OK);              /* idempotent */
  CHECK_STATUS(fdb_path_mark_empty_dir(db, OUTK), FDB_ERR_PATH_REJECTED); /* kinds never mix */
  f = fdb_path_open_db(db, "vectors.bin", "wb", &st);
  CHECK(f != NULL && st == FDB_OK);
  if (f) {
    fputs("hello", f);
    CHECK_STATUS(fdb_path_sync_file(f), FDB_OK);
    CHECK_STATUS(fdb_path_close(f), FDB_OK);
  }
  f = fdb_path_open_db(db, "vectors.bin", "rb", &st);
  CHECK(f != NULL);
  if (f) {
    char buf[8] = {0};
    CHECK(fread(buf, 1, 5, f) == 5 && strcmp(buf, "hello") == 0);
    fdb_path_close(f);
  }
  /* "wb" truncates, "ab" appends, "r+b" needs an existing file */
  f = fdb_path_open_db(db, "vectors.bin", "ab", &st);
  if (f) { fputs("!", f); fdb_path_close(f); }
  snprintf(p, sizeof p, "%s/vectors.bin", db);
  bytes = tu_read_file(p, &n);
  CHECK(bytes != NULL && n == 6 && memcmp(bytes, "hello!", 6) == 0);
  free(bytes);
  f = fdb_path_open_db(db, "vectors.bin", "wb", &st);
  if (f) fdb_path_close(f);
  bytes = tu_read_file(p, &n);
  CHECK(n == 0);
  free(bytes);
  CHECK(fdb_path_open_db(db, "events.bin", "r+b", &st) == NULL && st == FDB_ERR_NOT_FOUND);
  CHECK_STATUS(fdb_path_sync_dir(db), FDB_OK);

  /* bad names and bad modes */
  CHECK(fdb_path_open_db(db, "../escape.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "/etc/passwd", "rb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "random.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, FDB_MARKER_NAME, "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "meta.bin", "w", &st) == NULL && st == FDB_ERR_BAD_ARG);
  CHECK(fdb_path_open_db(db, "meta.bin", "w+b", &st) == NULL && st == FDB_ERR_BAD_ARG);
  /* outputs never go into a database folder */
  CHECK(fdb_path_open_output(db, "bench.csv", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);

  /* a non-empty folder without marker cannot be marked */
  tu_mkdir_in(tmp, "notempty", other);
  snprintf(p, sizeof p, "%s/precious.doc", other);
  tu_write_file(p, "keep me", 7);
  CHECK_STATUS(fdb_path_mark_empty_dir(other, DBK), FDB_ERR_PATH_REJECTED);
  CHECK(!fdb_path_has_marker(other, DBK));

  /* a symlinked file inside a marked folder is refused for read and write,
   * and the file it points at stays untouched */
  snprintf(outside, sizeof outside, "%s/outside.bin", tmp);
  tu_write_file(outside, "ORIGINAL", 8);
  snprintf(linkp, sizeof linkp, "%s/nodes.bin", db);
  tu_symlink("../outside.bin", linkp);
  CHECK(fdb_path_open_db(db, "nodes.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "nodes.bin", "rb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_remove_db_file(db, "nodes.bin"), FDB_ERR_PATH_REJECTED);
  bytes = tu_read_file(outside, &n);
  CHECK(bytes != NULL && n == 8 && memcmp(bytes, "ORIGINAL", 8) == 0);
  free(bytes);
  CHECK(tu_exists(linkp));

  /* a HARD link inside the marked folder is refused for every write mode,
   * so the outside file cannot be truncated or changed through it */
  snprintf(p, sizeof p, "%s/precious.doc", other);
  snprintf(hard, sizeof hard, "%s/edges.bin", db);
  tu_hardlink(p, hard);
  CHECK(fdb_path_open_db(db, "edges.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "edges.bin", "ab", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_db(db, "edges.bin", "r+b", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  f = fdb_path_open_db(db, "edges.bin", "rb", &st); /* reading is harmless */
  CHECK(f != NULL);
  if (f) fdb_path_close(f);
  bytes = tu_read_file(p, &n);
  CHECK(bytes != NULL && n == 7 && memcmp(bytes, "keep me", 7) == 0);
  free(bytes);

  /* atomic replace */
  f = fdb_path_open_db(db, "meta.bin.tmp", "wb", &st);
  CHECK(f != NULL);
  if (f) { fputs("NEW", f); fdb_path_close(f); }
  CHECK_STATUS(fdb_path_replace_db_file(db, "meta.bin"), FDB_OK);
  snprintf(p, sizeof p, "%s/meta.bin", db);
  bytes = tu_read_file(p, &n);
  CHECK(bytes != NULL && n == 3 && memcmp(bytes, "NEW", 3) == 0);
  free(bytes);
  snprintf(p, sizeof p, "%s/meta.bin.tmp", db);
  CHECK(!tu_exists(p));
  CHECK_STATUS(fdb_path_replace_db_file(db, "meta.bin"), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(fdb_path_replace_db_file(db, "meta.bin.tmp"), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_replace_db_file(db, FDB_MARKER_NAME), FDB_ERR_PATH_REJECTED);

  /* remove: only allowlisted, never the marker, only in a database folder */
  CHECK_STATUS(fdb_path_remove_db_file(db, "meta.bin"), FDB_OK);
  CHECK_STATUS(fdb_path_remove_db_file(db, "meta.bin"), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(fdb_path_remove_db_file(db, FDB_MARKER_NAME), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_remove_db_file(db, "../outside.bin"), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_remove_db_file(other, "vectors.bin"), FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_has_marker(db, DBK));
}

static void test_marker_content(const char *tmp) {
  char fake[256], p[300];
  FdbStatus st;
  /* a hand-made FDB_MARKER with the wrong text does not count */
  tu_mkdir_in(tmp, "fakemarker", fake);
  snprintf(p, sizeof p, "%s/FDB_MARKER", fake);
  tu_write_file(p, "please write here\n", 18);
  CHECK(!fdb_path_has_marker(fake, DBK));
  CHECK(!fdb_path_has_marker(fake, OUTK));
  CHECK(fdb_path_open_db(fake, "vectors.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_output(fake, "x.csv", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_mark_empty_dir(fake, DBK), FDB_ERR_PATH_REJECTED);
  /* the right text plus extra bytes does not count either */
  {
    char longer[256], m2[300];
    static const char good[] =
        "ForgetDB database folder v1. ForgetDB may write its own engine files here.\n";
    tu_mkdir_in(tmp, "longmarker", longer);
    snprintf(m2, sizeof m2, "%s/FDB_MARKER", longer);
    {
      char buf[200];
      size_t n = strlen(good);
      memcpy(buf, good, n);
      memcpy(buf + n, "extra", 5);
      tu_write_file(m2, buf, n + 5);
    }
    CHECK(!fdb_path_has_marker(longer, DBK));
    CHECK(fdb_path_open_db(longer, "vectors.bin", "wb", &st) == NULL);
  }
  /* a correct marker that is a hard link (two names) does not count */
  {
    char real[256], twin[256], m1[300], m3[300];
    tu_mkdir_in(tmp, "markreal", real);
    tu_mkdir_in(tmp, "marktwin", twin);
    CHECK_STATUS(fdb_path_mark_empty_dir(real, DBK), FDB_OK);
    snprintf(m1, sizeof m1, "%s/FDB_MARKER", real);
    snprintf(m3, sizeof m3, "%s/FDB_MARKER", twin);
    tu_hardlink(m1, m3);
    CHECK(!fdb_path_has_marker(twin, DBK));
    CHECK(!fdb_path_has_marker(real, DBK)); /* both names now have 2 links */
  }
}

static void test_output_and_input(const char *tmp) {
  char out[256], unmarked[256], p[300];
  FdbStatus st;
  FILE *f;
  tu_mkdir_in(tmp, "results", out);
  tu_mkdir_in(tmp, "unmarked", unmarked);
  CHECK_STATUS(fdb_path_mark_empty_dir(out, OUTK), FDB_OK);
  CHECK(fdb_path_has_marker(out, OUTK));
  CHECK_STATUS(fdb_path_mark_empty_dir(out, DBK), FDB_ERR_PATH_REJECTED);

  f = fdb_path_open_output(out, "bench.csv", "wb", &st);
  CHECK(f != NULL);
  if (f) { fputs("a,b\n", f); fdb_path_close(f); }
  f = fdb_path_open_output(out, "bench.csv", "ab", &st);
  CHECK(f != NULL);
  if (f) fdb_path_close(f);
  CHECK(fdb_path_open_output(out, "evil.sh", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_output(out, "vectors.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_output(out, "bench.csv", "rb", &st) == NULL && st == FDB_ERR_BAD_ARG);
  CHECK(fdb_path_open_output(out, "bench.csv", "r+b", &st) == NULL && st == FDB_ERR_BAD_ARG);
  CHECK(fdb_path_open_output(unmarked, "bench.csv", "wb", &st) == NULL &&
        st == FDB_ERR_PATH_REJECTED);
  snprintf(p, sizeof p, "%s/bench.csv", unmarked);
  CHECK(!tu_exists(p));
  /* a database cannot be written into an output folder */
  CHECK(fdb_path_open_db(out, "vectors.bin", "wb", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_remove_db_file(out, "vectors.bin"), FDB_ERR_PATH_REJECTED);

  /* inputs: read-only, no marker needed, same name rules */
  f = fdb_path_open_input(out, "bench.csv", &st);
  CHECK(f != NULL);
  if (f) fdb_path_close(f);
  CHECK(fdb_path_open_input(out, "../x.csv", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
  CHECK(fdb_path_open_input(out, "x.exe", &st) == NULL && st == FDB_ERR_PATH_REJECTED);
}

static void test_create_dir(const char *tmp) {
  char p[384], q[512], link[384], real[256];
  snprintf(p, sizeof p, "%s/newdb", tmp);
  CHECK_STATUS(fdb_path_create_dir(p, (FdbDirKind)0), FDB_ERR_BAD_ARG);
  CHECK(!tu_exists(p));
  CHECK_STATUS(fdb_path_create_dir(p, DBK), FDB_OK);
  CHECK(fdb_path_has_marker(p, DBK));
  CHECK_STATUS(fdb_path_create_dir(p, DBK), FDB_ERR_PATH_REJECTED); /* exists */
  snprintf(p, sizeof p, "%s/newout", tmp);
  CHECK_STATUS(fdb_path_create_dir(p, OUTK), FDB_OK);
  CHECK(fdb_path_has_marker(p, OUTK) && !fdb_path_has_marker(p, DBK));
  snprintf(q, sizeof q, "%s/..", tmp);
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  snprintf(q, sizeof q, "%s/a b", tmp);
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  snprintf(q, sizeof q, "%s/missing_parent/child", tmp);
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  /* a plain name creates the folder in the current folder */
  {
    char here[FDB_PATH_CAP], made[512];
    REQUIRE(getcwd(here, sizeof here) != NULL);
    REQUIRE(chdir(tmp) == 0);
    CHECK_STATUS(fdb_path_create_dir("plainnew", DBK), FDB_OK);
    CHECK(fdb_path_has_marker("plainnew", DBK));
    REQUIRE(chdir(here) == 0);
    snprintf(made, sizeof made, "%s/plainnew/FDB_MARKER", tmp);
    CHECK(tu_exists(made));
  }
  /* never directly under "/", however it is spelled */
  CHECK_STATUS(fdb_path_create_dir("/fdbt_never_here", DBK), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_create_dir("//fdbt_never_here", DBK), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_create_dir("/./fdbt_never_here", DBK), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_path_create_dir("/tmp/../fdbt_never_here", DBK), FDB_ERR_PATH_REJECTED);
  CHECK(!tu_exists("/fdbt_never_here"));
  /* parent that is a symlink is refused, including "link/." */
  tu_mkdir_in(tmp, "realparent", real);
  snprintf(link, sizeof link, "%s/linkparent", tmp);
  tu_symlink("realparent", link);
  snprintf(q, sizeof q, "%s/child", link);
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  snprintf(q, sizeof q, "%s/./child", link);
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  snprintf(q, sizeof q, "%s//child", link);        /* second review: "link//" */
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  snprintf(q, sizeof q, "%s/.//child", link);
  CHECK_STATUS(fdb_path_create_dir(q, DBK), FDB_ERR_PATH_REJECTED);
  snprintf(q, sizeof q, "%s/child", real);
  CHECK(!tu_exists(q));
}

/* The test cleanup helper itself must refuse a folder reached through a
 * symbolic link (ChatGPT review finding). Only the check runs; nothing is
 * removed here. */
static void test_cleanup_helper_confined(const char *tmp) {
  char victim[256], child[256], p[512], link[512];
  tu_mkdir_in(tmp, "victim", victim);
  snprintf(p, sizeof p, "%s/keep.txt", victim);
  tu_write_file(p, "KEEP", 4);
  snprintf(link, sizeof link, "%s/linkdir", tmp);
  tu_symlink("victim", link);
  tu_mkdir_in(victim, "keep_dir", child); /* must EXIST: otherwise even an unsafe check refuses it */
  CHECK(tu_rmtree_allowed(child));
  CHECK(tu_rmtree_allowed(tmp));
  CHECK(tu_rmtree_allowed(victim));
  CHECK(!tu_rmtree_allowed(link));                    /* the link itself */
  snprintf(p, sizeof p, "%s/linkdir/keep_dir", tmp);
  CHECK(!tu_rmtree_allowed(p));                       /* through the link */
  CHECK(!tu_rmtree_allowed("build/tmp"));             /* not an fdbt_ folder */
  CHECK(!tu_rmtree_allowed("build/tmp/fdbt_x/../.."));
  snprintf(p, sizeof p, "%s/keep.txt", victim);
  CHECK(tu_exists(p));
  tu_rmtree(child); /* cleanup remains deliberately limited to one child level */
}

/* R3: exercise actual writes, including links to a separate temp tree. */
static void test_helper_writes_confined(const char *tmp) {
  char victim[256], original[512], alias[512], escaped[512], hard[512];
  unsigned char *bytes;
  size_t n;
  tu_mkdtemp("writevictim", victim);
  snprintf(original, sizeof original, "%s/precious.txt", victim);
  tu_write_file(original, "ORIGINAL", 8);
  snprintf(alias, sizeof alias, "%s/write_link", tmp);
  {
    char absolute[4096];
    REQUIRE(realpath(victim, absolute) != NULL);
    tu_symlink(absolute, alias);
  }
  snprintf(escaped, sizeof escaped, "%s/write_link/precious.txt", tmp);
  CHECK(!tu_try_write_file(escaped, "CHANGED", 7));
  snprintf(escaped, sizeof escaped, "%s/write_link/new.txt", tmp);
  CHECK(!tu_try_write_file(escaped, "NEW", 3));
  snprintf(escaped, sizeof escaped, "%s/new.txt", victim);
  CHECK(!tu_exists(escaped));
  /* A hard link is not a symlink: check link count before truncating. */
  snprintf(hard, sizeof hard, "%s/hard.txt", tmp);
  tu_hardlink(original, hard);
  CHECK(!tu_try_write_file(hard, "CHANGED", 7));
  bytes = tu_read_file(original, &n);
  CHECK(bytes != NULL && n == 8 && memcmp(bytes, "ORIGINAL", 8) == 0);
  free(bytes);
  CHECK(!tu_try_write_file("build/tmp/outside.txt", "BAD", 3));
  /* this name passes the fdbt_ prefix test but sits directly in build/tmp,
   * not inside a test folder: only the parent-folder check refuses it
   * (without this case, deleting that check went unnoticed) */
  CHECK(!tu_try_write_file("build/tmp/fdbt_stray.txt", "BAD", 3));
  CHECK(!tu_exists("build/tmp/fdbt_stray.txt"));
  /* the LAST name being a symbolic link to a file (one with a single
   * name, so the hard-link check cannot be what refuses it) is refused too */
  {
    char absolute[4096], solo[512], flink[512];
    snprintf(solo, sizeof solo, "%s/solo.txt", victim);
    tu_write_file(solo, "SOLO", 4);
    REQUIRE(realpath(solo, absolute) != NULL);
    snprintf(flink, sizeof flink, "%s/file_link", tmp);
    tu_symlink(absolute, flink);
    CHECK(!tu_try_write_file(flink, "CHANGED", 7));
    bytes = tu_read_file(solo, &n);
    CHECK(bytes != NULL && n == 4 && memcmp(bytes, "SOLO", 4) == 0);
    free(bytes);
  }
  CHECK(!tu_try_write_file(NULL, "BAD", 3));
  snprintf(escaped, sizeof escaped, "%s/normal.txt", tmp);
  CHECK(tu_try_write_file(escaped, "LONGER", 6));
  CHECK(tu_try_write_file(escaped, "OK", 2));
  bytes = tu_read_file(escaped, &n);
  CHECK(bytes != NULL && n == 2 && memcmp(bytes, "OK", 2) == 0);
  free(bytes);
  tu_rmtree(victim); /* removes its own link; hard.txt is cleaned with tmp */
}

int main(void) {
  char tmp[256];
  tu_mkdtemp("pathguard", tmp);
  test_cleanup_helper_confined(tmp);
  test_helper_writes_confined(tmp);
  test_names();
  test_dirs(tmp);
  test_marker_and_open(tmp);
  test_marker_content(tmp);
  test_output_and_input(tmp);
  test_create_dir(tmp);
  tu_rmtree(tmp);
  CHECK(!tu_exists(tmp));
  return tu_finish("test_path_guard");
}
