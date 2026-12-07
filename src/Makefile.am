# Default help file directory
AM_CPPFLAGS = -D_XOPEN_SOURCE=700 @feature_cppflags@ \
    -DPOWWOW_DIR=\"$(pkgdatadir)\" -DPLUGIN_DIR=\"$(plugindir)\" \
    -DPOWWOW_BUILD_DIR=\"$(abs_builddir)\" \
    -DPOWWOW_SOURCE_DIR=\"$(abs_top_srcdir)\"
AM_CFLAGS = $(WARN_CFLAGS)

bin_PROGRAMS = powwow powwow-movieplay
if HAVE_CURSES
bin_PROGRAMS += powwow-muc
endif
powwow_SOURCES = beam.c cmd.c log.c edit.c cmd2.c eval.c \
    utils.c main.c tcp.c list.c map.c tty.c \
    ptr.c tls.c charset.c width.c sgr.c attr.c charname.c \
    secret.c sha256.c completion.c osc.c mccp.c wim.c
nodist_powwow_SOURCES = gitversion.h
powwow_LDFLAGS = @dl_ldflags@
powwowdir = $(pkgincludedir)
powwow_HEADERS = beam.h cmd.h log.h edit.h cmd2.h eval.h \
    utils.h main.h tcp.h list.h map.h tty.h \
    ptr.h defines.h tls.h charset.h width.h sgr.h attr.h \
    charname.h regexlib.h secret.h sha256.h completion.h esc.h osc.h \
    mccp.h wim.h
powwow_muc_SOURCES = powwow-muc.c
powwow_muc_LDADD = @CURSES_LIBS@
powwow_movieplay_SOURCES = powwow-movieplay.c

# the completion of bash, from powwow --completion bash, installed as
# powwow where bash-completion finds it
if BASH_COMPLETION
bashcompletion_DATA = completion/powwow
completion/powwow: powwow$(EXEEXT)
	$(MKDIR_P) completion
	./powwow$(EXEEXT) --completion bash > $@
endif

noinst_PROGRAMS = follow
follow_SOURCES = follow.c

check_PROGRAMS = test_charset test_ptr test_sgr test_attr test_secret \
    test_osc test_wim
test_charset_SOURCES = test_charset.c charset.c width.c
test_ptr_SOURCES = test_ptr.c ptr.c
test_sgr_SOURCES = test_sgr.c sgr.c
test_attr_SOURCES = test_attr.c attr.c
test_secret_SOURCES = test_secret.c secret.c sha256.c
test_osc_SOURCES = test_osc.c osc.c
test_wim_SOURCES = test_wim.c wim.c charset.c width.c
TESTS = test_charset test_ptr test_sgr test_attr test_secret test_osc \
    test_wim test_commands.sh test_split.sh
# for test_commands.sh to check the version that powwow tells the MUD
AM_TESTS_ENVIRONMENT = PACKAGE_VERSION='$(PACKAGE_VERSION)'; \
    export PACKAGE_VERSION;

EXTRA_DIST = plugtest.c test_commands.sh test_split.sh test_split.py

plugtest.so: plugtest.c
	$(CC) -c -fPIC $(DEFS) $(DEFAULT_INCLUDES) $(AM_CPPFLAGS) \
	    $(CPPFLAGS) $(WARN_CFLAGS) $(CFLAGS) -o plugtest.o \
	    $(srcdir)/plugtest.c
	$(CC) -shared $(CFLAGS) $(plugin_ldflags) $(LDFLAGS) \
	    -o plugtest.so plugtest.o

CLEANFILES = plugtest.so gitversion.h completion/powwow
MAINTAINERCLEANFILES = Makefile.in

# the commit that a build from a git checkout is of, which #ver shows for
# a -dev version, with -dirty if files are changed; empty in a tarball.
# Made on each make, but written only when it changes
BUILT_SOURCES = gitversion.h
gitversion.h: FORCE
	@commit=; top=$(top_srcdir); \
	if test -e "$$top/.git"; then \
	    commit=`git -C "$$top" rev-parse --short=8 HEAD 2>/dev/null`; \
	    if test -n "$$commit" \
	       && ! git -C "$$top" diff --quiet HEAD -- 2>/dev/null; then \
	        commit=$$commit-dirty; \
	    fi; \
	fi; \
	echo "#define GIT_COMMIT \"$$commit\"" > gitversion.h.new; \
	if cmp -s gitversion.h.new gitversion.h; then \
	    rm -f gitversion.h.new; \
	else \
	    mv gitversion.h.new gitversion.h; \
	fi
FORCE:
.PHONY: FORCE

SUFFIXES = .tidy
.c.tidy:
	$(AM_V_at)$(CLANG_TIDY) --quiet \
	    --config-file=$(top_srcdir)/.clang-tidy $(CLANG_TIDY_FLAGS) $< \
	    -- $(DEFS) $(DEFAULT_INCLUDES) $(AM_CPPFLAGS) $(CPPFLAGS) \
	    $(TIDY_CPPFLAGS)

# "make -j8 tidy" checks everything, "make foo.tidy" checks only foo.c
tidy: $(SOURCES:.c=.tidy) plugtest.tidy

.PHONY: tidy
