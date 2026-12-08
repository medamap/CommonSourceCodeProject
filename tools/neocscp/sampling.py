"""RGBA sampling primitive, exercised only with explicitly synthetic sizes.

No product size, ICO frame selection, platform mapping, or asset installation is
provided. Callers must supply every dimension and explicitly opt into a fixture.
"""

from fractions import Fraction

from .canonical import Refusal


def resize_rgba(pixels, source_width, source_height, width, height, sampling, *, purpose):
    if purpose != "fixture-only":
        raise Refusal("PENDING_ASSET_POLICY", "product dimensions/frame/platform policy is not authorized", 20)
    dimensions = (source_width, source_height, width, height)
    if any(type(n) is not int or n <= 0 for n in dimensions) or len(pixels) != source_width * source_height * 4:
        raise Refusal("INVALID_IMAGE", "positive dimensions and exact RGBA byte length required")
    if sampling not in ("nearest", "bilinear"):
        raise Refusal("INVALID_SAMPLING", sampling)
    if sampling == "bilinear" and (width > source_width or height > source_height or (width, height) == (source_width, source_height)):
        raise Refusal("UPSCALE_REQUIRES_NEAREST", "bilinear is downscale-only")

    def pixel(x, y, channel):
        return pixels[(y * source_width + x) * 4 + channel]

    output = bytearray()
    for y in range(height):
        for x in range(width):
            if sampling == "nearest":
                sx = min(source_width - 1, ((2*x + 1) * source_width) // (2*width))
                sy = min(source_height - 1, ((2*y + 1) * source_height) // (2*height))
                output.extend(pixel(sx, sy, c) for c in range(4))
            else:
                sx = max(Fraction(0), min(Fraction(source_width - 1), Fraction((2*x + 1) * source_width, 2*width) - Fraction(1, 2)))
                sy = max(Fraction(0), min(Fraction(source_height - 1), Fraction((2*y + 1) * source_height, 2*height) - Fraction(1, 2)))
                x0, y0 = int(sx), int(sy)
                x1, y1 = min(x0+1, source_width-1), min(y0+1, source_height-1)
                wx, wy = sx-x0, sy-y0
                for c in range(4):
                    value = pixel(x0, y0, c)*(1-wx)*(1-wy) + pixel(x1, y0, c)*wx*(1-wy) + pixel(x0, y1, c)*(1-wx)*wy + pixel(x1, y1, c)*wx*wy
                    output.append(int(value + Fraction(1, 2)))
    return bytes(output)
