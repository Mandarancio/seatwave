# Basic make variables.

CC	= gcc
INSTALL	= install -c -s
MKDIR_P	= mkdir -p

PREFIX	= /usr/local
BINDIR	= $(PREFIX)/bin
MANDIR	= $(PREFIX)/man

CFLAGS	?= -g -O2 -Wall
CFLAGS	+= -I. -I$(PROTODIR)
#CFLAGS	+= -std=c99 -pedantic -D_POSIX_C_SOURCE=200112L
LDFLAGS	?= -flto
LDFLAGS	+= -lwayland-client -lwayland-cursor -lxkbcommon -lm

CONFIG = config-seatwave.c
CFILES	= jrwm.c layout.c history.c activities.c palette.c modes.c mosaic.c canvas.c animation.c geometry.c panels.c catalog.c preview.c desktop.c bindings.c gestures.c keyconfig.c $(CONFIG) $(PROTOC)
OFILES	= $(CFILES:.c=.o)
HFILES	= jrwm.h catalog.h palette.h $(PROTOH)
PROTODIR = ./protocol


# Generated file variables.

PROTOS	= $(PROTODIR)/river-layer-shell-v1.xml $(PROTODIR)/river-window-management-v1.xml $(PROTODIR)/river-xkb-bindings-v1.xml $(PROTODIR)/viewporter.xml \
          $(PROTODIR)/ext-foreign-toplevel-list-v1.xml $(PROTODIR)/ext-image-capture-source-v1.xml \
          $(PROTODIR)/ext-image-copy-capture-v1.xml
PROTOC	= $(PROTOS:.xml=.c)
PROTOH	= $(PROTOS:.xml=.h)


# Manual targets that you would actually want to call.

jrwm	: $(OFILES)
	$(CC) -o jrwm $(CFLAGS) $(OFILES) $(LDFLAGS) $(shell pkg-config --libs pangocairo gio-unix-2.0 gtk+-3.0 json-c libinput libudev libsystemd)
$(OFILES)	: $(HFILES)

test_wm.o: jrwm.c $(HFILES)
	$(CC) $(CFLAGS) $(shell pkg-config --cflags glib-2.0) -Dmain=jrwm_main -c jrwm.c -o $@

test_seats test_workflow: %: %.o test_wm.o $(filter-out jrwm.o,$(OFILES))
	$(CC) -o $@ $^ $(LDFLAGS) $(shell pkg-config --libs pangocairo gio-unix-2.0 gtk+-3.0 json-c libinput libudev libsystemd)

test_catalog: test_catalog.o catalog.o
	$(CC) -o $@ $^ $(shell pkg-config --libs gio-unix-2.0)

check: jrwm test_geometry.o test_seats test_catalog test_workflow
	$(CC) -o test_geometry test_geometry.o geometry.o
	./jrwm --default-config | ./jrwm --check-config /dev/stdin
	./test_geometry
	./test_seats
	./test_workflow
	./test_catalog

test_workflow.o test_catalog.o test_seats.o test_geometry.o: $(HFILES)

clean	:
	rm -f jrwm test_workflow test_workflow.o test_catalog test_catalog.o test_wm.o test_seats test_seats.o test_geometry test_geometry.o $(PROTOC) $(OFILES) $(PROTOH)

install	: jrwm
	$(MKDIR_P) $(BINDIR)
	$(INSTALL) jrwm $(BINDIR)
	$(MKDIR_P) $(MANDIR)/man1
	cp doc/jrwm.1 $(MANDIR)/man1
	chmod 644 $(MANDIR)/man1/jrwm.1

.PHONY: check clean install


# XML file conversion.

.SUFFIXES: .xml .c .h

.c.o:
	$(CC) -c $< -o $@ $(CFLAGS) $(shell pkg-config --cflags pangocairo gio-unix-2.0 gtk+-3.0 json-c libinput libudev libsystemd)

.xml.c	:
	wayland-scanner private-code $< $@

.xml.h	:
	wayland-scanner client-header $< $@
