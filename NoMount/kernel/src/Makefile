# Makefile for NoMount

# Commit count in the imported NoMount tree (cd1cc931bafe).
NOMOUNT_COMMITS := 880
ccflags-y += -DNOMOUNT_COMMIT_COUNT=\"$(NOMOUNT_COMMITS)\"

obj-$(CONFIG_NOMOUNT) += nomount.o
ccflags-y += -std=gnu11 -Wno-declaration-after-statement -O3

ifeq ($(shell grep -qE '\(\*[[:space:]]*__get\)' $(srctree)/include/linux/xattr.h 2>/dev/null && echo 1 || echo 0),1)
ccflags-y += -DNM_HAS_XATTR__GET
endif

# Older kernels may backport the four-argument statx/getattr API.
ifeq ($(shell grep -qE 'vfs_getattr_nosec([^;]*,){3}' $(srctree)/include/linux/fs.h 2>/dev/null && echo 1 || echo 0),1)
ccflags-y += -DNM_HAS_GETATTR_REQUEST_MASK
endif

# Some downstream kernels remove ->iterate from file_operations while
# keeping an older LINUX_VERSION_CODE. Detect the field signature directly.
ifeq ($(shell grep -w iterate $(srctree)/include/linux/fs.h 2>/dev/null | grep -q dir_context && echo 1 || echo 0),1)
ccflags-y += -DNM_HAS_ITERATE
endif
