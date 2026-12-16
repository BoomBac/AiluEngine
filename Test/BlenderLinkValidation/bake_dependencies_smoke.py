"""Pure metadata fixtures for the isolated UV-dependency eligibility proof; no bpy, pixels, mesh or persistent IDs."""
import importlib.util
from pathlib import Path
from types import SimpleNamespace


def Main():
    path = Path(__file__).resolve().parents[2] / "Tools/Blender/ailu_live_link/bake_dependencies.py"
    spec = importlib.util.spec_from_file_location("bake_dependencies_under_test", path)
    dependencies = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(dependencies)
    checks = []

    def Node(kind, inputs=(), outputs=("Value",), **properties):
        node = SimpleNamespace(type=kind, inputs=[], outputs=[], mute=False, **properties)
        for names, collection in ((inputs, node.inputs), (outputs, node.outputs)):
            for name in names:
                collection.append(SimpleNamespace(name=name, identifier=name, node=node, is_linked=False, links=[]))
        return node

    def Socket(node, name, output=False):
        return next(value for value in (node.outputs if output else node.inputs) if value.name == name)

    def Link(source, target):
        target.is_linked = True
        target.links = [SimpleNamespace(from_socket=source, is_valid=True)]

    def Material(source):
        output = Node("OUTPUT_MATERIAL", ("Surface",), (), is_active_output=True)
        Link(source, output.inputs[0])
        return SimpleNamespace(use_nodes=True, node_tree=SimpleNamespace(nodes=[output]))

    def Check(name, material, expected):
        actual = dependencies.UsesOnlyUv(material)
        checks.append((name, actual == expected))
        if actual != expected:
            raise AssertionError(name + ": " + str(actual))

    uv = Node("TEX_COORD", outputs=("UV", "Generated", "Object"), from_instancer=False, object=None)
    image = Node("TEX_IMAGE", ("Vector",), ("Color", "Alpha"), image=object(), projection="FLAT")
    principled = Node("BSDF_PRINCIPLED", ("Base Color", "Roughness", "Normal"), ("BSDF",))
    Link(image.outputs[0], principled.inputs[0])
    material = Material(principled.outputs[0])
    Check("implicit image UV", material, True)
    geometry = Node("NEW_GEOMETRY", outputs=("Position", "Normal"))
    material.node_tree.nodes.extend([geometry, Node("UNKNOWN")])
    Check("dead spatial and unknown nodes", material, True)
    Link(geometry.outputs[0], principled.inputs[1])
    Check("live spatial roughness", material, False)
    principled.inputs[1].is_linked, principled.inputs[1].links = False, []
    Link(Socket(uv, "UV", True), image.inputs[0])
    Check("explicit UV", material, True)
    mapping = Node("MAPPING", ("Vector", "Location", "Rotation", "Scale"), ("Vector",))
    Link(Socket(uv, "UV", True), mapping.inputs[0])
    Link(mapping.outputs[0], image.inputs[0])
    Check("mapping UV", material, True)
    Link(geometry.outputs[0], mapping.inputs[1])
    Check("spatial mapping parameter", material, False)
    mapping.inputs[1].is_linked, mapping.inputs[1].links = False, []
    uv.object = object()
    Check("coordinate object override", material, False)
    uv.object, uv.from_instancer = None, True
    Check("instancer UV", material, False)
    uv.from_instancer = False
    Link(Socket(uv, "Generated", True), image.inputs[0])
    Check("generated image coordinates", material, False)
    Link(Socket(uv, "Object", True), image.inputs[0])
    Check("object image coordinates", material, False)
    uv_map = Node("UVMAP", outputs=("UV",), from_instancer=False)
    Link(uv_map.outputs[0], image.inputs[0])
    Check("explicit named UV map", material, True)
    uv_map.from_instancer = True
    Check("instancer UV map", material, False)
    Link(Socket(uv, "UV", True), image.inputs[0])
    image.projection = "BOX"
    Check("box image projection", material, False)
    image.projection = "FLAT"
    for kind in ("NORMAL_MAP", "BUMP", "OBJECT_INFO", "ATTRIBUTE", "VERTEX_COLOR", "UNKNOWN"):
        node = Node(kind, ("Color",), ("Result",))
        Link(image.outputs[0], node.inputs[0])
        Link(node.outputs[0], principled.inputs[2])
        Check("reject " + kind, material, False)
    principled.inputs[2].is_linked, principled.inputs[2].links = False, []
    checker = Node("TEX_CHECKER", ("Vector", "Scale"), ("Color",))
    Link(checker.outputs[0], principled.inputs[0])
    Check("implicit procedural coordinates", material, False)
    Link(Socket(uv, "UV", True), checker.inputs[0])
    Check("explicit UV procedural", material, True)
    Link(geometry.outputs[0], checker.inputs[1])
    Check("procedural secondary spatial input", material, False)

    group_input = Node("GROUP_INPUT", outputs=("Source", "Unused"))
    group_output = Node("GROUP_OUTPUT", ("Result", "Other"), (), is_active_output=True)
    Link(group_input.outputs[0], group_output.inputs[0])
    Link(geometry.outputs[0], group_output.inputs[1])
    tree = SimpleNamespace(nodes=[group_input, group_output])
    first = Node("GROUP", ("Source", "Unused"), ("Result", "Other"), node_tree=tree)
    second = Node("GROUP", ("Source", "Unused"), ("Result", "Other"), node_tree=tree)
    Link(Socket(uv, "UV", True), first.inputs[0])
    Link(geometry.outputs[0], first.inputs[1])
    Link(geometry.outputs[0], second.inputs[0])
    Link(first.outputs[0], image.inputs[0])
    Link(image.outputs[0], principled.inputs[0])
    Check("group selected output and unused instance input", material, True)
    Link(second.outputs[0], image.inputs[0])
    Check("same group different instance input", material, False)
    Link(first.outputs[1], image.inputs[0])
    Check("group other output spatial", material, False)
    mix = Node("MIX_RGB", ("Fac", "Color1", "Color2"), ("Color",))
    Link(first.outputs[0], mix.inputs[1])
    Link(second.outputs[0], mix.inputs[2])
    Link(mix.outputs[0], principled.inputs[0])
    Check("both group instances visited in one Surface", material, False)
    Link(first.outputs[0], second.inputs[0])
    Check("nested group instances preserve context", material, True)
    recursive_output = Node("GROUP_OUTPUT", ("Result",), (), is_active_output=True)
    recursive_tree = SimpleNamespace(nodes=[recursive_output])
    recursive = Node("GROUP", (), ("Result",), node_tree=recursive_tree)
    recursive_tree.nodes.append(recursive)
    Link(recursive.outputs[0], recursive_output.inputs[0])
    Link(recursive.outputs[0], principled.inputs[0])
    Check("recursive group tree", material, False)
    reroute = Node("REROUTE", ("Input",), ("Output",))
    Link(reroute.outputs[0], reroute.inputs[0])
    Link(reroute.outputs[0], principled.inputs[0])
    Check("socket cycle", material, False)
    chain = image.outputs[0]
    Link(Socket(uv, "UV", True), image.inputs[0])
    for _ in range(dependencies.kMaxDepth + 1):
        reroute = Node("REROUTE", ("Input",), ("Output",))
        Link(chain, reroute.inputs[0])
        chain = reroute.outputs[0]
    Link(chain, principled.inputs[0])
    Check("depth budget", material, False)
    Link(image.outputs[0], principled.inputs[0])
    socket_budget = dependencies.kMaxSockets
    try:
        dependencies.kMaxSockets = 2
        Check("socket budget", material, False)
    finally:
        dependencies.kMaxSockets = socket_budget
    Check("fresh call after rejected proof", material, True)
    Check("non-node material constants", SimpleNamespace(use_nodes=False), True)
    Check("missing active output", SimpleNamespace(use_nodes=True, node_tree=SimpleNamespace(nodes=[])), False)
    print("PASS bake_dependencies metadata checks=" + str(len(checks)))


if __name__ == "__main__":
    Main()
