/*
 * fdb_path.c - the only module that touches the file system (K).
 * See fdb_path.h for the rules. Every check fails closed: if anything is
 * unexpected, the call is refused with FDB_ERR_PATH_REJECTED.
 */
/* POSIX 2008 plus the X/Open extension that declares realpath() on glibc
 * with every compiler (GCC accepted it without; Clang did not). */
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "fdb_path.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

#define MAX_NAME_LEN 128

static const char *const DB_NAMES[] = {
    FDB_MARKER_NAME, "meta.bin",   "vectors.bin", "nodes.bin",
    "edges.bin",     "pending.bin", "events.bin", "payloads.bin",
    NULL};

static const char *const OUTPUT_EXTS[] = {".csv", ".fvecs", ".svg", ".txt",
                                          ".bin", NULL};

static const char MARKER_DB[] =
    "ForgetDB database folder v1. ForgetDB may write its own engine files here.\n";
static const char MARKER_OUT[] =
    "ForgetDB output folder v1. ForgetDB tools may write .csv .fvecs .svg .txt .bin files here.\n";

static const char *marker_text(FdbDirKind kind) {
  return kind == FDB_DIR_DATABASE ? MARKER_DB : kind == FDB_DIR_OUTPUT ? MARKER_OUT : NULL;
}

/* ---------- name checks ---------- */

int fdb_path_is_plain_name(const char *name) {
  size_t i, n;
  if (name == NULL) return 0;
  n = strlen(name);
  if (n == 0 || n > MAX_NAME_LEN) return 0;
  if (name[0] == '.' || name[0] == '-') return 0;
  if (strstr(name, "..") != NULL) return 0;
  for (i = 0; i < n; i++) {
    char c = name[i];
    int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
             (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) return 0;
  }
  return 1;
}

static int in_list(const char *name, const char *const *list) {
  size_t i;
  for (i = 0; list[i] != NULL; i++)
    if (strcmp(name, list[i]) == 0) return 1;
  return 0;
}

static int is_db_base_name(const char *name) { return in_list(name, DB_NAMES); }

/* "<allowlisted>.tmp" (never FDB_MARKER.tmp) */
static int is_db_tmp_name(const char *name) {
  size_t n = strlen(name);
  char base[MAX_NAME_LEN + 1];
  if (n <= 4 || n > MAX_NAME_LEN) return 0;
  if (strcmp(name + n - 4, ".tmp") != 0) return 0;
  memcpy(base, name, n - 4);
  base[n - 4] = '\0';
  if (strcmp(base, FDB_MARKER_NAME) == 0) return 0;
  return is_db_base_name(base);
}

int fdb_path_is_db_name(const char *name) {
  if (!fdb_path_is_plain_name(name)) return 0;
  return is_db_base_name(name) || is_db_tmp_name(name);
}

int fdb_path_is_output_name(const char *name) {
  size_t i, n, e;
  if (!fdb_path_is_plain_name(name)) return 0;
  if (is_db_base_name(name) || is_db_tmp_name(name)) return 0; /* never an engine file */
  n = strlen(name);
  for (i = 0; OUTPUT_EXTS[i] != NULL; i++) {
    e = strlen(OUTPUT_EXTS[i]);
    if (n > e && strcmp(name + n - e, OUTPUT_EXTS[i]) == 0) return 1;
  }
  return 0;
}

static int is_input_name(const char *name) {
  return fdb_path_is_db_name(name) || fdb_path_is_output_name(name);
}

/* ---------- directory checks ---------- */

/* Copy dir into buf, dropping trailing slashes so lstat sees a symlink
 * as a symlink ("link/" would follow it). Returns 0 if unusable. */
static int strip_trailing_slashes(const char *dir, char *buf, size_t cap) {
  size_t n;
  if (dir == NULL) return 0;
  n = strlen(dir);
  if (n == 0 || n >= cap) return 0;
  memcpy(buf, dir, n + 1);
  while (n > 1 && buf[n - 1] == '/') buf[--n] = '\0';
  return 1;
}

/* The last component must not be "." or ".." ("link/." would make lstat
 * follow the link). A bare "." (the current folder) is allowed. */
static int last_component_ok(const char *buf) {
  const char *slash = strrchr(buf, '/');
  const char *base = slash ? slash + 1 : buf;
  if (strcmp(base, ".") == 0) return strcmp(buf, ".") == 0;
  if (strcmp(base, "..") == 0) return 0;
  return 1;
}

static int same_resolved(const char *resolved, const char *path) {
  char r[FDB_PATH_CAP];
  if (path == NULL || path[0] == '\0') return 0;
  if (realpath(path, r) == NULL) return 0;
  return strcmp(resolved, r) == 0;
}

/* "/" and the user's home folder (from $HOME and from the password
 * database, so an unset or changed $HOME does not disable the check; under
 * sudo also the home of the user who ran sudo). */
static int is_forbidden_root(const char *resolved) {
  struct passwd *pw;
  const char *sudo_user;
  if (strcmp(resolved, "/") == 0) return 1;
  if (same_resolved(resolved, getenv("HOME"))) return 1;
  pw = getpwuid(getuid());
  if (pw != NULL && same_resolved(resolved, pw->pw_dir)) return 1;
  /* under sudo, also protect the home of the person who ran sudo */
  sudo_user = getenv("SUDO_USER");
  if (sudo_user != NULL && sudo_user[0] != '\0') {
    pw = getpwnam(sudo_user);
    if (pw != NULL && same_resolved(resolved, pw->pw_dir)) return 1;
  }
  return 0;
}

/* 1 if the resolved folder sits directly under "/" (like /media or /tmp).
 * ForgetDB never creates or marks such a folder. */
static int is_top_level(const char *resolved) {
  const char *slash = strrchr(resolved, '/');
  return slash == resolved;
}

FdbStatus fdb_path_resolve_dir(const char *dir, char *out, size_t cap) {
  char buf[FDB_PATH_CAP];
  char res[FDB_PATH_CAP];
  struct stat st;
  size_t n;
  if (out == NULL || cap == 0) return FDB_ERR_BAD_ARG;
  out[0] = '\0';
  if (!strip_trailing_slashes(dir, buf, sizeof buf)) return FDB_ERR_PATH_REJECTED;
  if (!last_component_ok(buf)) return FDB_ERR_PATH_REJECTED;
  if (lstat(buf, &st) != 0) return FDB_ERR_PATH_REJECTED;
  if (S_ISLNK(st.st_mode)) return FDB_ERR_PATH_REJECTED;
  if (!S_ISDIR(st.st_mode)) return FDB_ERR_PATH_REJECTED;
  if (realpath(buf, res) == NULL) return FDB_ERR_PATH_REJECTED;
  if (is_forbidden_root(res)) return FDB_ERR_PATH_REJECTED;
  n = strlen(res);
  if (n >= cap) return FDB_ERR_PATH_REJECTED;
  memcpy(out, res, n + 1);
  return FDB_OK;
}

static int join(const char *dir, const char *name, char *out, size_t cap) {
  size_t a = strlen(dir), b = strlen(name);
  if (a + 1 + b + 1 > cap) return 0;
  memcpy(out, dir, a);
  out[a] = '/';
  memcpy(out + a + 1, name, b + 1);
  return 1;
}

/* 1 if the resolved folder holds a regular, single-link FDB_MARKER whose
 * content is exactly the text for this kind. */
static int has_marker_resolved(const char *resolved, FdbDirKind kind) {
  char p[FDB_PATH_CAP], buf[256];
  const char *want = marker_text(kind);
  struct stat st;
  ssize_t got;
  int fd;
  if (want == NULL) return 0;
  if (!join(resolved, FDB_MARKER_NAME, p, sizeof p)) return 0;
  if (lstat(p, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) return 0;
  fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return 0;
  got = read(fd, buf, sizeof buf);
  close(fd);
  if (got < 0 || (size_t)got != strlen(want)) return 0;
  return memcmp(buf, want, (size_t)got) == 0;
}

int fdb_path_has_marker(const char *dir, FdbDirKind kind) {
  char res[FDB_PATH_CAP];
  if (fdb_path_resolve_dir(dir, res, sizeof res) != FDB_OK) return 0;
  return has_marker_resolved(res, kind);
}

/* ---------- opening ---------- */

typedef enum { KIND_DB, KIND_OUTPUT, KIND_INPUT } NameKind;

static int name_ok(const char *name, NameKind kind) {
  switch (kind) {
    case KIND_DB: return fdb_path_is_db_name(name);
    case KIND_OUTPUT: return fdb_path_is_output_name(name);
    case KIND_INPUT: return is_input_name(name);
  }
  return 0;
}

/* Parse mode into open() flags (without O_TRUNC: truncation happens only
 * after the opened file has been checked). Returns 0 on unsupported mode. */
static int parse_mode(const char *mode, int *flags, int *writes, int *trunc) {
  *trunc = 0;
  if (mode == NULL) return 0;
  if (strcmp(mode, "rb") == 0) { *flags = O_RDONLY; *writes = 0; return 1; }
  if (strcmp(mode, "wb") == 0) { *flags = O_WRONLY; *writes = 1; *trunc = 1; return 1; }
  if (strcmp(mode, "ab") == 0) { *flags = O_WRONLY | O_APPEND; *writes = 1; return 1; }
  if (strcmp(mode, "r+b") == 0) { *flags = O_RDWR; *writes = 1; return 1; }
  return 0;
}

static FILE *open_checked(const char *dir, const char *name, const char *mode,
                          NameKind kind, FdbStatus *st_out) {
  char res[FDB_PATH_CAP], full[FDB_PATH_CAP];
  struct stat before, after;
  int flags = 0, writes = 0, trunc = 0, fd, existed;
  FdbStatus st_dummy;
  FILE *f;
  if (st_out == NULL) st_out = &st_dummy;
  *st_out = FDB_ERR_PATH_REJECTED;
  if (!parse_mode(mode, &flags, &writes, &trunc)) { *st_out = FDB_ERR_BAD_ARG; return NULL; }
  if (kind == KIND_OUTPUT && (((flags & O_RDWR) != 0) || !writes)) { *st_out = FDB_ERR_BAD_ARG; return NULL; }
  if (kind == KIND_INPUT && writes) { *st_out = FDB_ERR_BAD_ARG; return NULL; }
  if (!name_ok(name, kind)) return NULL;
  if (writes && strcmp(name, FDB_MARKER_NAME) == 0) return NULL;
  if (fdb_path_resolve_dir(dir, res, sizeof res) != FDB_OK) return NULL;
  if (writes && !has_marker_resolved(res, kind == KIND_DB ? FDB_DIR_DATABASE : FDB_DIR_OUTPUT))
    return NULL;
  if (!join(res, name, full, sizeof full)) return NULL;

  existed = (lstat(full, &before) == 0);
  if (existed) {
    if (!S_ISREG(before.st_mode)) return NULL;          /* symlink, folder, device */
    if (writes && before.st_nlink != 1) return NULL;    /* hard link to another file */
  } else if (errno != ENOENT) {
    *st_out = FDB_ERR_IO;
    return NULL;
  } else if (!writes || (flags & O_RDWR) != 0) {
    *st_out = FDB_ERR_NOT_FOUND;                        /* read or r+b of a missing file */
    return NULL;
  }

  if (existed) fd = open(full, flags | O_NOFOLLOW | O_CLOEXEC);
  else fd = open(full, flags | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) { *st_out = FDB_ERR_IO; return NULL; }
  /* the file we opened must be the one we checked, and still single-link */
  if (fstat(fd, &after) != 0 || !S_ISREG(after.st_mode) ||
      (existed && (after.st_dev != before.st_dev || after.st_ino != before.st_ino)) ||
      (writes && after.st_nlink != 1)) {
    close(fd);
    *st_out = FDB_ERR_PATH_REJECTED;
    return NULL;
  }
  if (trunc && ftruncate(fd, 0) != 0) {
    close(fd);
    *st_out = FDB_ERR_IO;
    return NULL;
  }
  f = fdopen(fd, mode);
  if (f == NULL) {
    close(fd);
    *st_out = FDB_ERR_IO;
    return NULL;
  }
  *st_out = FDB_OK;
  return f;
}

FILE *fdb_path_open_db(const char *dir, const char *name, const char *mode,
                       FdbStatus *st) {
  return open_checked(dir, name, mode, KIND_DB, st);
}

FILE *fdb_path_open_output(const char *dir, const char *name, const char *mode,
                           FdbStatus *st) {
  return open_checked(dir, name, mode, KIND_OUTPUT, st);
}

FILE *fdb_path_open_input(const char *dir, const char *name, FdbStatus *st) {
  return open_checked(dir, name, "rb", KIND_INPUT, st);
}

FdbStatus fdb_path_sync_file(FILE *f) {
  if (f == NULL) return FDB_ERR_BAD_ARG;
  if (fflush(f) != 0) return FDB_ERR_IO;
  return fsync(fileno(f)) == 0 ? FDB_OK : FDB_ERR_IO;
}

FdbStatus fdb_path_close(FILE *f) {
  if (f == NULL) return FDB_ERR_BAD_ARG;
  return fclose(f) == 0 ? FDB_OK : FDB_ERR_IO;
}

/* ---------- remove, replace, sync ---------- */

FdbStatus fdb_path_remove_db_file(const char *dir, const char *name) {
  char res[FDB_PATH_CAP], full[FDB_PATH_CAP];
  struct stat st;
  if (!fdb_path_is_db_name(name)) return FDB_ERR_PATH_REJECTED;
  if (strcmp(name, FDB_MARKER_NAME) == 0) return FDB_ERR_PATH_REJECTED;
  if (fdb_path_resolve_dir(dir, res, sizeof res) != FDB_OK) return FDB_ERR_PATH_REJECTED;
  if (!has_marker_resolved(res, FDB_DIR_DATABASE)) return FDB_ERR_PATH_REJECTED;
  if (!join(res, name, full, sizeof full)) return FDB_ERR_PATH_REJECTED;
  if (lstat(full, &st) != 0) return errno == ENOENT ? FDB_ERR_NOT_FOUND : FDB_ERR_IO;
  if (!S_ISREG(st.st_mode)) return FDB_ERR_PATH_REJECTED;
  return unlink(full) == 0 ? FDB_OK : FDB_ERR_IO;
}

FdbStatus fdb_path_replace_db_file(const char *dir, const char *name) {
  char res[FDB_PATH_CAP], from[FDB_PATH_CAP], to[FDB_PATH_CAP], tmp[MAX_NAME_LEN + 8];
  struct stat st;
  size_t n;
  if (!fdb_path_is_db_name(name) || !is_db_base_name(name)) return FDB_ERR_PATH_REJECTED;
  if (strcmp(name, FDB_MARKER_NAME) == 0) return FDB_ERR_PATH_REJECTED;
  n = strlen(name);
  memcpy(tmp, name, n);
  memcpy(tmp + n, ".tmp", 5);
  if (fdb_path_resolve_dir(dir, res, sizeof res) != FDB_OK) return FDB_ERR_PATH_REJECTED;
  if (!has_marker_resolved(res, FDB_DIR_DATABASE)) return FDB_ERR_PATH_REJECTED;
  if (!join(res, tmp, from, sizeof from) || !join(res, name, to, sizeof to))
    return FDB_ERR_PATH_REJECTED;
  if (lstat(from, &st) != 0) return errno == ENOENT ? FDB_ERR_NOT_FOUND : FDB_ERR_IO;
  if (!S_ISREG(st.st_mode)) return FDB_ERR_PATH_REJECTED;
  if (lstat(to, &st) == 0 && !S_ISREG(st.st_mode)) return FDB_ERR_PATH_REJECTED;
  return rename(from, to) == 0 ? FDB_OK : FDB_ERR_IO;
}

FdbStatus fdb_path_sync_dir(const char *dir) {
  char res[FDB_PATH_CAP];
  int fd, rc;
  if (fdb_path_resolve_dir(dir, res, sizeof res) != FDB_OK) return FDB_ERR_PATH_REJECTED;
  fd = open(res, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) return FDB_ERR_IO;
  rc = fsync(fd);
  /* Fail closed: if the file system cannot sync a folder (EINVAL, seen on
   * some network or Windows-backed mounts), durability was NOT established,
   * so the caller must not report a durable commit. */
  close(fd);
  return rc == 0 ? FDB_OK : FDB_ERR_IO;
}

/* ---------- directory creation and marking ---------- */

static FdbStatus write_marker(const char *resolved_dir, FdbDirKind kind) {
  char p[FDB_PATH_CAP];
  const char *text = marker_text(kind);
  int fd;
  size_t len;
  ssize_t w;
  if (text == NULL) return FDB_ERR_BAD_ARG;
  len = strlen(text);
  if (!join(resolved_dir, FDB_MARKER_NAME, p, sizeof p)) return FDB_ERR_PATH_REJECTED;
  fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return FDB_ERR_IO;
  w = write(fd, text, len);
  if (close(fd) != 0 || w < 0 || (size_t)w != len) {
    unlink(p); /* only the half-written marker this call just created (O_EXCL) */
    return FDB_ERR_IO;
  }
  return FDB_OK;
}

FdbStatus fdb_path_create_dir(const char *dir, FdbDirKind kind) {
  char buf[FDB_PATH_CAP], parent[FDB_PATH_CAP], pres[FDB_PATH_CAP], full[FDB_PATH_CAP];
  const char *base;
  char *slash;
  struct stat st;
  FdbStatus s;
  if (marker_text(kind) == NULL) return FDB_ERR_BAD_ARG;
  if (!strip_trailing_slashes(dir, buf, sizeof buf)) return FDB_ERR_PATH_REJECTED;
  if (lstat(buf, &st) == 0 || errno != ENOENT) return FDB_ERR_PATH_REJECTED; /* must be new */
  slash = strrchr(buf, '/');
  if (slash == NULL) {
    memcpy(parent, ".", 2);
    base = buf;
  } else if (slash == buf) {
    return FDB_ERR_PATH_REJECTED; /* "/name" */
  } else {
    *slash = '\0';
    memcpy(parent, buf, strlen(buf) + 1);
    base = slash + 1;
  }
  if (!fdb_path_is_plain_name(base)) return FDB_ERR_PATH_REJECTED;
  /* parent: must exist, be a real folder, not a symlink (also not "x/." or
   * "x//"), and not "/" itself. It may be $HOME. */
  {
    char tmp[FDB_PATH_CAP];
    if (!strip_trailing_slashes(parent, tmp, sizeof tmp)) return FDB_ERR_PATH_REJECTED;
    memcpy(parent, tmp, strlen(tmp) + 1);
  }
  if (!last_component_ok(parent)) return FDB_ERR_PATH_REJECTED;
  if (lstat(parent, &st) != 0 || S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode))
    return FDB_ERR_PATH_REJECTED;
  if (realpath(parent, pres) == NULL) return FDB_ERR_PATH_REJECTED;
  if (strcmp(pres, "/") == 0) return FDB_ERR_PATH_REJECTED;
  if (!join(pres, base, full, sizeof full)) return FDB_ERR_PATH_REJECTED;
  if (mkdir(full, 0700) != 0) return FDB_ERR_IO;
  s = write_marker(full, kind); /* on failure it leaves the new folder empty */
  if (s != FDB_OK) {
    rmdir(full); /* only the empty folder we just created */
    return s;
  }
  return FDB_OK;
}

FdbStatus fdb_path_mark_empty_dir(const char *dir, FdbDirKind kind) {
  char res[FDB_PATH_CAP], p[FDB_PATH_CAP];
  struct stat st;
  DIR *d;
  struct dirent *e;
  int empty = 1;
  if (marker_text(kind) == NULL) return FDB_ERR_BAD_ARG;
  if (fdb_path_resolve_dir(dir, res, sizeof res) != FDB_OK) return FDB_ERR_PATH_REJECTED;
  if (is_top_level(res)) return FDB_ERR_PATH_REJECTED; /* e.g. /media, /mnt */
  if (has_marker_resolved(res, kind)) return FDB_OK; /* already marked, same kind */
  if (!join(res, FDB_MARKER_NAME, p, sizeof p)) return FDB_ERR_PATH_REJECTED;
  if (lstat(p, &st) == 0) return FDB_ERR_PATH_REJECTED; /* other kind or unknown marker */
  d = opendir(res);
  if (d == NULL) return FDB_ERR_IO;
  for (;;) {
    errno = 0;
    e = readdir(d);
    if (e == NULL) {
      /* NULL means "end of folder" only when errno is still 0; otherwise
       * the listing failed and we cannot know the folder is empty */
      if (errno != 0) {
        closedir(d);
        return FDB_ERR_IO;
      }
      break;
    }
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    empty = 0;
    break;
  }
  closedir(d);
  if (!empty) return FDB_ERR_PATH_REJECTED;
  return write_marker(res, kind);
}
