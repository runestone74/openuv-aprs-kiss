# Host checks only. The radio app is built by the Open-UV5R-Mini web builder.
CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -Iaprs_kiss
FW ?= /tmp/openuv/src

.PHONY: test syntax

test: tests/host_test
	./tests/host_test

tests/host_test: tests/host_test.c aprs_kiss/kiss.c aprs_kiss/gatt_kiss.c aprs_kiss/fcache.c aprs_kiss/aprspos.c aprs_kiss/kiss.h aprs_kiss/gatt_kiss.h aprs_kiss/fcache.h aprs_kiss/aprspos.h
	$(CC) $(CFLAGS) -o $@ tests/host_test.c aprs_kiss/kiss.c aprs_kiss/gatt_kiss.c aprs_kiss/fcache.c aprs_kiss/aprspos.c -lm

syntax:
	$(CC) -std=c11 -Wall -Wextra -Werror -fsyntax-only -I$(FW) -Iaprs_kiss aprs_kiss/aprs_kiss.c
