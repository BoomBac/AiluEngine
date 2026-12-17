"""Create a lantern courtyard from registered primitive meshes."""

CUBE = "engine://Meshs/src_res/cube.alasset"
SPHERE = "engine://Meshs/src_res/sphere.alasset"
CYLINDER = "engine://Meshs/src_res/cylinder.alasset"


def Build(scene, prefix):
    """Return an unapplied courtyard creation plan."""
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

    # Two rows of bistro tables leave the central walkway open.
    for row in range(2):
        for col in range(2):
            x, z = (-4.5, 4.5)[col], (-3, 3)[row]
            table = Part(f"Table_{row}_{col}", CUBE, (x, 0.9, z), (1.8, 0.14, 1.2))
            for dx in (-0.65, 0.65):
                for dz in (-0.4, 0.4):
                    Part(f"TableLeg_{row}_{col}_{dx}_{dz}", CYLINDER, (x + dx, 0.43, z + dz), (0.12, 0.86, 0.12), table)
            for side in (-1, 1):
                chair_x = x + side * 1.4
                chair = Part(f"Chair_{row}_{col}_{side}", CUBE, (chair_x, 0.48, z), (0.65, 0.14, 0.7))
                Part(f"ChairBack_{row}_{col}_{side}", CUBE, (chair_x + side * 0.27, 0.87, z), (0.1, 0.65, 0.7), chair)
                for dx in (-0.22, 0.22):
                    for dz in (-0.24, 0.24):
                        Part(f"ChairLeg_{row}_{col}_{side}_{dx}_{dz}", CYLINDER,
                             (chair_x + dx, 0.23, z + dz), (0.08, 0.46, 0.08), chair)

    # Paired lights mark the walkway edges.
    for index in range(4):
        for side in (-1, 1):
            x, z = side * 1.8, -5.5 + index * 3.5
            post = Part(f"WalkPost_{index}_{side}", CYLINDER, (x, 0.52, z), (0.13, 1.04, 0.13))
            globe = Part(f"WalkGlobe_{index}_{side}", SPHERE, (x, 1.15, z), (0.3, 0.3, 0.3), post)
            plan.AddComponent(globe, "Ailu.ECS.LightComponent")
            plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_type", "kPoint")
            plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLumen")
            plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_light._intensity", 800.0)
            plan.SetProperty(globe, "Ailu.ECS.LightComponent", "_light._range", 5.0)

    # Layered crowns and low branches frame the ends of the courtyard.
    for side in (-1, 1):
        for index in range(3):
            x, z = side * 8, -5 + index * 5
            trunk = Part(f"TreeTrunk_{side}_{index}", CYLINDER, (x, 1.2, z), (0.34, 2.4, 0.34))
            Part(f"TreeCrown_{side}_{index}", SPHERE, (x, 3.2, z), (2.2, 2.5, 2.2), trunk)
            for offset in (-1, 1):
                Part(f"TreeCluster_{side}_{index}_{offset}", SPHERE, (x, 2.8, z + offset * 0.8), (1.3, 1.5, 1.3), trunk)

    camera = plan.CreateEntity(f"{prefix}_Camera")
    plan.AddComponent(camera, "Ailu.ECS.CCamera")
    plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._position", [0, 7, -15])
    plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [0.19866933, 0, 0, 0.98006658])
    light = plan.CreateEntity(f"{prefix}_CourtyardLight")
    plan.AddComponent(light, "Ailu.ECS.LightComponent")
    # Directional sunlight with a 36-degree tilt and 65-degree heading.
    import math
    tilt, heading = math.radians(18), math.radians(32.5)
    rotation = [math.sin(tilt) * math.cos(heading), math.cos(tilt) * math.sin(heading),
                -math.sin(tilt) * math.sin(heading), math.cos(tilt) * math.cos(heading)]
    plan.SetProperty(light, "Ailu.ECS.TransformComponent", "_local_transform._rotation", rotation)
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_type", "kDirectional")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLux")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity", 50000.0)
    return plan


def Adjust(scene, entity_guid):
    """Return an unapplied update of only the specified entity's position.

    Review the current entity and plan before applying. Other properties remain untouched.
    """
    plan = scene.Plan()
    plan.SetProperty(entity_guid, "Ailu.ECS.TransformComponent", "_local_transform._position", [0, 7.5, -16])
    return plan
