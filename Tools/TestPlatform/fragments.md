# Case manifest fragments

Fragments are opt-in files passed with `--fragment <file>` (repeatable) or adapter `-Fragments`. They never auto-discover other worktrees,
read another task's progress, run a service or require S1 to complete the producing task. After integration, each oracle source must resolve
within the explicit owning combined checkout. Missing/invalid sources are validation errors, never synthetic acceptance.

Shape is the same version 1 manifest with required `namespace` (`s1`..`s7`) and ids beginning `<namespace>.`. Duplicate ids are errors across
all files. Case fields and allowed placeholders follow cases.json/README; env entries require matching `allowed_environment` declarations.
Producer must provide exact argument arrays, positive timeout, resource Cpu/Gpu/Desktop, required targets/paths, verification and original oracle.
No schema field implies the workload ran. All commands retain their existing standalone interface and original result/oracle.

```json
{
  "schema_version": 1,
  "namespace": "s2",
  "cases": [
    {
      "id": "s2.example",
      "category": "CPU",
      "resource": "Cpu",
      "verification": "UNVERIFIED",
      "reason": "Illustrative contract; replace with verified producer command before execution",
      "command": ["${python}", "-B", "${worktree}/Test/ShaderTools/example.py"],
      "cwd": "${output}",
      "timeout_seconds": 60,
      "required_targets": [],
      "required_paths": ["${worktree}/Test/ShaderTools/example.py"],
      "environment": {},
      "oracle": {"kind": "exit_code", "source": "Test/ShaderTools/example.py", "description": "Producer owns assertions"},
      "artifacts": [],
      "tags": ["CPU", "s2"]
    }
  ]
}
```

The example is intentionally UNVERIFIED and references a placeholder path; it is documentation, not an executable registration.
Simulation of s2/s4/s7 namespaces lives entirely in Test/TestPlatform/delivery_test.py and never reads or changes those task directories.
