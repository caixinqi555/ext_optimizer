# contrib/rows_hint/Makefile

PGFILEDESC = "rows_hint - generates rows hints for SQL"
PGAPPICON = win32

PROGRAM = rows_hint
OBJS = \
    $(WIN32RES) \
    rows_hint_connection.o \
    rows_hint.o

TAP_TESTS = 1

PG_CPPFLAGS = -I$(libpq_srcdir)
PG_LIBS_INTERNAL = -L$(top_builddir)/src/fe_utils -lpgfeutils $(libpq_pgport)

rows_hint: $(OBJS) | submake-libpq submake-libpgport submake-libpgfeutils

ifdef USE_PGXS
PG_CONFIG = pg_config
PGXS := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)
else
subdir = contrib/rows_hint
top_builddir = ../..
include $(top_builddir)/src/Makefile.global
include $(top_srcdir)/contrib/contrib-global.mk
endif
