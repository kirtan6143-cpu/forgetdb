/*
 * fdb_audit.c - program `fdb-audit` (Friend A, tasks A4/A5).
 *
 *   fdb-audit scan DIR [--fixture PATH.bin] [--chunk BYTES] [--quiet]
 *
 * Read-only, independent scan of one database folder (audit_scan.c).
 * Exit status: 0 PASS, 1 FAIL (findings listed with file and offset),
 * 2 INCOMPLETE or bad arguments. INCOMPLETE is never reported as PASS.
 * The fixture is the target vector's raw bytes (fdb-gen fixture); it is
 * outside the database folder and outside the audit's scope.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audit_scan.h"
#include "fdb_path.h"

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
