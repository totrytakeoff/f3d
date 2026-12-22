#ifndef F3DMassProperties_h
#define F3DMassProperties_h

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Tessellated mass properties of ONE closed, consistently oriented, manifold
// triangle shell. Vertices are already in world coordinates in millimetres.
// Results describe the tessellated surface approximation, not an exact CAD
// B-rep solid; they are computed only when explicitly requested and are not
// intended to be evaluated per frame.
namespace F3DMassProperties
{
using Vec3 = std::array<double, 3>;
using IndexTriangle = std::array<std::uint32_t, 3>;

inline constexpr double KgPerCubicMeterToKgPerCubicMillimeter = 1.0e-9;
inline constexpr std::size_t MaxVertices = 1000000;
inline constexpr std::size_t MaxTriangles = 1000000;

struct Options
{
  // Uniform density in kg/m^3. Absent means unknown: mass and inertia stay
  // zero (no default density is ever assumed). Present values must be finite
  // and strictly positive.
  std::optional<double> DensityKgPerM3;
};

struct Result
{
  bool Valid = false;
  // True when geometry came from an exact OCCT B-rep solid; false for the
  // tessellated display mesh fallback.
  bool FromOCCT = false;

  // Geometry-only results, always available when Valid is true.
  double VolumeMm3 = 0.0;
  double SurfaceAreaMm2 = 0.0;
  Vec3 CentroidMm{};

  bool HasDensity = false;
  double DensityKgPerM3 = 0.0;
  bool HasMass = false;
  double MassKg = 0.0;

  // Inertia tensor about the centroid, uniform density, units kg*mm^2:
  //   I = rho * integral (|r|^2 E - r r^T) dV, r = x - centroid.
  // Diagonal: Ixx = integral rho (y^2 + z^2), etc.
  // Off-diagonal (products of inertia, symmetric): Ixy = -integral rho x y.
  // All inertia components are zero when density is unknown.
  double Ixx = 0.0;
  double Iyy = 0.0;
  double Izz = 0.0;
  double Ixy = 0.0;
  double Ixz = 0.0;
  double Iyz = 0.0;
};

// Validates the mesh, welds vertices with exactly equal coordinates (split
// normals/UVs), then integrates signed tetrahedra relative to a local
// reference point. Rejects empty, non-finite, out-of-range, degenerate,
// open, non-manifold, inconsistently oriented, zero-volume and multi-shell
// (including internal cavity) input. Does not detect self-intersections.
bool Compute(const std::vector<Vec3>& verticesMm, const std::vector<IndexTriangle>& triangles,
  const Options& options, Result& result, std::string& error);
}

#endif
