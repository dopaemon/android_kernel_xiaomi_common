#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Report main-thread waits and per-layer FrameTimeline data from local traces."""

import argparse
import csv
import io
from pathlib import Path
import re
import subprocess
import sys

# Report each process lifetime and surface separately. An app can submit
# several layers under one frame token. Never add their frame counts together.
QUERY = """
WITH app AS (
  SELECT upid, pid FROM process WHERE name = {process}
), samples AS (
  SELECT app.upid, app.pid, t.tid, s.dur
  FROM app JOIN thread t USING (upid) JOIN thread_state s USING (utid)
  WHERE {thread} AND s.state IN ('R', 'R+') AND s.dur > 0
), frames AS (
  SELECT a.upid, a.pid, f.layer_name, f.dur, f.jank_type, f.present_type
  FROM app a JOIN actual_frame_timeline_slice f USING (upid)
  WHERE f.surface_frame_token IS NOT NULL AND f.dur > 0
), timings AS (
  SELECT 'runnable' AS metric, upid, pid, CAST(tid AS TEXT) AS scope,
         COUNT(*) AS samples, PERCENTILE(dur, 50) AS p50,
         PERCENTILE(dur, 95) AS p95, PERCENTILE(dur, 99) AS p99,
         NULL AS dropped, NULL AS app_missed
  FROM samples GROUP BY upid, pid, tid
  UNION ALL
  SELECT 'surface', upid, pid, layer_name, COUNT(*),
         PERCENTILE(CASE WHEN present_type != 'Dropped Frame' THEN dur END, 50),
         PERCENTILE(CASE WHEN present_type != 'Dropped Frame' THEN dur END, 95),
         PERCENTILE(CASE WHEN present_type != 'Dropped Frame' THEN dur END, 99),
         SUM(present_type = 'Dropped Frame'),
         SUM(jank_type GLOB '*App Deadline Missed*')
  FROM frames GROUP BY upid, pid, layer_name
  UNION ALL
  SELECT 'trace_error', NULL, NULL, name, SUM(value), NULL, NULL, NULL, NULL, NULL
  FROM stats WHERE severity IN ('error', 'data_loss') AND value > 0
  GROUP BY name
)
SELECT metric, upid, pid, scope, samples, ROUND(p50/1e6, 3) AS p50_ms,
       ROUND(p95/1e6, 3) AS p95_ms, ROUND(p99/1e6, 3) AS p99_ms,
       dropped, app_missed
FROM timings ORDER BY upid, metric, scope
"""


def literal(value):
    return "'" + value.replace("'", "''") + "'"


def analyze(tool, path, sql):
    if not path.is_file() or not path.stat().st_size:
        raise ValueError(f'{path} is missing or empty')
    result = subprocess.run(
        [tool, 'query', '--format', 'csv', str(path.resolve()), sql],
        capture_output=True, text=True)
    if result.returncode:
        raise ValueError(result.stderr.strip() or 'Perfetto query failed')
    return list(csv.DictReader(io.StringIO(result.stdout)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('process', help='exact Android process name')
    parser.add_argument('traces', type=Path, nargs='+')
    parser.add_argument('--thread', help='exact thread name (defaults to the main thread)')
    parser.add_argument('--processor', default='trace_processor_shell',
                        help='Perfetto trace_processor_shell executable')
    args = parser.parse_args()
    if not re.fullmatch(r'[A-Za-z0-9_.:]+', args.process):
        parser.error('Expected an Android process name')
    thread = 't.tid = app.pid' if not args.thread else 't.name = ' + literal(args.thread)
    sql = QUERY.format(process=literal(args.process), thread=thread)
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(['trace', 'metric', 'upid', 'pid', 'thread_id_or_layer', 'samples',
                     'p50_ms', 'p95_ms', 'p99_ms', 'dropped', 'app_missed'])
    incomplete = False
    for path in args.traces:
        rows = analyze(args.processor, path, sql)
        for row in rows:
            writer.writerow([str(path), *row.values()])
        kinds = {row['metric'] for row in rows}
        if 'trace_error' in kinds:
            print(f'{path} has trace errors or data loss', file=sys.stderr)
            incomplete = True
        for kind in ['runnable', 'surface']:
            if kind not in kinds:
                print(f'{path} has no matching {kind} samples', file=sys.stderr)
                incomplete = True
    return int(incomplete)


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, csv.Error, KeyError) as error:
        sys.exit(str(error))
