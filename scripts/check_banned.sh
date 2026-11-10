#!/usr/bin/env bash
# check_banned.sh - fail if forbidden code appears in the sources (K).
# Rules R1, R3, R4, R5 and invariants I2, I8 of docs/ARCHITECTURE.md.
#
# How it works: one perl rule engine (below) reads each C file, joins
# backslash-continued lines, blanks comments and the contents of string and
# character literals, then looks for forbidden functions, including aliases
# (#define X rename, function pointers, (fopen)(...)). Using perl instead of
# the C compiler means the result is the same with GCC and Clang.
#
# It FAILS CLOSED: perl missing, a file it cannot read, a symbolic link
# among the sources, or a failed built-in self-test (known-bad and
# known-good snippets run through the same rules every time) all FAIL.
# The patterns themselves are best effort: code review is still the real
# check. Works with the old bash 3.2 that macOS ships.
set -u
cd "$(dirname "$0")/.." || exit 2

fail=0
report() {
  echo "  BANNED: $1"
  fail=1
}

if ! command -v perl >/dev/null 2>&1; then
  echo "  BANNED: perl not found; cannot check sources (install perl)"
  echo "check_banned: FAIL"
  exit 1
fi

RULES=$(cat <<'PERL'
use strict; use warnings;
my ($mode, $file) = @ARGV;
my $raw;
{ local $/;
  if ($file eq '-') { $raw = <STDIN>; }
  else { open(my $fh, '<', $file) or do { print "ERROR cannot read $file\n"; exit 2 }; $raw = <$fh>; close $fh; } }
$raw = '' unless defined $raw;

if ($mode eq 'shell') {               # R5 for the Makefile and scripts
  (my $t = $raw) =~ s/\\\r?\n/ /g;
  my $n = 0;
  for my $line (split /\n/, $t) {
    $n++;
    next if $line =~ /^\s*#/;
    next if $line =~ /^\s*rm -rf build\s*$/;   # the one allowed removal (make clean)
    if ($line =~ /\brm\b|\$\(RM\)|\s-delete\b|\bshred\b|\bunlink\b|\brmdir\b|\btruncate\s+-s\b/) {
      print "removal command on line $n: $line\n";
    }
  }
  exit 0;
}

(my $j = $raw) =~ s/\\\r?\n//g;      # join continuation lines
my $strip = sub {
  my ($text, $keep_strings) = @_;
  $text =~ s{(/\*.*?\*/)|(//[^\n]*)|("(?:\\.|[^"\\\n])*")|('(?:\\.|[^'\\\n])*')}{
      defined $1 ? do { (my $c = $1) =~ s/[^\n]/ /g; $c }
    : defined $2 ? ' ' x length($2)
    : defined $3 ? ($keep_strings ? $3 : '""')
    : "' '" }gse;
  return $text;
};
my $code  = $strip->($j, 0);          # no comments, no literal contents
my $nocom = $strip->($j, 1);          # no comments, strings kept
if ($raw =~ /^\s*#\s*include/m && $code !~ /#\s*include/) { print "ERROR stripping lost the code\n"; exit 2; }

my %hit;
sub words { my ($t, @w) = @_; my $re = join('|', @w);
  while ($t =~ /\b($re)\b/g) { $hit{$1} = 1 } }
sub common { my ($t, @w) = @_; my $re = join('|', @w);
  while ($t =~ /(?<![\w.>])($re)\s*\(/g)                             { $hit{"$1("} = 1 }        # call, not a member
  while ($t =~ /\(\s*($re)\s*\)\s*\(/g)                               { $hit{"($1)("} = 1 }      # (name)(...)
  while ($t =~ /#\s*define\s+\w+(?:\([^)]*\))?\s+\(?\s*($re)\b/g)     { $hit{"#define .. $1"} = 1 }
  while ($t =~ /=\s*&?\s*\(?\s*($re)\s*\)?\s*[;,}]/g)                 { $hit{"= $1"} = 1 }       # function pointer, also .field = name }
  while ($t =~ /[{,]\s*&?\s*\(?\s*($re)\s*\)?\s*[,}]/g)               { $hit{"{ $1 }"} = 1 }     # in an initializer list
  while ($t =~ /[(,]\s*&\s*($re)\b/g)                                 { $hit{"&$1"} = 1 } }

if ($mode eq 'never') {               # R3: never allowed anywhere
  words($code, qw(popen execl execlp execle execv execve execvp execvpe fexecve posix_spawn posix_spawnp nftw ftw fts_open dlopen syscall));
  common($code, qw(system));
} elsif ($mode eq 'fs') {             # R1 / I8: only src/safety/fdb_path.c
  words($code, qw(fopen fopen64 freopen freopen64 fdopen open64 openat openat2 creat creat64
                  renameat renameat2 unlink unlinkat rmdir mkdir mkdirat mkdtemp mkstemp mkstemps
                  mkostemp mkostemps mkfifo mkfifoat mknod mknodat tmpfile tmpnam tempnam symlink
                  symlinkat linkat ftruncate chmod fchmod fchmodat chown fchown fchownat lchown
                  utime utimes futimens utimensat));
  common($code, qw(open rename remove link truncate));
} elsif ($mode eq 'alloc') {          # engine code uses fdb_alloc.h
  common($code, qw(malloc calloc realloc));
} elsif ($mode eq 'edge') {           # I2: edge lists only in graph.c / reverse.c
  while ($code =~ /((?:\.|->)(?:out|in)\.(?:len|cap|items)\s*(?:\[[^\]]*\]\s*)?(?:=(?!=)|\+=|-=|\+\+|--))/g) { $hit{"write $1"} = 1 }
  while ($code =~ /((?:\+\+|--)\s*[A-Za-z_][\w>.\[\]-]*(?:\.|->)(?:out|in)\.(?:len|cap))/g)              { $hit{"write $1"} = 1 }
  while ($code =~ /\b(idxlist_push|idxlist_reserve|rev_add|rev_remove)\s*\(/g)                         { $hit{"call $1"} = 1 }
} elsif ($mode eq 'audit') {          # R4: fdb-audit is read-only
  while ($code =~ /\b(fdb_path_(?:open_db|open_output|remove_db_file|replace_db_file|create_dir|mark_empty_dir|sync_file|sync_dir)|fdb_save|fdb_delete|fdb_insert|fdb_scrub_slot|fdbi_set_state|fdbi_restore_node|fdb_wipe|vs_zero|graph_add_edge|graph_remove_edge|O_WRONLY|O_RDWR|O_CREAT|O_TRUNC|O_APPEND)\b/g) { $hit{$1} = 1 }
  my $bal = qr/(\((?:[^()]++|(?-1))*\))/;
  while ($code =~ /\b(fwrite|fputs|fputc|putc|putw|fputws|fputwc|fprintf|vfprintf|dprintf)\s*$bal/g) {
    my ($fn, $args) = ($1, $2);
    my $in = substr($args, 1, -1);
    my $ok = ($fn =~ /^(fprintf|vfprintf)$/) ? ($in =~ /^\s*(stdout|stderr)\s*,/)
           : ($fn eq 'dprintf')              ? ($in =~ /^\s*(1|2|STDOUT_FILENO|STDERR_FILENO)\s*,/)
           :                                   ($in =~ /,\s*(stdout|stderr)\s*$/);
    $hit{"$fn to a file"} = 1 unless $ok;
  }
  while ($nocom =~ /"((?:\\.|[^"\\\n])*)"/g) {
    my $s = $1;
    $hit{"mode \"$s\""} = 1 if $s =~ /^[rwax][bt+]{0,3}$/ && $s =~ /[wax+]/;
  }
} else { print "ERROR unknown mode $mode\n"; exit 2; }
print join(' ', sort keys %hit), "\n" if %hit;
exit 0;
PERL
)

# rules MODE FILE|- : prints hits (empty = clean); exit 2 = could not check
rules() { perl -e "$RULES" -- "$1" "$2"; }

# ---------------- built-in self-test (same rules, known answers) ----------------
selftest_fail=0
expect() { # expect MODE bad|good SNIPPET
  local out rc
  out=$(printf '%s\n' "$3" | rules "$1" -); rc=$?
  if [ $rc -ne 0 ]; then echo "  SELFTEST: rule engine error ($1): $out"; selftest_fail=1; return; fi
  if [ "$2" = bad ] && [ -z "$out" ]; then echo "  SELFTEST: missed ($1): $3"; selftest_fail=1; fi
  if [ "$2" = good ] && [ -n "$out" ]; then echo "  SELFTEST: false alarm ($1): $3 -> $out"; selftest_fail=1; fi
}
expect never bad  'int x(void){ return system("rm -rf ~/Documents"); }'
expect never bad  'void x(void){ execve("/bin/sh", 0, 0); }'
expect never bad  'void x(void){ posix_spawn(0, "/bin/sh", 0, 0, 0, 0); }'
expect never bad  'long x(void){ return syscall(87, "a"); }'
expect never bad  'int (*f)(const char *) = system;'
expect never bad  '#define RUN system'
expect never good 'struct s { char system[32]; };'
expect never good 'int x(struct s *p){ return p->system[0]; }'
expect fs bad  'void *x(void){ return fopen("a", "w"); }'
expect fs bad  'void *x(void){ return (fopen)("a", "w"); }'
expect fs bad  'void *(*fp)(const char *, const char *) = fopen;'
expect fs bad  'int x(void){ return rem\
ove("a"); }'
expect fs bad  '#define MOVE_FILE rename'
expect fs bad  'int (*del)(const char *) = remove;'
expect fs bad  'int (*del)(const char *) = &remove;'
expect fs bad  'int (*ops[])(const char *) = { remove };'
expect fs bad  'static int (*const tbl[2])(const char *) = { 0, &remove };'
expect fs bad  'struct ops o = { .del = remove };'
expect never bad 'static int (*run[])(const char *) = { system };'
expect fs good 'int f(int a, int link){ return g(a, link); }'
expect fs bad  'int x(void){ return mkstemps(0, 1); }'
expect fs bad  'int x(void){ return renameat2(0, "a", 0, "b", 0); }'
expect fs bad  'int x(void){ return open64("a", 1); }'
expect fs bad  'int x(void){ return linkat(0, "a", 0, "b", 0); }'
expect fs bad  'int x(void){ return truncate("a", 0); }'
expect fs good 'int x(int n){ int truncate = n > 4; return truncate; }'
expect fs good 'int x(struct r *r){ return r->open ("x"); }'
expect fs good 'int x(void){ return hm_remove(0, 1) + graph_remove_edge(0, 1, 2); }'
expect fs good 'const char *m = "call remove( or fopen( here";'
expect fs good '/* never call unlink() or system() here */'
expect fs good 'int x(int link){ return link; }'
expect alloc bad  'void *x(void){ return malloc(4); }'
expect alloc bad  'void *(*a)(size_t) = malloc;'
expect alloc good 'void *x(void){ return fdb_malloc(4); }'
expect edge bad  'void x(FdbNode *n){ n->out.len--; }'
expect edge bad  'void x(Fdb *db){ db->nodes[0].in.items[0] = 3; }'
expect edge bad  'void x(FdbNode *n){ (void)idxlist_push(&n->out, 1); }'
expect edge good 'void x(FdbNode *n){ if (n->out.len == 0) return; }'
expect audit bad  'void x(void){ FILE *f = fdb_path_open_db(d, "v.bin", "rb", 0); fwrite(b, 1, 1, f); }'
expect audit bad  'void x(Fdb *db){ fdb_save(db, "x"); }'
expect audit bad  'void x(FILE *f){ fprintf(f, "x"); }'
expect audit bad  'void x(void){ const char *m = "wb"; }'
expect audit bad  'void x(void){ int fl = O_RDWR; }'
expect audit good 'void x(void){ fputs("ok\n", stdout); putc(10, stdout); fprintf(stderr, "e %d\n", 1); fwrite(b, 1, 2, stderr); }'
expect audit good '/* never open with "wb" */ void x(void){ FILE *f = fdb_path_open_input(d, n, 0); (void)f; }'
expect shell bad  'zap:
	rm -f -r "$X"'
expect shell bad  'zap:
	find "$X" -name y -exec rm {} +'
expect shell bad  'zap:
	rm -rf "$X"; rm -rf build'
expect shell bad  'zap:
	$(RM) -r junk'
expect shell bad  'zap:
	find . -name x -delete'
expect shell bad  'zap:
	rm -f build/x.a'
expect shell good 'clean:
	rm -rf build'
expect shell good '# rm -rf / is never allowed (a comment)'
if [ $selftest_fail -ne 0 ]; then
  echo "check_banned: FAIL (self-test failed: the rules themselves are broken)"
  exit 1
fi

# ---------------- scan the real sources ----------------
links=$(find src tools tests include -type l 2>/dev/null)
if [ -n "$links" ]; then
  report "symbolic links among the sources are not allowed (they could hide code from this check): $(echo $links)"
fi

FILES=$(find src tools tests include -type f \( -name '*.c' -o -name '*.h' \) | sort)
nfiles=0
check_file() { # check_file MODE FILE LABEL
  local out rc
  out=$(rules "$1" "$2"); rc=$?
  if [ $rc -ne 0 ]; then report "$2: could not be checked ($out)"; return 0; fi
  if [ -n "$out" ]; then report "$2 $3: $out"; fi
  return 0
}
includes_internal() { grep -qE '#[[:space:]]*include[[:space:]]*"(fdb_internal|graph|search|reverse|repair|rebuild|exact)\.h"' "$1"; }

for f in $FILES; do
  nfiles=$((nfiles + 1))
  check_file never "$f" "uses a process or recursive-walk function (R3)"
  case "$f" in
    src/safety/fdb_path.c|tests/support/test_util.h) ;;   # the only files allowed to touch the file system
    *) check_file fs "$f" "uses file-system functions outside src/safety/fdb_path.c (R1, I8)" ;;
  esac
  case "$f" in
    src/core/fdb_alloc.c|src/cli/*) ;;
    src/*) check_file alloc "$f" "calls malloc/calloc/realloc directly; use fdb_malloc/fdb_calloc/fdb_realloc (fdb_alloc.h)" ;;
  esac
  case "$f" in
    src/core/graph.c|src/core/reverse.c|src/core/reverse.h|tests/test_graph_invariants.c) ;;  # owners; the test corrupts lists on purpose
    *) if includes_internal "$f"; then check_file edge "$f" "changes edge lists directly; use graph_add_edge/graph_remove_edge (I2)"; fi ;;
  esac
done

# R4: fdb-audit and every tools/ helper it includes are read-only
if [ -f tools/fdb_audit.c ]; then
  check_file audit tools/fdb_audit.c "writes something (R4: fdb-audit is read-only)"
  for h in $(grep -oE '#[[:space:]]*include[[:space:]]*"[A-Za-z0-9_]+\.h"' tools/fdb_audit.c | sed -E 's/.*"([A-Za-z0-9_]+)\.h"/\1/'); do
    if [ -f "tools/$h.c" ]; then check_file audit "tools/$h.c" "is used by fdb-audit and writes something (R4)"; fi
  done
fi

# R5: no removal commands in the Makefile or scripts except `rm -rf build`
for f in Makefile scripts/*.sh; do
  [ -f "$f" ] || continue
  [ "$f" = scripts/check_banned.sh ] && continue   # this file only holds the patterns
  check_file shell "$f" "(R5)"
done

if [ "$fail" -ne 0 ]; then
  echo "check_banned: FAIL"
  exit 1
fi
echo "check_banned: PASS ($nfiles files scanned, self-test passed)"
exit 0
