#ifndef F3DOCCTShapeDistance_h
#define F3DOCCTShapeDistance_h

#include <TopoDS_Shape.hxx>

class vtkPolyData;

namespace F3DOCCTShapeDistance
{
// Attach a lightweight OCCT shape reference and instance placement to the
// display polydata of one instance. The command lives in the marker array's
// observer list, so its lifetime follows the polydata field data.
void AttachShape(vtkPolyData* polydata, const TopoDS_Shape& shape, const double placement[16]);
}

#endif
