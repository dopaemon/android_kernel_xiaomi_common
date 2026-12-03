# SPDX-License-Identifier: GPL-2.0-only
ccflags-y += -I$(srctree) -I$(srctree)/drivers/soc/oplus/game_opt

obj-$(CONFIG_OPLUS_FEATURE_GAME_OPT) += oplus_game_opt_drv.o
oplus_game_opt_drv-y := \
	game_ctrl.o \
	oem_data/game_oem_data.o \
	cpu_load.o \
	cpufreq_limits.o \
	critical_task_boost.o \
	debug.o \
	dsu_freq.o \
	early_detect.o \
	fake_cpufreq.o \
	frame_load.o \
	frame_sync.o \
	multi_rt_info.o \
	multi_task_util.o \
	rt_info.o \
	task_load_track.o \
	task_util.o \
	yield_opt.o \
	frame_detect/frame_detect.o \
	task_boost/boost_proc.o \
	task_boost/heavy_task_boost.o
