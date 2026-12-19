# Dot M2 Remote MCP Benchmark (Retest PASS)

- Raw JSON: `reports/m2-benchmark-dot.json`
- Original failed run (preserved): `reports/m2-benchmark-dot-failed-run.json`
- Endpoint: `https://happen-pixels-bullet-housewares.trycloudflare.com/mcp`
- Environment: Linux x86_64 (Dot cloud), Python 3.12.16, MCP SDK 2.3.0
- Timestamp (UTC): `2026-12-17T13:39:22+00:00`
- Warmup 3, formal samples 30 per mode/level; P95 nearest-rank `sorted[ceil(0.95*n)-1]`
- Fixed payload: `ping {"message":"benchmark-ping"}`

## cold

- Success: 30/30 (100%), 0 failures
- Total: mean 8604.875 ms, median 8196.129 ms, P95 20394.106 ms, min 4888.438 ms, max 20621.41 ms
- Initialize: mean 3840.215 ms / median 3558.484 ms / P95 8104.096 ms
- Discovery (`tools/list`): mean 3769.624 ms / median 3671.927 ms / P95 5187.014 ms
- Call: mean 991.901 ms / median 382.99 ms / P95 984.138 ms

## reused-http

- Success: 30/30 (100%), 0 failures
- Total: mean 5489.536 ms, median 5118.894 ms, P95 6458.792 ms, min 3771.677 ms, max 20395.353 ms
- Initialize: mean 653.539 ms / median 595.077 ms / P95 1356.388 ms
- Discovery: mean 4164.508 ms / median 3779.166 ms / P95 4967.73 ms
- Call: mean 670.97 ms / median 386.725 ms / P95 1355.9 ms

## reused-session

- Success: 30/30 (100%), 0 failures
- Call latency: mean 634.252 ms, median 374.625 ms, P95 1345.084 ms, min 350.787 ms, max 1351.837 ms
- One-time setup: initialize 3106.02 ms, discovery 4768.259 ms

## http-probe (not full MCP)

- Success: 30/30 (100%), 0 failures
- Mean 711.366 ms, median 375.091 ms, P95 2155.872 ms, min 352.994 ms, max 3905.611 ms

## concurrency

| Level | Success | Mean ms | Median ms | P95 ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 30/30 | 512.796 | 370.009 | 1007.321 | 1154.64 | 1.95 |
| 2 | 30/30 | 857.331 | 620.835 | 1778.879 | 5877.148 | 2.061 |
| 4 | 30/30 | 1833.297 | 609.25 | 12691.919 | 12725.923 | 1.797 |
| 8 | 30/30 | 1845.932 | 779.82 | 5828.374 | 5830.571 | 3.704 |

## Original failed run disposition

The first Dot run (`m2-benchmark-dot-failed-run.json`) failed only in `reused-http`: 0/30 with `RuntimeError: Cannot open a client instance more than once.` caused by `dot_benchmark.py` entering a shared `httpx2.AsyncClient` context twice. `cold`, `reused-session`, `http-probe`, and all concurrency levels succeeded 30/30 in that run. The script was fixed so reused HTTP clients are opened once by the mode owner; local smoke and the retest above passed all modes.
