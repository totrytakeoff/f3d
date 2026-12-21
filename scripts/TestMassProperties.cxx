#include "F3DMassProperties.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace F3DMassProperties;

namespace
{
int failures = 0;

void Check(bool condition, const char* name)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << name << '\n';
    ++failures;
  }
}

void Near(double actual, double expected, double scale, const char* name)
{
  const double magnitude = std::max({ std::abs(actual), std::abs(expected), scale, 1.0e-30 });
  if (!std::isfinite(actual) || std::abs(actual - expected) > 1.0e-9 * magnitude)
  {
    std::cerr << "FAIL: " << name << " expected " << expected << " got " << actual << '\n';
    ++failures;
  }
}

struct Mesh
{
  std::vector<Vec3> Vertices;
  std::vector<IndexTriangle> Triangles;
};

void AddQuad(Mesh& mesh, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d)
{
  const auto base = static_cast<std::uint32_t>(mesh.Vertices.size());
  mesh.Vertices.push_back(a);
  mesh.Vertices.push_back(b);
  mesh.Vertices.push_back(c);
  mesh.Vertices.push_back(d);
  mesh.Triangles.push_back({ base, base + 1, base + 2 });
  mesh.Triangles.push_back({ base, base + 2, base + 3 });
}

Mesh Box(double a, double b, double c, const Vec3& offset = { 0.0, 0.0, 0.0 })
{
  Mesh mesh;
  const double x = offset[0];
  const double y = offset[1];
  const double z = offset[2];
  AddQuad(mesh, { x, y, z }, { x, y + b, z }, { x + a, y + b, z }, { x + a, y, z });
  AddQuad(mesh, { x, y, z + c }, { x + a, y, z + c }, { x + a, y + b, z + c }, { x, y + b, z + c });
  AddQuad(mesh, { x, y, z }, { x + a, y, z }, { x + a, y, z + c }, { x, y, z + c });
  AddQuad(mesh, { x + a, y, z }, { x + a, y + b, z }, { x + a, y + b, z + c }, { x + a, y, z + c });
  AddQuad(mesh, { x + a, y + b, z }, { x, y + b, z }, { x, y + b, z + c }, { x + a, y + b, z + c });
  AddQuad(mesh, { x, y + b, z }, { x, y, z }, { x, y, z + c }, { x, y + b, z + c });
  return mesh;
}

Mesh SplitBox(double a, double b, double c)
{
  // Each face has its own four vertices with identical coordinates, as in a
  // renderer mesh split along UV/normal seams.
  Mesh mesh;
  AddQuad(mesh, { 0, 0, 0 }, { 0, b, 0 }, { a, b, 0 }, { a, 0, 0 });
  AddQuad(mesh, { 0, 0, c }, { a, 0, c }, { a, b, c }, { 0, b, c });
  AddQuad(mesh, { 0, 0, 0 }, { a, 0, 0 }, { a, 0, c }, { 0, 0, c });
  AddQuad(mesh, { a, 0, 0 }, { a, b, 0 }, { a, b, c }, { a, 0, c });
  AddQuad(mesh, { a, b, 0 }, { 0, b, 0 }, { 0, b, c }, { a, b, c });
  AddQuad(mesh, { 0, b, 0 }, { 0, 0, 0 }, { 0, 0, c }, { 0, b, c });
  return mesh;
}

Mesh Tetra(const Vec3& origin, const Vec3& a, const Vec3& b, const Vec3& c)
{
  Mesh mesh;
  mesh.Vertices = { origin, { origin[0] + a[0], origin[1] + a[1], origin[2] + a[2] },
    { origin[0] + b[0], origin[1] + b[1], origin[2] + b[2] },
    { origin[0] + c[0], origin[1] + c[1], origin[2] + c[2] } };
  const double det = a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) +
    a[2] * (b[0] * c[1] - b[1] * c[0]);
  if (det >= 0.0)
  {
    mesh.Triangles = { { 0, 2, 1 }, { 0, 1, 3 }, { 0, 3, 2 }, { 1, 2, 3 } };
  }
  else
  {
    mesh.Triangles = { { 0, 1, 2 }, { 0, 3, 1 }, { 0, 2, 3 }, { 1, 3, 2 } };
  }
  return mesh;
}

void Append(Mesh& target, const Mesh& source)
{
  const auto offset = static_cast<std::uint32_t>(target.Vertices.size());
  target.Vertices.insert(target.Vertices.end(), source.Vertices.begin(), source.Vertices.end());
  for (IndexTriangle t : source.Triangles)
  {
    t[0] += offset;
    t[1] += offset;
    t[2] += offset;
    target.Triangles.push_back(t);
  }
}

Vec3 TransformPoint(
  const std::array<std::array<double, 3>, 3>& rotation, const Vec3& translation, const Vec3& p)
{
  Vec3 out{};
  for (int i = 0; i < 3; ++i)
  {
    out[i] = translation[i] + rotation[i][0] * p[0] + rotation[i][1] * p[1] + rotation[i][2] * p[2];
  }
  return out;
}

Mesh TransformMesh(
  const std::array<std::array<double, 3>, 3>& rotation, const Vec3& translation, const Mesh& mesh)
{
  Mesh out;
  out.Triangles = mesh.Triangles;
  for (const Vec3& p : mesh.Vertices)
  {
    out.Vertices.push_back(TransformPoint(rotation, translation, p));
  }
  return out;
}

Mesh ReverseFaces(const Mesh& mesh)
{
  Mesh out = mesh;
  for (IndexTriangle& t : out.Triangles)
  {
    std::swap(t[1], t[2]);
  }
  return out;
}

Mesh MirrorX(const Mesh& mesh)
{
  Mesh out = mesh;
  for (Vec3& p : out.Vertices)
  {
    p[0] = -p[0];
  }
  return out;
}

bool Accepts(const Mesh& mesh, const Options& options, Result& result, std::string& error)
{
  return Compute(mesh.Vertices, mesh.Triangles, options, result, error);
}

void ExpectReject(const Mesh& mesh, const Options& options, const char* name)
{
  Result result;
  std::string error;
  const bool ok = Compute(mesh.Vertices, mesh.Triangles, options, result, error);
  Check(!ok, name);
  Check(!error.empty(), "non-empty error message");
  Check(!result.Valid, "result invalid on rejection");
}

}

int main()
{
  const double a = 10.0;
  const double b = 20.0;
  const double c = 30.0;
  const double density = 7800.0;
  Options dense;
  dense.DensityKgPerM3 = density;

  // Box with known analytic values.
  const Mesh box = Box(a, b, c);
  Result boxResult;
  std::string error;
  Check(Accepts(box, dense, boxResult, error), "box accepted");
  if (boxResult.Valid)
  {
    const double mass = density * KgPerCubicMeterToKgPerCubicMillimeter * (a * b * c);
    Near(boxResult.VolumeMm3, a * b * c, a * b * c, "box volume");
    Near(boxResult.SurfaceAreaMm2, 2.0 * (a * b + a * c + b * c), 2.0 * (a * b + a * c + b * c),
      "box area");
    Near(boxResult.CentroidMm[0], a / 2, a, "box centroid x");
    Near(boxResult.CentroidMm[1], b / 2, b, "box centroid y");
    Near(boxResult.CentroidMm[2], c / 2, c, "box centroid z");
    Check(boxResult.HasDensity && boxResult.HasMass, "box has mass");
    Near(boxResult.MassKg, mass, mass, "box mass");
    Near(boxResult.Ixx, mass / 12.0 * (b * b + c * c), mass * c * c, "box Ixx");
    Near(boxResult.Iyy, mass / 12.0 * (a * a + c * c), mass * c * c, "box Iyy");
    Near(boxResult.Izz, mass / 12.0 * (a * a + b * b), mass * c * c, "box Izz");
    Near(boxResult.Ixy, 0.0, mass * c * c * 1.0e-3, "box Ixy");
    Near(boxResult.Ixz, 0.0, mass * c * c * 1.0e-3, "box Ixz");
    Near(boxResult.Iyz, 0.0, mass * c * c * 1.0e-3, "box Iyz");
  }

  // Unknown density: geometry only, never a default mass.
  {
    Result r;
    std::string err;
    Check(Accepts(box, Options{}, r, err), "box without density accepted");
    Check(r.Valid && !r.HasDensity && !r.HasMass, "unknown density reported");
    Check(r.MassKg == 0.0 && r.Ixx == 0.0 && r.Iyy == 0.0 && r.Izz == 0.0 && r.Ixy == 0.0 &&
        r.Ixz == 0.0 && r.Iyz == 0.0,
      "unknown density leaves mass and inertia zero");
    Near(r.VolumeMm3, a * b * c, a * b * c, "volume without density");
    Near(r.CentroidMm[0], a / 2, a, "centroid without density");
  }

  // Illegal density values.
  {
    for (double bad : { 0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
           std::numeric_limits<double>::infinity() })
    {
      Options options;
      options.DensityKgPerM3 = bad;
      ExpectReject(box, options, "illegal density rejected");
    }
  }

  // Tetrahedron with known centroid, volume and non-diagonal inertia.
  {
    const double ta = 6.0;
    const double tb = 8.0;
    const double tc = 12.0;
    const Mesh tetra = Tetra({ 0, 0, 0 }, { ta, 0, 0 }, { 0, tb, 0 }, { 0, 0, tc });
    Options options;
    options.DensityKgPerM3 = 1000.0;
    Result r;
    std::string err;
    Check(Accepts(tetra, options, r, err), "tetra accepted");
    if (r.Valid)
    {
      const double volume = ta * tb * tc / 6.0;
      const double mass = 1000.0 * KgPerCubicMeterToKgPerCubicMillimeter * volume;
      Near(r.VolumeMm3, volume, volume, "tetra volume");
      Near(r.CentroidMm[0], ta / 4.0, ta, "tetra centroid x");
      Near(r.CentroidMm[1], tb / 4.0, tb, "tetra centroid y");
      Near(r.CentroidMm[2], tc / 4.0, tc, "tetra centroid z");
      Near(r.Ixx, mass * 3.0 * (tb * tb + tc * tc) / 80.0, mass * tc * tc, "tetra Ixx");
      Near(r.Iyy, mass * 3.0 * (ta * ta + tc * tc) / 80.0, mass * tc * tc, "tetra Iyy");
      Near(r.Izz, mass * 3.0 * (ta * ta + tb * tb) / 80.0, mass * tc * tc, "tetra Izz");
      Near(r.Ixy, mass * ta * tb / 80.0, mass * ta * tb, "tetra Ixy");
      Near(r.Ixz, mass * ta * tc / 80.0, mass * ta * tc, "tetra Ixz");
      Near(r.Iyz, mass * tb * tc / 80.0, mass * tb * tc, "tetra Iyz");
    }
  }

  // Split vertices at normal/UV seams weld by exact coordinates.
  {
    const Mesh split = SplitBox(a, b, c);
    Result merged;
    std::string err;
    Check(Compute(box.Vertices, box.Triangles, dense, merged, err), "merged box accepted");
    Result seam;
    Check(Compute(split.Vertices, split.Triangles, dense, seam, err), "split box accepted");
    if (merged.Valid && seam.Valid)
    {
      Near(seam.VolumeMm3, merged.VolumeMm3, merged.VolumeMm3, "split volume");
      Near(seam.SurfaceAreaMm2, merged.SurfaceAreaMm2, merged.SurfaceAreaMm2, "split area");
      Near(seam.CentroidMm[0], merged.CentroidMm[0], a, "split centroid x");
      Near(seam.CentroidMm[1], merged.CentroidMm[1], b, "split centroid y");
      Near(seam.CentroidMm[2], merged.CentroidMm[2], c, "split centroid z");
      Near(seam.Ixx, merged.Ixx, merged.Ixx, "split Ixx");
      Near(seam.Iyy, merged.Iyy, merged.Iyy, "split Iyy");
      Near(seam.Izz, merged.Izz, merged.Izz, "split Izz");
    }
  }

  // Global reversal and mirroring give the same positive mass.
  {
    Result original;
    std::string err;
    Check(Compute(box.Vertices, box.Triangles, dense, original, err), "original box accepted");
    Result reversed;
    const Mesh reversedMesh = ReverseFaces(box);
    Check(Compute(reversedMesh.Vertices, reversedMesh.Triangles, dense, reversed, err),
      "reversed box accepted");
    Result mirrored;
    const Mesh mirroredMesh = MirrorX(box);
    Check(Compute(mirroredMesh.Vertices, mirroredMesh.Triangles, dense, mirrored, err),
      "mirrored box accepted");
    if (original.Valid && reversed.Valid && mirrored.Valid)
    {
      Check(reversed.VolumeMm3 > 0.0 && mirrored.VolumeMm3 > 0.0, "positive volume");
      Near(reversed.VolumeMm3, original.VolumeMm3, original.VolumeMm3, "reversed volume");
      Near(reversed.MassKg, original.MassKg, original.MassKg, "reversed mass");
      Near(reversed.Ixx, original.Ixx, original.Ixx, "reversed Ixx");
      Near(reversed.Iyy, original.Iyy, original.Iyy, "reversed Iyy");
      Near(reversed.Izz, original.Izz, original.Izz, "reversed Izz");
      Near(mirrored.VolumeMm3, original.VolumeMm3, original.VolumeMm3, "mirror volume");
      Near(mirrored.MassKg, original.MassKg, original.MassKg, "mirror mass");
      Near(mirrored.CentroidMm[0], -a / 2.0, a, "mirror centroid x");
      Near(mirrored.Ixx, original.Ixx, original.Ixx, "mirror Ixx");
      Near(mirrored.Iyy, original.Iyy, original.Iyy, "mirror Iyy");
      Near(mirrored.Izz, original.Izz, original.Izz, "mirror Izz");
    }
  }

  // Rotation and translation: transform centroid and inertia tensor.
  {
    const double angle = 0.6435011087932844; // atan2(6, 8), arbitrary
    const double ca = std::cos(angle);
    const double sa = std::sin(angle);
    // Rotation about the z axis then translation.
    const std::array<std::array<double, 3>, 3> rotation = { { { ca, -sa, 0.0 }, { sa, ca, 0.0 },
      { 0.0, 0.0, 1.0 } } };
    const Vec3 translation = { 123.0, -45.0, 67.0 };
    const Mesh moved = TransformMesh(rotation, translation, box);
    Result before;
    Result after;
    std::string err;
    Check(Compute(box.Vertices, box.Triangles, dense, before, err), "box before transform");
    Check(Compute(moved.Vertices, moved.Triangles, dense, after, err), "box after transform");
    if (before.Valid && after.Valid)
    {
      const Vec3 expectedCentroid = TransformPoint(rotation, translation, before.CentroidMm);
      for (int i = 0; i < 3; ++i)
      {
        Near(after.CentroidMm[i], expectedCentroid[i], 200.0, "rotated centroid");
      }
      Near(after.VolumeMm3, before.VolumeMm3, before.VolumeMm3, "rotated volume");
      Near(after.SurfaceAreaMm2, before.SurfaceAreaMm2, before.SurfaceAreaMm2, "rotated area");
      Near(after.MassKg, before.MassKg, before.MassKg, "rotated mass");
      const double iOld[3][3] = { { before.Ixx, before.Ixy, before.Ixz },
        { before.Ixy, before.Iyy, before.Iyz }, { before.Ixz, before.Iyz, before.Izz } };
      double expected[3][3] = {};
      for (int i = 0; i < 3; ++i)
      {
        for (int j = 0; j < 3; ++j)
        {
          for (int k = 0; k < 3; ++k)
          {
            for (int l = 0; l < 3; ++l)
            {
              expected[i][j] += rotation[i][k] * iOld[k][l] * rotation[j][l];
            }
          }
        }
      }
      const double scale = std::max(before.Ixx, before.Izz);
      Near(after.Ixx, expected[0][0], scale, "rotated Ixx");
      Near(after.Iyy, expected[1][1], scale, "rotated Iyy");
      Near(after.Izz, expected[2][2], scale, "rotated Izz");
      Near(after.Ixy, expected[0][1], scale, "rotated Ixy");
      Near(after.Ixz, expected[0][2], scale, "rotated Ixz");
      Near(after.Iyz, expected[1][2], scale, "rotated Iyz");
    }
  }

  // Far from the origin: relative integration avoids cancellation.
  {
    const Vec3 offset = { 1.0e6, -2.0e6, 3.0e6 };
    const Mesh farBox = Box(a, b, c, offset);
    Result nearResult;
    Result farResult;
    std::string err;
    Check(Compute(box.Vertices, box.Triangles, dense, nearResult, err), "near box accepted");
    Check(Compute(farBox.Vertices, farBox.Triangles, dense, farResult, err), "far box accepted");
    if (nearResult.Valid && farResult.Valid)
    {
      for (int i = 0; i < 3; ++i)
      {
        const double expected = offset[i] + nearResult.CentroidMm[i];
        Near(farResult.CentroidMm[i], expected, 1.0e6, "far centroid");
      }
      Near(farResult.VolumeMm3, nearResult.VolumeMm3, nearResult.VolumeMm3, "far volume");
      Near(farResult.MassKg, nearResult.MassKg, nearResult.MassKg, "far mass");
      Near(farResult.Ixx, nearResult.Ixx, nearResult.Ixx, "far Ixx");
      Near(farResult.Iyy, nearResult.Iyy, nearResult.Iyy, "far Iyy");
      Near(farResult.Izz, nearResult.Izz, nearResult.Izz, "far Izz");
      Near(farResult.Ixy, 0.0, nearResult.Ixx * 1.0e-3, "far Ixy");
      Near(farResult.Ixz, 0.0, nearResult.Ixx * 1.0e-3, "far Ixz");
      Near(farResult.Iyz, 0.0, nearResult.Ixx * 1.0e-3, "far Iyz");
    }
  }

  // Bad input: empty, non-finite, out of range, degenerate, bad density.
  {
    ExpectReject(Mesh{}, Options{}, "empty mesh rejected");
    Mesh noTriangles = box;
    noTriangles.Triangles.clear();
    ExpectReject(noTriangles, Options{}, "no triangles rejected");

    Mesh nonFinite = box;
    nonFinite.Vertices[0][1] = std::numeric_limits<double>::quiet_NaN();
    ExpectReject(nonFinite, Options{}, "NaN vertex rejected");
    Mesh infinite = box;
    infinite.Vertices[1][2] = std::numeric_limits<double>::infinity();
    ExpectReject(infinite, Options{}, "infinite vertex rejected");

    Mesh outOfRange = box;
    outOfRange.Triangles.push_back({ 0, 1, 9999 });
    ExpectReject(outOfRange, Options{}, "out-of-range index rejected");

    Mesh repeated = box;
    repeated.Triangles[0] = { 0, 0, 1 };
    ExpectReject(repeated, Options{}, "repeated index rejected");

    Mesh collinear;
    collinear.Vertices = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 } };
    collinear.Triangles = { { 0, 1, 2 } };
    ExpectReject(collinear, Options{}, "zero-area triangle rejected");

    Mesh zeroVolume;
    zeroVolume.Vertices = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
    zeroVolume.Triangles = { { 0, 1, 2 }, { 0, 2, 1 } };
    ExpectReject(zeroVolume, Options{}, "zero-volume closed pair rejected");

    // Results that underflow to zero in double must be rejected rather than
    // reported as valid with zero mass or volume. These cases also reject on
    // platforms where long double lacks extra exponent range.
    const Mesh unitTetra = Tetra({ 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 });
    Options tinyDensity;
    tinyDensity.DensityKgPerM3 = 1.0e-320;
    ExpectReject(unitTetra, tinyDensity, "density underflow to zero mass rejected");

    const double tiny = 1.0e-110;
    const Mesh tinyTetra = Tetra({ 0, 0, 0 }, { tiny, 0, 0 }, { 0, tiny, 0 }, { 0, 0, tiny });
    Options steel;
    steel.DensityKgPerM3 = 7850.0;
    ExpectReject(tinyTetra, steel, "tiny geometry underflow with density rejected");
    ExpectReject(tinyTetra, Options{}, "tiny geometry underflow without density rejected");
  }

  // Topology errors.
  {
    Mesh open = box;
    open.Triangles.pop_back();
    ExpectReject(open, Options{}, "open shell rejected");

    Mesh flipped = box;
    std::swap(flipped.Triangles[0][1], flipped.Triangles[0][2]);
    ExpectReject(flipped, Options{}, "inconsistent orientation rejected");

    Mesh duplicate = box;
    duplicate.Triangles.push_back(duplicate.Triangles[0]);
    ExpectReject(duplicate, Options{}, "duplicate triangle rejected");

    Mesh fin = box;
    fin.Vertices.push_back({ 100, 100, 100 });
    const auto finIndex = static_cast<std::uint32_t>(fin.Vertices.size() - 1);
    fin.Triangles.push_back({ 0, 1, finIndex });
    ExpectReject(fin, Options{}, "non-manifold edge/fin rejected");

    // Two tetrahedra sharing an edge: every triangle has three edges, but the
    // shared edge has four adjacent faces.
    const Mesh firstTetra = Tetra({ 0, 0, 0 }, { 2, 0, 0 }, { 0, 2, 0 }, { 0, 0, 2 });
    const Mesh secondTetra = Tetra({ 0, 0, 0 }, { 2, 0, 0 }, { 0, 0, -2 }, { 0, -2, 0 });
    Mesh edgeShare;
    Append(edgeShare, firstTetra);
    Append(edgeShare, secondTetra);
    ExpectReject(edgeShare, Options{}, "non-manifold edge rejected");

    // Two tetrahedra sharing only a vertex: edge counts and orientation are
    // manifold, the shells are vertex-connected, but the vertex fan splits.
    const Mesh otherTetra = Tetra({ 0, 0, 0 }, { -2, 0, 0 }, { 0, -2, 0 }, { 0, 0, -2 });
    Mesh pinch;
    Append(pinch, firstTetra);
    Append(pinch, otherTetra);
    ExpectReject(pinch, Options{}, "pinch vertex (split fan) rejected");

    // Two disconnected shells.
    Mesh disconnected;
    Append(disconnected, box);
    Append(disconnected, Box(a, b, c, { 100.0, 0.0, 0.0 }));
    ExpectReject(disconnected, Options{}, "disconnected shells rejected");

    // Outer shell with an inner cavity shell (also disconnected).
    Mesh cavity;
    Append(cavity, box);
    Append(cavity, Box(a / 2, b / 2, c / 2, { a / 4, b / 4, c / 4 }));
    ExpectReject(cavity, Options{}, "internal cavity shell rejected");
  }

  if (failures != 0)
  {
    std::cerr << failures << " failure(s)\n";
    return 1;
  }
  std::cout << "All F3DMassProperties tests passed\n";
  return 0;
}
