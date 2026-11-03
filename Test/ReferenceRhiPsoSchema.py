"""Independent little-endian/FNV128 M11 golden oracle; does not invoke engine serialization."""

import json
import struct


def Fnv128(data):
    value = 0x6C62272E07BB014262B821756295C58D
    for byte in data:
        value = ((value ^ byte) * 0x1000000000000000000013B) % (1 << 128)
    return value


def U32(*values):
    return struct.pack("<" + "I" * len(values), *values)


def U64(*values):
    return struct.pack("<" + "Q" * len(values), *values)


def Sized(data):
    return U32(len(data)) + data


def String(value):
    return Sized(value.encode("utf-8"))


def GraphicsKeyBytes(version):
    data = U32(version, 1) + U64(0, 0) + b"\x01" + U64(0, 0) + b"\0\0\0" + U64(0, 0, 0, 0)
    data += U32(0, 0, 0, 1) + String("POSITION") + U32(0, 6, 0, 0, 0, 0) + b"\0\0"
    data += (b"\0\0" + U32(2, 1, 1, 2, 1, 1, 5) + b"\x0f") * 8
    data += U32(3, 3) + b"\0" + U32(0, 0, 0) + b"\x01\0\0" + U32(0, 0)
    data += b"\x01" + U32(1, 2) + b"\0\xff\xff" + U32(1, 1, 1, 8) * 2
    data += U32(0xFFFFFFFF, 0, 3, 1, 28, 0, 1, 0, 0, 0)
    return data


def RecipeRecord(version, graphics):
    if graphics:
        data = b"\x01" + String("shader://builtin/standard") + String("builtin") + String("opaque")
        data += U32(2) + U64(0x1122334455667788) + U32(2) + String("USE_NORMAL_MAP") + String("USE_SKINNING")
        data += U64(0x1234, 0x5678, 9) + U32(version, 1) + Sized(bytes((0x10, 0x20, 0x30, 0x40)))
        data += U64(1, 2, 12) + String("build-43")
    else:
        data = b"\x02" + String("shader://builtin/tonemap") + String("builtin") + String("main")
        data += U32(0) + U64(0) + U32(1) + String("HDR")
        data += U64(0x99, 0xAA, 0) + U32(version, 1) + Sized(bytes((1, 2))) + U64(0, 0, 0) + String("")
    return data


def RecipeBytes(version):
    payload = RecipeRecord(version, True) + RecipeRecord(version, False)
    checksum = Fnv128(payload)
    return U32(0x524F5350, version, 1, 2, len(payload)) + checksum.to_bytes(16, "little") + payload


def Main():
    assert Fnv128(b"") == 0x6C62272E07BB014262B821756295C58D
    assert Fnv128(b"hello") == 0xE3E1EFD54283D94F7081314B599D31B3
    assert Fnv128(GraphicsKeyBytes(1)) == 0x612B79E2B981D16EB44F5BC44077D482
    assert Fnv128(RecipeBytes(1)) == 0x46B513D8CBEC86594007D557A0E1FC27
    print(json.dumps({"reference": "Python arbitrary-precision FNV-1a128 and explicit wire fixtures",
                      "schema": 2, "graphics_bytes": GraphicsKeyBytes(2).hex(),
                      "graphics_key": f"{Fnv128(GraphicsKeyBytes(2)):032x}",
                      "recipe_key": f"{Fnv128(RecipeBytes(2)):032x}"}, indent=2))


if __name__ == "__main__":
    Main()
