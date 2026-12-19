# MCP Benchmark Report

- Timestamp (UTC): `2026-12-17T12:26:22+00:00`
- Label: `windows-public`
- Endpoint: `https://achievements-matched-diagram-bond.trycloudflare.com/mcp`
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
| 30 | 30 | 0 | 100.0 | 4362.407 | 3973.356 | 6668.087 | 2534.178 | 7721.457 | 0.229 |

| Phase | Count | Mean ms | Median ms | P95 ms | Min ms | Max ms |
|---|---:|---:|---:|---:|---:|---:|
| init | 30 | 1529.411 | 1114.774 | 3712.222 | 771.311 | 3757.259 |
| discovery | 30 | 2066.987 | 1662.903 | 4124.996 | 1164.115 | 5730.841 |
| call | 30 | 765.569 | 632.966 | 1442.07 | 394.873 | 1594.219 |

- Server-side ping handler: expected=30 observed=30 mean=0.366 median=0.35 p95=0.49 max=0.528 ms

## reused-http

| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 27 | 3 | 90.0 | 3652.894 | 3534.981 | 5715.651 | 262.966 | 6506.124 | 0.274 |

| Phase | Count | Mean ms | Median ms | P95 ms | Min ms | Max ms |
|---|---:|---:|---:|---:|---:|---:|
| init | 27 | 633.842 | 422.709 | 1151.918 | 392.088 | 2303.456 |
| discovery | 27 | 2343.064 | 1982.243 | 4294.093 | 1159.002 | 4408.529 |
| call | 27 | 819.681 | 629.927 | 1670.474 | 387.752 | 1920.478 |

- Server-side ping handler: expected=27 observed=27 mean=0.358 median=0.36 p95=0.401 max=0.436 ms

## Notes

- Layered differences are estimates; no precise network attribution is claimed.
- Failures remain in raw JSON and are excluded only from phase aggregates where a phase was not reached.
- No Bearer Token or Authorization header is written to this report; only the fixed benchmark message is recorded.
