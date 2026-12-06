# S4-M2 content repairs and preserved failures

All edits used actual public asset.write_script with validate=true, expected native hash and full readback. No Engine game-specific code or oracle change.

| Context | Lua SHA / native content hash | Actual result |
| --- | --- | --- |
| Typed Widget locals | fda676e0 / d5351eb38b3ea71c | strict Collect/Cook04 and initial final five fresh/cold PASS; Player01 FAIL: creation native owner unavailable |
| Creation-only emit guard | 09c8e09c / c6e2b51033728ea2 | public write+Cook05 PASS, Player02 Ready/render PASS but first background mouse Attack timed out |
| HUD initial Attack / Resume return-to-Pause focus | 1e3c33bb / 175f60fe0944df60 | public write+Cook06, Editor fresh04/cold02, reload02, actual keyboard Player03 PASS |

C/creator/actual-player-01 and02 retain raw failures, exact used drivers, normal native exit0, module audit and exact source Assets restoration.
Creation typed character is_valid proves Scene/Entity/component lifetime, not native observation readiness. Ordinary Player's zero-delta Scene Tick
runs on_create before first fixed Synchronize. Creation-only telemetry uses the already existing ECS numeric fallback; later callbacks still read native
state strictly, and no grounded/contact proof is synthesized. No pcall hides runtime errors.

UILayer polls the current OS cursor for button events, while MouseMoved carries lParam coordinates. Background PostMessage button coordinates alone
were not a valid pointer-input proof. No foreground/global-cursor workaround was used. Existing public ScriptUIHud.Focus chooses a keyboard scope;
actual Player03 uses only native owned-HWND Tab/Enter -> real Button Submit callbacks, not probe input/state or Editor/MCP inside Player.

Final source is stored in the ordinary editable project and its exact cooked copy; legacy hashes/receipts are not relabeled current. Initial native probe
captures can show transient bind pose; validated gameplay-ready images after sixty application frames show real evaluated geometry. This is not an
all-frame temporal, performance, default-provider or human manual visual certification.
