"""Ordinary keyboard routes for the shipped adventure templates.

Only Win32 key operations and read-only Player snapshots/events are used. No game
state injection, direct scene mutation, fixed-step execution, or difficulty edits.
"""
import time


def Position(driver):
    return driver.Entity("Player")["position"]


def Events(driver, name, after=0):
    return [event for event in driver.run.Events()[after:] if event["type"] == name]


def Axis(driver, axis, target, tolerance=.23, timeout=24):
    """Short ordinary key pulses; read snapshots only after motion has stopped."""
    deadline = time.monotonic() + timeout
    platformer = driver.report.get("template") == "platformer"
    speed = 4.6 if platformer else 3.5
    event_start = len(driver.run.Events())
    while time.monotonic() < deadline:
        position = Position(driver)
        delta = target-position[axis]
        if abs(delta) <= tolerance or (platformer and Events(driver, "won", event_start)):
            return position
        key = ord(("D" if delta > 0 else "A") if axis == 0 else ("W" if delta > 0 else "S"))
        # Key() itself holds for .08 seconds; the platformer also coasts slightly.
        seconds = max(.005, min(.45, abs(delta)/speed - (.17 if platformer else .09)))
        driver.Hold(key, seconds)
        driver.Rest(.32)
    raise TimeoutError("Ordinary walk blocked before waypoint: " + str((axis, target, Position(driver))))


def Walk(driver, x, y):
    Axis(driver, 1, y)
    return Axis(driver, 0, x)


def JumpTo(driver, x, top, label):
    """Time ordinary directional holds; read the probe after releasing the keys."""
    count = len(driver.run.Events())
    start = Position(driver)
    direction = ord("D" if x > start[0] else "A")
    # Physics movement is 4.6 m/s. Acceleration and braking nearly cancel on a hop.
    travel_seconds = abs(x-start[0])/4.6
    moving, second = False, False
    # When a high balcony begins immediately overhead, gain height beside its
    # wall before moving under it. This uses the ordinary jump/air-jump controls.
    if top-(start[1]-.5) >= 2.35:
        driver.Key(0x20)
        driver.Key(0x20, True)
        driver.Rest(.20)
        driver.Key(0x20)
        driver.Key(0x20, True)
        second = True
    started = time.monotonic()
    try:
        driver.Key(direction)
        moving = True
        if not second:
            driver.Key(0x20)
            driver.Key(0x20, True)
        while moving or not second:
            elapsed = time.monotonic()-started
            if moving and elapsed >= travel_seconds:
                driver.Key(direction, True)
                moving = False
            if not second and elapsed >= .36:
                driver.Key(0x20)
                driver.Key(0x20, True)
                second = True
            driver.Rest(.015)
    finally:
        if moving:
            driver.Key(direction, True)
    deadline = time.monotonic()+6
    framing_samples = []
    driver.Rest(.32)
    while time.monotonic() < deadline:
        snapshot = driver.run.Snapshot()
        player_sample = next(entity for entity in snapshot["entities"] if entity["name"] == "Player")
        camera_sample = next(entity for entity in snapshot["entities"] if entity["name"] == "Sample Camera")
        position = player_sample["position"]
        framing_samples.append(dict(player=position, camera=camera_sample["position"]))
        if Events(driver, "died", count):
            raise AssertionError("Adventure route fell before " + label + ": " + str(position))
        if Events(driver, "landed", count) and abs(position[1]-(top+.5)) < .25:
            break
        driver.Rest(.10)
    else:
        raise TimeoutError("Jump did not land at " + label + ": " + str(Position(driver)))
    driver.Check("platformer_camera_framing_"+label,
                 all(abs(sample["player"][1]-sample["camera"][1])+.55 < 5.0625 for sample in framing_samples),
                 dict(samples=framing_samples, vertical_half_extent=5.0625, camera_y_range=[2.0, 4.8]))
    landed = Position(driver)
    platforms = [entity for entity in driver.run.Snapshot()["entities"]
                 if entity["name"] == "Ground" or entity["name"].startswith("Island")]
    platform = next(entity for entity in platforms
                    if abs(entity["position"][1]+entity["scale"][1]*.5-top) < .02
                    and entity["position"][0]-entity["scale"][0]*.5 <= x <= entity["position"][0]+entity["scale"][0]*.5)
    left = platform["position"][0]-platform["scale"][0]*.5
    right = platform["position"][0]+platform["scale"][0]*.5
    supported = left-.28 < landed[0] < right+.28 and abs(landed[1]-(top+.5)) < .25
    driver.Check("platformer_landing_"+label, supported,
                 dict(start=start, landed=landed, platform=platform, supported_range=[left-.28, right+.28]))
    # A real supported landing is required before walking on the ledge. Short
    # ordinary pulses then line up the next launch and collect its visible shard.
    if not Events(driver, "won", count):
        Axis(driver, 0, x, tolerance=.23)
    aligned = Position(driver)
    driver.Check("platformer_ledge_"+label,
                 left-.28 < aligned[0] < right+.28 and abs(aligned[1]-(top+.5)) < .25
                 and (abs(aligned[0]-x) < .40 or bool(Events(driver, "won", count))),
                 dict(landed=landed, aligned=aligned, target=[x, top+.5], held_seconds=travel_seconds))


def RunPlatformer(driver):
    driver.Event("hud_ready")
    driver.Capture("lanternfall-departure")
    driver.Check("platformer_original_world", len(driver.run.Snapshot()["entities"]) >= 30)
    # A small first move picks up the first low shard before learning the ledges.
    Axis(driver, 0, 1.0)
    driver.Event("collectible")
    JumpTo(driver, 3.0, 1.3, "departure-balcony")
    JumpTo(driver, 8.0, 0.0, "first-crossing")
    JumpTo(driver, 10.0, 1.5, "garden-step")
    JumpTo(driver, 15.0, 1.0, "first-lantern")
    driver.Event("checkpoint")
    driver.Event("double_jump")
    driver.Capture("lanternfall-checkpoint-one")
    # Prove ordinary fall/death and R reconstructs the player at the saved lantern.
    count = len(driver.run.Events())
    driver.Hold(ord("A"), .42)
    driver.Event("died", count)
    driver.Capture("lanternfall-thorns")
    driver.Tap(ord("R"))
    driver.Event("restart", count)
    driver.Rest(.4)
    respawn = Position(driver)
    driver.Check("platformer_checkpoint_respawn", abs(respawn[0]-15.0) < .1 and 1.3 < respawn[1] < 1.8, respawn)
    for x, top, label in [(18, 3.1, "high-garden"), (23, 2, "upper-ruins"), (25, 4.5, "moon-balcony"),
                          (30, 1, "second-lantern"), (32, 3.5, "last-garden"), (38, 2, "last-crossing"),
                          (40, 4.5, "beacon-balcony"), (46.3, 3, "beacon")]:
        JumpTo(driver, x, top, label)
        if x == 30:
            driver.Capture("lanternfall-checkpoint-two")
    won = driver.Event("won")
    driver.Check("platformer_complete", int(won["payload"]) >= 6, won)
    driver.Check("platformer_two_checkpoints", {event["payload"] for event in Events(driver, "checkpoint")} == {"1", "2"})
    driver.Capture("lanternfall-complete")
    count = len(driver.run.Events())
    driver.Tap(ord("R"))
    driver.Event("restart", count)
    driver.Rest(.3)
    driver.Check("platformer_victory_restarts_journey", abs(Position(driver)[0]) < .1, Position(driver))


def Choose(driver, label):
    count = len(driver.run.Events())
    driver.Tap(ord("E"))
    driver.Event("dialogue_opened", count)
    driver.Capture(label)
    driver.Tap(0x0D)
    driver.Rest(.18)


def RunRpg(driver):
    driver.Event("hud_ready")
    driver.Capture("willowmere-plaza")
    Walk(driver, -3.6, -1.2)
    Choose(driver, "willowmere-elias-quest")
    driver.Event("quest_accepted")
    driver.Check("rpg_quest_requires_exploration", not Events(driver, "item_received"))
    # Mira's optional branch is completed with a real trip to the garden.
    Walk(driver, -8, 1.5)
    Choose(driver, "willowmere-mira-quest")
    driver.Event("side_quest_accepted")
    Walk(driver, -8, -4.2)
    Choose(driver, "willowmere-moonflower")
    driver.Check("rpg_garden_item", driver.Event("item_received")["payload"] == "Moonflower:1")
    Walk(driver, -8, 1.5)
    Choose(driver, "willowmere-tea-reward")
    driver.Event("side_quest_complete")
    driver.Check("rpg_charm_received", any(e["payload"] == "WillowCharm:1" for e in Events(driver, "item_received")))
    driver.Tap(ord("I"))
    driver.Event("inventory_opened")
    driver.Capture("willowmere-satchel")
    driver.Tap(ord("I"))
    # The stream is a real movement boundary; only the two bridge lanes cross it.
    Walk(driver, 0.6, -1.0)
    Axis(driver, 0, 4.0)
    driver.Capture("willowmere-central-bridge")
    Axis(driver, 0, 8.0)
    Axis(driver, 1, 2.0)
    count = len(driver.run.Events())
    driver.Tap(ord("E"))
    driver.Event("dialogue_opened", count)
    driver.Capture("willowmere-rowan")
    driver.Tap(0x1B)
    driver.Event("dialogue_declined", count)
    Axis(driver, 1, 3.05)
    Choose(driver, "willowmere-sun-token")
    token_events = [e for e in Events(driver, "item_received") if e["payload"] == "SunToken:1"]
    driver.Check("rpg_relic_found_at_shrine", len(token_events) == 1, token_events)
    Axis(driver, 1, -1.0)
    Axis(driver, 0, -3.4)
    Choose(driver, "willowmere-restore-dawn")
    driver.Event("quest_complete")
    driver.Check("rpg_main_and_side_complete", driver.Event("won")["payload"] == "kindness")
    driver.Check("rpg_relic_consumed", any(e["payload"] == "SunToken:1" for e in Events(driver, "item_consumed")))
    driver.Capture("willowmere-dawn-restored")
    # A separate southern crossing exposes optional authored history.
    Walk(driver, -3.4, -4.0)
    Axis(driver, 0, 5.0)
    Choose(driver, "willowmere-ferry-inscription")
    driver.Event("lore_discovered")
    driver.Check("rpg_four_locations", len({e["payload"] for e in Events(driver, "location_discovered")}) == 4)
    driver.Capture("willowmere-complete")
