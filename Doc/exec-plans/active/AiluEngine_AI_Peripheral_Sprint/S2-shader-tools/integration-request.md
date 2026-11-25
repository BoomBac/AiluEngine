# S2 integration request

## Status

No shared registration/CMake/Engine API change is requested. All executable entry points are standalone tools or registrations inside the existing VS Code extension.
The implementation touches only this task's Write Allowlist. Shared build files, engine/runtime shader/cache formats, environment scripts and other task plans remain unchanged.

## Review / Validation / Rollback

Review milestone commits and `maintainer-guide.md`; exact evidence is in `progress.md`. No cross-task manifest registration has been performed.
After maintainer integration, rerun isolated `Run-Acceptance.ps1` and the actual private-VSIX host smoke if extension code changes.
Rollback is the task's commits in reverse order; there is no glue patch to remove. No automatic merge or push was performed.

## Follow-up

GPU Playground preview and runtime variant/cache equivalence remain unsupported and are not acceptance claims. Any future native engine preview needs a separately scoped request.
Archive this completed task plan only when the coordinator is authorized to move it outside the current task Write Allowlist.
