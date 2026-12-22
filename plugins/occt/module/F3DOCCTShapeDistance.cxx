#include "F3DOCCTShapeDistance.h"
#include "F3DOCCTSWBRep.h"

#include "F3DOCCTDistanceProtocol.h"

#include <vtkCommand.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkTypeUInt64Array.h>

#include <BRepAdaptor_Curve.hxx>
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
#include <ElCLib.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Circ.hxx>
#include <gp_Dir.hxx>
#include <gp_Mat.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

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

bool FinitePoint(const gp_Pnt& p)
{
  return std::isfinite(p.X()) && std::isfinite(p.Y()) && std::isfinite(p.Z());
}

enum class SnapCacheState
{
  NotBuilt,
  Ready,
  TooComplex,
  Failed
};

struct SnapEdgeData
{
  enum class Type
  {
    Line,
    Arc,
    Circle
  };
  Type Kind = Type::Line;
  gp_Pnt Start{};
  gp_Pnt End{};
  gp_Pnt Mid{};
  bool HasVertices = false;
  bool HasMid = false;
  gp_Circ Circle{};
  double First = 0.0;
  double Last = 0.0;
  bool FullCircle = false;
};

bool FiniteCircle(const gp_Circ& circle)
{
  const gp_Pnt& center = circle.Location();
  const gp_Dir axis = circle.Axis().Direction();
  const double radius = circle.Radius();
  return FinitePoint(center) && std::isfinite(radius) && radius > 0.0 && std::isfinite(axis.X()) &&
    std::isfinite(axis.Y()) && std::isfinite(axis.Z());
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
    this->ResetSnapCache();
    std::copy(placement, placement + 16, this->Placement.begin());
  }

  void SetBrep(const char* data, std::size_t size, const double placement[16])
  {
    this->Shape.Nullify();
    this->LazyBrep = true;
    this->BrepAttempted = false;
    this->Brep.assign(data, size);
    this->ResetSnapCache();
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
    if (eventId == SnapCommandEventId)
    {
      auto& request = *static_cast<Request*>(callData);
      request.Result = Status::UnsupportedData;
      request.SnapResult = SnapKind::None;
      request.SnapPosition = {};
      this->Snap(request);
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
  void ResetSnapCache()
  {
    this->SnapEdges.clear();
    this->SnapCacheStatus = SnapCacheState::NotBuilt;
  }

  void BuildSnapCache()
  {
    this->SnapEdges.clear();
    this->SnapCacheStatus = SnapCacheState::NotBuilt;
    const TopoDS_Shape& shape = this->GetShape();
    if (shape.IsNull())
    {
      this->SnapCacheStatus = SnapCacheState::Failed;
      return;
    }
    try
    {
      TopTools_IndexedMapOfShape uniqueEdges;
      for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next())
      {
        const TopoDS_Shape& current = it.Current();
        if (current.IsNull() || current.ShapeType() != TopAbs_EDGE || uniqueEdges.Contains(current))
        {
          continue;
        }
        if (uniqueEdges.Extent() >= static_cast<int>(MaxSnapEdges))
        {
          this->SnapEdges.clear();
          this->SnapCacheStatus = SnapCacheState::TooComplex;
          return;
        }
        uniqueEdges.Add(current);
      }

      TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
      TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
      const double twoPi = 2.0 * std::acos(-1.0);
      for (int i = 1; i <= uniqueEdges.Extent(); ++i)
      {
        const TopoDS_Shape& shapeEdge = uniqueEdges(i);
        if (shapeEdge.IsNull() || shapeEdge.ShapeType() != TopAbs_EDGE)
        {
          continue;
        }
        const TopoDS_Edge edge = TopoDS::Edge(shapeEdge);
        if (BRep_Tool::Degenerated(edge))
        {
          continue;
        }
        bool seam = false;
        if (edgeFaces.Contains(edge))
        {
          const TopTools_ListOfShape& faces = edgeFaces.FindFromKey(edge);
          for (TopTools_ListIteratorOfListOfShape fit(faces); fit.More(); fit.Next())
          {
            const TopoDS_Shape& faceShape = fit.Value();
            if (!faceShape.IsNull() && faceShape.ShapeType() == TopAbs_FACE &&
              BRep_Tool::IsClosed(edge, TopoDS::Face(faceShape)))
            {
              seam = true;
              break;
            }
          }
        }
        if (seam)
        {
          continue;
        }
        try
        {
          BRepAdaptor_Curve curve(edge);
          const GeomAbs_CurveType type = curve.GetType();
          const double first = curve.FirstParameter();
          const double last = curve.LastParameter();
          if (!std::isfinite(first) || !std::isfinite(last) || !(last > first))
          {
            continue;
          }
          const double span = last - first;
          if (!std::isfinite(span) || !(span > 1e-12))
          {
            continue;
          }
          if (type == GeomAbs_Line)
          {
            const gp_Pnt start = curve.Value(first);
            const gp_Pnt end = curve.Value(last);
            const gp_Pnt mid = curve.Value(first + span * 0.5);
            if (!FinitePoint(start) || !FinitePoint(end) || !FinitePoint(mid) ||
              !(start.Distance(end) > 1e-12))
            {
              continue;
            }
            SnapEdgeData data;
            data.Kind = SnapEdgeData::Type::Line;
            data.Start = start;
            data.End = end;
            data.Mid = mid;
            data.HasVertices = true;
            data.HasMid = true;
            data.First = first;
            data.Last = last;
            this->SnapEdges.push_back(data);
          }
          else if (type == GeomAbs_Circle)
          {
            const gp_Circ circle = curve.Circle();
            if (!FiniteCircle(circle) || !(span <= twoPi + 1e-9))
            {
              continue;
            }
            SnapEdgeData data;
            data.Circle = circle;
            data.First = first;
            data.Last = last;
            if (std::abs(span - twoPi) <= 1e-9)
            {
              data.Kind = SnapEdgeData::Type::Circle;
              data.FullCircle = true;
            }
            else
            {
              const gp_Pnt start = curve.Value(first);
              const gp_Pnt end = curve.Value(last);
              const gp_Pnt mid = curve.Value(first + span * 0.5);
              if (!FinitePoint(start) || !FinitePoint(end) || !FinitePoint(mid) ||
                !(start.Distance(end) > 1e-12))
              {
                continue;
              }
              data.Kind = SnapEdgeData::Type::Arc;
              data.Start = start;
              data.End = end;
              data.Mid = mid;
              data.HasVertices = true;
              data.HasMid = true;
            }
            this->SnapEdges.push_back(data);
          }
        }
        catch (const Standard_Failure&)
        {
          continue;
        }
        catch (...)
        {
          continue;
        }
      }
      this->SnapCacheStatus = SnapCacheState::Ready;
    }
    catch (const Standard_Failure&)
    {
      this->SnapEdges.clear();
      this->SnapCacheStatus = SnapCacheState::Failed;
    }
    catch (...)
    {
      this->SnapEdges.clear();
      this->SnapCacheStatus = SnapCacheState::Failed;
    }
  }

  void Snap(Request& request)
  {
    request.SnapResult = SnapKind::None;
    request.SnapPosition = {};
    if (!std::isfinite(request.SnapPoint[0]) || !std::isfinite(request.SnapPoint[1]) ||
      !std::isfinite(request.SnapPoint[2]) || !std::isfinite(request.SnapRadius) ||
      !(request.SnapRadius > 0.0))
    {
      request.Result = Status::UnsupportedData;
      return;
    }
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
      if (this->SnapCacheStatus == SnapCacheState::NotBuilt)
      {
        this->BuildSnapCache();
      }
      if (this->SnapCacheStatus == SnapCacheState::TooComplex)
      {
        request.Result = Status::ComplexityExceeded;
        return;
      }
      if (this->SnapCacheStatus != SnapCacheState::Ready)
      {
        return;
      }
      gp_Trsf trsf;
      trsf.SetValues(matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5], matrix[6],
        matrix[7], matrix[8], matrix[9], matrix[10], matrix[11]);
      const gp_Trsf inverse = trsf.Inverted();
      const gp_Pnt query = gp_Pnt(request.SnapPoint[0], request.SnapPoint[1], request.SnapPoint[2])
                             .Transformed(inverse);
      if (!FinitePoint(query))
      {
        return;
      }
      const double radius = request.SnapRadius;
      const double radius2 = radius * radius;
      if (!std::isfinite(radius2))
      {
        return;
      }
      struct Candidate
      {
        bool Valid = false;
        double Dist2 = std::numeric_limits<double>::infinity();
        gp_Pnt Point{};
        SnapKind Kind = SnapKind::None;
      };
      Candidate vertexCandidate, midpointCandidate, edgeCandidate;
      auto consider = [&](Candidate& best, const gp_Pnt& point, SnapKind kind)
      {
        if (!FinitePoint(point))
        {
          return;
        }
        const double dx = point.X() - query.X();
        const double dy = point.Y() - query.Y();
        const double dz = point.Z() - query.Z();
        const double dist2 = dx * dx + dy * dy + dz * dz;
        if (!std::isfinite(dist2) || dist2 > radius2)
        {
          return;
        }
        if (!best.Valid || dist2 < best.Dist2)
        {
          best.Valid = true;
          best.Dist2 = dist2;
          best.Point = point;
          best.Kind = kind;
        }
      };

      const double twoPi = 2.0 * std::acos(-1.0);
      const double paramTolerance = 1e-9;
      for (const SnapEdgeData& data : this->SnapEdges)
      {
        if (data.HasVertices)
        {
          consider(vertexCandidate, data.Start, SnapKind::Vertex);
          consider(vertexCandidate, data.End, SnapKind::Vertex);
        }
        if (data.HasMid)
        {
          consider(midpointCandidate, data.Mid, SnapKind::Midpoint);
        }
        if (data.Kind == SnapEdgeData::Type::Line)
        {
          const double sx = data.Start.X(), sy = data.Start.Y(), sz = data.Start.Z();
          const double abx = data.End.X() - sx;
          const double aby = data.End.Y() - sy;
          const double abz = data.End.Z() - sz;
          const double ab2 = abx * abx + aby * aby + abz * abz;
          if (!(ab2 > 0.0) || !std::isfinite(ab2))
          {
            continue;
          }
          double t =
            ((query.X() - sx) * abx + (query.Y() - sy) * aby + (query.Z() - sz) * abz) / ab2;
          t = std::clamp(t, 0.0, 1.0);
          const gp_Pnt projected(sx + abx * t, sy + aby * t, sz + abz * t);
          consider(edgeCandidate, projected, SnapKind::Line);
        }
        else
        {
          const gp_Circ& circle = data.Circle;
          const gp_Pnt center = circle.Location();
          const gp_Dir axis = circle.Axis().Direction();
          const double qx = query.X() - center.X();
          const double qy = query.Y() - center.Y();
          const double qz = query.Z() - center.Z();
          const double along = qx * axis.X() + qy * axis.Y() + qz * axis.Z();
          const double rx = qx - along * axis.X();
          const double ry = qy - along * axis.Y();
          const double rz = qz - along * axis.Z();
          const double radial2 = rx * rx + ry * ry + rz * rz;
          const double circleRadius = circle.Radius();
          const double minRadial2 = std::max(1e-24, circleRadius * circleRadius * 1e-24);
          if (!std::isfinite(radial2) || !(radial2 > minRadial2))
          {
            continue;
          }
          const double scale = circleRadius / std::sqrt(radial2);
          const gp_Pnt projected(
            center.X() + rx * scale, center.Y() + ry * scale, center.Z() + rz * scale);
          if (!FinitePoint(projected))
          {
            continue;
          }
          if (!data.FullCircle)
          {
            const double u = ElCLib::Parameter(circle, projected);
            if (!std::isfinite(u))
            {
              continue;
            }
            const double k = std::floor((u - data.First) / twoPi);
            double t = u - k * twoPi;
            if (t < data.First - paramTolerance)
            {
              t += twoPi;
            }
            if (t < data.First - paramTolerance || t > data.Last + paramTolerance)
            {
              continue;
            }
          }
          consider(edgeCandidate, projected, SnapKind::Arc);
        }
      }

      const Candidate* chosen = vertexCandidate.Valid ? &vertexCandidate
        : midpointCandidate.Valid                     ? &midpointCandidate
        : edgeCandidate.Valid                         ? &edgeCandidate
                                                      : nullptr;
      if (!chosen)
      {
        request.Result = Status::Ok;
        return;
      }
      const gp_Pnt world = chosen->Point.Transformed(trsf);
      if (!FinitePoint(world))
      {
        return;
      }
      request.SnapPosition = { world.X(), world.Y(), world.Z() };
      request.SnapResult = chosen->Kind;
      request.Result = Status::Ok;
    }
    catch (const Standard_Failure&)
    {
      request.SnapResult = SnapKind::None;
      request.SnapPosition = {};
      request.Result = Status::ComputationFailed;
    }
    catch (...)
    {
      request.SnapResult = SnapKind::None;
      request.SnapPosition = {};
      request.Result = Status::ComputationFailed;
    }
  }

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
  std::vector<SnapEdgeData> SnapEdges;
  SnapCacheState SnapCacheStatus = SnapCacheState::NotBuilt;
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
