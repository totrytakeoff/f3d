#ifndef F3DOCCTSWBRep_h
#define F3DOCCTSWBRep_h

#include <cstddef>

class vtkPolyData;

namespace F3DOCCTShapeDistance
{
// Attach ASCII OCCT BRep bytes to a display polydata. The BRep is not parsed
// here; it is read lazily on the first OCCT distance or interference request
// and cached by the attached command. The bytes are copied. placement is a
// row-major 4x4 transform from BRep coordinates to polydata local coordinates.
#if defined(__GNUC__) && !defined(_WIN32)
__attribute__((visibility("default")))
#endif
bool AttachBrep(
  vtkPolyData* polydata, const char* data, std::size_t size, const double placement[16]);
}

#endif
