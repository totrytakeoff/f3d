#include "F3DMassProperties.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace F3DMassProperties
{
namespace
{
struct VertexKey
{
  double X;
  double Y;
  double Z;

  bool operator==(const VertexKey& other) const
  {
    return X == other.X && Y == other.Y && Z == other.Z;
  }
};

std::uint64_t DoubleBits(double value)
{
  return std::bit_cast<std::uint64_t>(value);
}

std::uint64_t Mix(std::uint64_t value)
{
  value ^= value >> 30;
  value *= 0xbf58476d1ce4e5b9ULL;
  value ^= value >> 27;
  value *= 0x94d049bb133111ebULL;
  value ^= value >> 31;
  return value;
}

struct VertexKeyHash
{
  std::size_t operator()(const VertexKey& key) const
  {
    std::uint64_t h = Mix(DoubleBits(key.X));
    h ^= Mix(DoubleBits(key.Y) + 0x9e3779b97f4a7c15ULL);
    h ^= Mix(DoubleBits(key.Z) + 0x3c6ef372fe94f82bULL);
    return static_cast<std::size_t>(Mix(h));
  }
};

struct EdgeKey
{
  std::uint32_t Low;
  std::uint32_t High;

  bool operator==(const EdgeKey& other) const
  {
    return Low == other.Low && High == other.High;
  }
};

struct EdgeKeyHash
{
  std::size_t operator()(const EdgeKey& key) const
  {
    const std::uint64_t packed =
      (static_cast<std::uint64_t>(key.Low) << 32) | static_cast<std::uint64_t>(key.High);
    return static_cast<std::size_t>(Mix(packed));
  }
};

struct EdgeUse
{
  std::uint32_t Forward = 0; // low -> high
  std::uint32_t Reverse = 0; // high -> low
};

struct Triangle
{
  std::uint32_t A;
  std::uint32_t B;
  std::uint32_t C;
};

struct DisjointSet
{
  std::vector<std::uint32_t> Parent;

  explicit DisjointSet(std::size_t count)
    : Parent(count)
  {
    std::iota(Parent.begin(), Parent.end(), 0u);
  }

  std::uint32_t Find(std::uint32_t x)
  {
    while (Parent[x] != x)
    {
      Parent[x] = Parent[Parent[x]];
      x = Parent[x];
    }
    return x;
  }

  void Unite(std::uint32_t a, std::uint32_t b)
  {
    a = Find(a);
    b = Find(b);
    if (a != b)
    {
      Parent[b] = a;
    }
  }
};

double NormalizeZero(double value)
{
  return value == 0.0 ? 0.0 : value;
}

bool AddDirectedEdge(std::unordered_map<EdgeKey, EdgeUse, EdgeKeyHash>& edges, std::uint32_t from,
  std::uint32_t to, std::string& error)
{
  const std::uint32_t low = std::min(from, to);
  const std::uint32_t high = std::max(from, to);
  EdgeUse& use = edges[EdgeKey{ low, high }];
  if (from < to)
  {
    ++use.Forward;
  }
  else
  {
    ++use.Reverse;
  }
  if (use.Forward > 2 || use.Reverse > 2)
  {
    error = "非流形边：相邻三角形超过两个";
    return false;
  }
  return true;
}
}

bool Compute(const std::vector<Vec3>& verticesMm, const std::vector<IndexTriangle>& triangles,
  const Options& options, Result& result, std::string& error)
{
  result = Result{};
  error.clear();

  if (options.DensityKgPerM3)
  {
    const double density = *options.DensityKgPerM3;
    if (!std::isfinite(density) || density <= 0.0)
    {
      error = "密度必须为有限正数（kg/m^3）";
      return false;
    }
  }
  if (verticesMm.empty())
  {
    error = "网格为空：没有顶点";
    return false;
  }
  if (triangles.empty())
  {
    error = "网格为空：没有三角形";
    return false;
  }
  if (verticesMm.size() > MaxVertices)
  {
    error = "顶点数量超过上限";
    return false;
  }
  if (triangles.size() > MaxTriangles)
  {
    error = "三角形数量超过上限";
    return false;
  }

  for (std::size_t i = 0; i < verticesMm.size(); ++i)
  {
    const Vec3& v = verticesMm[i];
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
    {
      error = "顶点 " + std::to_string(i) + " 含非有限坐标";
      return false;
    }
  }

  // Weld vertices whose coordinates are exactly equal. This joins split
  // normals/UV seams without introducing a tolerance-based closure leak.
  std::vector<std::uint32_t> remap(verticesMm.size());
  std::vector<Vec3> welded;
  welded.reserve(verticesMm.size());
  {
    std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash> weldMap;
    weldMap.max_load_factor(0.7f);
    weldMap.reserve(verticesMm.size());
    for (std::size_t i = 0; i < verticesMm.size(); ++i)
    {
      const Vec3& v = verticesMm[i];
      const VertexKey key{ NormalizeZero(v[0]), NormalizeZero(v[1]), NormalizeZero(v[2]) };
      const auto inserted = weldMap.try_emplace(key, static_cast<std::uint32_t>(welded.size()));
      if (inserted.second)
      {
        welded.push_back({ key.X, key.Y, key.Z });
      }
      remap[i] = inserted.first->second;
    }
  }
  if (welded.size() > std::numeric_limits<std::uint32_t>::max())
  {
    error = "焊接后顶点数量超出索引范围";
    return false;
  }

  std::vector<Triangle> tris;
  tris.reserve(triangles.size());
  for (std::size_t i = 0; i < triangles.size(); ++i)
  {
    const IndexTriangle& raw = triangles[i];
    if (raw[0] >= verticesMm.size() || raw[1] >= verticesMm.size() || raw[2] >= verticesMm.size())
    {
      error = "三角形 " + std::to_string(i) + " 的顶点索引越界";
      return false;
    }
    const std::uint32_t a = remap[raw[0]];
    const std::uint32_t b = remap[raw[1]];
    const std::uint32_t c = remap[raw[2]];
    if (a == b || b == c || a == c)
    {
      error = "三角形 " + std::to_string(i) + " 退化：顶点重合";
      return false;
    }
    const Vec3& pa = welded[a];
    const Vec3& pb = welded[b];
    const Vec3& pc = welded[c];
    const long double ux = static_cast<long double>(pb[0]) - static_cast<long double>(pa[0]);
    const long double uy = static_cast<long double>(pb[1]) - static_cast<long double>(pa[1]);
    const long double uz = static_cast<long double>(pb[2]) - static_cast<long double>(pa[2]);
    const long double vx = static_cast<long double>(pc[0]) - static_cast<long double>(pa[0]);
    const long double vy = static_cast<long double>(pc[1]) - static_cast<long double>(pa[1]);
    const long double vz = static_cast<long double>(pc[2]) - static_cast<long double>(pa[2]);
    const long double cx = uy * vz - uz * vy;
    const long double cy = uz * vx - ux * vz;
    const long double cz = ux * vy - uy * vx;
    const long double cross2 = cx * cx + cy * cy + cz * cz;
    const long double edge2 = std::max({ ux * ux + uy * uy + uz * uz, vx * vx + vy * vy + vz * vz,
      (vx - ux) * (vx - ux) + (vy - uy) * (vy - uy) + (vz - uz) * (vz - uz) });
    if (!(edge2 > 0.0L) || !std::isfinite(static_cast<double>(cross2)) ||
      cross2 <= 1.0e-24L * edge2 * edge2)
    {
      error = "三角形 " + std::to_string(i) + " 退化：面积为零";
      return false;
    }
    tris.push_back({ a, b, c });
  }
  std::vector<std::uint32_t>().swap(remap);

  // Closed 2-manifold validation: every undirected edge is used exactly twice,
  // once in each direction. This checks closedness, manifoldness and
  // consistent orientation together.
  {
    std::unordered_map<EdgeKey, EdgeUse, EdgeKeyHash> edges;
    edges.max_load_factor(0.7f);
    edges.reserve(tris.size() * 2);
    for (const Triangle& t : tris)
    {
      if (!AddDirectedEdge(edges, t.A, t.B, error) || !AddDirectedEdge(edges, t.B, t.C, error) ||
        !AddDirectedEdge(edges, t.C, t.A, error))
      {
        return false;
      }
    }
    for (const auto& entry : edges)
    {
      const EdgeUse& use = entry.second;
      const std::uint32_t total = use.Forward + use.Reverse;
      if (total != 2)
      {
        error = "网格未闭合或存在非流形边：每条边必须恰好属于两个三角形";
        return false;
      }
      if (use.Forward != 1 || use.Reverse != 1)
      {
        error = "边相邻三角形方向不一致";
        return false;
      }
    }
  }

  const std::size_t vertexCount = welded.size();

  // Single connected shell (rejects separate shells and internal cavities).
  {
    DisjointSet shells(vertexCount);
    std::vector<std::uint32_t> incidence(vertexCount, 0);
    for (const Triangle& t : tris)
    {
      shells.Unite(t.A, t.B);
      shells.Unite(t.B, t.C);
      shells.Unite(t.C, t.A);
      ++incidence[t.A];
      ++incidence[t.B];
      ++incidence[t.C];
    }
    std::uint32_t shellRoot = std::numeric_limits<std::uint32_t>::max();
    for (std::uint32_t v = 0; v < vertexCount; ++v)
    {
      if (incidence[v] == 0)
      {
        continue;
      }
      if (shellRoot == std::numeric_limits<std::uint32_t>::max())
      {
        shellRoot = shells.Find(v);
      }
      else if (shells.Find(v) != shellRoot)
      {
        error = "仅支持单个连通闭合壳体（存在多个不连通壳或内腔）";
        return false;
      }
    }
  }

  // Fan validation: incident triangles around every vertex must be connected
  // through shared edges. This rejects pinch vertices where two shells or two
  // cones meet at a single point.
  {
    std::vector<std::size_t> fanOffsets(vertexCount + 1, 0);
    const std::size_t incidenceCount = tris.size() * 3;
    for (const Triangle& t : tris)
    {
      ++fanOffsets[t.A + 1];
      ++fanOffsets[t.B + 1];
      ++fanOffsets[t.C + 1];
    }
    for (std::uint32_t v = 0; v < vertexCount; ++v)
    {
      fanOffsets[v + 1] += fanOffsets[v];
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> fanPairs(incidenceCount);
    std::vector<std::size_t> cursor(fanOffsets.begin(), fanOffsets.end() - 1);
    for (const Triangle& t : tris)
    {
      fanPairs[cursor[t.A]++] = { t.B, t.C };
      fanPairs[cursor[t.B]++] = { t.C, t.A };
      fanPairs[cursor[t.C]++] = { t.A, t.B };
    }
    std::vector<std::size_t>().swap(cursor);
    std::vector<std::uint32_t> neighbours;
    std::vector<std::uint32_t> localParent;
    for (std::uint32_t v = 0; v < vertexCount; ++v)
    {
      const std::size_t begin = fanOffsets[v];
      const std::size_t end = fanOffsets[v + 1];
      if (begin == end)
      {
        continue;
      }
      neighbours.clear();
      neighbours.reserve((end - begin) * 2);
      for (std::size_t i = begin; i < end; ++i)
      {
        neighbours.push_back(fanPairs[i].first);
        neighbours.push_back(fanPairs[i].second);
      }
      std::sort(neighbours.begin(), neighbours.end());
      neighbours.erase(std::unique(neighbours.begin(), neighbours.end()), neighbours.end());
      const std::size_t localCount = neighbours.size();
      localParent.resize(localCount);
      std::iota(localParent.begin(), localParent.end(), 0u);
      const auto localFind = [&localParent](std::uint32_t x)
      {
        while (localParent[x] != x)
        {
          localParent[x] = localParent[localParent[x]];
          x = localParent[x];
        }
        return x;
      };
      for (std::size_t i = begin; i < end; ++i)
      {
        const auto first =
          std::lower_bound(neighbours.begin(), neighbours.end(), fanPairs[i].first);
        const auto second =
          std::lower_bound(neighbours.begin(), neighbours.end(), fanPairs[i].second);
        const std::uint32_t x = static_cast<std::uint32_t>(first - neighbours.begin());
        const std::uint32_t y = static_cast<std::uint32_t>(second - neighbours.begin());
        const std::uint32_t rx = localFind(x);
        const std::uint32_t ry = localFind(y);
        if (rx != ry)
        {
          localParent[ry] = rx;
        }
      }
      const std::uint32_t root = localFind(0);
      for (std::size_t i = 1; i < localCount; ++i)
      {
        if (localFind(static_cast<std::uint32_t>(i)) != root)
        {
          error = "非流形顶点：相邻三角形在顶点处分裂为多个三角扇";
          return false;
        }
      }
    }
  }

  // Integrate relative to the bounding-box centre to avoid cancellation far
  // from the world origin, accumulating in extended precision.
  Vec3 minPt = welded[tris[0].A];
  Vec3 maxPt = minPt;
  for (const Triangle& t : tris)
  {
    for (const std::uint32_t index : { t.A, t.B, t.C })
    {
      const Vec3& p = welded[index];
      for (int axis = 0; axis < 3; ++axis)
      {
        minPt[axis] = std::min(minPt[axis], p[axis]);
        maxPt[axis] = std::max(maxPt[axis], p[axis]);
      }
    }
  }
  const long double origin[3] = {
    (static_cast<long double>(minPt[0]) + static_cast<long double>(maxPt[0])) * 0.5L,
    (static_cast<long double>(minPt[1]) + static_cast<long double>(maxPt[1])) * 0.5L,
    (static_cast<long double>(minPt[2]) + static_cast<long double>(maxPt[2])) * 0.5L
  };
  long double maxExtent = 0.0L;
  for (int axis = 0; axis < 3; ++axis)
  {
    const long double extent =
      static_cast<long double>(maxPt[axis]) - static_cast<long double>(minPt[axis]);
    maxExtent = std::max(maxExtent, extent);
  }

  long double signedVolume = 0.0L;
  long double firstMoment[3] = { 0.0L, 0.0L, 0.0L };
  long double secondRaw[3][3] = { { 0.0L, 0.0L, 0.0L }, { 0.0L, 0.0L, 0.0L },
    { 0.0L, 0.0L, 0.0L } };
  long double surfaceArea = 0.0L;

  for (const Triangle& t : tris)
  {
    const Vec3& va = welded[t.A];
    const Vec3& vb = welded[t.B];
    const Vec3& vc = welded[t.C];
    long double p[3];
    long double q[3];
    long double r[3];
    for (int axis = 0; axis < 3; ++axis)
    {
      p[axis] = static_cast<long double>(va[axis]) - origin[axis];
      q[axis] = static_cast<long double>(vb[axis]) - origin[axis];
      r[axis] = static_cast<long double>(vc[axis]) - origin[axis];
    }
    const long double ux = q[0] - p[0];
    const long double uy = q[1] - p[1];
    const long double uz = q[2] - p[2];
    const long double vx = r[0] - p[0];
    const long double vy = r[1] - p[1];
    const long double vz = r[2] - p[2];
    const long double cx = uy * vz - uz * vy;
    const long double cy = uz * vx - ux * vz;
    const long double cz = ux * vy - uy * vx;
    surfaceArea += 0.5L * std::sqrt(cx * cx + cy * cy + cz * cz);

    const long double det = p[0] * (q[1] * r[2] - q[2] * r[1]) -
      p[1] * (q[0] * r[2] - q[2] * r[0]) + p[2] * (q[0] * r[1] - q[1] * r[0]);
    const long double tetVolume = det / 6.0L;
    signedVolume += tetVolume;

    long double sum[3];
    for (int axis = 0; axis < 3; ++axis)
    {
      sum[axis] = p[axis] + q[axis] + r[axis];
      firstMoment[axis] += tetVolume * sum[axis] * 0.25L;
    }
    for (int i = 0; i < 3; ++i)
    {
      for (int j = 0; j < 3; ++j)
      {
        secondRaw[i][j] +=
          tetVolume * 0.05L * (p[i] * p[j] + q[i] * q[j] + r[i] * r[j] + sum[i] * sum[j]);
      }
    }
  }

  if (!(maxExtent > 0.0L) || !std::isfinite(static_cast<double>(signedVolume)))
  {
    error = "网格退化或体积不可计算";
    return false;
  }
  const long double volume = std::fabs(signedVolume);
  if (!(volume > 1.0e-12L * maxExtent * maxExtent * maxExtent))
  {
    error = "网格退化或体积过小";
    return false;
  }
  if (!(surfaceArea > 0.0L) || !std::isfinite(static_cast<double>(surfaceArea)))
  {
    error = "网格表面积不可计算";
    return false;
  }

  long double centroidOffset[3];
  for (int axis = 0; axis < 3; ++axis)
  {
    centroidOffset[axis] = firstMoment[axis] / signedVolume;
  }
  const long double sign = signedVolume < 0.0L ? -1.0L : 1.0L;
  long double centeredSecond[3][3];
  for (int i = 0; i < 3; ++i)
  {
    for (int j = 0; j < 3; ++j)
    {
      const long double centered =
        secondRaw[i][j] - signedVolume * centroidOffset[i] * centroidOffset[j];
      centeredSecond[i][j] = sign * centered;
    }
  }

  Result out;
  out.Valid = true;
  out.VolumeMm3 = static_cast<double>(volume);
  out.SurfaceAreaMm2 = static_cast<double>(surfaceArea);
  for (int axis = 0; axis < 3; ++axis)
  {
    out.CentroidMm[axis] = static_cast<double>(origin[axis] + centroidOffset[axis]);
  }

  if (options.DensityKgPerM3)
  {
    const double density = *options.DensityKgPerM3;
    const long double densityKgPerMm3 = static_cast<long double>(density) *
      static_cast<long double>(KgPerCubicMeterToKgPerCubicMillimeter);
    out.HasDensity = true;
    out.DensityKgPerM3 = density;
    out.MassKg = static_cast<double>(densityKgPerMm3 * volume);
    out.HasMass = true;
    out.Ixx = static_cast<double>(densityKgPerMm3 * (centeredSecond[1][1] + centeredSecond[2][2]));
    out.Iyy = static_cast<double>(densityKgPerMm3 * (centeredSecond[0][0] + centeredSecond[2][2]));
    out.Izz = static_cast<double>(densityKgPerMm3 * (centeredSecond[0][0] + centeredSecond[1][1]));
    out.Ixy = static_cast<double>(-densityKgPerMm3 * centeredSecond[0][1]);
    out.Ixz = static_cast<double>(-densityKgPerMm3 * centeredSecond[0][2]);
    out.Iyz = static_cast<double>(-densityKgPerMm3 * centeredSecond[1][2]);
  }

  const double scalars[] = { out.VolumeMm3, out.SurfaceAreaMm2, out.CentroidMm[0],
    out.CentroidMm[1], out.CentroidMm[2], out.MassKg, out.Ixx, out.Iyy, out.Izz, out.Ixy, out.Ixz,
    out.Iyz };
  for (const double value : scalars)
  {
    if (!std::isfinite(value))
    {
      error = "质量属性计算结果非有限";
      return false;
    }
  }
  if (!(out.VolumeMm3 > 0.0) || !(out.SurfaceAreaMm2 > 0.0))
  {
    error = "网格退化或体积过小：双精度结果下溢为零";
    return false;
  }
  if (out.HasDensity && !(out.MassKg > 0.0 && out.Ixx > 0.0 && out.Iyy > 0.0 && out.Izz > 0.0))
  {
    error = "网格退化或体积过小：质量或惯量下溢为零";
    return false;
  }

  result = out;
  return true;
}
}
