# KernelSU-Next / SUSFS integration

This integration targets the Xiaomi Android 15 / Linux 6.6.164 tree at
`7e57bed7d601`. It uses the WildKernels recipe with the official KernelSU-Next
`dev` sources and the matching Android 15 / 6.6 branch from simonpunk.

## Sources

| Component | Repository | Revision |
| --- | --- | --- |
| Recipe | https://github.com/WildKernels/GKI_KernelSU_SUSFS (`main`) | `e09f64b32b5e3cce57aa939e7c8c3b5583ed33dd` |
| KernelSU-Next | https://github.com/KernelSU-Next/KernelSU-Next (`dev`) | `27f6c02a92446178d48e685abb76899e4be0562d` |
| SUSFS | https://gitlab.com/simonpunk/susfs4ksu (`gki-android15-6.6`) | `d7351e7bafb92a4e4ada170c96311ddb7a9b1815` |
| Patch collection | https://github.com/WildKernels/kernel_patches (`main`) | `14baf6a7b405cb60405cbbed4dfa6909003cca33` |
| Baseband Guard | https://github.com/vc-teahouse/Baseband-guard | `48d9fdea643bcb41d204541400e9d8656b97a54f` |
| NoMount | https://github.com/maxsteeel/nomount (`dev`) | `2e696f6dabd24617285119b39a90129663f8d711` |
| DroidSpaces | https://github.com/ravindu644/Droidspaces-OSS | `cdadb9eb5d0f86aacffff60776333e6f6b73a30a` |

The component sources live in the kernel tree. The symlink at
`drivers/kernelsu` points to `../KernelSU-Next/kernel`. The manager, userspace
tools and UAPI come from the same official revision as the driver. Use the
official Manager for this revision. The driver checks the official signing
certificate and no longer includes the additional pershoot certificate.

## Application order

1. Import the official KernelSU-Next source tree into `KernelSU-Next/`.
2. Update the kernel patch and `fs/susfs.c` from simonpunk. The headers
   are unchanged upstream since `f98f08223bbf`. Preserve the local header
   additions, the existing priority helper guard and the fanotify fix.
3. Integrate the built-in driver with the SUSFS 2.4.0 patch and WildKernels'
   Next compatibility patches. The upstream task marker refactor at
   `27f6c02a9244` changes the context in `hook/setuid_hook.c` and
   `policy/app_profile.c`. The built-in configuration uses the SUSFS
   versions of those two call sites.
4. Pin the driver version to 33766 (30000 plus 3766 upstream commits)
   and the latest ancestor tag `v3.4.2` in `KernelSU-Next/kernel/Kbuild`.
   The following existing device integrations remain unchanged.
5. Apply the Android 15 / 6.6 BBRv3 patch and integrate Baseband Guard.
6. Apply DroidSpaces' `fix_sysvipc_kabi_6_7_8` patch, then the 6.6 NTSync
   compatibility patch, NTSync base patch and Unicode 6.1+ fix.
7. Integrate NoMount and enable the recipe's default feature configuration
   in `arch/arm64/configs/gki_defconfig`. Add the Xiaomi
   `device_find_any_child` ABI symbol from the device action.

## Adaptations to this tree

- BBRv3: retain the existing `tcp_in_ack_event()` call and pass `&rs` to
  `tcp_process_tlp_ack()` at its current location. Omit the upstream patch's
  unrelated comment typo (`from:->`).
- DroidSpaces: retain the existing runtime-verification block following the
  task ABI reserves; the patch's old trailing comment context is obsolete.
  The SYSVIPC fields still occupy ABI reserves 6/7/8 as upstream intended.
- Component versions are pinned in their build files because subtree imports
  share the kernel Git repository. This prevents reporting the enclosing
  kernel's commit count or SHA as a component version.
- The kernel Makefile name, localversion, `scripts/setlocalversion`, Xiaomi
  build configuration and `wonder.fragment` are preserved. The branding and
  dirty-flag rewrite actions are intentionally omitted.
- The Samsung min_kdp shim is not added to this Xiaomi device tree.
- The old-sublevel SUSFS context fixes are unnecessary on 6.6.164.

## Validation

The 6.6.164 check used Clang and LLD 19.1.4 with ThinLTO and the ARM64 GKI
configuration. The following targets compiled successfully.

```sh
make O=../out ARCH=arm64 LLVM=1 gki_defconfig
make O=../out ARCH=arm64 LLVM=1 CONFIG_LLVM_POLLY= CONFIG_UAPI_HEADER_TEST=n -j8 \
    drivers/kernelsu/ fs/susfs.o security/selinux/ kernel/kallsyms.o \
    block/ioprio.o drivers/input/input.o fs/exec.o fs/namei.o fs/namespace.o \
    fs/notify/fdinfo.o fs/open.o fs/proc/base.o fs/proc/bootconfig.o \
    fs/proc/fd.o fs/proc/task_mmu.o fs/proc_namespace.o fs/read_write.o \
    fs/readdir.o fs/stat.o fs/statfs.o fs/super.o kernel/reboot.o \
    kernel/sys.o mm/memory.o net/unix/af_unix.o security/baseband-guard/
```

A relocatable link of the KernelSU, SUSFS, SELinux and kernel patch objects
resolved all KernelSU and SUSFS references. The host kallsyms tool built and
processed the symbol map from this link.

The test toolchain lacks Polly. The Xiaomi header test previously failed on
types in `include/uapi/media/ispv3_defs.h`. Both overrides apply only to the
test command. The committed defconfig retains both options.

The earlier Clang 18 vmlinux result predates this update. Full vmlinux
linking, device boot and Manager operation remain untested for this revision.
