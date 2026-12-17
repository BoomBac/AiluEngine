"""Restricted metadata proof for additive Transparent + Emission previews; no pixels, bake, IDs or global cache.

Supported strength shapes are k*R and k*max(a*R*Screen(Sphere(P0),Sphere(P1)),b*R). R is a two-stop grayscale
RGB/EASE ramp of kf*dielectric-Fresnel(IOR, unmodified shading normal). Sphere coordinates must be explicit Object
overrides through identity POINT Mapping nodes. Group instances/reroutes resolve actual sockets. Unknowns return None.
The recipe freezes referenced control transforms at export time; callers must invalidate/resend it when controls move.
This is an additive radiance route with unit transmission, not an alpha-opacity approximation or a standard lit surface.
"""
import math


kSchema = 1
kMaxDepth = 48
kMaxNodes = 128


def _Pointer(value):
    return value.as_pointer() if hasattr(value, "as_pointer") else id(value)


def _Named(sockets, name):
    return next((value for value in sockets if value.name == name), None)


def _Matching(sockets, source):
    return next((value for value in sockets if value.identifier == source.identifier), None)


def _Number(value):
    return isinstance(value, (int, float)) and math.isfinite(value)


def _Scalar(value):
    if _Number(value):
        return float(value)
    if isinstance(value, (str, bytes)):
        raise ValueError("Not a scalar")
    values = tuple(float(component) for component in value)
    if len(values) not in (3, 4) or not all(math.isfinite(component) for component in values) or len(set(values[:3])) != 1:
        raise ValueError("Color-to-scalar is supported only for strictly grayscale RGB")
    return values[0]


class _Planner:
    def __init__(self):
        self._active = set()
        self._visited = 0

    def Source(self, socket, groups=(), depth=0):
        if socket is None or depth >= kMaxDepth:
            raise ValueError("Missing or oversized dependency")
        if not socket.is_linked:
            return None, socket, groups
        if len(socket.links) != 1:
            raise ValueError("Ambiguous dependency")
        output = socket.links[0].from_socket
        node = output.node
        if getattr(node, "mute", False):
            raise ValueError("Muted node is outside this contract")
        if node.type == "REROUTE":
            return self.Source(node.inputs[0], groups, depth + 1)
        if node.type == "GROUP":
            if node.node_tree is None or any(group.node_tree == node.node_tree for group in groups):
                raise ValueError("Missing or recursive group")
            outputs = [value for value in node.node_tree.nodes if value.type == "GROUP_OUTPUT" and value.is_active_output]
            target = _Matching(outputs[0].inputs, output) if len(outputs) == 1 else None
            return self.Source(target, groups + (node,), depth + 1)
        if node.type == "GROUP_INPUT":
            return self.Source(_Matching(groups[-1].inputs, output) if groups else None, groups[:-1], depth + 1)
        return node, output, groups

    def Literal(self, socket, groups=()):
        node, output, _ = self.Source(socket, groups)
        if node is not None and node.type not in {"VALUE", "RGB"}:
            raise ValueError("Linked expression is not a literal")
        return output.default_value

    def Expr(self, socket, groups=(), depth=0):
        if depth >= kMaxDepth or self._visited >= kMaxNodes:
            raise ValueError("Oversized expression")
        node, output, context = self.Source(socket, groups)
        if node is None or node.type in {"VALUE", "RGB"}:
            return ("constant", _Scalar(output.default_value))
        key = (_Pointer(output), tuple(_Pointer(group) for group in context))
        if key in self._active:
            raise ValueError("Cyclic expression")
        self._active.add(key)
        self._visited += 1
        try:
            if node.type == "MATH" and not node.use_clamp and node.operation in {"MULTIPLY", "MAXIMUM"}:
                return (node.operation.lower(), self.Expr(node.inputs[0], context, depth + 1), self.Expr(node.inputs[1], context, depth + 1))
            if node.type == "FRESNEL":
                normal = _Named(node.inputs, "Normal")
                if normal is not None and normal.is_linked:
                    raise ValueError("Modified Fresnel normal")
                eta = _Scalar(self.Literal(_Named(node.inputs, "IOR"), context))
                if not 1e-4 <= eta <= 100.0:
                    raise ValueError("Unsupported IOR")
                return ("fresnel", eta)
            if node.type == "VALTORGB" and output.name == "Color":
                ramp = node.color_ramp
                if ramp.color_mode != "RGB" or ramp.interpolation != "EASE" or len(ramp.elements) != 2:
                    raise ValueError("Only two-stop RGB/EASE ramps are supported")
                positions = tuple(float(value.position) for value in ramp.elements)
                values = tuple(_Scalar(value.color) for value in ramp.elements)
                if not 0.0 <= positions[0] < positions[1] <= 1.0 or not all(0.0 <= value <= 65504.0 for value in values):
                    raise ValueError("Invalid ramp")
                scale, atoms = _Factors(self.Expr(node.inputs[0], context, depth + 1))
                if len(atoms) != 1 or atoms[0][0] != "fresnel" or not 0.0 <= scale <= 10000.0:
                    raise ValueError("Ramp does not depend exclusively on scaled Fresnel")
                return ("ramp", atoms[0][1], scale, positions, values)
            if node.type in {"MIX", "MIX_RGB"} and output.name in {"Result", "Color"}:
                if node.blend_type != "SCREEN" or getattr(node, "clamp_result", False) or getattr(node, "use_clamp", False):
                    raise ValueError("Unsupported blend")
                if node.type == "MIX":
                    if node.data_type != "RGBA" or node.factor_mode != "UNIFORM":
                        raise ValueError("Unsupported Mix input type")
                    find = lambda identifier: next((value for value in node.inputs if value.identifier == identifier), None)
                    factor, first, second = find("Factor_Float"), find("A_Color"), find("B_Color")
                else:
                    if getattr(node, "use_alpha", False):
                        raise ValueError("Unsupported Mix alpha")
                    factor, first, second = node.inputs[:3]
                if _Scalar(self.Literal(factor, context)) != 1.0:
                    raise ValueError("SCREEN requires literal factor one")
                a, b = self.Expr(first, context, depth + 1), self.Expr(second, context, depth + 1)
                if a[0] != "sphere" or b[0] != "sphere":
                    raise ValueError("SCREEN requires two proven spherical gradients")
                return ("screen", a, b)
            if node.type == "TEX_GRADIENT" and node.gradient_type == "SPHERICAL" and output.name in {"Color", "Fac"}:
                return ("sphere", self.ControlRows(_Named(node.inputs, "Vector"), context))
            raise ValueError("Unsupported active dependency: " + node.type)
        finally:
            self._active.remove(key)

    def ControlRows(self, socket, groups):
        node, output, context = self.Source(socket, groups)
        for _ in range(kMaxDepth):
            if node is None or node.type != "MAPPING":
                break
            if node.vector_type != "POINT":
                raise ValueError("Only identity POINT Mapping is supported")
            for name, expected in (("Location", (0., 0., 0.)), ("Rotation", (0., 0., 0.)), ("Scale", (1., 1., 1.))):
                if tuple(self.Literal(_Named(node.inputs, name), context)) != expected:
                    raise ValueError("Nonidentity Mapping")
            node, output, context = self.Source(_Named(node.inputs, "Vector"), context)
        if node is None or node.type != "TEX_COORD" or output.name != "Object" or node.from_instancer or node.object is None:
            raise ValueError("Spherical gradient requires an explicit stable object-coordinate override")
        matrix = node.object.matrix_world.inverted()
        # Blender -> Engine basis is (x,z,-y). These rows consume Engine world positions and produce Blender control-local positions.
        rows = tuple((float(row[0]), float(row[2]), -float(row[1]), float(row[3])) for row in list(matrix)[:3])
        if len(rows) != 3 or not all(math.isfinite(value) and abs(value) <= 1e8 for row in rows for value in row):
            raise ValueError("Invalid control transform")
        return rows


def _Factors(expr):
    if expr[0] == "constant":
        return expr[1], []
    if expr[0] == "multiply":
        a, first = _Factors(expr[1])
        b, second = _Factors(expr[2])
        return a * b, first + second
    return 1.0, [expr]


def Plan(material):
    """Return a JSON-compatible schema-1 dust_recipe or None. Never substitute defaults for linked expressions."""
    try:
        if material is None or not material.use_nodes or material.node_tree is None:
            return None
        outputs = [node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output]
        if len(outputs) != 1:
            return None
        for name in ("Volume", "Displacement"):
            socket = _Named(outputs[0].inputs, name)
            if socket is not None and socket.is_linked:
                return None
        planner = _Planner()
        add, _, groups = planner.Source(_Named(outputs[0].inputs, "Surface"))
        if add is None or add.type != "ADD_SHADER" or len(add.inputs) != 2:
            return None
        branches = [planner.Source(value, groups) for value in add.inputs]
        if sorted(node.type if node else "" for node, _, _ in branches) != ["BSDF_TRANSPARENT", "EMISSION"]:
            return None
        transparent, _, transparent_groups = next(value for value in branches if value[0].type == "BSDF_TRANSPARENT")
        emission, _, emission_groups = next(value for value in branches if value[0].type == "EMISSION")
        if tuple(planner.Literal(_Named(transparent.inputs, "Color"), transparent_groups)) != (1., 1., 1., 1.):
            return None
        for node in (transparent, emission):
            weight = _Named(node.inputs, "Weight")
            if weight is not None and weight.is_linked:
                return None
        color = tuple(float(value) for value in planner.Literal(_Named(emission.inputs, "Color"), emission_groups))
        if len(color) != 4 or not all(math.isfinite(value) and 0.0 <= value <= 65504.0 for value in color):
            return None
        scale, atoms = _Factors(planner.Expr(_Named(emission.inputs, "Strength"), emission_groups))
        gain, floor, controls = 0.0, 1.0, []
        if len(atoms) == 1 and atoms[0][0] == "maximum":
            branches = [_Factors(value) for value in atoms[0][1:]]
            spatial = next(((factor, values) for factor, values in branches if len(values) == 2), None)
            constant = next(((factor, values) for factor, values in branches if len(values) == 1), None)
            if spatial is None or constant is None:
                return None
            gain, values = spatial
            floor, single = constant
            ramp = next((value for value in values if value[0] == "ramp"), None)
            screen = next((value for value in values if value[0] == "screen"), None)
            if ramp is None or screen is None or single[0] != ramp:
                return None
            controls = [screen[1][1], screen[2][1]]
        elif len(atoms) == 1 and atoms[0][0] == "ramp":
            ramp = atoms[0]
        elif not atoms:
            ramp = ("ramp", 1.5, 1.0, (0.0, 1.0), (1.0, 1.0))
        else:
            return None
        if not all(math.isfinite(value) and 0.0 <= value <= 10000.0 for value in (scale, gain, floor)):
            return None
        return {"schema": kSchema, "emission_rgb": list(color[:3]), "fresnel_ior": ramp[1], "fresnel_scale": ramp[2],
                "ramp_positions": list(ramp[3]), "ramp_values": list(ramp[4]), "strength_scale": scale,
                "spatial_gain": gain, "spatial_floor": floor, "control_rows": [[list(row) for row in rows] for rows in controls]}
    except (AttributeError, IndexError, KeyError, ReferenceError, RuntimeError, TypeError, ValueError, OverflowError):
        return None


def EvaluateStrength(recipe, world_position, normal_dot_view, backface=False):
    """CPU numerical oracle for this recipe, matching Cycles svm/fresnel.h (including backface eta inversion)."""
    eta = 1.0 / recipe["fresnel_ior"] if backface else recipe["fresnel_ior"]
    cosine = abs(normal_dot_view)
    g = eta * eta - 1.0 + cosine * cosine
    if g <= 0.0:
        fresnel = 1.0
    else:
        g = math.sqrt(g)
        a = (g - cosine) / (g + cosine)
        b = (cosine * (g + cosine) - 1.0) / (cosine * (g - cosine) + 1.0)
        fresnel = 0.5 * a * a * (1.0 + b * b)
    low, high = recipe["ramp_positions"]
    t = min(1.0, max(0.0, (recipe["fresnel_scale"] * fresnel - low) / (high - low)))
    t = t * t * (3.0 - 2.0 * t)
    ramp = recipe["ramp_values"][0] * (1.0 - t) + recipe["ramp_values"][1] * t
    sphere = []
    point = tuple(world_position) + (1.0,)
    for rows in recipe["control_rows"]:
        local = [sum(value * component for value, component in zip(row, point)) for row in rows]
        # Cycles svm/gradient.h deliberately biases the unit-sphere boundary by 1e-6.
        sphere.append(max(0.999999 - math.sqrt(sum(value * value for value in local)), 0.0))
    spatial = 1.0 - (1.0 - sphere[0]) * (1.0 - sphere[1]) if sphere else 0.0
    return recipe["strength_scale"] * max(recipe["spatial_gain"] * ramp * spatial, recipe["spatial_floor"] * ramp)
