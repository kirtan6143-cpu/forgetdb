# ForgetDB Makefile (K).
# Targets: all test verify verify-p1 verify-a verify-b clean
#
# New .c files are picked up automatically:
#   src/core, src/safety, src/storage  -> engine library
#   tools/fdb_<name>.c                 -> program build/rel/bin/fdb-<name>
#   tools/<other>.c (e.g. csv_writer)  -> linked into every tool
#   tests/test_<name>.c                -> test program (release and sanitizer builds)
#   tests/support/*.c                  -> linked into every test

# Run only from the project folder: every path below is relative, and
# `make clean` must only ever remove this project's build/ folder.
ifeq ($(wildcard include/fdb.h),)
$(error Run make from the forgetdb folder (the one that contains include/fdb.h))
endif

# Windows line endings (CRLF) break the shell scripts with confusing
# errors, so name the files and the fix up front. (This happens if a file
# was edited or copied on the Windows side; unzipping inside WSL is fine.)
CRLF_FILES := $(shell grep -lI "$$(printf '\r')" Makefile scripts/*.sh include/*.h src/*/*.c src/*/*.h tests/*.c tests/support/* 2>/dev/null)
ifneq ($(strip $(CRLF_FILES)),)
$(error Windows line endings (CRLF) in: $(CRLF_FILES) -- fix inside WSL with: sed -i 's/\r$$//' FILE (for each file), or unzip the project again inside your WSL home folder)
endif

CC      ?= cc
CSTD    := -std=c17
WARN    := -Wall -Wextra -Wpedantic -Werror
INC     := -Iinclude -Isrc/core -Isrc/safety -Isrc/storage -Itools -Itests/support
REL_FLAGS := $(CSTD) $(WARN) -O2 $(INC)
SAN_FLAGS := $(CSTD) $(WARN) -O1 -g -fno-omit-frame-pointer \
             -fsanitize=address,undefined -fno-sanitize-recover=all $(INC)
LDLIBS  := -lm

LIB_SRC      := $(sort $(wildcard src/core/*.c src/safety/*.c src/storage/*.c))
CLI_SRC      := src/cli/fdb_main.c
TOOL_MAIN    := $(sort $(wildcard tools/fdb_*.c))
TOOL_LIB_SRC := $(filter-out $(TOOL_MAIN),$(sort $(wildcard tools/*.c)))
SUPPORT_SRC  := $(sort $(wildcard tests/support/*.c))
TEST_SRC     := $(sort $(wildcard tests/test_*.c))

obj = $(patsubst %.c,build/$(1)/obj/%.o,$(2))

# Rebuild everything when the compiler or flags change (so the compiler
# reported by `make verify-p1` is always the one that built the objects).
# The compiler's own version line is included, so a different compiler
# behind the same name (PATH change, upgrade) also triggers a rebuild.
CC_VERSION  := $(subst ',,$(shell $(CC) --version 2>/dev/null | head -1))
CONFIG_LINE := $(CC) | $(CC_VERSION) | $(REL_FLAGS) | $(SAN_FLAGS) | $(LDLIBS)
CONFIG_STAMP := build/config.txt
$(shell mkdir -p build && { [ -f $(CONFIG_STAMP) ] && [ "$$(cat $(CONFIG_STAMP))" = '$(CONFIG_LINE)' ]; } || printf '%s\n' '$(CONFIG_LINE)' > $(CONFIG_STAMP))

REL_LIB := build/rel/libforgetdb.a
SAN_LIB := build/san/libforgetdb.a

TOOL_BINS     := $(foreach t,$(TOOL_MAIN),build/rel/bin/$(subst _,-,$(basename $(notdir $(t)))))
REL_TESTS     := $(patsubst tests/%.c,build/rel/tests/%,$(TEST_SRC))
SAN_TESTS     := $(patsubst tests/%.c,build/san/tests/%,$(TEST_SRC))

.PHONY: all test verify verify-p1 verify-a verify-b clean
# keep object files between runs (they are intermediate files of the test rules)
.SECONDARY:

all: build/rel/bin/fdb $(TOOL_BINS) $(REL_TESTS) $(SAN_TESTS)

# ---------- compile ----------
build/rel/obj/%.o: %.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(REL_FLAGS) -MMD -MP -c $< -o $@

build/san/obj/%.o: %.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(SAN_FLAGS) -MMD -MP -c $< -o $@

# ---------- libraries ----------
# `ar rcs` replaces changed members in place, so building never deletes a
# file. If you DELETE or RENAME a .c file, run `make clean` once so its old
# object leaves the library.
$(REL_LIB): $(call obj,rel,$(LIB_SRC))
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(SAN_LIB): $(call obj,san,$(LIB_SRC))
	@mkdir -p $(dir $@)
	ar rcs $@ $^

# ---------- programs ----------
build/rel/bin/fdb: $(call obj,rel,$(CLI_SRC)) $(REL_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(REL_FLAGS) $^ -o $@ $(LDLIBS)

define TOOL_RULE
build/rel/bin/$(subst _,-,$(basename $(notdir $(1)))): $(call obj,rel,$(1)) $(call obj,rel,$(TOOL_LIB_SRC)) $(REL_LIB)
	@mkdir -p $$(dir $$@)
	$(CC) $(REL_FLAGS) $$^ -o $$@ $(LDLIBS)
endef
$(foreach t,$(TOOL_MAIN),$(eval $(call TOOL_RULE,$(t))))

# ---------- tests ----------
build/rel/tests/test_%: build/rel/obj/tests/test_%.o $(call obj,rel,$(SUPPORT_SRC)) $(REL_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(REL_FLAGS) $^ -o $@ $(LDLIBS)

build/san/tests/test_%: build/san/obj/tests/test_%.o $(call obj,san,$(SUPPORT_SRC)) $(SAN_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(SAN_FLAGS) $^ -o $@ $(LDLIBS)

# ---------- run ----------
# The verify script builds first (check V1) so a build failure still
# produces the PASS/FAIL table.
test:
	bash scripts/run_verify.sh tests

verify-p1:
	bash scripts/run_verify.sh p1

verify-a:
	bash scripts/run_verify.sh a

verify-b:
	bash scripts/run_verify.sh b

verify:
	bash scripts/run_verify.sh all

# Rule R5: removes only the fixed relative folder build/. No variables.
clean:
	rm -rf build

-include $(wildcard build/*/obj/*/*.d build/*/obj/*/*/*.d build/*/obj/*/*/*/*.d)
