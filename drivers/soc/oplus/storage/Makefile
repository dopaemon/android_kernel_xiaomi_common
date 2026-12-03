# SPDX-License-Identifier: GPL-2.0-only
ccflags-y += -I$(srctree)/drivers/scsi

obj-$(CONFIG_OPLUS_FEATURE_IO_PRIORITY) += oplus_io_priority.o
obj-$(CONFIG_OPLUS_FEATURE_UFS_FASTDISCARD) += oplus_ufs_fastdiscard.o
obj-$(CONFIG_OPLUS_FEATURE_RESCTRL) += oplus_resctrl_drv.o
oplus_resctrl_drv-y := oplus_resctrl.o oplus_iocost.o
