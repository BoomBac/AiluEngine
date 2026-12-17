"""Pure CPU metadata/closed-form tests; no bpy, bake, image decode, render, GPU or source file modification."""
import importlib.util
import math
from pathlib import Path
from types import SimpleNamespace


def Main():
    path = Path(__file__).resolve().parents[2] / "Tools/Blender/ailu_live_link/preview_emission.py"
    spec = importlib.util.spec_from_file_location("preview_emission_under_test", path)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    checks = []

    def Check(name, condition):
        checks.append(name)
        if not condition:
            raise AssertionError(name)

    def Node(kind, inputs=(), outputs=("Value",), **properties):
        node = SimpleNamespace(type=kind, inputs=[], outputs=[], mute=False, **properties)
        for identifier, default in inputs:
            node.inputs.append(SimpleNamespace(name=identifier, identifier=identifier, node=node, is_linked=False, links=[], default_value=default))
        for name in outputs:
            node.outputs.append(SimpleNamespace(name=name, identifier=name, node=node, is_linked=False, links=[], default_value=0.0))
        return node

    def Link(source, target):
        target.is_linked = True
        target.links = [SimpleNamespace(from_socket=source)]

    def Math(operation, first, second):
        node = Node("MATH", (("Value", first if isinstance(first, (int, float)) else .5),
                             ("Value_001", second if isinstance(second, (int, float)) else .5)), operation=operation, use_clamp=False)
        for value, socket in zip((first, second), node.inputs):
            if not isinstance(value, (int, float)):
                Link(value, socket)
        return node

    def Base():
        fresnel = Node("FRESNEL", (("IOR", 2.15), ("Normal", (0., 0., 0.))), ("Factor",))
        scaled = Math("MULTIPLY", fresnel.outputs[0], 5.0)
        ramp = Node("VALTORGB", (("Fac", .5),), ("Color", "Alpha"), color_ramp=SimpleNamespace(
            color_mode="RGB", interpolation="EASE", elements=[SimpleNamespace(position=.0454545468, color=(5., 5., 5., 1.)),
                                                            SimpleNamespace(position=.727272987, color=(0., 0., 0., 1.))]))
        Link(scaled.outputs[0], ramp.inputs[0])
        strength = Math("MULTIPLY", ramp.outputs[0], .05)
        emission = Node("EMISSION", (("Color", (.76, .62, .35, 1.)), ("Strength", 14.8), ("Weight", 0.)), ("Emission",))
        Link(strength.outputs[0], emission.inputs[1])
        transparent = Node("BSDF_TRANSPARENT", (("Color", (1., 1., 1., 1.)), ("Weight", 0.)), ("BSDF",))
        add = Node("ADD_SHADER", (("Shader", None), ("Shader_001", None)), ("Shader",))
        Link(emission.outputs[0], add.inputs[0])
        Link(transparent.outputs[0], add.inputs[1])
        output = Node("OUTPUT_MATERIAL", (("Surface", None), ("Volume", None)), (), is_active_output=True)
        Link(add.outputs[0], output.inputs[0])
        material = SimpleNamespace(use_nodes=True, node_tree=SimpleNamespace(nodes=[output, add, transparent, emission, ramp, scaled, fresnel, strength]))
        return SimpleNamespace(material=material, output=output, add=add, emission=emission, transparent=transparent,
                               ramp=ramp, fresnel=fresnel, scaled=scaled, strength=strength)

    class InverseMatrix:
        def __init__(self, x):
            self._x = x

        def inverted(self):
            return ((1., 0., 0., self._x), (0., 1., 0., 0.), (0., 0., 1., 0.), (0., 0., 0., 1.))

    def Sphere(offset):
        coordinates = Node("TEX_COORD", (), ("Object",), from_instancer=False,
                           object=SimpleNamespace(matrix_world=InverseMatrix(offset)))
        mapping = Node("MAPPING", (("Vector", (0., 0., 0.)), ("Location", (0., 0., 0.)),
                                   ("Rotation", (0., 0., 0.)), ("Scale", (1., 1., 1.))), ("Vector",), vector_type="POINT")
        Link(coordinates.outputs[0], mapping.inputs[0])
        gradient = Node("TEX_GRADIENT", (("Vector", (0., 0., 0.)),), ("Color", "Fac"), gradient_type="SPHERICAL")
        Link(mapping.outputs[0], gradient.inputs[0])
        return SimpleNamespace(coordinates=coordinates, mapping=mapping, gradient=gradient)

    simple = Base()
    recipe = helper.Plan(simple.material)
    Check("fresnel ramp closure accepted", recipe is not None and recipe["schema"] == 1 and recipe["control_rows"] == [])
    Check("linked strength never uses default14.8", recipe["strength_scale"] == .05)
    Check("exact emission color", recipe["emission_rgb"] == [.76, .62, .35])
    Check("normal incidence dim finite emission", 0.0 < helper.EvaluateStrength(recipe, (0., 0., 0.), 1.0) < .25)
    Check("grazing ramp extinguishes emission", helper.EvaluateStrength(recipe, (0., 0., 0.), 0.0) == 0.0)
    Check("backface TIR changes strength", helper.EvaluateStrength(recipe, (0., 0., 0.), .85, True) == 0.0 and
          helper.EvaluateStrength(recipe, (0., 0., 0.), .85, False) > 0.0)
    for angle in range(91):
        value = helper.EvaluateStrength(recipe, (0., 0., 0.), math.cos(math.radians(angle)))
        Check("finite bounded angle " + str(angle), math.isfinite(value) and 0.0 <= value <= .25)

    spatial = Base()
    first, second = Sphere(0.), Sphere(-2.)
    mix = Node("MIX", (("Factor_Float", 1.), ("A_Color", (.5, .5, .5, 1.)), ("B_Color", (.5, .5, .5, 1.))),
               ("Result",), blend_type="SCREEN", data_type="RGBA", factor_mode="UNIFORM", clamp_result=False, clamp_factor=True)
    Link(first.gradient.outputs[0], mix.inputs[1])
    Link(second.gradient.outputs[0], mix.inputs[2])
    product = Math("MULTIPLY", spatial.ramp.outputs[0], mix.outputs[0])
    gain = Math("MULTIPLY", product.outputs[0], .18)
    floor = Math("MULTIPLY", spatial.ramp.outputs[0], .02)
    maximum = Math("MAXIMUM", gain.outputs[0], floor.outputs[0])
    final = Math("MULTIPLY", maximum.outputs[0], .05)
    Link(final.outputs[0], spatial.emission.inputs[1])
    spatial_recipe = helper.Plan(spatial.material)
    Check("bounded closed spatial expression", spatial_recipe is not None and spatial_recipe["spatial_gain"] == .18 and
          spatial_recipe["spatial_floor"] == .02 and spatial_recipe["strength_scale"] == .05)
    Check("world-to-control basis", spatial_recipe["control_rows"][0] == [[1., 0., -0., 0.], [0., 0., -1., 0.], [0., 1., -0., 0.]])
    base = helper.EvaluateStrength(recipe, (0., 0., 0.), 1.0)
    center = helper.EvaluateStrength(spatial_recipe, (0., 0., 0.), 1.0)
    outside = helper.EvaluateStrength(spatial_recipe, (8., 9., 10.), 1.0)
    Check("sphere center uses gain and exact Cycles sphere bias", abs(center - base * .18 * .999999) < 1e-10)
    Check("outside spheres retains floor rather than dropping dust", abs(outside - base * .02) < 1e-10 and outside > 0.0)
    first.gradient.gradient_type = "LINEAR"
    Check("unknown gradient rejected", helper.Plan(spatial.material) is None)
    first.gradient.gradient_type = "SPHERICAL"
    first.mapping.inputs[3].default_value = (2., 1., 1.)
    Check("nonidentity mapping rejected", helper.Plan(spatial.material) is None)
    first.mapping.inputs[3].default_value = (1., 1., 1.)
    first.coordinates.object = None
    Check("unproven self object coordinate rejected", helper.Plan(spatial.material) is None)
    mix.blend_type = "MULTIPLY"
    Check("unproven mix operation rejected", helper.Plan(spatial.material) is None)

    for mutation in ("ramp", "normal", "clamp", "unknown", "colored_transmission", "nested_opaque", "cycle", "nan"):
        fixture = Base()
        if mutation == "ramp":
            fixture.ramp.color_ramp.interpolation = "LINEAR"
        elif mutation == "normal":
            Link(fixture.ramp.outputs[0], fixture.fresnel.inputs[1])
        elif mutation == "clamp":
            fixture.scaled.use_clamp = True
        elif mutation == "unknown":
            fixture.scaled.operation = "POWER"
        elif mutation == "colored_transmission":
            fixture.transparent.inputs[0].default_value = (.5, 1., 1., 1.)
        elif mutation == "nested_opaque":
            fixture.transparent.type = "BSDF_PRINCIPLED"
        elif mutation == "cycle":
            Link(fixture.strength.outputs[0], fixture.strength.inputs[0])
        else:
            fixture.emission.inputs[0].default_value = (math.nan, 1., 1., 1.)
        Check("reject " + mutation, helper.Plan(fixture.material) is None)

    # Group instances/reroutes must resolve the selected output and each instance's corresponding input.
    fixture = Base()
    group_input = Node("GROUP_INPUT", (), ("Strength",))
    group_output = Node("GROUP_OUTPUT", (("Result", None),), (), is_active_output=True)
    Link(group_input.outputs[0], group_output.inputs[0])
    tree = SimpleNamespace(nodes=[group_input, group_output])
    group = Node("GROUP", (("Strength", 0.),), ("Result",), node_tree=tree)
    Link(fixture.strength.outputs[0], group.inputs[0])
    Link(group.outputs[0], fixture.emission.inputs[1])
    Check("group actual instance wiring", helper.Plan(fixture.material) == recipe)
    group.inputs[0].is_linked = False
    group.inputs[0].links = []
    group.inputs[0].default_value = .125
    Check("group input defaults are actual literals", helper.Plan(fixture.material)["strength_scale"] == .125)
    fixture = Base()
    fixture.material.node_tree.nodes.append(Node("CAMERA", (), ("View Vector",)))
    Check("dead spatial or camera nodes do not taint surface proof", helper.Plan(fixture.material) == recipe)
    displacement = SimpleNamespace(name="Displacement", identifier="Displacement", node=fixture.output, is_linked=True,
                                   links=[SimpleNamespace(from_socket=fixture.ramp.outputs[0])], default_value=(0., 0., 0.))
    fixture.output.inputs.append(displacement)
    Check("active displacement is outside additive proof", helper.Plan(fixture.material) is None)
    print("PASS preview_emission checks=" + str(len(checks)))


if __name__ == "__main__":
    Main()
