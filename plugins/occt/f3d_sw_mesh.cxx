// Small native helper for decoding SolidWorks display-mesh triangle strips.
//
// The ABI is deliberately plain C and dependency-free.  All input bytes are read
// as little-endian, unaligned-safe values.  The caller supplies the output
// buffers after a separate measure pass, so malformed lengths/offsets never
// trigger an allocation proportional to the declared input lengths.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#if defined(_WIN32)
#define F3D_SW_MESH_API __declspec(dllexport)
#else
#define F3D_SW_MESH_API __attribute__((visibility("default")))
#endif

extern "C"
{
struct F3dSwTable
{
  uint64_t offset;
  uint64_t vertex_count;
  uint64_t lengths_offset;
  uint64_t length_count;
};
}

namespace
{
constexpr uint32_t AbiVersion = 1;
constexpr int StatusOk = 0;
constexpr int StatusInvalid = 1;
constexpr int StatusNonFinite = 2;
constexpr uint64_t MaxU64 = std::numeric_limits<uint64_t>::max();

static_assert(sizeof(float) == 4, "float must be 32-bit IEEE-754");
static_assert(std::numeric_limits<float>::is_iec559, "float must be IEEE-754");

uint32_t ReadLE32(const uint8_t* p)
{
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
    (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

float ReadLEFloat(const uint8_t* p)
{
  const uint32_t bits = ReadLE32(p);
  float value = 0.0f;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

// Advances the strip cursor while preserving the Python rule
// `cursor += max(0, length)`; once cursor > count it stays invalid.
// Returns false when the strip is not usable.
bool AdvanceCursor(uint64_t& cursor, uint64_t count, uint64_t delta)
{
  if (cursor > count)
  {
    return false;
  }
  if (delta > count - cursor)
  {
    cursor = count + 1;
    return false;
  }
  cursor += delta;
  return true;
}

int32_t MeasureImpl(const uint8_t* data, size_t dataLen, const struct F3dSwTable* tables,
  size_t tableCount, const int64_t* lengths, size_t lengthsCount, uint64_t& vertexDoubles,
  uint64_t& indexCount)
{
  if (tableCount > 0 && tables == nullptr)
  {
    return StatusInvalid;
  }
  if (lengthsCount > 0 && lengths == nullptr)
  {
    return StatusInvalid;
  }
  const uint64_t dataSize = static_cast<uint64_t>(dataLen);
  if (data == nullptr && dataSize != 0)
  {
    return StatusInvalid;
  }
  uint64_t totalVertices = 0;
  uint64_t totalTriangles = 0;
  for (size_t ti = 0; ti < tableCount; ++ti)
  {
    const F3dSwTable& table = tables[ti];
    if (table.lengths_offset > lengthsCount ||
      table.length_count > lengthsCount - table.lengths_offset)
    {
      return StatusInvalid;
    }
    if (table.offset > dataSize)
    {
      return StatusInvalid;
    }
    if (table.vertex_count > (dataSize - table.offset) / 12)
    {
      return StatusInvalid;
    }
    if (table.vertex_count == 0)
    {
      continue;
    }
    if (table.vertex_count > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()))
    {
      return StatusInvalid;
    }
    if (totalVertices >
      static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) - table.vertex_count)
    {
      return StatusInvalid;
    }
    totalVertices += table.vertex_count;
    uint64_t cursor = 0;
    const uint64_t count = table.vertex_count;
    for (uint64_t li = 0; li < table.length_count; ++li)
    {
      const int64_t raw = lengths[table.lengths_offset + li];
      if (raw < 3)
      {
        const uint64_t delta = raw > 0 ? static_cast<uint64_t>(raw) : 0;
        AdvanceCursor(cursor, count, delta);
        continue;
      }
      const uint64_t length = static_cast<uint64_t>(raw);
      if (!AdvanceCursor(cursor, count, length))
      {
        continue;
      }
      const uint64_t triangles = length - 2;
      if (totalTriangles > MaxU64 - triangles)
      {
        return StatusInvalid;
      }
      totalTriangles += triangles;
    }
  }
  if (totalVertices > static_cast<uint64_t>(std::numeric_limits<size_t>::max()) / 3)
  {
    return StatusInvalid;
  }
  if (totalTriangles > static_cast<uint64_t>(std::numeric_limits<size_t>::max()) / 3)
  {
    return StatusInvalid;
  }
  vertexDoubles = totalVertices * 3;
  indexCount = totalTriangles * 3;
  return StatusOk;
}
} // namespace

extern "C" F3D_SW_MESH_API uint32_t f3d_sw_mesh_abi_version(void)
{
  return AbiVersion;
}

extern "C" F3D_SW_MESH_API int32_t f3d_sw_mesh_measure(const uint8_t* data, size_t data_len,
  const struct F3dSwTable* tables, size_t table_count, const int64_t* lengths,
  size_t lengths_count, uint64_t* out_vertex_doubles, uint64_t* out_indices)
{
  if (out_vertex_doubles == nullptr || out_indices == nullptr)
  {
    return StatusInvalid;
  }
  return MeasureImpl(data, data_len, tables, table_count, lengths, lengths_count,
    *out_vertex_doubles, *out_indices);
}

extern "C" F3D_SW_MESH_API int32_t f3d_sw_mesh_fill(const uint8_t* data, size_t data_len,
  const struct F3dSwTable* tables, size_t table_count, const int64_t* lengths,
  size_t lengths_count, double* out_vertices, size_t vertex_capacity, uint32_t* out_indices,
  size_t index_capacity)
{
  uint64_t neededVertices = 0;
  uint64_t neededIndices = 0;
  const int32_t measure = MeasureImpl(data, data_len, tables, table_count, lengths,
    lengths_count, neededVertices, neededIndices);
  if (measure != StatusOk)
  {
    return measure;
  }
  if (neededVertices > static_cast<uint64_t>(vertex_capacity) ||
    neededIndices > static_cast<uint64_t>(index_capacity))
  {
    return StatusInvalid;
  }
  if (neededVertices > 0 && out_vertices == nullptr)
  {
    return StatusInvalid;
  }
  if (neededIndices > 0 && out_indices == nullptr)
  {
    return StatusInvalid;
  }

  if (table_count > 0 && (tables == nullptr || data == nullptr))
  {
    return StatusInvalid;
  }
  if (lengths_count > 0 && lengths == nullptr)
  {
    return StatusInvalid;
  }
  uint64_t vertexBase = 0;
  uint64_t indexPos = 0;
  for (size_t ti = 0; ti < table_count; ++ti)
  {
    const F3dSwTable& table = tables[ti];
    if (table.vertex_count == 0)
    {
      continue;
    }
    const uint64_t count = table.vertex_count;
    const uint8_t* bytes = data + table.offset;
    for (uint64_t vi = 0; vi < count; ++vi)
    {
      const uint8_t* record = bytes + vi * 12;
      const float fx = ReadLEFloat(record);
      const float fy = ReadLEFloat(record + 4);
      const float fz = ReadLEFloat(record + 8);
      if (!std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(fz))
      {
        return StatusNonFinite;
      }
      const double x = static_cast<double>(fx);
      const double y = static_cast<double>(fy);
      const double z = static_cast<double>(fz);
      double* out = out_vertices + (vertexBase + vi) * 3;
      out[0] = 1000.0 * x;
      out[1] = 1000.0 * z;
      out[2] = -1000.0 * y;
    }
    uint64_t cursor = 0;
    for (uint64_t li = 0; li < table.length_count; ++li)
    {
      const int64_t raw = lengths[table.lengths_offset + li];
      if (raw < 3)
      {
        const uint64_t delta = raw > 0 ? static_cast<uint64_t>(raw) : 0;
        AdvanceCursor(cursor, count, delta);
        continue;
      }
      const uint64_t length = static_cast<uint64_t>(raw);
      // AdvanceCursor adds `length` to cursor in place, so remember the strip's
      // starting index before advancing and index triangles from there.
      const uint64_t stripStart = cursor;
      if (!AdvanceCursor(cursor, count, length))
      {
        continue;
      }
      const uint64_t triangles = length - 2;
      for (uint64_t k = 0; k < triangles; ++k)
      {
        const uint64_t i0 = vertexBase + stripStart + k;
        const uint64_t i1 = i0 + 1;
        const uint64_t i2 = i0 + 2;
        if (k % 2 != 0)
        {
          out_indices[indexPos++] = static_cast<uint32_t>(i0);
          out_indices[indexPos++] = static_cast<uint32_t>(i2);
          out_indices[indexPos++] = static_cast<uint32_t>(i1);
        }
        else
        {
          out_indices[indexPos++] = static_cast<uint32_t>(i0);
          out_indices[indexPos++] = static_cast<uint32_t>(i1);
          out_indices[indexPos++] = static_cast<uint32_t>(i2);
        }
      }
    }
    vertexBase += count;
  }
  if (vertexBase * 3 != neededVertices || indexPos != neededIndices)
  {
    return StatusInvalid;
  }
  return StatusOk;
}
