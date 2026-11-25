# M0 tool inventory

The original evidence remains at `F:/AiluEngine/TestArtifacts/Editor_HeapStacks_20261125_01`. M0 writes its index, byte-for-byte script copies and replay artifacts to `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M0_20261125`. Paths below are relative to the evidence root. `evidence_index.json` lists both the original paths and SHA256 digests of the preserved candidates.

| Existing entry | Inputs and outputs | Requirements and reuse |
|---|---|---|
| `analyze_heap.py` | UMDH and VMMap → allocation, module and call-site tables | Python and optional LLVM symbolizer. LLVM and build paths are machine-specific. The UMDH parser and module matching work offline. |
| `heap-accounting/query_heap.py` | Verified live PID → Windows debug buffer heap walk | Python/ctypes and target access. Diagnostic-only. Native structure layouts and WOW64 behavior need validation before public integration. |
| `heap-accounting/account_heap.py` | VMMap, UMDH, native heap walks → requested/free/overhead ledger | Python. Existing command writes into its input directory. Use a staged copy or the read-only M0 replay. The initial live CDB heap walk timed out and is excluded. |
| `heap-accounting/frozen/recover_missing_stacks.py` | DMP, full CDB walk, UMDH controls → missing-stack coverage, modules and call sites | Python and matching Windows heap layout. Calibrates with known UMDH stacks. Symbolization depends on matching binaries and PDBs. Historical entry writes into its own evidence tree. |
| `writecombine/writecombine_report.py`, `frozen_owners.py` | DMP and D3D12 symbol/layout observations → mapped resources and owners | Python. The native vtable/field addresses and registry address apply only to that exact dump/build. Treat this as a case decoder. |
| `writecombine/map_trace_report.py`, `wddm_trace_report.py` | Same-process mapping trace and VMMap → overlap and address matches | Python, no live access for replay. Range overlap can identify a mapping path. Coverage of an entire VAD requires additional commit evidence. |
| `writecombine/live/capture-d3d-maps.cdb`, `wddm-lock/lock.cdb` | CDB breakpoint callbacks → mapped CPU addresses and call stacks | Authorized debugger, matching D3D12/WDDM layouts and symptoms. Return-side volatile registers were unreliable in the first WDDM attempt. The retained script pairs thread identity at entry/return. |
| `writecombine/vad-origin-140525/continued/{trace.cdb,wcprobe.cpp,build.cmd,attribute_spans.py}` | CDB extension snapshots and same-PID VMMap → per-interval origin ledger | Visual C++ and Debugging Tools headers for the extension. The trace scripts contain local DLL paths and version-specific offsets. Analysis was replayed from a copy at M0. |
| `writecombine/vad-origin-140525/run/attribute_vads.py` | Trace scanner and CSV reader used by the precise interval analyzer | Python. The original broad live capture exceeded its readiness deadline. The successfully reused part is the offline parser. |
| `writecombine/private-rw-origin-142358/{trace.cdb,wcprobe.cpp,build.cmd}` | Device creation trace and read/write VAD commits → target allocation and queue/device origins | Same native prerequisites and explicit debugger consent. The original shell parser was not retained as a source file. M0 reconstructs its decisive handle/address and byte checks. |

## Environment and identity

- Repository base `aeb0b00b246fa05a06fac060c883ed445b1ed7c3`. The only pre-existing dirty entries were the ten untracked ExecPlan files. The historical PE files cannot be tied to a Git SHA from the retained evidence.
- VMMap 3.4. CDB and locally installed UMDH 10.0.17763.132 AMD64. Python and LLVM symbolizer were used. The indexed Editor and Engine Debug binaries match their archived SHA256 records and the local PDB CodeView GUID/age pairs.
- Historical captures used the isolated Surfel case, GTX 1050, PIX and the D3D12 Debug Layer. The baseline and Graphics captures used on-demand Tracy. The frozen Heap capture used startup UST. The baseline timestamp has legacy identity and is reported using its recorded age. Each trace/replay retains its own run ID.
- `Tools/DiagSessionProfiler/ToolLocator.cs` and `Test/RunBenchmark.py` are later integration references. M0 is independent of both.
