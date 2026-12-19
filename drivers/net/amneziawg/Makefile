# SPDX-License-Identifier: GPL-2.0
# Based on amnezia-vpn/amneziawg-linux-kernel-module at
# 63ed35de3d3f135b17e8eae0b84949e7700303be, using Linux 6.6 crypto APIs.

ccflags-y := -D'pr_fmt(fmt)=KBUILD_MODNAME ": " fmt'
ccflags-$(CONFIG_AMNEZIAWG_DEBUG) += -DDEBUG

amneziawg-y := main.o noise.o device.o peer.o timers.o queueing.o send.o \
	       receive.o socket.o peerlookup.o allowedips.o ratelimiter.o \
	       cookie.o netlink.o junk.o header_protection.o

obj-$(CONFIG_AMNEZIAWG) := amneziawg.o
