# Space Shooter sample input

M0 starter: a valid empty project plus the unchanged existing M6 recipe, Lua, input assets, replay and objective acceptance oracle. Generation alone does not author or validate a game.

Run `python Tools/SampleProjects/sample_projects.py generate --sample space-shooter --output-root <private-tests> --name Shooter` from this checkout. The destination must not exist. Only run the generated project; never open `template/` as a project.

The generated `Fixture/space-shooter` carries all inputs. `Test/GameSamples/Run-SampleBaseline.ps1` runs the existing `M6.EndToEnd` driver, then `M6.Reload` in a new Editor process. Invoke it through the suite Desktop wrapper after the coordinator reserves the resource. It creates assets through the public Automation service, saves the scene and checks fixed gameplay assertions. A/D move; Space or left click fire.

Expected fixed replay: steps 25, 60, 110 and 180; final shots=2, kills=2, score=2, game_over=true, projectiles=0, no scene errors. The complete tolerances are frozen in `fixture/acceptance.json`. `fixture.lock.json` pins all input bytes; the existing engine driver also enforces its original text hashes. Never edit thresholds to turn a failed run green.

Dependencies: the matching Windows Debug Editor/Engine and existing bundled dependencies, Python standard library for generation, PowerShell 7 for the runner. No new dependency or download. This M0 fixture uses sprite HUD; it does not certify retained GameUI or complete M1 shooter gameplay (health/restart).

Art: seven existing Kenney CC0 images, provenance in `fixture/ASSET_LICENSE.md`. Recipe/Lua/oracle are existing project-authored inputs copied byte-for-byte from the local M6 fixture; no upstream game code is imported. This repository has no root LICENSE granting general code redistribution; external distribution of code requires the repository owner's terms. No claim of a new license is made.

Status: generation/reload/gameplay/package/Player are separate gates; see the S5 progress record for actual evidence. Package and Player validation belong to a later milestone and remain NOT_RUN.
