# MCP Benchmark Report

- Timestamp (UTC): `2026-12-17T12:48:31+00:00`
- Label: `windows-public-http2`
- Endpoint: `https://wires-alike-firefox-sentence.trycloudflare.com/mcp`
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
| 30 | 30 | 0 | 100.0 | 5723.121 | 5648.416 | 8609.588 | 2992.121 | 12065.153 | 0.175 |

| Phase | Count | Mean ms | Median ms | P95 ms | Min ms | Max ms |
|---|---:|---:|---:|---:|---:|---:|
| init | 30 | 1821.445 | 1707.385 | 4082.194 | 786.125 | 4500.012 |
| discovery | 30 | 3009.18 | 2762.02 | 5886.266 | 1425.825 | 6189.974 |
| call | 30 | 892.075 | 925.514 | 1845.097 | 397.081 | 1995.182 |

- Server-side ping handler: expected=30 observed=30 mean=0.359 median=0.352 p95=0.428 max=0.457 ms

## reused-session

| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 30 | 0 | 100.0 | 882.483 | 643.809 | 1960.933 | 400.029 | 4553.46 | 1.133 |

- Session setup: initialize=2040.275 ms, discovery=2857.895 ms, protocol=2025-11-25, server=Local MCP Test 0.1.0

- Server-side ping handler: expected=30 observed=30 mean=0.361 median=0.344 p95=0.453 max=0.454 ms

## Notes

- Layered differences are estimates; no precise network attribution is claimed.
- Failures remain in raw JSON and are excluded only from phase aggregates where a phase was not reached.
- No Bearer Token or Authorization header is written to this report; only the fixed benchmark message is recorded.
