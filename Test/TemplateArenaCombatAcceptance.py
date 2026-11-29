"""Arena combat through ordinary guarded Player input and read-only observations.

RunArenaCombat(driver) is called after TemplateInput.FirstPerson's wall / switch
regression. It neither writes scene state nor changes difficulty or simulation.
"""
import math
import time


def Events(driver, event_type, after=0):
    return [event for event in driver.run.Events()[after:] if event["type"] == event_type]


def Aim(driver, position, tolerance=.9):
    """Convert observed world direction into real relative mouse counts."""
    for _ in range(5):
        state = driver.Latest(lambda sample: sample["state"] == "playing" and sample["active"])
        player = driver.Entity("Player")["position"]
        dx, dy, dz = position[0]-player[0], position[1]-player[1]-.65, position[2]-player[2]
        length = math.sqrt(dx*dx+dy*dy+dz*dz)
        if length < .01:
            raise AssertionError("Aim target overlaps camera")
        target_yaw = math.degrees(math.atan2(dx, dz))
        target_pitch = -math.degrees(math.asin(dy/length))
        yaw_delta = (target_yaw-state["yaw"]+180) % 360-180
        pitch_delta = target_pitch-state["pitch"]
        if abs(yaw_delta) <= tolerance and abs(pitch_delta) <= tolerance:
            return
        driver.Move(round(max(-700, min(700, yaw_delta/.12))), round(max(-500, min(500, pitch_delta/.12))))
        driver.Rest(.065)
    final = driver.Latest()
    driver.Check("arena_relative_aim", abs((target_yaw-final["yaw"]+180) % 360-180) < 2.0 and
                 abs(target_pitch-final["pitch"]) < 2.0, dict(target=position, sample=final))


def WalkAxis(driver, axis, target, timeout=8):
    deadline = time.monotonic()+timeout
    held = None
    try:
        while time.monotonic() < deadline:
            player = driver.Entity("Player")["position"]
            delta = target-player[axis]
            if abs(delta) < .2:
                return
            # Look north before walking: W/S maps to world Z, A/D to world X.
            Aim(driver, [player[0], player[1]+.65, player[2]+10])
            key = ord(("D" if delta > 0 else "A") if axis == 0 else ("W" if delta > 0 else "S"))
            if held != key:
                if held is not None:
                    driver.Key(held, True)
                driver.Key(key)
                held = key
            driver.Rest(.05)
        raise TimeoutError("Arena ordinary walk blocked: " + str((axis, target, driver.Entity("Player"))))
    finally:
        if held is not None:
            driver.Key(held, True)


def RunArenaCombat(driver):
    begin = len(driver.run.Events())
    driver.Check("arena_switch_started_wave", bool(Events(driver, "interaction")) and bool(Events(driver, "wave_started")))
    # Both firearms and their reloads must work before the AI aiming loop starts.
    for key, label in (("1", "PULSE CARBINE"), ("2", "SCATTER CANNON")):
        count = len(driver.run.Events())
        driver.Tap(ord(key))
        driver.Event("weapon_changed", count)
        driver.Rest(.25)
        driver.Tap(0x20)
        shot = driver.Event("weapon_fired", count)
        driver.Check("arena_weapon_"+key, label in shot["payload"], shot)
        driver.Tap(ord("F"))
        driver.Event("reload_started", count)
        driver.Event("reload_completed", count, 5)
    driver.Tap(ord("1"))
    WalkAxis(driver, 2, -6.4)
    WalkAxis(driver, 0, 8.3)
    WalkAxis(driver, 2, 7.0)
    driver.Event("elevation_reached",begin,4)
    driver.Rest(.3)
    high_position=driver.Entity("Player")["position"]
    driver.Check("arena_walked_flanking_ramp", high_position[1]>2.4,high_position)
    driver.Capture("arena-upper-flank")
    deadline = time.monotonic()+95
    try:
        for wave in range(3):
            for number in (wave*2+1, wave*2+2):
                activation_deadline=time.monotonic()+4
                while not any(event["payload"]==str(number) for event in Events(driver,"enemy_activated")):
                    if time.monotonic() > activation_deadline:
                        raise TimeoutError("Arena drone was not deployed: "+str(number))
                    driver.Rest(.05)
                appeared=False
                while time.monotonic() < deadline:
                    if Events(driver, "defeat", begin):
                        raise AssertionError("Arena combat ended in defeat: " + str(Events(driver, "defeat", begin)))
                    drone = driver.Entity("Drone"+str(number))
                    if drone["position"][1] > 0:
                        appeared=True
                    if drone["position"][1] < -10 and appeared:
                        break
                    if not appeared:
                        driver.Rest(.05)
                        continue
                    Aim(driver, drone["position"])
                    driver.Button()
                    driver.Rest(.32)
                    driver.Button(True)
                    driver.Rest(.06)
                else:
                    raise TimeoutError("Arena did not clear drone through ordinary aim/fire: " + str(number))
            driver.Capture("arena-wave-"+str(wave+1))
        victory = driver.Event("victory", begin, 5)
        driver.Check("arena_three_waves_cleared", "kills=6" in victory["payload"], victory)
        driver.Check("arena_real_hit_feedback", len(Events(driver, "enemy_hit", begin)) >= 30)
        driver.Check("arena_six_drones_disabled", len(Events(driver, "enemy_defeated", begin)) == 6)
        driver.Check("arena_enemy_fire", bool(Events(driver, "enemy_fired", begin)))
        driver.Check("arena_audio_requested", any("played=true" in event["payload"] for event in Events(driver, "audio_feedback", begin)))
        driver.Capture("arena-victory")
        count = len(driver.run.Events())
        driver.Tap(ord("R"))
        driver.Event("arena_reset", count)
        driver.Latest(lambda sample: sample["state"] == "playing" and sample["active"] and sample["z"] < -3.9)
        driver.Rest(.3)
        driver.Check("arena_victory_restart", all(driver.Entity("Drone"+str(index))["position"][1] < -10 for index in range(1, 7)))
        driver.Capture("arena-restarted")
    finally:
        driver.ReleaseHeld()
