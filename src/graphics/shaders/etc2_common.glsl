// ETC2/EAC block decode shared by the decode and transcode shaders. The
// including shader declares the `src` buffer and the `job` push constants.

const uint kRgb8 = 0u;
const uint kRgb8A1 = 1u;
const uint kRgba8 = 2u;
const uint kR11 = 3u;
const uint kR11Signed = 4u;
const uint kRg11 = 5u;
const uint kRg11Signed = 6u;

const int kDistance[8] = int[8](3, 6, 11, 16, 23, 32, 41, 64);
const int kDelta[8] = int[8](0, 1, 2, 3, -4, -3, -2, -1);
// Each ETC1 table is two magnitudes with a selector-controlled sign.
const uint kEtc1Packed[8] = uint[8](
    2u | (8u << 8u), 5u | (17u << 8u),
    9u | (29u << 8u), 13u | (42u << 8u),
    18u | (60u << 8u), 24u | (80u << 8u),
    33u | (106u << 8u), 47u | (183u << 8u));
// Four signed modifier bytes per word. Loading one pair per block avoids
// dynamically indexing a 128-element table for every decoded texel.
const uvec2 kEacPacked[16] = uvec2[16](
    uvec2(0xf1f7fafdu, 0x0e080502u),
    uvec2(0xf3f6f9fdu, 0x0c090602u),
    uvec2(0xf3f8fbfeu, 0x0c070401u),
    uvec2(0xf3fafcfeu, 0x0c050301u),
    uvec2(0xf4f8fafdu, 0x0b070502u),
    uvec2(0xf5f7f9fdu, 0x0a080602u),
    uvec2(0xf5f8f9fcu, 0x0a070603u),
    uvec2(0xf5f8fbfdu, 0x0a070402u),
    uvec2(0xf6f8fafeu, 0x09070501u),
    uvec2(0xf6f8fbfeu, 0x09070401u),
    uvec2(0xf6f8fcfeu, 0x09070301u),
    uvec2(0xf6f9fbfeu, 0x09060401u),
    uvec2(0xf6f9fcfdu, 0x09060302u),
    uvec2(0xf6fdfeffu, 0x09020100u),
    uvec2(0xf7f8fafcu, 0x08070503u),
    uvec2(0xf7f9fbfdu, 0x08060402u));

int Byte(uint word, uint index) {
  return int((src[word + (index >> 2u)] >> ((index & 3u) * 8u)) & 0xFFu);
}

int Expand4(int v) { return (v << 4) | v; }
int Expand5(int v) { return (v << 3) | (v >> 2); }
int Expand6(int v) { return (v << 2) | (v >> 4); }
int Expand7(int v) { return (v << 1) | (v >> 6); }

uint Rgba(ivec3 c, int a) {
  ivec4 v = clamp(ivec4(c, a), ivec4(0), ivec4(255));
  return uint(v.r) | (uint(v.g) << 8u) | (uint(v.b) << 16u) | (uint(v.a) << 24u);
}

void DecodeRgb(uint word, bool punchthrough, out uint texels[16]) {
  int b[8];
  for (uint i = 0u; i < 8u; ++i) {
    b[i] = Byte(word, i);
  }
  bool diff_or_opaque = (b[3] & 2) != 0;
  bool opaque = !punchthrough || diff_or_opaque;
  int msb = (b[4] << 8) | b[5];
  int lsb = (b[6] << 8) | b[7];
  int r_sum = (b[0] >> 3) + kDelta[b[0] & 7];
  int g_sum = (b[1] >> 3) + kDelta[b[1] & 7];
  int b_sum = (b[2] >> 3) + kDelta[b[2] & 7];
  bool individual = !punchthrough && !diff_or_opaque;

  if (!individual && (r_sum < 0 || r_sum > 31 || g_sum < 0 || g_sum > 31)) {
    ivec3 paint[4];
    if (r_sum < 0 || r_sum > 31) {
      ivec3 c1 = ivec3(Expand4((((b[0] >> 3) & 3) << 2) | (b[0] & 3)),
                       Expand4(b[1] >> 4), Expand4(b[1] & 15));
      ivec3 c2 = ivec3(Expand4(b[2] >> 4), Expand4(b[2] & 15), Expand4(b[3] >> 4));
      int d = kDistance[(((b[3] >> 2) & 3) << 1) | (b[3] & 1)];
      paint[0] = c1;
      paint[1] = c2 + d;
      paint[2] = c2;
      paint[3] = c2 - d;
    } else {
      ivec3 c1 = ivec3(Expand4((b[0] >> 3) & 15),
                       Expand4(((b[0] & 7) << 1) | ((b[1] >> 4) & 1)),
                       Expand4((b[1] & 8) | ((b[1] & 3) << 1) | (b[2] >> 7)));
      ivec3 c2 = ivec3(Expand4((b[2] >> 3) & 15),
                       Expand4(((b[2] & 7) << 1) | (b[3] >> 7)),
                       Expand4((b[3] >> 3) & 15));
      int v1 = (c1.r << 16) | (c1.g << 8) | c1.b;
      int v2 = (c2.r << 16) | (c2.g << 8) | c2.b;
      int d = kDistance[(b[3] & 4) | ((b[3] & 1) << 1) | (v1 >= v2 ? 1 : 0)];
      paint[0] = c1 + d;
      paint[1] = c1 - d;
      paint[2] = c2 + d;
      paint[3] = c2 - d;
    }
    for (int t = 0; t < 16; ++t) {
      int index = (((msb >> t) & 1) << 1) | ((lsb >> t) & 1);
      texels[t] = (!opaque && index == 2) ? 0u : Rgba(paint[index], 255);
    }
    return;
  }

  if (!individual && (b_sum < 0 || b_sum > 31)) {
    ivec3 o = ivec3(Expand6((b[0] >> 1) & 63),
                    Expand7(((b[0] & 1) << 6) | ((b[1] >> 1) & 63)),
                    Expand6(((b[1] & 1) << 5) | (b[2] & 0x18) | ((b[2] & 3) << 1) |
                            (b[3] >> 7)));
    ivec3 h = ivec3(Expand6(((b[3] & 0x7c) >> 1) | (b[3] & 1)), Expand7(b[4] >> 1),
                    Expand6(((b[4] & 1) << 5) | (b[5] >> 3)));
    ivec3 v = ivec3(Expand6(((b[5] & 7) << 3) | (b[6] >> 5)),
                    Expand7(((b[6] & 31) << 2) | (b[7] >> 6)), Expand6(b[7] & 63));
    for (int x = 0; x < 4; ++x) {
      for (int y = 0; y < 4; ++y) {
        texels[x * 4 + y] = Rgba((x * (h - o) + y * (v - o) + 4 * o + 2) >> 2, 255);
      }
    }
    return;
  }

  ivec3 base[2];
  if (individual) {
    base[0] = ivec3(Expand4(b[0] >> 4), Expand4(b[1] >> 4), Expand4(b[2] >> 4));
    base[1] = ivec3(Expand4(b[0] & 15), Expand4(b[1] & 15), Expand4(b[2] & 15));
  } else {
    base[0] = ivec3(Expand5(b[0] >> 3), Expand5(b[1] >> 3), Expand5(b[2] >> 3));
    base[1] = ivec3(Expand5(r_sum), Expand5(g_sum), Expand5(b_sum));
  }
  uint table0 = kEtc1Packed[b[3] >> 5];
  uint table1 = kEtc1Packed[(b[3] >> 2) & 7];
  bool flipped = (b[3] & 1) != 0;
  for (int x = 0; x < 4; ++x) {
    for (int y = 0; y < 4; ++y) {
      int t = x * 4 + y;
      int index = (((msb >> t) & 1) << 1) | ((lsb >> t) & 1);
      int sub = flipped ? (y >= 2 ? 1 : 0) : (x >= 2 ? 1 : 0);
      if (!opaque && index == 2) {
        texels[t] = 0u;
      } else {
        uint packed = sub == 0 ? table0 : table1;
        int magnitude = int((packed >> ((index & 1) * 8)) & 255u);
        int modifier = (!opaque && index == 0) ? 0 :
                       ((index & 2) != 0 ? -magnitude : magnitude);
        texels[t] = Rgba(base[sub] + modifier, 255);
      }
    }
  }
}

// Each invocation consumes an entire block. Load its two words once and
// unpack the selectors/parameters outside the per-texel loops.
struct EacBlock {
  uint high;
  uint low;
  int base;
  uvec2 modifiers;
  int multiplier;
};

EacBlock LoadEacBlock(uint word) {
  uint a = src[word];
  uint b = src[word + 1u];
  uint high = ((a >> 16u) & 255u) << 16u |
              ((a >> 24u) & 255u) << 8u | (b & 255u);
  uint low = ((b >> 8u) & 255u) << 16u |
             ((b >> 16u) & 255u) << 8u | (b >> 24u);
  int b1 = int((a >> 8u) & 255u);
  return EacBlock(high, low, int(a & 255u), kEacPacked[b1 & 15], b1 >> 4);
}

int EacIndex(EacBlock block, int t) {
  int shift = 45 - t * 3;
  return int((shift >= 24 ? (block.high >> (shift - 24)) :
                             (block.low >> shift)) & 7u);
}

int EacModifier(EacBlock block, int index) {
  return bitfieldExtract(int(index < 4 ? block.modifiers.x : block.modifiers.y),
                         (index & 3) * 8, 8);
}

uint EacValue(EacBlock block, int index, bool is_signed) {
  int modifier = EacModifier(block, index);
  int scaled = modifier * max(1, block.multiplier * 8);
  if (!is_signed) {
    int value = clamp(block.base * 8 + 4 + scaled, 0, 2047);
    return uint((value << 5) | (value >> 6));
  }
  int base = max(-127, block.base >= 128 ? block.base - 256 : block.base);
  int value = clamp(base * 8 + scaled, -1023, 1023);
  int magnitude = abs(value);
  int expanded = (magnitude << 5) | (magnitude >> 5);
  return uint(value < 0 ? 65536 - expanded : expanded) & 0xFFFFu;
}

// Texels of an ETC2 colour block in ETC order (t = x * 4 + y), with EAC
// alpha applied for kRgba8.
void DecodeColorBlock(uint word, uint format, out uint texels[16]) {
  if (format == kRgba8) {
    DecodeRgb(word + 2u, false, texels);
    EacBlock alpha_block = LoadEacBlock(word);
    for (int t = 0; t < 16; ++t) {
      int alpha = clamp(alpha_block.base +
          EacModifier(alpha_block, EacIndex(alpha_block, t)) *
          alpha_block.multiplier, 0, 255);
      texels[t] = (texels[t] & 0x00FFFFFFu) | (uint(alpha) << 24u);
    }
  } else {
    DecodeRgb(word, format == kRgb8A1, texels);
  }
}
