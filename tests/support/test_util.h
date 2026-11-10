/*
 * test_util.h - tiny test framework, seeded RNG, temp folders (K).
 *
 * Include this FIRST in every test file (it sets the POSIX feature macro).
 *
 * Rule R3 exception: this is the only file outside src/safety/fdb_path.c
 * allowed to create and remove files and folders, and only below
 * build/tmp/ with the fixed prefix "fdbt_". tu_rmtree refuses anything
 * else. Tests run from the repository root (the Makefile and
 * scripts/run_verify.sh make sure of that).
 */
#ifndef FDB_TEST_UTIL_H
#define FDB_TEST_UTIL_H

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700 /* realpath() under Clang + glibc */
#endif

#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fdb.h"

/* ---------- checks ---------- */

static int tu_failures = 0;
static int tu_checks = 0;

#define CHECK(cond)                                                       \
  do {                                                                    \
    tu_checks++;                                                          \
    if (!(cond)) {                                                        \
      tu_failures++;                                                      \
      fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                     \
  } while (0)

#define CHECK_STATUS(expr, want)                                          \
  do {                                                                    \
    FdbStatus tu_got_ = (expr);                                           \
    tu_checks++;                                                          \
    if (tu_got_ != (want)) {                                              \
      tu_failures++;                                                      \
      fprintf(stderr, "  FAIL %s:%d: %s returned %s, expected %s\n",      \
              __FILE__, __LINE__, #expr, fdb_status_name(tu_got_),        \
              fdb_status_name(want));                                     \
    }                                                                     \
  } while (0)

/* stop the test program now (for setup failures) */
#define REQUIRE(cond)                                                     \
  do {                                                                    \
    if (!(cond)) {                                                        \
      fprintf(stderr, "  FATAL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
      exit(1);                                                            \
    }                                                                     \
  } while (0)

static inline int tu_finish(const char *name) {
  printf("%s: %d checks, %d failures -> %s\n", name, tu_checks, tu_failures,
         tu_failures ? "FAIL" : "PASS");
  return tu_failures ? 1 : 0;
}

/* ---------- seeded RNG (splitmix64): same numbers on every machine ---------- */

typedef struct { uint64_t s; } TuRng;

static inline uint64_t tu_next(TuRng *r) {
  uint64_t z = (r->s += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}
static inline double tu_uniform(TuRng *r) { return (double)(tu_next(r) >> 11) / 9007199254740992.0; }
static inline uint64_t tu_below(TuRng *r, uint64_t n) { return n ? tu_next(r) % n : 0; }

/* ---------- temp folders under build/tmp/ ---------- */

#define TU_TMP_ROOT "build/tmp"
#define TU_PREFIX "fdbt_"

/* Test containment implements ARCHITECTURE R3: every path component is
 * opened without following links. The process working directory is the
 * trusted project root; concurrent directory relocation is out of scope. */
static inline int tu_is_safe_tmp(const char *p) {
  return p != NULL &&
         strncmp(p, TU_TMP_ROOT "/" TU_PREFIX, strlen(TU_TMP_ROOT "/" TU_PREFIX)) == 0 &&
         strstr(p, "..") == NULL;
}

static inline int tu_plain_component(const char *s) {
  size_t i;
  if (s == NULL || s[0] == '\0' || s[0] == '.' || strstr(s, "..")) return 0;
  for (i = 0; s[i]; i++)
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') ||
          (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-' || s[i] == '.')) return 0;
  return 1;
}

/* Return an owned descriptor, or -1. Also used to check build/tmp itself. */
static inline int tu_open_dir(const char *path) {
  char copy[512], *part, *slash;
  int fd, next;
  size_t n;
  if (path == NULL || (strcmp(path, TU_TMP_ROOT) != 0 && !tu_is_safe_tmp(path))) return -1;
  n = strlen(path);
  if (n >= sizeof copy) return -1;
  memcpy(copy, path, n + 1);
  fd = open(".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return -1;
  part = copy;
  for (;;) {
    slash = strchr(part, '/');
    if (slash) *slash = '\0';
    if (!tu_plain_component(part)) { close(fd); return -1; }
    next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(fd);
    if (next < 0) return -1;
    fd = next;
    if (!slash) return fd;
    part = slash + 1;
  }
}

/* Split a file path and anchor its parent. name needs 512 bytes. */
static inline int tu_parent_fd(const char *path, char *name) {
  char parent[512];
  const char *slash;
  size_t n;
  if (!tu_is_safe_tmp(path) || strlen(path) >= sizeof parent) return -1;
  slash = strrchr(path, '/');
  if (!slash || !tu_plain_component(slash + 1)) return -1;
  n = (size_t)(slash - path);
  memcpy(parent, path, n); parent[n] = '\0';
  /* A file must be INSIDE a named fdbt_ folder, not in build/tmp itself. */
  if (!tu_is_safe_tmp(parent)) return -1;
  strcpy(name, slash + 1);
  return tu_open_dir(parent);
}

/* Create build/tmp/fdbt_<tag>_XXXXXX. out needs 256 bytes. */
static inline void tu_mkdtemp(const char *tag, char *out) {
  int fd, n;
  struct stat st;
  REQUIRE(tu_plain_component(tag));
  REQUIRE(mkdir("build", 0700) == 0 || errno == EEXIST);
  REQUIRE(lstat("build", &st) == 0 && S_ISDIR(st.st_mode));
  REQUIRE(mkdir(TU_TMP_ROOT, 0700) == 0 || errno == EEXIST);
  fd = tu_open_dir(TU_TMP_ROOT);
  REQUIRE(fd >= 0);
  close(fd);
  n = snprintf(out, 256, TU_TMP_ROOT "/" TU_PREFIX "%s_XXXXXX", tag);
  REQUIRE(n > 0 && n < 256);
  REQUIRE(mkdtemp(out) != NULL);
}

static inline void tu_mkdir_in(const char *tmpdir, const char *name, char *out) {
  int fd, n;
  REQUIRE(tu_is_safe_tmp(tmpdir) && tu_plain_component(name));
  n = snprintf(out, 256, "%s/%s", tmpdir, name);
  REQUIRE(n > 0 && n < 256);
  fd = tu_open_dir(tmpdir);
  REQUIRE(fd >= 0);
  REQUIRE(mkdirat(fd, name, 0700) == 0);
  REQUIRE(close(fd) == 0);
}

static inline int tu_rmtree_allowed(const char *dir) {
  int fd;
  if (!tu_is_safe_tmp(dir)) return 0;
  fd = tu_open_dir(dir);
  if (fd < 0) return 0;
  close(fd);
  return 1;
}

/* Remove files and ONE level of child folders, never recursively follow
 * links. Unexpected deeper directories cause failure, not wider deletion. */
static inline void tu_rmtree(const char *dir) {
  char name[512];
  int parent, fd;
  DIR *d;
  struct dirent *e;
  REQUIRE(tu_rmtree_allowed(dir));
  /* The root fdbt_ folder's parent is build/tmp, which is intentionally
   * allowed here but not by the file-writing parent helper. */
  {
    char p[512];
    const char *slash = strrchr(dir, '/');
    size_t n = (size_t)(slash - dir);
    REQUIRE(n < sizeof p && tu_plain_component(slash + 1));
    memcpy(p, dir, n); p[n] = '\0';
    strcpy(name, slash + 1);
    parent = tu_open_dir(p);
  }
  REQUIRE(parent >= 0);
  fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  REQUIRE(fd >= 0);
  d = fdopendir(fd);
  REQUIRE(d != NULL);
  for (;;) {
    struct stat st;
    errno = 0; e = readdir(d);
    if (!e) { REQUIRE(errno == 0); break; }
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    REQUIRE(fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0);
    if (S_ISDIR(st.st_mode)) {
      int child = openat(fd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      DIR *d2;
      struct dirent *e2;
      REQUIRE(child >= 0);
      d2 = fdopendir(child); REQUIRE(d2 != NULL);
      for (;;) {
        errno = 0; e2 = readdir(d2);
        if (!e2) { REQUIRE(errno == 0); break; }
        if (!strcmp(e2->d_name, ".") || !strcmp(e2->d_name, "..")) continue;
        REQUIRE(unlinkat(child, e2->d_name, 0) == 0);
      }
      REQUIRE(closedir(d2) == 0);
      REQUIRE(unlinkat(fd, e->d_name, AT_REMOVEDIR) == 0);
    } else REQUIRE(unlinkat(fd, e->d_name, 0) == 0);
  }
  REQUIRE(closedir(d) == 0);
  REQUIRE(unlinkat(parent, name, AT_REMOVEDIR) == 0);
  REQUIRE(close(parent) == 0);
}

/* Refusable form lets regression tests exercise the actual write operation.
 * Never truncate until a regular, single-link inode has been verified. */
static inline int tu_try_write_file(const char *path, const void *data, size_t n) {
  char name[512];
  struct stat before, after;
  int parent = tu_parent_fd(path, name), fd, exists;
  size_t done = 0;
  const unsigned char *bytes = (const unsigned char *)data;
  if (parent < 0) return 0;
  if (n && data == NULL) { close(parent); return 0; }
  exists = fstatat(parent, name, &before, AT_SYMLINK_NOFOLLOW) == 0;
  if ((exists && (!S_ISREG(before.st_mode) || before.st_nlink != 1)) ||
      (!exists && errno != ENOENT)) { close(parent); return 0; }
  fd = openat(parent, name, O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK |
              (exists ? 0 : O_CREAT | O_EXCL), 0600);
  close(parent);
  if (fd < 0) return 0;
  if (fstat(fd, &after) != 0 || !S_ISREG(after.st_mode) || after.st_nlink != 1 ||
      (exists && (before.st_dev != after.st_dev || before.st_ino != after.st_ino)) ||
      ftruncate(fd, 0) != 0) { close(fd); return 0; }
  while (done < n) {
    ssize_t written = write(fd, bytes + done, n - done);
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) { close(fd); return 0; }
    done += (size_t)written;
  }
  return close(fd) == 0;
}

static inline void tu_write_file(const char *path, const void *data, size_t n) {
  REQUIRE(tu_try_write_file(path, data, n));
}

/* Returns malloc'd bytes (caller frees) or NULL if missing; sets *n. */
static inline unsigned char *tu_read_file(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  unsigned char *buf;
  long len;
  *n = 0;
  if (f == NULL) return NULL;
  REQUIRE(fseek(f, 0, SEEK_END) == 0);
  len = ftell(f);
  REQUIRE(len >= 0);
  REQUIRE(fseek(f, 0, SEEK_SET) == 0);
  buf = (unsigned char *)malloc((size_t)len + 1);
  REQUIRE(buf != NULL);
  REQUIRE(fread(buf, 1, (size_t)len, f) == (size_t)len);
  fclose(f);
  *n = (size_t)len;
  return buf;
}

static inline int tu_exists(const char *path) {
  struct stat st;
  return lstat(path, &st) == 0;
}

/* Create a symbolic link or a hard link (the new name must be inside
 * build/tmp/fdbt_; the target may point anywhere, that is the attack). */
static inline void tu_symlink(const char *target, const char *linkpath) {
  char name[512];
  int fd = tu_parent_fd(linkpath, name);
  REQUIRE(fd >= 0);
  REQUIRE(symlinkat(target, fd, name) == 0);
  REQUIRE(close(fd) == 0);
}
static inline void tu_hardlink(const char *existing, const char *newpath) {
  char oldname[512], newname[512];
  struct stat st;
  int from = tu_parent_fd(existing, oldname), to = tu_parent_fd(newpath, newname);
  REQUIRE(from >= 0 && to >= 0);
  REQUIRE(fstatat(from, oldname, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode));
  REQUIRE(linkat(from, oldname, to, newname, 0) == 0);
  REQUIRE(close(from) == 0 && close(to) == 0);
}

/* Default options used by most tests */
static inline FdbOptions tu_opts(uint32_t dim) {
  FdbOptions o;
  memset(&o, 0, sizeof o);
  o.dim = dim;
  o.M = 16;
  o.ef_construction = 100;
  o.ef_search = 64;
  return o;
}

#endif
