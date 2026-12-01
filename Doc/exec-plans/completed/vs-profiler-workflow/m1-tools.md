# M1: repeatable capture and analysis

## Implementation
Replace both hard-coded sample-unit explanations with the trace's actual interval. Test real report output at 1, 10 and 0.25ms;
verify JSON interval/sample counts remain unchanged. Keep all test/build/cache artifacts on F:.
Add bounded VS CPU capture with explicit target PID or owned launch, verified collector/config defaults, GUID sessions, identity metadata,
successful-start-only stop and optional automatic parsing. Resolve dotnet without depending on PATH; isolate analyzer build outputs.
Document exact tested launch/attach boundaries, matching PDB requirements, per-module symbol coverage and sampling interpretation.
Update the existing performance skill rather than adding another workflow hierarchy.

## Tests / Acceptance Criteria
- Real ReportBuilder regression tests pass at all three sampling intervals.
- PowerShell syntax and relevant success/failure ownership paths are verified.
- A short real CPU smoke can produce a nonempty diagsession and parse target samples with matching project symbols.
- Documentation and skill commands match final script parameters and scope. Review diff before M2.

## Outcome
Accepted: three-interval tests, real 501-sample reparse, AST/mock ownership cases, native capture and wrapper/default-F build+parse passed.
Later real Editor validation added runtime-DLL prerequisites, readiness/frame checks and symbol/stack interpretation boundaries to docs/skill.
