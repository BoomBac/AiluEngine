# Automated Playtest (M6)

`game.Playtest()` / `ailu playtest` drives fixed-step verification over existing Editor Automation (`gameplay.start/input/step/snapshot/assert/capture/stop`, `ui.interact`, `editor.observe`) without adding a separate simulation clock or engine interpreter.

## CLI

```powershell
$env:PYTHONPATH = (Resolve-Path Tools/GameCreation).Path
python -B -m ailu playtest-validate Tools/GameCreation/examples/playtest/park_playtest.json
python -B -m ailu --project F:/MyTask/project --runner $runner --allow-write playtest Tools/GameCreation/examples/playtest/park_playtest.json --output F:/MyTask/playtest-run
```

- `playtest-validate`: offline schema, sorted/unique checkpoint, budget and input validation. Exit `0` valid, `2` invalid.
- `playtest`: requires `--allow-write` and Edit mode with no active run. Exit `0` PASS, `1` assertion/MCP failure, `2` local input failure.

## Spec (JSON v1)

Key fields:
- `version`: `1`, `scene`: canonical `project://...` URI, `seed`, `fixed_delta` (`0.0001..0.1`), `max_steps` (`1..36000`), `wall_timeout` (`<= 600`s).
- `expected_scene_revision`, `expected_scripts` (`[{uri, expected_hash}]`): optional preflight guards.
- `observe_domains`: optional subset of `["physics", "animation", "ui"]`.
- `actions`: `[{name, type}]` (`button` | `axis1d` | `axis2d` | `axis3d`).
- `inputs`: `[{step, name, value, hold_steps}]` injected via `gameplay.input` (`harness_action_override`).
- `checkpoints`: sorted non-decreasing by `step`, unique `id`, optional `ui_interactions` (`ui.interact`), bounded `snapshot` selectors, `assert` (native `gameplay.assert` + bounded SDK predicates: `entity_position`, `entity_moved`, `entity_count`, `event_count`, `event_payload`, `event_sequence`, `ui_text`, `ui_value`, `ui_visible`, `ui_element_reachable`, `state_hash_equals`, `telemetry_unchanged_since`), and `capture` (`game` | `scene` | `camera`).

## Artifacts & Guarantees

Every run writes `spec.snapshot.json` (with frozen `spec_hash`), `report.json`, `summary.txt`, and `captures/*.png` into a fresh directory.
- Refuses to take over or stop an already-active foreign `run_instance`.
- Separately counts `harness_action_override_count`, `ui_interact_count`, and `native_player_input_count` (`0` for Harness runs).
- Verifies post-run cleanup (`active_run_residual=false`, `play_mode_residual=false`, `edit_revision_preserved=true`) and records bounded truncation flags and error logs.
