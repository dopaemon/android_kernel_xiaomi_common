#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0

import os
import subprocess
import sys
import time

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
import _damon_sysfs


def read_snapshots(scheme):
    path = os.path.join(scheme.sysfs_dir(), 'stats', 'nr_snapshots')
    with open(path) as f:
        return int(f.read())


def measure(sz_region):
    # Access two regions for two seconds each.
    proc = subprocess.Popen(['./access_memory', '2', str(sz_region), '2000'])

    kdamonds = _damon_sysfs.Kdamonds([_damon_sysfs.Kdamond(
            contexts=[_damon_sysfs.DamonCtx(
                ops='vaddr',
                targets=[_damon_sysfs.DamonTarget(pid=proc.pid)],
                schemes=[
                    _damon_sysfs.Damos(
                        access_pattern=_damon_sysfs.DamosAccessPattern(
                            # >= 25% access rate, >= 200ms age
                            nr_accesses=[5, 20], age=[2, 2**64 - 1]),
                        # aggregation interval (100 ms) is used
                        apply_interval_us=0),
                    # use 10ms apply interval
                    _damon_sysfs.Damos(
                        access_pattern=_damon_sysfs.DamosAccessPattern(
                            # >= 25% access rate, >= 200ms age
                            nr_accesses=[5, 20], age=[2, 2**64 - 1]),
                        # explicitly set 10 ms apply interval
                        apply_interval_us=10 * 1000)
                    ] # schemes
                )] # contexts
            )]) # kdamonds

    started = False
    try:
        err = kdamonds.start()
        if err is not None:
            sys.exit('kdamond start failed: %s' % err)

        started = True
        while proc.poll() is None:
            time.sleep(0.1)
            err = kdamonds.kdamonds[0].update_schemes_stats()
            if err is not None:
                sys.exit('stats update failed: %s' % err)
        if proc.returncode:
            sys.exit('access_memory failed: %d' % proc.returncode)
        schemes = kdamonds.kdamonds[0].contexts[0].schemes
        # nr_tried counts matching regions. nr_snapshots directly counts
        # completed scheme passes, even when no region matched.
        snapshots = [read_snapshots(s) for s in schemes]
        check_ratio('snapshots', *snapshots)
        return [scheme.stats.nr_tried for scheme in schemes]
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait()
        # The target may exit before its monitor observes the exit.
        # Stop our monitor before reconfiguring nr_kdamonds.
        if started:
            err = kdamonds.kdamonds[0].stop()
            if err is not None:
                sys.exit('kdamond stop failed: %s' % err)


def check_ratio(name, reference, fast):
    print('%s: %d / %d' % (name, fast, reference))
    if not reference or fast < 9 * reference:
        sys.exit('%s: expected at least nine fast passes per reference' % name)


def main():
    # As in the WSS test, DAMON does not flush the TLB. On CPUs with
    # large TLBs a 10 MiB workload can yield very few reference samples.
    # Grow the working set only when the ratio is undefined.
    for mib in (20, 40, 80, 160):
        reference, fast = measure(mib * 1024 * 1024)
        if reference:
            break
        print('%d MiB: no reference samples' % mib)
    else:
        sys.exit('no reference samples up to 160 MiB')

    # The 10 ms scheme should run ten times as often as the 100 ms one.
    # Retain the original timing tolerance on matching regions as well.
    check_ratio('tried regions', reference, fast)


if __name__ == '__main__':
    main()
