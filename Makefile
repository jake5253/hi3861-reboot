# hi3861-reboot: ask the Hi3861L to reset the T31 (see README.md)
#
# Camera build (static), e.g. with the Thingino toolchain:
#   make CROSS_COMPILE=/home/j/Development/thingino_firmware_master/output/master/anran_c2_t31zl_mis2008_hi3861-3.10.14-uclibc/host/bin/mipsel-linux-
# Host self-test:
#   make test

CROSS_COMPILE ?=
CC := $(CROSS_COMPILE)gcc
CFLAGS += -std=c99 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -static -s

.PHONY: all test clean

all: hi3861-reboot

hi3861-reboot: hi3861-reboot.c
	$(CC) $(CFLAGS) -o $@ $<

test: hi3861-reboot.c
	gcc -std=c99 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -o hi3861-reboot-host $<
	./hi3861-reboot-host -T
	rm -f hi3861-reboot-host

clean:
	rm -f hi3861-reboot hi3861-reboot-host
