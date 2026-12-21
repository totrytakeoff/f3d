#ifndef F3DOCCTDistanceProtocol_h
#define F3DOCCTDistanceProtocol_h

#include <vtkDataArray.h>

#include <array>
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
inline constexpr double Tolerance = 1e-7;

enum class Status : int
{
  Ok = 0,
  NoShape,
  UnsupportedData,
  UnsupportedTransform,
  ComputationFailed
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
};
}
#endif
