/* csv_writer.h - tiny CSV row writer shared with fdb-bench (Friend A, A2).
 *
 * Writes only through fdb_path_open_output into an OUTPUT folder (rule R7),
 * e.g. results/. Fields are separated by commas; a text field containing a
 * comma, quote or newline is quoted, with quotes doubled (RFC 4180 style).
 *
 * Usage:
 *   CsvWriter w;
 *   if (csv_open(&w, "results", "bench.csv") != FDB_OK) ...;
 *   csv_str(&w, "mode"); csv_str(&w, "recall"); csv_end_row(&w);
 *   csv_str(&w, "repair"); csv_f64(&w, 0.981, 4); csv_end_row(&w);
 *   csv_close(&w);   // FDB_ERR_IO if any write failed
 */
#ifndef FDB_CSV_WRITER_H
#define FDB_CSV_WRITER_H

#include <stdint.h>
#include <stdio.h>

#include "fdb.h"

typedef struct {
  FILE *f;
  int col;   /* fields written in the current row */
  int err;   /* sticky write error */
} CsvWriter;

FdbStatus csv_open(CsvWriter *w, const char *dir, const char *name);
void csv_str(CsvWriter *w, const char *s);
void csv_u64(CsvWriter *w, uint64_t v);
void csv_i64(CsvWriter *w, int64_t v);
void csv_f64(CsvWriter *w, double v, int decimals);
void csv_hex64(CsvWriter *w, uint64_t v);   /* 16 hex digits, e.g. checksums */
void csv_end_row(CsvWriter *w);
FdbStatus csv_close(CsvWriter *w);

#endif
