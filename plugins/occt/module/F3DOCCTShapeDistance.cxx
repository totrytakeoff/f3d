#include "F3DOCCTShapeDistance.h"

#include "F3DOCCTDistanceProtocol.h"

#include <vtkCommand.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkTypeUInt64Array.h>

#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepExtrema_SupportType.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
using namespace F3DOCCTDistanceProtocol;

double Dot(const double a[3], const double b[3])
{
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

bool Combine(const std::array<double, 16>& actor, const std::array<double, 16>& placement,
  std::array<double, 16>& result)
{
  for (int i = 0; i < 4; ++i)
  {
    for (int j = 0; j < 4; ++j)
    {
      double sum = 0;
      for (int k = 0; k < 4; ++k)
      {
        sum += actor[4 * i + k] * placement[4 * k + j];
      }
      result[4 * i + j] = sum;
    }
  }
  return std::all_of(result.begin(), result.end(), [](double v) { return std::isfinite(v); });
}

bool IsRigid(const std::array<double, 16>& m)
{
  constexpr double tol = 1e-6;
  if (std::abs(m[12]) > tol || std::abs(m[13]) > tol || std::abs(m[14]) > tol ||
    std::abs(m[15] - 1.0) > tol)
  {
    return false;
  }
  const double c0[3] = { m[0], m[4], m[8] };
  const double c1[3] = { m[1], m[5], m[9] };
  const double c2[3] = { m[2], m[6], m[10] };
  const double cross[3] = { c1[1] * c2[2] - c1[2] * c2[1], c1[2] * c2[0] - c1[0] * c2[2],
    c1[0] * c2[1] - c1[1] * c2[0] };
  return std::abs(Dot(c0, c0) - 1.0) <= tol && std::abs(Dot(c1, c1) - 1.0) <= tol &&
    std::abs(Dot(c2, c2) - 1.0) <= tol && std::abs(Dot(c0, c1)) <= tol &&
    std::abs(Dot(c0, c2)) <= tol && std::abs(Dot(c1, c2)) <= tol &&
    std::abs(Dot(c0, cross) - 1.0) <= tol;
}

bool BuildFaceCompound(const TopoDS_Shape& shape, const gp_Trsf& trsf, TopoDS_Compound& compound)
{
  const TopoDS_Shape placed = shape.Moved(TopLoc_Location(trsf));
  TopoDS_Builder builder;
  builder.MakeCompound(compound);
  int faces = 0;
  for (TopExp_Explorer it(placed, TopAbs_FACE); it.More(); it.Next())
  {
    builder.Add(compound, it.Current());
    ++faces;
  }
  return faces > 0;
}

class vtkF3DOCCTShapeDistanceCommand : public vtkCommand
{
public:
  static vtkF3DOCCTShapeDistanceCommand* New()
  {
    return new vtkF3DOCCTShapeDistanceCommand();
  }
  vtkTypeMacro(vtkF3DOCCTShapeDistanceCommand, vtkCommand);

  void SetShape(const TopoDS_Shape& shape, const double placement[16])
  {
    this->Shape = shape;
    std::copy(placement, placement + 16, this->Placement.begin());
  }

  void Execute(vtkObject*, unsigned long eventId, void* callData) override
  {
    if (eventId != CommandEventId || !callData)
    {
      return;
    }
    auto& request = *static_cast<Request*>(callData);
    request.Result = Status::UnsupportedData;
    auto* marker = vtkTypeUInt64Array::SafeDownCast(request.SecondMarker);
    if (marker && marker->GetNumberOfComponents() == 1 && marker->GetNumberOfTuples() == 1)
    {
      const vtkTypeUInt64 rawTag = marker->GetValue(0);
      const unsigned long tag = static_cast<unsigned long>(rawTag);
      vtkCommand* other =
        static_cast<vtkTypeUInt64>(tag) == rawTag ? marker->GetCommand(tag) : nullptr;
      if (other && other->IsA(CommandClassName))
      {
        this->Measure(*static_cast<const vtkF3DOCCTShapeDistanceCommand*>(other), request);
      }
    }
  }

protected:
  vtkF3DOCCTShapeDistanceCommand() = default;
  ~vtkF3DOCCTShapeDistanceCommand() override = default;

private:
  void Measure(const vtkF3DOCCTShapeDistanceCommand& other, Request& request) const
  {
    if (this->Shape.IsNull() || other.Shape.IsNull())
    {
      request.Result = Status::NoShape;
      return;
    }
    std::array<double, 16> matrixA, matrixB;
    if (!Combine(request.ActorMatrixA, this->Placement, matrixA) ||
      !Combine(request.ActorMatrixB, other.Placement, matrixB) || !IsRigid(matrixA) ||
      !IsRigid(matrixB))
    {
      request.Result = Status::UnsupportedTransform;
      return;
    }
    request.Result = Status::ComputationFailed;
    try
    {
      gp_Trsf trsfA, trsfB;
      trsfA.SetValues(matrixA[0], matrixA[1], matrixA[2], matrixA[3], matrixA[4], matrixA[5],
        matrixA[6], matrixA[7], matrixA[8], matrixA[9], matrixA[10], matrixA[11]);
      trsfB.SetValues(matrixB[0], matrixB[1], matrixB[2], matrixB[3], matrixB[4], matrixB[5],
        matrixB[6], matrixB[7], matrixB[8], matrixB[9], matrixB[10], matrixB[11]);
      TopoDS_Compound facesA, facesB;
      if (!BuildFaceCompound(this->Shape, trsfA, facesA) ||
        !BuildFaceCompound(other.Shape, trsfB, facesB))
      {
        request.Result = Status::NoShape;
        return;
      }
      BRepExtrema_DistShapeShape distance;
      distance.SetDeflection(Tolerance);
      distance.LoadS1(facesA);
      distance.LoadS2(facesB);
      if (!distance.Perform() || !distance.IsDone() || distance.NbSolution() <= 0)
      {
        return;
      }
      const BRepExtrema_SupportType supportA = distance.SupportTypeShape1(1);
      const BRepExtrema_SupportType supportB = distance.SupportTypeShape2(1);
      if ((supportA != BRepExtrema_IsVertex && supportA != BRepExtrema_IsOnEdge &&
            supportA != BRepExtrema_IsInFace) ||
        (supportB != BRepExtrema_IsVertex && supportB != BRepExtrema_IsOnEdge &&
          supportB != BRepExtrema_IsInFace))
      {
        return;
      }
      const double value = distance.Value();
      const gp_Pnt pointA = distance.PointOnShape1(1);
      const gp_Pnt pointB = distance.PointOnShape2(1);
      const double chord = pointA.Distance(pointB);
      if (!std::isfinite(value) || value < -Tolerance || !std::isfinite(pointA.X()) ||
        !std::isfinite(pointA.Y()) || !std::isfinite(pointA.Z()) || !std::isfinite(pointB.X()) ||
        !std::isfinite(pointB.Y()) || !std::isfinite(pointB.Z()) ||
        std::abs(chord - value) > std::max(1e-6, value * 1e-6))
      {
        return;
      }
      request.Distance = std::max(0.0, value);
      request.PointA = { pointA.X(), pointA.Y(), pointA.Z() };
      request.PointB = { pointB.X(), pointB.Y(), pointB.Z() };
      request.Result = Status::Ok;
    }
    catch (const Standard_Failure&)
    {
      request.Result = Status::ComputationFailed;
    }
  }

  TopoDS_Shape Shape;
  std::array<double, 16> Placement{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
};
}

namespace F3DOCCTShapeDistance
{
void AttachShape(vtkPolyData* polydata, const TopoDS_Shape& shape, const double placement[16])
{
  if (!polydata)
  {
    return;
  }
  vtkNew<vtkTypeUInt64Array> marker;
  marker->SetName(MarkerArrayName);
  marker->SetNumberOfComponents(1);
  marker->SetNumberOfTuples(1);
  marker->SetValue(0, 0);
  vtkNew<vtkF3DOCCTShapeDistanceCommand> command;
  command->SetShape(shape, placement);
  const unsigned long tag = marker->AddObserver(CommandEventId, command.GetPointer());
  marker->SetValue(0, static_cast<vtkTypeUInt64>(tag));
  polydata->GetFieldData()->AddArray(marker);
}
}
