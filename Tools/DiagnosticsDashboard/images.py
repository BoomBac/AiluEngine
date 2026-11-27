"""有限格式、只读图像数值检查：PNG8 gray/RGB/RGBA；DDS DX10 R8/R32F/RGBA16F/RGBA32F。"""
import hashlib
import math
import struct
import zlib
from pathlib import Path
from adapters import AdapterError, Number

kMaximumPixels = 4 * 1024 * 1024


def Dimensions(width, height):
    if width <= 0 or height <= 0 or width * height > kMaximumPixels:
        raise AdapterError("图像尺寸无效或超过 4M 像素上限")


def Paeth(left, up, upper_left):
    prediction = left + up - upper_left
    distances = (abs(prediction - left), abs(prediction - up), abs(prediction - upper_left))
    return (left, up, upper_left)[distances.index(min(distances))]


def DecodePng(blob):
    if blob[:8] != b"\x89PNG\r\n\x1a\n":
        raise AdapterError("PNG signature 无效")
    offset, header, compressed, ended = 8, None, bytearray(), False
    while offset + 12 <= len(blob):
        length = struct.unpack_from(">I", blob, offset)[0]
        kind = blob[offset + 4:offset + 8]
        end = offset + 12 + length
        if end > len(blob):
            raise AdapterError("PNG chunk 截断")
        payload = blob[offset + 8:end - 4]
        if zlib.crc32(kind + payload) != struct.unpack_from(">I", blob, end - 4)[0]:
            raise AdapterError("PNG CRC 不匹配")
        if kind == b"IHDR":
            if header is not None or length != 13:
                raise AdapterError("PNG IHDR 无效")
            header = struct.unpack(">IIBBBBB", payload)
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            ended = length == 0 and end == len(blob)
            break
        elif kind[0] & 32 == 0:
            raise AdapterError("不支持的 PNG critical chunk")
        offset = end
    if header is None or not ended:
        raise AdapterError("PNG 缺少完整 IHDR/IEND")
    width, height, depth, color, compression, filtering, interlace = header
    Dimensions(width, height)
    channels = {0: 1, 2: 3, 6: 4}.get(color)
    if depth != 8 or channels is None or compression or filtering or interlace:
        raise AdapterError("仅支持非交错 PNG8 gray/RGB/RGBA")
    stride = width * channels
    expected = (stride + 1) * height
    decoder = zlib.decompressobj()
    raw = decoder.decompress(compressed, expected + 1)
    if len(raw) != expected or not decoder.eof or decoder.unused_data:
        raise AdapterError("PNG 解压数据大小不匹配")
    previous = bytearray(stride)
    pixels = []
    for row_index in range(height):
        start = row_index * (stride + 1)
        method = raw[start]
        row = bytearray(raw[start + 1:start + 1 + stride])
        if method > 4:
            raise AdapterError("未知 PNG filter")
        for index in range(stride):
            left = row[index - channels] if index >= channels else 0
            up = previous[index]
            upper_left = previous[index - channels] if index >= channels else 0
            correction = (0, left, up, (left + up) // 2, Paeth(left, up, upper_left))[method]
            row[index] = (row[index] + correction) & 255
        pixels.extend(tuple(row[index:index + channels]) for index in range(0, stride, channels))
        previous = row
    return width, height, channels, "PNG8 display values", pixels


def DecodeDds(blob):
    if len(blob) < 148 or blob[:4] != b"DDS " or struct.unpack_from("<I", blob, 4)[0] != 124 or blob[84:88] != b"DX10":
        raise AdapterError("仅支持 DDS DX10 header")
    height, width = struct.unpack_from("<II", blob, 12)
    Dimensions(width, height)
    format_id, dimension, flags, array_size, _ = struct.unpack_from("<IIIII", blob, 128)
    mip_count = struct.unpack_from("<I", blob, 28)[0]
    if dimension != 3 or array_size != 1 or mip_count > 1 or flags & 4:
        raise AdapterError("仅支持单层/单mip二维 DDS")
    formats = {61: (1, "B", "R8_UNORM raw 0..255"), 41: (1, "f", "R32_FLOAT native linear"),
               10: (4, "e", "RGBA16_FLOAT native linear"), 2: (4, "f", "RGBA32_FLOAT native linear")}
    if format_id not in formats:
        raise AdapterError("不支持的 DDS DXGI 格式；不猜测 block/packed/深度编码")
    channels, code, domain = formats[format_id]
    layout = "<" + code * channels
    stride = struct.calcsize(layout)
    if len(blob) != 148 + width * height * stride:
        raise AdapterError("DDS payload 大小不匹配")
    pixels = list(struct.iter_unpack(layout, blob[148:]))
    if any(not math.isfinite(value) for pixel in pixels for value in pixel):
        raise AdapterError("DDS 原生数据包含 NaN/Infinity")
    return width, height, channels, domain, pixels


def InspectImage(path, channel="r", pixel=None, bins=256):
    path = Path(path).resolve(strict=True)
    with path.open("rb") as stream:
        blob = stream.read(64 * 1024 * 1024 + 1)
    if len(blob) > 64 * 1024 * 1024:
        raise AdapterError("图像超过 64 MiB")
    decoded = DecodePng(blob) if blob.startswith(b"\x89PNG") else DecodeDds(blob)
    width, height, channels, domain, pixels = decoded
    if channel not in ("r", "g", "b", "a") or "rgba".index(channel) >= channels:
        raise AdapterError("输入不存在所选通道")
    if not isinstance(bins, int) or not 2 <= bins <= 4096:
        raise AdapterError("histogram bins 必须在 2..4096")
    component = "rgba".index(channel)
    values = [entry[component] for entry in pixels]
    lower, upper = min(values), max(values)
    histogram = [0] * bins
    for value in values:
        index = int((value - lower) / (upper - lower) * (bins - 1)) if upper > lower else 0
        histogram[index] += 1
    selected = None
    if pixel is not None:
        x, y = pixel
        Number(x, "pixel.x", True)
        Number(y, "pixel.y", True)
        if x >= width or y >= height:
            raise AdapterError("像素坐标越界")
        selected = dict(x=x, y=y, values=dict(zip("rgba"[:channels], pixels[y * width + x])))
    return dict(dashboard_schema_version=1, kind="image-inspection-v1", source=dict(path=str(path), sha256=hashlib.sha256(blob).hexdigest()),
                width=width, height=height, channels=list("rgba"[:channels]), domain=domain, selected_channel=channel, selected_pixel=selected,
                histogram=dict(bins=bins, minimum=lower, maximum=upper, counts=histogram, total=len(values)),
                mean=math.fsum(values) / len(values), warnings=["只读原始像素；PNG display 值不等于线性 HDR；不做曝光/色彩空间推断。"])
