"""Metadata-only proof of UV/context-independent Surface dependencies.

This is an eligibility proof, not a bake/output equivalence proof. Callers must still prove evaluated geometry,
material slots, atlas/UV policy, images, graph properties and output validity before sharing baked payloads.
No Blender data, pixels, mesh, persistent identity or files are accessed or retained between calls.
"""


kMaxDepth = 64
kMaxSockets = 4096
kPointNodes = frozenset({
    "MATH", "VECT_MATH", "MAP_RANGE", "CLAMP", "MIX_RGB", "MIX", "RGBTOBW", "VALTORGB", "CURVE_RGB",
    "HUE_SAT", "BRIGHTCONTRAST", "GAMMA", "INVERT", "SEPXYZ", "COMBXYZ", "SEPRGB", "COMBRGB",
    "SEPARATE_COLOR", "COMBINE_COLOR", "VECTOR_ROTATE", "MAPPING",
})
kClosureNodes = frozenset({
    "BSDF_PRINCIPLED", "BSDF_DIFFUSE", "BSDF_GLOSSY", "BSDF_TRANSPARENT", "BSDF_TRANSLUCENT", "BSDF_GLASS",
    "BSDF_REFRACTION", "EMISSION", "MIX_SHADER", "ADD_SHADER",
})
kProceduralNodes = frozenset({"TEX_NOISE", "TEX_VORONOI", "TEX_CHECKER", "TEX_GRADIENT", "TEX_WAVE", "TEX_BRICK", "TEX_MAGIC", "TEX_WHITE_NOISE"})


def _Pointer(value):
    return value.as_pointer() if hasattr(value, "as_pointer") else id(value)


def _Named(sockets, name):
    return next((socket for socket in sockets if socket.name == name), None)


def _Matching(sockets, source):
    matches = [socket for socket in sockets if socket.identifier == source.identifier]
    return matches[0] if len(matches) == 1 else None


def _ActiveOutput(tree, kind):
    outputs = [node for node in tree.nodes if node.type == kind and node.is_active_output]
    return outputs[0] if len(outputs) == 1 else None


class _DependencyWalker:
    def __init__(self):
        self._active = set()
        self._results = {}

    def Input(self, socket, groups, depth, coordinate=False):
        if socket is None or depth >= kMaxDepth:
            return False
        if not socket.is_linked:
            # An explicit coordinate chain must terminate at a proven UV source, not a constant/default vector.
            return not coordinate
        links = list(socket.links)
        if len(links) != 1 or not getattr(links[0], "is_valid", True):
            return False
        return self.Output(links[0].from_socket, groups, depth + 1, coordinate)

    def Output(self, socket, groups, depth, coordinate=False):
        if socket is None or depth >= kMaxDepth:
            return False
        key = (_Pointer(socket), tuple(_Pointer(group) for group in groups), coordinate)
        if key in self._active:
            return False
        if key in self._results:
            return self._results[key]
        if len(self._results) + len(self._active) >= kMaxSockets:
            return False
        self._active.add(key)
        try:
            result = self.Node(socket, groups, depth, coordinate)
            self._results[key] = result
            return result
        finally:
            self._active.remove(key)

    def Node(self, socket, groups, depth, coordinate):
        node = socket.node
        if getattr(node, "mute", False):
            # Muted-node internal bypass semantics are deliberately outside this proof.
            return False
        if node.type == "REROUTE":
            return self.Input(node.inputs[0], groups, depth + 1, coordinate)
        if node.type == "GROUP":
            if node.node_tree is None:
                return False
            output = _ActiveOutput(node.node_tree, "GROUP_OUTPUT")
            target = _Matching(output.inputs, socket) if output else None
            return self.Input(target, groups + (node,), depth + 1, coordinate)
        if node.type == "GROUP_INPUT":
            target = _Matching(groups[-1].inputs, socket) if groups else None
            return self.Input(target, groups[:-1], depth + 1, coordinate)
        if node.type == "TEX_COORD":
            return socket.name == "UV" and not node.from_instancer and node.object is None
        if node.type == "UVMAP":
            return socket.name == "UV" and not node.from_instancer
        if coordinate:
            if node.type != "MAPPING":
                return False
            vector = _Named(node.inputs, "Vector")
            return self.Input(vector, groups, depth + 1, True) and all(
                self.Input(value, groups, depth + 1) for value in node.inputs if value != vector)
        if node.type in {"VALUE", "RGB"}:
            return True
        if node.type == "TEX_IMAGE":
            vector = _Named(node.inputs, "Vector")
            # Implicit image Vector means the render UV. BOX/SPHERE/TUBE projection is not this UV contract.
            return node.image is not None and node.projection == "FLAT" and vector is not None and (
                not vector.is_linked or self.Input(vector, groups, depth + 1, True))
        if node.type in kProceduralNodes:
            vector = _Named(node.inputs, "Vector")
            # Procedural defaults are generated/object coordinates, unlike an image's implicit UV input.
            return vector is not None and vector.is_linked and self.Input(vector, groups, depth + 1, True) and all(
                self.Input(value, groups, depth + 1) for value in node.inputs if value != vector)
        if node.type in kPointNodes or node.type in kClosureNodes:
            return all(self.Input(value, groups, depth + 1) for value in node.inputs)
        # Includes NORMAL_MAP, BUMP, NEW_GEOMETRY, OBJECT_INFO, ATTRIBUTE, VERTEX_COLOR and unknown implementations.
        # Their geometry/derivative/object dependencies must not disappear merely because their scalar input uses UV.
        return False


def UsesOnlyUv(material):
    """Prove a restricted active Surface graph uses only constants/UV-dependent inputs; uncertainty returns False.

    Supported: constants; ordinary pointwise math/color nodes; listed closures; FLAT image sampling with implicit UV or
    explicit UV/UVMap through Mapping/reroute/groups; listed procedural nodes with the same explicit UV coordinate chain.
    NormalMap/Bump and all spatial/object/attribute sources remain unsupported. Unlinked closure inputs retain their native
    defaults; linked inputs are always inspected. This does not classify Volume/Displacement, which are outside this bake path.
    """
    try:
        if material is None:
            return False
        if not material.use_nodes:
            return True
        if material.node_tree is None:
            return False
        output = _ActiveOutput(material.node_tree, "OUTPUT_MATERIAL")
        if output is None or getattr(output, "mute", False):
            return False
        return _DependencyWalker().Input(_Named(output.inputs, "Surface"), (), 0)
    except (AttributeError, IndexError, KeyError, ReferenceError, RuntimeError, TypeError, ValueError, RecursionError):
        return False
