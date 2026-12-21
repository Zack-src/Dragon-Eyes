CC = gcc
INCLUDES = -Iinc
CFLAGS := -O2 -std=c99 \
          $(INCLUDES)
CFLAGS += -DLEVEL=3

tool: tool.c
	$(CC) $(CFLAGS) -o $@ $<
