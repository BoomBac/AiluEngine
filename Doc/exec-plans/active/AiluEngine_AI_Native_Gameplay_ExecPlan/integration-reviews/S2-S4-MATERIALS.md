# S2 S4 material-slot shared approval

Status: APPROVED_SHARED_COMMIT. S4-M2 remains NOT_PASS; this approves exact source delivery, not final game visual or owner runtime.

Domain source:3c3aa5f9db79ebd06410427ca741069bbc60e06e, parent8b8f034977707d24af3df508843c0fefbf295355.
Independent shared origin:7c6681eb3ba88d4040130e3b455614bcc1a1f53e, parent3c3aa5f9db79ebd06410427ca741069bbc60e06e.
Only paths:Editor/Inc/Automation/AutomationCommand.h and Editor/Src/Automation/AutomationCommand.cpp.
No Physics/UI delta, combined private tree or managed preset is delivered to S2. Use cherry-pick -x and verify all release blobs/hashes.

Contract:explicit0..64Material GUID slots, empty-string null slot, []clear; staged current published typed refs. Undo owns both original
vectors and restores them exactly, including differing lengths and retained refs with empty GUIDs. Existing weak actual Scene/fullEntity
and pending-delete protection applies; existing full-component Remove Undo remains. No renderer fallback or implicit mesh-side materials.

Formal compiled source2041abbe3c223c66737ce22d9158333f74114169: one build-debug batch Editor/AnimationPreviewAutomationSmoke/package_player
PASS63.002s/exit0; affected actual CPU187/0PASS/exit0. Original149checks remain;38new material checks cover strict input,64/65boundary,
complete owning Undo, publication replacement, failed transaction revision/dirty restoration and entity/Scene lifetime rejection.
These are formal combined binary evidence. Owner independent build/runtime remains NOT_RUN; only provenance/static application requested.

R/s4-m2-skeletal-materials-20261205-01/{independent-release,approval}.json records exact parent/tree/path Git blobs/normalized SHA and
root candidate a6790176 provenance. T/integration-shared/combat-sandbox/{build-skeletal-materials-01.json,material-cpu-01/receipt.json,
binary-context-skeletal-materials.json} preserves actual logs/hash context. Original f0cbb game binaries are archived in the release root.
Actual regular Scene characters/materials/animation visual and complete game replay/Cook/Player remain pending.
