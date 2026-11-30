/* csv_writer.c - tiny CSV row writer (Friend A, task A2). See csv_writer.h. */
#include "csv_writer.h"

#include <string.h>

#include "fdb_path.h"

FdbStatus csv_open(CsvWriter *w, const char *dir, const char *name) {
  FdbStatus st;
  memset(w, 0, sizeof *w);
  w->f = fdb_path_open_output(dir, name, "wb", &st);
  return w->f ? FDB_OK : st;
}

static void sep(CsvWriter *w) {
  if (w->col++ > 0 && fputc(',', w->f) == EOF) w->err = 1;
}

void csv_str(CsvWriter *w, const char *s) {
  if (w->f == NULL) return;
  sep(w);
  if (s == NULL) s = "";
  if (strpbrk(s, ",\"\r\n") == NULL) {
    if (fputs(s, w->f) == EOF) w->err = 1;
    return;
  }
  if (fputc('"', w->f) == EOF) w->err = 1;
  for (; *s; s++) {
    if (*s == '"' && fputc('"', w->f) == EOF) w->err = 1;
    if (fputc(*s, w->f) == EOF) w->err = 1;
  }
  if (fputc('"', w->f) == EOF) w->err = 1;
}

void csv_u64(CsvWriter *w, uint64_t v) {
  if (w->f == NULL) return;
  sep(w);
  if (fprintf(w->f, "%llu", (unsigned long long)v) < 0) w->err = 1;
}

void csv_i64(CsvWriter *w, int64_t v) {
  if (w->f == NULL) return;
  sep(w);
  if (fprintf(w->f, "%lld", (long long)v) < 0) w->err = 1;
}

void csv_f64(CsvWriter *w, double v, int decimals) {
  if (w->f == NULL) return;
  sep(w);
  if (fprintf(w->f, "%.*f", decimals, v) < 0) w->err = 1;
}

void csv_hex64(CsvWriter *w, uint64_t v) {
  if (w->f == NULL) return;
  sep(w);
  if (fprintf(w->f, "%016llx", (unsigned long long)v) < 0) w->err = 1;
}

void csv_end_row(CsvWriter *w) {
  if (w->f == NULL) return;
  if (fputc('\n', w->f) == EOF) w->err = 1;
  w->col = 0;
}

FdbStatus csv_close(CsvWriter *w) {
  FdbStatus st;
  if (w->f == NULL) return FDB_ERR_BAD_ARG;
  st = fdb_path_close(w->f);
  w->f = NULL;
  if (w->err) return FDB_ERR_IO;
  return st;
}
