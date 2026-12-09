"""M5 packaged Player: hidden owned launch, canonical support/motion/seam telemetry and real frame transport."""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
sys.dont_write_bytecode = True
import PlayerDeliverySmoke as delivery


class HiddenPlayerRun(delivery.PlayerDeliveryRun):
    def Start(self):
        if not self._prepared or self.process is not None or self.probe_directory.exists():
            raise ValueError("Start requires a fresh prepared owned run")
        self._CheckUnavailableSources()
        self._streams = [(self.cwd / "stdout.log").open("wb"), (self.cwd / "stderr.log").open("wb")]
        command = [str(self.executable), "--run-probe", self.run_id, str(self.probe_directory)]
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = 0
        env = delivery.CleanEnvironment()
        env.update(TEMP=str(self.output / "temp"), TMP=str(self.output / "temp"))
        (self.output / "temp").mkdir()
        self._start_ns = time.time_ns()
        self.process = subprocess.Popen(command, cwd=self.cwd, env=env, stdout=self._streams[0], stderr=self._streams[1],
                                        creationflags=subprocess.CREATE_NO_WINDOW, startupinfo=startup)
        self._guard_stream = (self.output / "window-guard.log").open("wb")
        self.guard = subprocess.Popen([sys.executable, str(self.guard_script), str(self.pid),
                                      str(self.output / "background-window-guard.json")], cwd=self.cwd, env=env,
                                     stdout=self._guard_stream, stderr=subprocess.STDOUT,
                                     creationflags=subprocess.CREATE_NO_WINDOW, startupinfo=startup)
        self.record["runtime"] = {"status": "running", "pid": self.pid, "command": command,
                                  "started_unix_ns": self._start_ns, "startup_window_show": "SW_HIDE", "guard_pid": self.guard.pid}
        delivery.SaveJson(self.output / "result.json", self.record)
        return self.process

    def Cleanup(self):
        try:
            return super().Cleanup()
        finally:
            if hasattr(self, "guard"):
                self.guard.wait(timeout=10)
                self._guard_stream.close()
                self.record["background_window_guard"] = delivery.ReadJson(self.output / "background-window-guard.json")
                assert not self.record["background_window_guard"]["hidden_events"] and self.record["background_window_guard"]["visibility_checks"] > 0
                delivery.SaveJson(self.output / "result.json", self.record)


def Canonical(run, guid):
    manifest = delivery.ReadJson(run.runtime_directory / run.config["manifest"])
    row = next(item for item in manifest["assets"] if item["guid"] == guid)
    data_root = (run.runtime_directory / "Data").resolve()
    document_path = (data_root / row["payload"]).resolve(strict=True)
    document = delivery.ReadJson(document_path)
    payload_path = (document_path.parent / document["_file"]).resolve(strict=True)
    assert document_path.is_relative_to(data_root) and payload_path.is_relative_to(data_root)
    payload = payload_path.read_bytes()
    assert len(payload) == document["_payload_bytes"]
    magic, version, endian, nx, nz, wx, wz, size_x, size_z, heights, weights, _ = struct.unpack_from("<8s6I2f3Q", payload)
    assert magic == b"AILUTRN1" and version in (1, 2) and endian == 0x01020304
    assert heights == nx * nz and weights == wx * wz * 4 and len(payload) >= 64 + heights * 4 + weights

    def height(x, z):
        assert math.isfinite(x) and math.isfinite(z) and 0 <= x <= size_x and 0 <= z <= size_z
        sx, sz = x * (nx - 1) / size_x, z * (nz - 1) / size_z
        ix, iz = min(math.floor(sx), nx - 2), min(math.floor(sz), nz - 2)
        u, v = sx - ix, sz - iz
        def sample(column, row):
            return struct.unpack_from("<f", payload, 64 + (row * nx + column) * 4)[0]
        a, b, c, d = sample(ix, iz), sample(ix + 1, iz), sample(ix, iz + 1), sample(ix + 1, iz + 1)
        return a + v * (c - a) + u * (d - c) if v >= u else a + u * (b - a) + v * (d - b)
    return height, f"{int(document['_payload_hash']):016x}", [size_x / (nx - 1) * 128, size_z / (nz - 1) * 128]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--package", type=Path, required=True)
    p.add_argument("--identity", type=Path, required=True)
    p.add_argument("--verify-tool", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--guard", type=Path, required=True)
    p.add_argument("--unavailable-source-root", type=Path, action="append", default=[])
    p.add_argument("--desktop-module", type=Path, action="append", default=[])
    p.add_argument("--timeout", type=float, default=180)
    a = p.parse_args()
    identity = delivery.ReadJson(a.identity)
    run = HiddenPlayerRun(a.package, a.output, a.verify_tool, "project://Scenes/Main.almap",
                          unavailable_source_roots=a.unavailable_source_root, desktop_modules=a.desktop_module)
    run.guard_script = a.guard.resolve(strict=True)
    passed = False
    try:
        run.PrepareRun()
        assert all(run.engine_config.get(key) is True for key in ("isMultiThreadRender", "enable_graphics_job", "_enable_async_pso_compilation"))
        run.record["configured_mt_jobs_async_pso"] = True
        run.record["native_gbv"] = "not_run: unchanged official suite config has runtime debug layer disabled; Editor GBV evidence is separate"
        height, payload_hash, tile_size = Canonical(run, identity["asset_guid"])
        origin = identity.get("translation", [0, 0, 0])
        run.Start()
        for phase, timeout in (("loading", 30), ("init", 150), ("first-frame", 90)):
            run.WaitForPhase(phase, timeout)
        deadline = time.monotonic() + a.timeout
        samples, tiles, support_samples = [], set(), 0
        seam_x = identity["tile_seam_local_x"]
        seam_sides = {"left": 0, "right": 0}
        seam_margin = 0.5
        assert math.isclose(seam_x / tile_size[0], round(seam_x / tile_size[0]), abs_tol=1e-6)
        last_sequence = -1
        while time.monotonic() < deadline:
            if run.process.poll() is not None:
                raise RuntimeError("Player exited before support/seam observation")
            snapshot = run.Snapshot()
            sequence = int(snapshot.get("sequence", -1))
            if sequence <= last_sequence:
                time.sleep(.05)
                continue
            last_sequence = sequence
            delivery.SaveJson(run.output / "telemetry" / f"snapshot-{sequence}.json", snapshot)
            entities = {row["guid"]: row for row in snapshot.get("entities", [])}
            terrain, actor = entities.get(identity["entity_guid"]), entities.get(identity["actor_guid"])
            if not terrain or not actor:
                continue
            collision = terrain.get("terrain_collision", {})
            matches = [row for row in snapshot.get("terrain_render", []) if row.get("entity") == terrain["entity_id"]]
            if len(matches) != 1:
                continue
            render = matches[0]
            if any(owner.get("state") in ("failed", "stale", "unsupported") for owner in (render, collision)):
                raise AssertionError({"render": render, "collision": collision})
            if not all(owner.get("state") == "ready" for owner in (render, collision)):
                continue
            assert all(owner.get("asset_guid") == identity["asset_guid"] and owner.get("cpu_hash") == payload_hash
                       for owner in (render, collision))
            revision, epoch = int(collision.get("asset_revision", 0)), int(collision.get("instance_epoch", 0))
            assert revision > 0 and collision.get("applied_revision") == revision and epoch > 0 and collision.get("applied_epoch") == epoch
            assert render.get("ready_revision") == render.get("asset_revision") == revision
            if render.get("recorded_revision") != revision or int(render.get("patches", 0)) <= 0:
                continue
            assert snapshot.get("playing") and snapshot.get("scene_guid") == identity["scene_guid"]
            x, y, z = actor["position"]
            clearance = y - origin[1] - height(x - origin[0], z - origin[2])
            assert clearance >= .95, f"Actual sphere fell below canonical support: {clearance}"
            samples.append({"sequence": sequence, "position": actor["position"], "clearance": clearance,
                            "requested_revision": render["asset_revision"], "physics_epoch": collision.get("instance_epoch")})
            if clearance <= 1.10:
                support_samples += 1
                tiles.add((math.floor((x - origin[0]) / tile_size[0]), math.floor((z - origin[2]) / tile_size[1])))
                local_x = x - origin[0]
                if local_x <= seam_x - seam_margin:
                    seam_sides["left"] += 1
                elif local_x >= seam_x + seam_margin:
                    seam_sides["right"] += 1
            if support_samples >= 12 and min(seam_sides.values()) >= 3:
                break
            time.sleep(.05)
        assert support_samples >= 12 and min(seam_sides.values()) >= 3, {"support_samples": support_samples, "tiles": list(tiles),
                                                                                  "seam_sides": seam_sides, "samples": samples}
        travel = max(math.dist(row["position"], samples[0]["position"]) for row in samples)
        assert travel >= 2, "Actor did not actually move across the tile boundary"
        capture = run.RequestCapture("m5-final-hidden")
        run.record["terrain_m5"] = {"passed": True, "samples": samples, "support_samples": support_samples,
                                    "visited_tiles": sorted(tiles), "travel_m": travel, "capture": capture,
                                    "intended_x_seam_local": seam_x, "seam_margin_m": seam_margin, "supported_seam_sides": seam_sides,
                                    "scope": "Actual spherical dynamic test body; no full FPS claim. Source scene/project unavailable."}
        run.Close()
        passed = True
    except Exception as error:
        run.record["terrain_m5_failure"] = repr(error)
        raise
    finally:
        run.record["passed"] = passed
        run.Cleanup()
    print(json.dumps(run.record["terrain_m5"], indent=2))


if __name__ == "__main__":
    main()
