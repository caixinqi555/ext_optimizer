# contrib/hint_adviser/Makefile

PGFILEDESC = "hint_adviser - generates optimizer hints for SQL"
PGAPPICON = win32

PROGRAM = hint_adviser
OBJS = \
    $(WIN32RES) \
    hint_adviser_connection.o \
    hint_adviser_hint.o \
    hint_adviser_json.o \
    hint_adviser.o

TAP_TESTS = 1

PG_CPPFLAGS = -I$(libpq_srcdir)
PG_LIBS_INTERNAL = -L$(top_builddir)/src/fe_utils -lpgfeutils $(libpq_pgport)

hint_adviser: $(OBJS) | submake-libpq submake-libpgport submake-libpgfeutils

ifdef USE_PGXS
PG_CONFIG = pg_config
PGXS := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)
else
subdir = contrib/hint_adviser
top_builddir = ../..
include $(top_builddir)/src/Makefile.global
include $(top_srcdir)/contrib/contrib-global.mk
endif
