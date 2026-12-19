# MCP Benchmark Report

- Timestamp (UTC): `2026-12-17T12:24:09+00:00`
- Label: `windows-localhost`
- Endpoint: `http://127.0.0.1:8765/mcp`
- OS: `Windows-11-10.0.26320-SP0`
- Python: `3.14.7`
- MCP SDK: `2.3.0`
- Warmup: `3`, formal samples per mode: `30`
- Timing: client-side `time.perf_counter()`, P95 nearest-rank `sorted[ceil(0.95*n)-1]`, failures counted separately
- Server side: `server.log` middleware `duration_ms` (includes SDK dispatch and tool handler)
- Fixed payload: `{"tool": "ping", "arguments": {"message": "benchmark-ping"}}`

## cold

| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 30 | 0 | 100.0 | 10.246 | 10.102 | 10.77 | 9.559 | 13.728 | 97.124 |

| Phase | Count | Mean ms | Median ms | P95 ms | Min ms | Max ms |
|---|---:|---:|---:|---:|---:|---:|
| init | 30 | 3.343 | 3.269 | 3.744 | 2.85 | 6.07 |
| discovery | 30 | 3.652 | 3.594 | 4.186 | 3.125 | 4.304 |
| call | 30 | 2.957 | 2.993 | 3.346 | 2.562 | 3.427 |

- Server-side ping handler: expected=30 observed=30 mean=0.31 median=0.295 p95=0.395 max=0.526 ms

## reused-http

| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 30 | 0 | 100.0 | 9.276 | 9.222 | 10.711 | 8.216 | 10.918 | 107.7 |

| Phase | Count | Mean ms | Median ms | P95 ms | Min ms | Max ms |
|---|---:|---:|---:|---:|---:|---:|
| init | 30 | 2.114 | 2.04 | 2.576 | 1.694 | 2.784 |
| discovery | 30 | 3.922 | 3.952 | 4.631 | 3.232 | 5.085 |
| call | 30 | 3.036 | 2.96 | 3.522 | 2.528 | 3.852 |

- Server-side ping handler: expected=30 observed=30 mean=0.326 median=0.314 p95=0.429 max=0.455 ms

## reused-session

| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 30 | 0 | 100.0 | 1.933 | 1.886 | 2.441 | 1.609 | 2.489 | 516.566 |

- Session setup: initialize=3.336 ms, discovery=3.912 ms, protocol=2025-11-25, server=Local MCP Test 0.1.0

- Server-side ping handler: expected=30 observed=30 mean=0.229 median=0.215 p95=0.335 max=0.338 ms

## concurrency

| Level | Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 30 | 30 | 0 | 100.0 | 2.04 | 1.954 | 2.635 | 3.618 | 488.938 |
| 2 | 30 | 30 | 0 | 100.0 | 2.793 | 2.609 | 3.168 | 7.547 | 690.079 |
| 4 | 30 | 30 | 0 | 100.0 | 6.062 | 5.28 | 13.301 | 14.805 | 621.843 |
| 8 | 30 | 30 | 0 | 100.0 | 14.284 | 11.308 | 30.071 | 31.485 | 509.865 |

- Level 1 server-side: observed=30 mean=0.235 median=0.219 p95=0.335 max=0.39
- Level 2 server-side: observed=30 mean=0.247 median=0.24 p95=0.317 max=0.512
- Level 4 server-side: observed=30 mean=0.914 median=0.845 p95=1.869 max=2.524
- Level 8 server-side: observed=30 mean=1.654 median=1.708 p95=3.031 max=5.565

## http-probe

| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 30 | 0 | 100.0 | 1.384 | 1.319 | 1.791 | 1.14 | 1.934 | 720.873 |

- Note: Authenticated raw HTTP POST JSON-RPC initialize; equivalent HTTPS RTT probe, not a full MCP SDK session

## Notes

- Layered differences are estimates; no precise network attribution is claimed.
- Failures remain in raw JSON and are excluded only from phase aggregates where a phase was not reached.
- No Bearer Token or Authorization header is written to this report; only the fixed benchmark message is recorded.
