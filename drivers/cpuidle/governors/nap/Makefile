# SPDX-License-Identifier: GPL-2.0-only
obj-$(CONFIG_CPU_IDLE_GOV_NAP) += cpuidle_gov_nap.o
cpuidle_gov_nap-y := nap.o nap_fpu.o nap_fpu_scalar.o nap_fpu_neon.o

# Isolate all FP code from the scheduler and IRQ-disabled callbacks.
# No cross-TU inlining into the integer side, even with ThinLTO.
nap_fp_remove := -mgeneral-regs-only $(CC_FLAGS_LTO)
CFLAGS_REMOVE_nap_fpu.o        += $(nap_fp_remove)
CFLAGS_REMOVE_nap_fpu_scalar.o += $(nap_fp_remove)
CFLAGS_REMOVE_nap_fpu_neon.o   += $(nap_fp_remove)
nap_fp_flags := -ffreestanding -ffp-contract=off
CFLAGS_nap_fpu.o        += $(nap_fp_flags)
CFLAGS_nap_fpu_scalar.o += $(nap_fp_flags) -fno-tree-vectorize -fno-tree-slp-vectorize
CFLAGS_nap_fpu_neon.o   += $(nap_fp_flags)
