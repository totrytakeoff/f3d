#include "F3DOCCTShapeDistance.h"
#include "F3DOCCTSWBRep.h"

#include "F3DOCCTDistanceProtocol.h"

#include <vtkCommand.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkTypeUInt64Array.h>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepExtrema_SupportType.hxx>
#include <BRepGProp.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Mat.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <sstream>
#include <string>
#include <utility>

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

enum class ShapeCheck
{
  Ok,
  Invalid,
  TooComplex
};

ShapeCheck CheckSingleClosedSolid(
  const TopoDS_Shape& shape, TopoDS_Solid& solid, std::size_t& faceCount, std::size_t& edgeCount)
{
  faceCount = 0;
  edgeCount = 0;
  if (shape.IsNull())
  {
    return ShapeCheck::Invalid;
  }
  TopExp_Explorer solids(shape, TopAbs_SOLID);
  if (!solids.More())
  {
    return ShapeCheck::Invalid;
  }
  solid = TopoDS::Solid(solids.Current());
  solids.Next();
  if (solids.More() || solid.IsNull())
  {
    return ShapeCheck::Invalid;
  }
  const TopAbs_ShapeEnum outsideTypes[] = { TopAbs_FACE, TopAbs_EDGE, TopAbs_VERTEX };
  for (TopAbs_ShapeEnum type : outsideTypes)
  {
    for (TopExp_Explorer it(shape, type, TopAbs_SOLID); it.More(); it.Next())
    {
      return ShapeCheck::Invalid;
    }
  }

  std::size_t shapeFaces = 0;
  std::size_t solidFaces = 0;
  for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next())
  {
    if (++shapeFaces > MaxInterferenceFaces)
    {
      return ShapeCheck::TooComplex;
    }
  }
  for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next())
  {
    if (++solidFaces > MaxInterferenceFaces)
    {
      return ShapeCheck::TooComplex;
    }
  }
  if (solidFaces == 0 || shapeFaces != solidFaces)
  {
    return ShapeCheck::Invalid;
  }
  for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next())
  {
    if (++edgeCount > MaxInterferenceEdges)
    {
      return ShapeCheck::TooComplex;
    }
  }
  int shells = 0;
  for (TopExp_Explorer it(solid, TopAbs_SHELL); it.More(); it.Next())
  {
    ++shells;
    if (!BRep_Tool::IsClosed(it.Current()))
    {
      return ShapeCheck::Invalid;
    }
  }
  if (shells == 0)
  {
    return ShapeCheck::Invalid;
  }
  BRepCheck_Analyzer check(solid);
  if (!check.IsValid())
  {
    return ShapeCheck::Invalid;
  }
  faceCount = solidFaces;
  return ShapeCheck::Ok;
}

bool SolidVolume(const TopoDS_Shape& shape, double& volume)
{
  GProp_GProps props;
  BRepGProp::VolumeProperties(shape, props);
  const double value = props.Mass();
  if (!std::isfinite(value))
  {
    return false;
  }
  volume = value;
  return true;
}

bool AdaptiveVolumeProperties(const TopoDS_Shape& shape, GProp_GProps& props)
{
  const double err = BRepGProp::VolumeProperties(shape, props, 1e-12, Standard_True, Standard_False);
  return std::isfinite(err) && err >= 0 && err <= 1e-6;
}

bool AdaptiveSurfaceProperties(const TopoDS_Shape& shape, GProp_GProps& props)
{
  const double err = BRepGProp::SurfaceProperties(shape, props, 1e-12, Standard_False);
  return std::isfinite(err) && err >= 0 && err <= 1e-6;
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
    this->LazyBrep = false;
    this->BrepAttempted = false;
    this->Brep.clear();
    std::copy(placement, placement + 16, this->Placement.begin());
  }

  void SetBrep(const char* data, std::size_t size, const double placement[16])
  {
    this->Shape.Nullify();
    this->LazyBrep = true;
    this->BrepAttempted = false;
    this->Brep.assign(data, size);
    std::copy(placement, placement + 16, this->Placement.begin());
  }

  const TopoDS_Shape& GetShape() const
  {
    if (!this->LazyBrep || this->BrepAttempted)
    {
      return this->Shape;
    }
    this->BrepAttempted = true;
    this->Shape.Nullify();
    try
    {
      std::istringstream stream(this->Brep);
      BRep_Builder builder;
      TopoDS_Shape loaded;
      BRepTools::Read(loaded, stream, builder);
      if (!loaded.IsNull())
      {
        this->Shape = loaded;
      }
    }
    catch (const Standard_Failure&)
    {
      this->Shape.Nullify();
    }
    catch (...)
    {
      this->Shape.Nullify();
    }
    std::string().swap(this->Brep);
    return this->Shape;
  }

  void Execute(vtkObject*, unsigned long eventId, void* callData) override
  {
    if (!callData)
    {
      return;
    }
    if (eventId == MassCommandEventId)
    {
      auto& request = *static_cast<Request*>(callData);
      request.Result = Status::UnsupportedData;
      this->MeasureMass(request);
      return;
    }
    if (eventId != CommandEventId && eventId != InterferenceCommandEventId)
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
        const auto& otherShape = *static_cast<const vtkF3DOCCTShapeDistanceCommand*>(other);
        if (eventId == CommandEventId)
        {
          this->Measure(otherShape, request);
        }
        else
        {
          this->Intersect(otherShape, request);
        }
      }
    }
  }

protected:
  vtkF3DOCCTShapeDistanceCommand() = default;
  ~vtkF3DOCCTShapeDistanceCommand() override = default;

private:
  void MeasureMass(Request& request) const
  {
    request.VolumeA = 0.0;
    request.AreaA = 0.0;
    request.CentroidA = {};
    request.InertiaA = {};
    const TopoDS_Shape& shape = this->GetShape();
    if (shape.IsNull())
    {
      request.Result = Status::NoShape;
      return;
    }
    std::array<double, 16> matrix;
    if (!Combine(request.ActorMatrixA, this->Placement, matrix) || !IsRigid(matrix))
    {
      request.Result = Status::UnsupportedTransform;
      return;
    }
    request.Result = Status::ComputationFailed;
    try
    {
      TopoDS_Solid solid;
      std::size_t faces = 0, edges = 0;
      const ShapeCheck check = CheckSingleClosedSolid(shape, solid, faces, edges);
      if (check == ShapeCheck::TooComplex)
      {
        request.Result = Status::ComplexityExceeded;
        return;
      }
      if (check != ShapeCheck::Ok)
      {
        request.Result = Status::InvalidShape;
        return;
      }

      GProp_GProps volumeProps;
      if (!AdaptiveVolumeProperties(solid, volumeProps))
      {
        return;
      }
      const double volume = volumeProps.Mass();
      const gp_Pnt localCenter = volumeProps.CentreOfMass();
      if (!std::isfinite(volume) || !(volume > 0.0) || !std::isfinite(localCenter.X()) ||
        !std::isfinite(localCenter.Y()) || !std::isfinite(localCenter.Z()))
      {
        return;
      }
      GProp_GProps surfaceProps;
      if (!AdaptiveSurfaceProperties(solid, surfaceProps))
      {
        return;
      }
      const double area = surfaceProps.Mass();
      if (!std::isfinite(area) || !(area > 0.0))
      {
        return;
      }

      const gp_Mat localInertiaMat = volumeProps.MatrixOfInertia();
      double localInertia[3][3];
      for (int i = 0; i < 3; ++i)
      {
        for (int j = 0; j < 3; ++j)
        {
          localInertia[i][j] = localInertiaMat.Value(i + 1, j + 1);
          if (!std::isfinite(localInertia[i][j]))
          {
            return;
          }
        }
      }
      double rotation[3][3];
      for (int i = 0; i < 3; ++i)
      {
        for (int j = 0; j < 3; ++j)
        {
          rotation[i][j] = matrix[4 * i + j];
        }
      }
      const double localCenterArray[3] = { localCenter.X(), localCenter.Y(), localCenter.Z() };
      double worldCenter[3];
      for (int i = 0; i < 3; ++i)
      {
        double sum = matrix[4 * i + 3];
        for (int j = 0; j < 3; ++j)
        {
          sum += rotation[i][j] * localCenterArray[j];
        }
        if (!std::isfinite(sum))
        {
          return;
        }
        worldCenter[i] = sum;
      }
      double worldInertia[3][3];
      for (int i = 0; i < 3; ++i)
      {
        for (int j = 0; j < 3; ++j)
        {
          double sum = 0.0;
          for (int k = 0; k < 3; ++k)
          {
            for (int l = 0; l < 3; ++l)
            {
              sum += rotation[i][k] * localInertia[k][l] * rotation[j][l];
            }
          }
          if (!std::isfinite(sum))
          {
            return;
          }
          worldInertia[i][j] = sum;
        }
      }

      request.VolumeA = volume;
      request.AreaA = area;
      request.CentroidA = { worldCenter[0], worldCenter[1], worldCenter[2] };
      request.InertiaA = { worldInertia[0][0], worldInertia[1][1], worldInertia[2][2],
        worldInertia[0][1], worldInertia[0][2], worldInertia[1][2] };
      request.Result = Status::Ok;
    }
    catch (const Standard_Failure&)
    {
      request.Result = Status::ComputationFailed;
    }
  }

  void Measure(const vtkF3DOCCTShapeDistanceCommand& other, Request& request) const
  {
    const TopoDS_Shape& shapeA = this->GetShape();
    const TopoDS_Shape& shapeB = other.GetShape();
    if (shapeA.IsNull() || shapeB.IsNull())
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
      if (!BuildFaceCompound(shapeA, trsfA, facesA) || !BuildFaceCompound(shapeB, trsfB, facesB))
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

  void Intersect(const vtkF3DOCCTShapeDistanceCommand& other, Request& request) const
  {
    request.CommonVolume = 0.0;
    request.VolumeA = 0.0;
    request.VolumeB = 0.0;
    request.VolumeTolerance = 0.0;
    const TopoDS_Shape& shapeA = this->GetShape();
    const TopoDS_Shape& shapeB = other.GetShape();
    if (shapeA.IsNull() || shapeB.IsNull())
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
      TopoDS_Solid solidA, solidB;
      std::size_t facesA = 0, edgesA = 0, facesB = 0, edgesB = 0;
      const ShapeCheck checkA = CheckSingleClosedSolid(shapeA, solidA, facesA, edgesA);
      const ShapeCheck checkB = CheckSingleClosedSolid(shapeB, solidB, facesB, edgesB);
      if (checkA == ShapeCheck::TooComplex || checkB == ShapeCheck::TooComplex ||
        facesA + facesB > MaxInterferenceFaces || edgesA + edgesB > MaxInterferenceEdges)
      {
        request.Result = Status::ComplexityExceeded;
        return;
      }
      if (checkA != ShapeCheck::Ok || checkB != ShapeCheck::Ok)
      {
        request.Result = Status::InvalidShape;
        return;
      }

      gp_Trsf trsfA, trsfB;
      trsfA.SetValues(matrixA[0], matrixA[1], matrixA[2], matrixA[3], matrixA[4], matrixA[5],
        matrixA[6], matrixA[7], matrixA[8], matrixA[9], matrixA[10], matrixA[11]);
      trsfB.SetValues(matrixB[0], matrixB[1], matrixB[2], matrixB[3], matrixB[4], matrixB[5],
        matrixB[6], matrixB[7], matrixB[8], matrixB[9], matrixB[10], matrixB[11]);
      // Moved returns a located copy; source solids are never modified.
      const TopoDS_Shape copyA = solidA.Moved(TopLoc_Location(trsfA));
      const TopoDS_Shape copyB = solidB.Moved(TopLoc_Location(trsfB));

      double volumeA = 0.0, volumeB = 0.0;
      if (!SolidVolume(solidA, volumeA) || !SolidVolume(solidB, volumeB) || !(volumeA > 0.0) ||
        !(volumeB > 0.0))
      {
        request.Result = Status::InvalidShape;
        return;
      }
      request.VolumeA = volumeA;
      request.VolumeB = volumeB;
      const double tolerance =
        std::max(Tolerance * Tolerance * Tolerance, 1e-12 * std::min(volumeA, volumeB));
      request.VolumeTolerance = tolerance;

      Bnd_Box boxA, boxB;
      BRepBndLib::Add(copyA, boxA);
      BRepBndLib::Add(copyB, boxB);
      if (boxA.IsVoid() || boxB.IsVoid())
      {
        request.Result = Status::ComputationFailed;
        return;
      }
      if (boxA.Distance(boxB) > Tolerance)
      {
        request.CommonVolume = 0.0;
        request.Result = Status::Ok;
        return;
      }

      BRepAlgoAPI_Common common;
      common.SetNonDestructive(true);
      TopTools_ListOfShape arguments;
      arguments.Append(copyA);
      TopTools_ListOfShape tools;
      tools.Append(copyB);
      common.SetArguments(arguments);
      common.SetTools(tools);
      common.Build();
      if (!common.IsDone() || common.HasErrors() || common.HasWarnings())
      {
        request.Result = Status::ComputationFailed;
        return;
      }
      const TopoDS_Shape& resultShape = common.Shape();
      if (resultShape.IsNull())
      {
        request.Result = Status::ComputationFailed;
        return;
      }
      BRepCheck_Analyzer resultCheck(resultShape);
      if (!resultCheck.IsValid())
      {
        request.Result = Status::ComputationFailed;
        return;
      }
      double commonVolume = 0.0;
      for (TopExp_Explorer it(resultShape, TopAbs_SOLID); it.More(); it.Next())
      {
        double volume = 0.0;
        if (!SolidVolume(it.Current(), volume) || !(volume > 0.0))
        {
          request.Result = Status::ComputationFailed;
          return;
        }
        commonVolume += volume;
        if (!std::isfinite(commonVolume))
        {
          request.Result = Status::ComputationFailed;
          return;
        }
      }
      if (commonVolume <= tolerance)
      {
        request.CommonVolume = 0.0;
      }
      else
      {
        const double smaller = std::min(volumeA, volumeB);
        if (commonVolume > smaller + tolerance)
        {
          request.Result = Status::ComputationFailed;
          return;
        }
        if (commonVolume > smaller)
        {
          commonVolume = smaller;
        }
        request.CommonVolume = commonVolume;
      }
      request.Result = Status::Ok;
    }
    catch (const Standard_Failure&)
    {
      request.Result = Status::ComputationFailed;
    }
  }

  mutable TopoDS_Shape Shape;
  bool LazyBrep = false;
  mutable bool BrepAttempted = false;
  mutable std::string Brep;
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

bool AttachBrep(
  vtkPolyData* polydata, const char* data, std::size_t size, const double placement[16])
{
  if (!polydata || !data || size == 0 || !placement)
  {
    return false;
  }
  vtkNew<vtkTypeUInt64Array> marker;
  marker->SetName(MarkerArrayName);
  marker->SetNumberOfComponents(1);
  marker->SetNumberOfTuples(1);
  marker->SetValue(0, 0);
  vtkNew<vtkF3DOCCTShapeDistanceCommand> command;
  command->SetBrep(data, size, placement);
  const unsigned long tag = marker->AddObserver(CommandEventId, command.GetPointer());
  marker->SetValue(0, static_cast<vtkTypeUInt64>(tag));
  polydata->GetFieldData()->AddArray(marker);
  return true;
}
}
