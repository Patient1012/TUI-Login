CC      ?= cc
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin

TARGET  := tuilogin
SRCDIR  := src
OBJDIR  := build

SRC     := $(wildcard $(SRCDIR)/*.c)
OBJ     := $(SRC:$(SRCDIR)/%.c=$(OBJDIR)/%.o)
DEP     := $(OBJ:.o=.d)

CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wpedantic -D_GNU_SOURCE
CFLAGS  += -I$(SRCDIR)
LDFLAGS ?=
LDLIBS  := -lncurses -lpam

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OBJDIR)/%.o: $(SRCDIR)/%.c | $(OBJDIR)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR):
	mkdir -p $(OBJDIR)

clean:
	rm -rf $(OBJDIR) $(TARGET)

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

-include $(DEP)
