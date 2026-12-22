#ifndef F3DOCCTDistanceProtocol_h
#define F3DOCCTDistanceProtocol_h

#include <vtkDataArray.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace F3DOCCTDistanceProtocol
{
// In-memory field data array attached by the OCCT readers. Its single
// unsigned long long tuple stores the observer tag of the command below.
// Files cannot carry the attached vtkCommand, so a missing command means the
// geometry is treated as unsupported and the mesh fallback is used.
inline constexpr const char* MarkerArrayName = "F3DOCCTShapeRef";
inline constexpr const char* CommandClassName = "vtkF3DOCCTShapeDistanceCommand";
inline constexpr unsigned long CommandEventId = 0x3f3d1901UL;
inline constexpr unsigned long InterferenceCommandEventId = 0x3f3d1902UL;
inline constexpr unsigned long MassCommandEventId = 0x3f3d1903UL;
inline constexpr unsigned long SnapCommandEventId = 0x3f3d1904UL;
inline constexpr double Tolerance = 1e-7;
inline constexpr std::size_t MaxInterferenceFaces = 50000;
inline constexpr std::size_t MaxInterferenceEdges = 200000;
inline constexpr std::size_t MaxSnapEdges = 20000;

enum class Status : int
{
  Ok = 0,
  NoShape,
  UnsupportedData,
  UnsupportedTransform,
  ComputationFailed,
  InvalidShape,
  ComplexityExceeded
};

enum class SnapKind : int
{
  None = 0,
  Vertex,
  Midpoint,
  Line,
  Arc
};

struct Request
{
  // Row-major 4x4 affine matrices: world = M * local, translation in 3, 7, 11.
  std::array<double, 16> ActorMatrixA{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
  std::array<double, 16> ActorMatrixB{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
  // In-memory marker array of the second shape; never read from model files.
  vtkDataArray* SecondMarker = nullptr;
  Status Result = Status::UnsupportedData;
  double Distance = 0;
  std::array<double, 3> PointA{};
  std::array<double, 3> PointB{};
  // Interference results are in model units cubed; the renderer converts to
  // millimetres cubed using the declared input unit.
  double CommonVolume = 0.0;
  double VolumeA = 0.0;
  double VolumeB = 0.0;
  double VolumeTolerance = 0.0;
  double AreaA = 0;
  std::array<double, 3> CentroidA{};
  std::array<double, 6> InertiaA{}; // Ixx Iyy Izz Ixy Ixz Iyz
  // Analytic snap query: world-space point and maximum world distance.
  std::array<double, 3> SnapPoint{};
  double SnapRadius = 0.0;
  std::array<double, 3> SnapPosition{};
  SnapKind SnapResult = SnapKind::None;
};
}
#endif
