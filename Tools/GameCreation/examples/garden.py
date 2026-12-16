"""Create a garden courtyard from existing engine meshes."""
CUBE = "engine://Meshs/src_res/cube.alasset"
SPHERE = "engine://Meshs/src_res/sphere.alasset"
CYLINDER = "engine://Meshs/src_res/cylinder.alasset"


def BuildGarden(scene, prefix="Garden", cube=CUBE, sphere=SPHERE, cylinder=CYLINDER):
    """Return an unapplied plan for review."""
    plan = scene.Plan()

    world_transforms = {}

    def Part(name, mesh, position, scale, parent=None):
        # Every parent in this scene has an axis-aligned world transform.
        world_position, world_scale = position, scale
        if parent is not None:
            parent_position, parent_scale = world_transforms[parent]
            position = tuple((position[axis] - parent_position[axis]) / parent_scale[axis] for axis in range(3))
            scale = tuple(scale[axis] / parent_scale[axis] for axis in range(3))
        entity = plan.Spawn(f"{prefix}_{name}", mesh=mesh, position=position, scale=scale, parent=parent)
        world_transforms[entity] = (world_position, world_scale)
        return entity

    for row in range(2):
        for col in range(2):
            x, z = col * 7 - 3.5, row * 7 - 3.5
            table = Part(f"Table_{row}_{col}", cube, (x, 0.9, z), (1.8, 0.14, 1.1))
            for leg_x in (-0.65, 0.65):
                for leg_z in (-0.36, 0.36):
                    Part(f"Leg_{row}_{col}_{leg_x}_{leg_z}", cube, (x + leg_x, 0.42, z + leg_z), (0.12, 0.85, 0.12), table)
            for side in (-1, 1):
                chair = Part(f"Chair_{row}_{col}_{side}", cube, (x + side * 1.3, 0.48, z), (0.65, 0.14, 0.65))
                Part(f"Back_{row}_{col}_{side}", cube, (x + side * 1.57, 0.88, z), (0.12, 0.65, 0.65), chair)
                for dx in (-0.22, 0.22):
                    for dz in (-0.22, 0.22):
                        Part(f"Foot_{row}_{col}_{side}_{dx}_{dz}", cube, (x + side * 1.3 + dx, 0.23, z + dz), (0.09, 0.45, 0.09), chair)

    for index in range(8):
        post = Part(f"PathPost_{index}", cylinder, (-6 + index * 1.7, 0.55, 5), (0.12, 1.1, 0.12))
        globe = Part(f"PathGlobe_{index}", sphere, (-6 + index * 1.7, 1.25, 5), (0.32, 0.32, 0.32), post)
        plan.AddComponent(globe, "Ailu.ECS.LightComponent")
        plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_type", "kPoint")
        plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLumen")
        plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_light._intensity", 800.0)
        plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_light._range", 5.0)
    for index in range(4):
        trunk = Part(f"Tree_{index}", cylinder, (-7 + index * 4.5, 1.2, -7), (0.35, 2.4, 0.35))
        Part(f"Crown_{index}", sphere, (-7 + index * 4.5, 3, -7), (2.2, 2.5, 2.2), trunk)
    camera = plan.CreateEntity(f"{prefix}_Camera")
    plan.AddComponent(camera, "Ailu.ECS.CCamera")
    plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._position", [0, 6, -14])
    plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [0.19866933, 0, 0, 0.98006658])
    light = plan.CreateEntity(f"{prefix}_Light")
    plan.AddComponent(light, "Ailu.ECS.LightComponent")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_type", "kDirectional")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLux")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity", 50000.0)
    plan.SetProperty(light, "Ailu.ECS.TransformComponent", "_local_transform._rotation",
                     [0.26062229, 0.51100229, -0.16603471, 0.80211293])
    return plan


if __name__ == "__main__":
    import argparse
    import json
    from ailu import connect

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", required=True)
    parser.add_argument("--runner", required=True, help="Path to AiluMcpServer.dll")
    parser.add_argument("--prefix", default="Garden")
    parser.add_argument("--apply", action="store_true", help="Explicitly authorize scene changes")
    args = parser.parse_args()
    with connect(project=args.project, runner=["dotnet", args.runner], allow_write=args.apply) as game:
        scene = game.Scene()
        plan = BuildGarden(scene, args.prefix)
        print(json.dumps(plan.Preview(), indent=2))
        if args.apply:
            print(json.dumps(plan.Apply(), indent=2))
            print(json.dumps(scene.Save(), indent=2))
