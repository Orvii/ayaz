// Included twice by etc2_decoder.cc: one baseline and one SSSE3 specialization.
// Both use the same ETC2 mode and palette arithmetic.
AYAZ_RGB_TARGET
void AYAZ_RGB_DECODE(const std::uint8_t* b, bool punchthrough,
                    std::uint32_t* out32) {
  static constexpr int kDelta[8] = {0, 1, 2, 3, -4, -3, -2, -1};
  const bool diff_or_opaque = (b[3] & 2) != 0;
  const bool opaque = !punchthrough || diff_or_opaque;
  const int msb = (b[4] << 8) | b[5];
  const int lsb = (b[6] << 8) | b[7];
  auto index_of = [msb, lsb](int texel) {
    return (((msb >> texel) & 1) << 1) | ((lsb >> texel) & 1);
  };

  const int r_sum = (b[0] >> 3) + kDelta[b[0] & 7];
  const int g_sum = (b[1] >> 3) + kDelta[b[1] & 7];
  const int b_sum = (b[2] >> 3) + kDelta[b[2] & 7];
  const bool individual = !punchthrough && !diff_or_opaque;

  if (!individual && (r_sum < 0 || r_sum > 31 || g_sum < 0 || g_sum > 31)) {
    std::array<std::array<int, 3>, 4> paint{};
    if (r_sum < 0 || r_sum > 31) {
      const std::array<int, 3> c1 = {
          Expand4((((b[0] >> 3) & 3) << 2) | (b[0] & 3)),
          Expand4(b[1] >> 4), Expand4(b[1] & 15)};
      const std::array<int, 3> c2 = {Expand4(b[2] >> 4), Expand4(b[2] & 15),
                                     Expand4(b[3] >> 4)};
      const int d = kDistance[(((b[3] >> 2) & 3) << 1) | (b[3] & 1)];
      for (int c = 0; c < 3; ++c) {
        paint[0][c] = c1[c];
        paint[1][c] = c2[c] + d;
        paint[2][c] = c2[c];
        paint[3][c] = c2[c] - d;
      }
    } else {
      const std::array<int, 3> c1 = {
          Expand4((b[0] >> 3) & 15),
          Expand4(((b[0] & 7) << 1) | ((b[1] >> 4) & 1)),
          Expand4((b[1] & 8) | ((b[1] & 3) << 1) | (b[2] >> 7))};
      const std::array<int, 3> c2 = {
          Expand4((b[2] >> 3) & 15), Expand4(((b[2] & 7) << 1) | (b[3] >> 7)),
          Expand4((b[3] >> 3) & 15)};
      const int v1 = (c1[0] << 16) | (c1[1] << 8) | c1[2];
      const int v2 = (c2[0] << 16) | (c2[1] << 8) | c2[2];
      const int d =
          kDistance[(b[3] & 4) | ((b[3] & 1) << 1) | (v1 >= v2 ? 1 : 0)];
      for (int c = 0; c < 3; ++c) {
        paint[0][c] = c1[c] + d;
        paint[1][c] = c1[c] - d;
        paint[2][c] = c2[c] + d;
        paint[3][c] = c2[c] - d;
      }
    }
    std::uint32_t paint32[4];
    for (int i = 0; i < 4; ++i) {
      paint32[i] = MakeRgba32(paint[i][0], paint[i][1], paint[i][2], 255);
    }
    if (!opaque) paint32[2] = 0;
#if AYAZ_RGB_SHUFFLE
    const __m128i colors =
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(paint32));
    for (int x = 0; x < 4; ++x) {
      const int combo = (((msb >> (x * 4)) & 15) << 4) |
                        ((lsb >> (x * 4)) & 15);
      const __m128i mask = _mm_load_si128(
          reinterpret_cast<const __m128i*>(kColShuffleTable.masks[combo]));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out32 + x * 4),
                       _mm_shuffle_epi8(colors, mask));
    }
#else
    for (int texel = 0; texel < 16; ++texel) {
      out32[texel] = paint32[index_of(texel)];
    }
#endif
    return;
  }

  if (!individual && (b_sum < 0 || b_sum > 31)) {
    const int ro = Expand6((b[0] >> 1) & 63);
    const int go = Expand7(((b[0] & 1) << 6) | ((b[1] >> 1) & 63));
    const int bo = Expand6(((b[1] & 1) << 5) | (b[2] & 0x18) |
                           ((b[2] & 3) << 1) | (b[3] >> 7));
    const int rh = Expand6(((b[3] & 0x7c) >> 1) | (b[3] & 1));
    const int gh = Expand7(b[4] >> 1);
    const int bh = Expand6(((b[4] & 1) << 5) | (b[5] >> 3));
    const int rv = Expand6(((b[5] & 7) << 3) | (b[6] >> 5));
    const int gv = Expand7(((b[6] & 31) << 2) | (b[7] >> 6));
    const int bv = Expand6(b[7] & 63);
#if defined(__SSE2__)
    // The signed channel numerators fit in int16_t. Calculate two adjacent
    // texels per vector, then saturate four packed RGBA pixels in one pass.
    const auto dr = rv - ro, dg = gv - go, db = bv - bo;
    const __m128i step_x = _mm_setr_epi16(
        rh - ro, gh - go, bh - bo, 0, rh - ro, gh - go, bh - bo, 0);
    const __m128i step_y2 = _mm_setr_epi16(
        2 * dr, 2 * dg, 2 * db, 0, 2 * dr, 2 * dg, 2 * db, 0);
    __m128i base = _mm_setr_epi16(
        4 * ro + 2, 4 * go + 2, 4 * bo + 2, 1020,
        4 * ro + 2 + dr, 4 * go + 2 + dg, 4 * bo + 2 + db, 1020);
    for (int x = 0; x < 4; ++x) {
      const __m128i lo = _mm_srai_epi16(base, 2);
      const __m128i hi = _mm_srai_epi16(_mm_add_epi16(base, step_y2), 2);
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out32 + x * 4),
                       _mm_packus_epi16(lo, hi));
      base = _mm_add_epi16(base, step_x);
    }
#else
    for (int x = 0; x < 4; ++x) {
      for (int y = 0; y < 4; ++y) {
        out32[x * 4 + y] = MakeRgba32(
            (x * (rh - ro) + y * (rv - ro) + 4 * ro + 2) >> 2,
            (x * (gh - go) + y * (gv - go) + 4 * go + 2) >> 2,
            (x * (bh - bo) + y * (bv - bo) + 4 * bo + 2) >> 2, 255);
      }
    }
#endif
    return;
  }

  std::array<std::array<int, 3>, 2> base{};
  for (int c = 0; c < 3; ++c) {
    if (individual) {
      base[0][c] = Expand4(b[c] >> 4);
      base[1][c] = Expand4(b[c] & 15);
    } else {
      base[0][c] = Expand5(b[c] >> 3);
      base[1][c] = Expand5((b[c] >> 3) + kDelta[b[c] & 7]);
    }
  }
  const int tables[2] = {b[3] >> 5, (b[3] >> 2) & 7};
  const bool flipped = (b[3] & 1) != 0;

  // Basis Universal palette precalculation: 8 colors per block instead of 48 additions/clamps.
  std::uint32_t palette[2][4];
#if AYAZ_RGB_SHUFFLE
  // Add the four signed modifiers to two copies of RGB in pairs. Preserve
  // alpha and saturate to bytes only once per four-colour palette.
  struct alignas(16) Deltas { std::int16_t lanes[2][8]; };
  static constexpr auto deltas = [] {
    std::array<Deltas, 8> result{};
    for (int t = 0; t < 8; ++t)
      for (int i = 0; i < 4; ++i)
        for (int c = 0; c < 3; ++c)
          result[t].lanes[i / 2][(i % 2) * 4 + c] = kEtc1Modifiers[t][i];
    return result;
  }();
  if (opaque) {
    for (int sub = 0; sub < 2; ++sub) {
      const auto& rgb = base[sub];
      const auto pair = _mm_setr_epi16(rgb[0], rgb[1], rgb[2], 255,
                                       rgb[0], rgb[1], rgb[2], 255);
      const auto& d = deltas[tables[sub]];
      const auto lo = _mm_load_si128(reinterpret_cast<const __m128i*>(d.lanes[0]));
      const auto hi = _mm_load_si128(reinterpret_cast<const __m128i*>(d.lanes[1]));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(palette[sub]),
                       _mm_packus_epi16(_mm_add_epi16(pair, lo),
                                        _mm_add_epi16(pair, hi)));
    }
  } else
#endif
  {
    for (int sub = 0; sub < 2; ++sub) {
      for (int idx = 0; idx < 4; ++idx) {
        const int modifier =
            (!opaque && idx == 0) ? 0 : kEtc1Modifiers[tables[sub]][idx];
        palette[sub][idx] = MakeRgba32(base[sub][0] + modifier,
                                       base[sub][1] + modifier,
                                       base[sub][2] + modifier, 255);
      }
    }
  }

  if (opaque) {
#if AYAZ_RGB_SHUFFLE
    const __m128i pal0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(palette[0]));
    const __m128i pal1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(palette[1]));
    if (!flipped) {
      for (int x = 0; x < 2; ++x) {
        const int combo = (((msb >> (x * 4)) & 15) << 4) | ((lsb >> (x * 4)) & 15);
        const __m128i mask = _mm_load_si128(
            reinterpret_cast<const __m128i*>(kColShuffleTable.masks[combo]));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out32 + x * 4),
                         _mm_shuffle_epi8(pal0, mask));
      }
      for (int x = 2; x < 4; ++x) {
        const int combo = (((msb >> (x * 4)) & 15) << 4) | ((lsb >> (x * 4)) & 15);
        const __m128i mask = _mm_load_si128(
            reinterpret_cast<const __m128i*>(kColShuffleTable.masks[combo]));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out32 + x * 4),
                         _mm_shuffle_epi8(pal1, mask));
      }
    } else {
      for (int x = 0; x < 4; ++x) {
        const int combo = (((msb >> (x * 4)) & 15) << 4) | ((lsb >> (x * 4)) & 15);
        const __m128i mask = _mm_load_si128(
            reinterpret_cast<const __m128i*>(kColShuffleTable.masks[combo]));
        const __m128i col0 = _mm_shuffle_epi8(pal0, mask);
        const __m128i col1 = _mm_shuffle_epi8(pal1, mask);
        const __m128i blended =
            _mm_unpacklo_epi64(col0, _mm_srli_si128(col1, 8));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out32 + x * 4), blended);
      }
    }
#else
    if (!flipped) {
      for (int x = 0; x < 2; ++x) {
        const std::uint32_t* pal = palette[0];
        out32[x * 4 + 0] = pal[index_of(x * 4 + 0)];
        out32[x * 4 + 1] = pal[index_of(x * 4 + 1)];
        out32[x * 4 + 2] = pal[index_of(x * 4 + 2)];
        out32[x * 4 + 3] = pal[index_of(x * 4 + 3)];
      }
      for (int x = 2; x < 4; ++x) {
        const std::uint32_t* pal = palette[1];
        out32[x * 4 + 0] = pal[index_of(x * 4 + 0)];
        out32[x * 4 + 1] = pal[index_of(x * 4 + 1)];
        out32[x * 4 + 2] = pal[index_of(x * 4 + 2)];
        out32[x * 4 + 3] = pal[index_of(x * 4 + 3)];
      }
    } else {
      for (int x = 0; x < 4; ++x) {
        out32[x * 4 + 0] = palette[0][index_of(x * 4 + 0)];
        out32[x * 4 + 1] = palette[0][index_of(x * 4 + 1)];
        out32[x * 4 + 2] = palette[1][index_of(x * 4 + 2)];
        out32[x * 4 + 3] = palette[1][index_of(x * 4 + 3)];
      }
    }
#endif
  } else {
    for (int x = 0; x < 4; ++x) {
      for (int y = 0; y < 4; ++y) {
        const int texel = x * 4 + y;
        const int index = index_of(texel);
        if (index == 2) {
          out32[texel] = 0;
        } else {
          const int sub = flipped ? (y >= 2 ? 1 : 0) : (x >= 2 ? 1 : 0);
          out32[texel] = palette[sub][index];
        }
      }
    }
  }
}
