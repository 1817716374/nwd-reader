#include "geometry_stream.hpp"
namespace nwd {
std::array<float, 4> attribute_value(const AttributeArray &a, size_t slot) {
  return attribute_value(a, slot, AttributeDecodeProfile::modern);
}
std::array<float, 4> attribute_value(const AttributeArray &a, size_t slot,
                                     AttributeDecodeProfile profile) {
  using detail::require;
  require(slot < a.indices.size(), "attribute slot outside array");
  bool normal = a.type == 59 || a.type == 100;
  bool float_color = a.type == 56 || a.type == 57;
  require(normal || float_color || a.type == 58 || a.type == 61,
          "unsupported attribute type");
  require(a.type != 56 || a.raw, "packed RGB is not a ColorSet3f");
  auto index = a.indices[slot];
  std::array<float, 4> out{};
  if (index < 0) {
    require(normal && index >= -6, "invalid attribute axis reference");
    unsigned axis = static_cast<unsigned>(-index - 1);
    out[axis / 2] = axis % 2 ? -1.f : 1.f;
    return out;
  }
  require(static_cast<uint32_t>(index) < a.palette_count,
          "attribute index outside palette");
  unsigned components = normal || a.type == 56         ? 3
                        : a.type == 58 || a.type == 57 ? 4
                                                       : 2;
  if (a.raw) {
    unsigned bytes_per_component = a.type == 100 ? 2 : a.type == 58 ? 1 : 4;
    size_t offset = uint64_t(index) * components * bytes_per_component;
    require(offset <= a.packed_palette.size() &&
                components * bytes_per_component <=
                    a.packed_palette.size() - offset,
            "truncated raw attribute");
    for (unsigned j = 0; j < components; ++j) {
      auto p = a.packed_palette.data() + offset + j * bytes_per_component;
      if (a.type == 100) {
        int16_t v;
        std::memcpy(&v, p, 2);
        out[j] = v / 32767.f;
      } else if (a.type == 58)
        out[j] = *p / 255.f;
      else
        std::memcpy(&out[j], p, 4);
    }
  } else if (a.type == 61) {
    unsigned stride = a.component_bits[0] + a.component_bits[1];
    uint64_t bit = uint64_t(index) * stride;
    for (unsigned j = 0; j < 2; ++j) {
      unsigned width = a.component_bits[j];
      uint32_t value = detail::packed_bits(a.packed_palette, bit, width);
      float extent = a.quantization_bounds[j + 2] - a.quantization_bounds[j];
      float step =
          width ? extent / static_cast<float>((1ull << width) - 1) : 0.f;
      out[j] = a.quantization_bounds[j] + static_cast<float>(value) * step;
      bit += width;
    }
  } else {
    require(a.type == 100  ? a.bits >= 1 && a.bits <= 16
            : a.type == 59 || a.type == 57 ? a.bits <= 32
                           : a.bits >= 1 && a.bits <= 8,
            "unsupported attribute precision");
    for (unsigned j = 0; j < components; ++j) {
      uint32_t value = detail::packed_bits(
          a.packed_palette, (uint64_t(index) * components + j) * a.bits,
          a.bits);
      if (normal) {
        int64_t signed_value = value;
        if (a.bits && (value & (1u << (a.bits - 1))))
          signed_value -= int64_t(1) << a.bits;
        if (a.type == 59 && profile == AttributeDecodeProfile::freedom_2013) {
          const float scale = static_cast<float>((1u << ((a.bits - 1) & 31)) - 1);
          out[j] = static_cast<float>(static_cast<long double>(signed_value) / scale);
          continue;
        }
        out[j] =
            a.type == 100
                ? (signed_value * static_cast<int32_t>(1u << (16 - a.bits))) /
                      32767.f
                // Native 32-bit shifts mask the count. In particular bits0
                // yields a zero code divided by float(INT32_MAX), and bits1
                // yields division by zero. Retain the resulting IEEE values.
                : static_cast<float>(signed_value) /
                      static_cast<float>((1u << ((a.bits - 1) & 31)) - 1);
      } else if (a.type == 57) {
        if (profile == AttributeDecodeProfile::freedom_2013) {
          // Scalar x86 SHL masks the count, then FILD uses the signed
          // numerator directly. At width 32 the stored scale is zero.
          const float scale = static_cast<float>((1u << (a.bits & 31)) - 1);
          const auto v = std::bit_cast<int32_t>(value);
          out[j] = static_cast<float>(static_cast<long double>(v) / scale);
          continue;
        }
        // The vectorized reader converts both lanes as signed int32 after
        // shifting a 32-bit one and subtracting one. Width 32 yields -1.
        const auto scale = a.bits == 32 ? -1 : int32_t((1u << a.bits) - 1);
        out[j] = static_cast<float>(std::bit_cast<int32_t>(value)) /
                 static_cast<float>(scale);
      } else
        out[j] = static_cast<float>(value << (8 - a.bits)) / 255.f;
    }
  }
  return out;
}
} // namespace nwd
