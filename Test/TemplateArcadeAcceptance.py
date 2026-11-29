"""Ordinary input pilots for the two shipped arcade samples; observations never mutate gameplay."""

import ctypes
from ctypes import wintypes
import math
import time


def Enemies(snapshot):
    return [e for e in snapshot["entities"] if e["name"] in {"Enemy A", "Enemy B", "Dreadnought"} or e["name"].startswith("Raider ")]


def SetKeys(driver, wanted, owned):
    for key in sorted(owned - wanted):
        driver.Key(key, True)
    for key in sorted(wanted - owned):
        driver.Key(key)
    owned.clear()
    owned.update(wanted)


def WorldMouse(driver, position):
    driver.Guard()
    client = wintypes.RECT()
    assert driver.native.user32.GetClientRect(driver.native.handle, ctypes.byref(client))
    # Camera width is the authored 24 units; its height follows the actual Player viewport aspect.
    x = (position[0] / 24 + .5) * client.right
    y = client.bottom * .5 - position[1] / 24 * client.right
    driver.native.Move([max(2, min(client.right - 3, x)), max(2, min(client.bottom - 3, y)), 0, 0])


def EventsSince(driver, offset, name):
    return [e for e in driver.run.Events()[offset:] if e["type"] == name]


def RunArcade(driver, sample):
    assert sample in {"space-shooter", "top-down-shooter"}
    space = sample == "space-shooter"
    base = len(driver.run.Events())
    driver.Tap(ord("R"))
    driver.Event("restart", base)
    driver.Rest(.2)
    authored = driver.run.Snapshot()
    driver.Check("arcade_authored_scene", sum(e["name"].startswith("Formation Slot " if space else "Coolant Stack ")
                 for e in authored["entities"]) >= (9 if space else 4), authored)
    driver.Check("arcade_initial_formation", len(Enemies(authored)) >= (7 if space else 6), Enemies(authored))
    before = driver.Entity("Player")
    if space:
        driver.Hold(ord("D"), .25)
    else:
        # Independent channels: strafe right while the weapon points and shoots left.
        driver.Key(ord("D"))
        try:
            driver.Hold(0x25, .3)
        finally:
            driver.Key(ord("D"), True)
    after = driver.Entity("Player")
    driver.Check("arcade_independent_movement", after["position"][0] > before["position"][0] + .25,
                 dict(before=before, after=after, aimed_left=not space))
    driver.Hold(0x20, .2)
    driver.Event("shot", base)
    driver.Tap(ord("X"))
    driver.Check("arcade_ordinary_bomb", bool(driver.Event("bomb", base)), None)
    driver.Capture("arcade-inputs-and-bomb")
    driver.Tap(ord("R"))
    driver.Event("restart", base)
    victory = None
    attempts = []
    for attempt in range(4):
        owned = set()
        attempt_base = len(driver.run.Events())
        started, checkpoint, last_capture = time.monotonic(), 0, 0
        last_positions = {}
        last_time = time.monotonic()
        target_id = None
        wave_seen, wave_since = 1, started
        bombed_waves = set()
        route = [(9.4, -4.65), (9.4, 4.55), (-9.4, 4.55), (-9.4, -4.65)]
        route_index = 0
        mouse_down = False
        try:
            if not space:
                # The desktop cursor can still be outside this Player even while its keyboard focus is correct.
                WorldMouse(driver, (0.0, 0.0))
                driver.Button()
                mouse_down = True
            while time.monotonic() - started < 180:
                driver.Guard()
                events = driver.run.Events()[attempt_base:]
                victories = [e for e in events if e["type"] == "victory"]
                if victories:
                    victory = victories[-1]
                    break
                if any(e["type"] == "died" for e in events):
                    break
                now = time.monotonic()
                snapshot = driver.run.Snapshot()
                player = next(e for e in snapshot["entities"] if e["name"] == "Player")["position"]
                enemies = Enemies(snapshot)
                bullets = [e for e in snapshot["entities"] if e["name"] == "EnemyProjectile"]
                wave = max([int(e["payload"]) for e in events if e["type"] == "wave_started"] or [1])
                if wave != wave_seen:
                    wave_seen, wave_since = wave, now
                wanted = {0x20} if space else set()
                if space:
                    if enemies:
                        # Commit to one live target until it is destroyed; nearest-target switching previously chased adjacent sine waves.
                        target = next((e for e in enemies if e["entity_id"] == target_id), None)
                        if target is None:
                            target = min(enemies, key=lambda e: abs(e["position"][0] - player[0]))
                            target_id = target["entity_id"]
                        pos = target["position"]
                        previous = last_positions.get(target["entity_id"], pos)
                        vx = max(-6, min(6, (pos[0] - previous[0]) / max(.1, now - last_time)))
                        aim_x = pos[0] + vx * max(0, (pos[1] - player[1]) / 19) * .65
                        if abs(aim_x - player[0]) > .4:
                            wanted.add(ord("D") if aim_x > player[0] else ord("A"))
                    danger = [b for b in bullets if abs(b["position"][0] - player[0]) < .7 and
                              -.1 < b["position"][1] - player[1] < 1.6]
                    if danger:
                        wanted.discard(ord("A")); wanted.discard(ord("D"))
                        wanted.add(ord("D") if player[0] < 0 else ord("A"))
                    if player[1] > -4.5:
                        wanted.add(ord("S"))
                else:
                    if enemies:
                        target = min(enemies, key=lambda e: math.dist(e["position"][:2], player[:2]))
                        pos = target["position"]
                        previous = last_positions.get(target["entity_id"], pos)
                        travel = math.dist(pos[:2], player[:2]) / 19
                        lead = [pos[i] + max(-3, min(3, (pos[i] - previous[i]) / max(.1, now - last_time))) * travel * .65
                                for i in range(2)]
                        WorldMouse(driver, lead)
                    tx, ty = route[route_index]
                    if math.hypot(tx - player[0], ty - player[1]) < .8:
                        route_index = (route_index + 1) % len(route)
                        tx, ty = route[route_index]
                    if abs(tx - player[0]) > .4:
                        wanted.add(ord("D") if tx > player[0] else ord("A"))
                    if abs(ty - player[1]) > .4:
                        wanted.add(ord("W") if ty > player[1] else ord("S"))
                    danger = [e for e in enemies + bullets if math.dist(e["position"][:2], player[:2]) < 2]
                kills = sum(e["type"] == "enemy_destroyed" for e in events)
                used = sum(e["type"] == "bomb" for e in events)
                bombs = 3 + kills // 10 - used
                formation_nova = space and wave < 3 and wave not in bombed_waves and len(enemies) >= 4 and now - wave_since > 2.5
                if bombs > 0 and (formation_nova or len(danger) >= 2 or
                                  (not space and any(math.dist(e["position"][:2], player[:2]) < 1.6 for e in enemies))):
                    SetKeys(driver, set(), owned)
                    driver.Key(ord("X"))
                    driver.Key(ord("X"), True)
                    bombed_waves.add(wave)
                SetKeys(driver, wanted, owned)
                if wave > checkpoint and now - last_capture > 2:
                    checkpoint, last_capture = wave, now
                    driver.Capture("arcade-attempt-%d-wave-%d" % (attempt + 1, wave))
                last_positions = {e["entity_id"]: e["position"] for e in enemies}
                last_time = now
                driver.Rest(.06)
        finally:
            if not driver.taken_over:
                SetKeys(driver, set(), owned)
                if mouse_down:
                    driver.Button(True)
            driver.ReleaseHeld()
        attempts.append(dict(attempt=attempt + 1, elapsed=time.monotonic() - started,
                             kills=len(EventsSince(driver, attempt_base, "enemy_destroyed")),
                             waves=[e["payload"] for e in EventsSince(driver, attempt_base, "wave_started")], victory=victory))
        if victory:
            break
        driver.Capture("arcade-attempt-%d-ended" % (attempt + 1))
        driver.Tap(ord("R"))
        driver.Event("restart", attempt_base)
    driver.Check("arcade_full_three_stage_victory", victory is not None, attempts)
    if space:
        driver.Check("arcade_real_boss_combat", bool(EventsSince(driver, base, "boss_started")) and
                     bool(EventsSince(driver, base, "boss_volley")) and bool(EventsSince(driver, base, "boss_destroyed")), attempts)
    driver.Capture("arcade-victory")
    restart_base = len(driver.run.Events())
    driver.Tap(ord("R"))
    restart = driver.Event("restart", restart_base)
    driver.Rest(.3)
    driver.Check("arcade_restart_after_victory", len(Enemies(driver.run.Snapshot())) >= (7 if space else 6), restart)
    driver.Capture("arcade-restarted")
