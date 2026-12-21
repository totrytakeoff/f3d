#include "vtkF3DRenderer.h"

#include "vtkF3DMetaImporter.h"

#include <vtkActor.h>
#include <vtkActorCollection.h>
#include <vtkCellArray.h>
#include <vtkCleanPolyData.h>
#include <vtkContourTriangulator.h>
#include <vtkCutter.h>
#include <vtkMatrix4x4.h>
#include <vtkPlane.h>
#include <vtkPlaneCollection.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{
constexpr vtkIdType MaxCapSourceCells = 4000000;
constexpr std::size_t MaxCapContourPoints = 200000;
constexpr std::size_t MaxCapTriangles = 250000;
constexpr std::size_t MaxCapContainedTests = 2000;

struct ClipInstance
{
  vtkActor* Actor = nullptr;
  vtkPolyData* Data = nullptr;
  std::array<double, 16> Matrix{};
};

void GatherVisibleInstances(vtkF3DMetaImporter* importer, std::vector<ClipInstance>& out)
{
  out.clear();
  if (!importer)
  {
    return;
  }

  std::unordered_map<vtkActor*, vtkActor*> coloringActors;
  for (const auto& coloring : importer->GetColoringActorsAndMappers())
  {
    if (coloring.OriginalActor && coloring.Actor)
    {
      coloringActors[coloring.OriginalActor] = coloring.Actor;
    }
  }

  std::unordered_set<vtkActor*> seen;
  for (int i = 0; i < importer->GetImporterInfoCount(); ++i)
  {
    const auto& info = importer->GetImporterInfo(i);
    vtkActorCollection* actors = info.Importer ? info.Importer->GetImportedActors() : nullptr;
    if (!actors)
    {
      continue;
    }

    actors->InitTraversal();
    while (vtkActor* actor = actors->GetNextActor())
    {
      vtkActor* display = nullptr;
      if (actor->GetVisibility())
      {
        display = actor;
      }
      else
      {
        auto it = coloringActors.find(actor);
        if (it != coloringActors.end() && it->second && it->second->GetVisibility())
        {
          display = it->second;
        }
      }
      if (!display || !seen.insert(display).second)
      {
        continue;
      }

      auto* mapper = vtkPolyDataMapper::SafeDownCast(display->GetMapper());
      if (!mapper)
      {
        continue;
      }
      vtkPolyData* data = mapper->GetInput();
      if (!data || data->GetNumberOfCells() == 0)
      {
        continue;
      }
      vtkMatrix4x4* matrix = display->GetMatrix();
      if (!matrix)
      {
        continue;
      }

      ClipInstance instance;
      instance.Actor = display;
      instance.Data = data;
      bool finite = true;
      for (int r = 0; r < 4; ++r)
      {
        for (int c = 0; c < 4; ++c)
        {
          const double value = matrix->Element[r][c];
          finite = finite && std::isfinite(value);
          instance.Matrix[static_cast<std::size_t>(r * 4 + c)] = value;
        }
      }
      if (!finite)
      {
        continue;
      }
      out.push_back(instance);
    }
  }

  std::sort(out.begin(), out.end(),
    [](const ClipInstance& a, const ClipInstance& b)
    {
      const auto pa = reinterpret_cast<std::uintptr_t>(a.Actor);
      const auto pb = reinterpret_cast<std::uintptr_t>(b.Actor);
      if (pa != pb)
      {
        return pa < pb;
      }
      return reinterpret_cast<std::uintptr_t>(a.Data) < reinterpret_cast<std::uintptr_t>(b.Data);
    });
}

bool MakePlaneBasis(const double rawNormal[3], double normal[3], double u[3], double v[3])
{
  const double len = std::sqrt(
    rawNormal[0] * rawNormal[0] + rawNormal[1] * rawNormal[1] + rawNormal[2] * rawNormal[2]);
  if (!(len > 1e-12) || !std::isfinite(len))
  {
    return false;
  }
  normal[0] = rawNormal[0] / len;
  normal[1] = rawNormal[1] / len;
  normal[2] = rawNormal[2] / len;

  double ref[3] = { 0.0, 0.0, 0.0 };
  if (std::abs(normal[0]) <= std::abs(normal[1]) && std::abs(normal[0]) <= std::abs(normal[2]))
  {
    ref[0] = 1.0;
  }
  else if (std::abs(normal[1]) <= std::abs(normal[2]))
  {
    ref[1] = 1.0;
  }
  else
  {
    ref[2] = 1.0;
  }

  u[0] = ref[1] * normal[2] - ref[2] * normal[1];
  u[1] = ref[2] * normal[0] - ref[0] * normal[2];
  u[2] = ref[0] * normal[1] - ref[1] * normal[0];
  const double ulen = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
  if (!(ulen > 1e-12))
  {
    return false;
  }
  u[0] /= ulen;
  u[1] /= ulen;
  u[2] /= ulen;

  v[0] = normal[1] * u[2] - normal[2] * u[1];
  v[1] = normal[2] * u[0] - normal[0] * u[2];
  v[2] = normal[0] * u[1] - normal[1] * u[0];
  return true;
}

bool PlaneIntersectsBounds(const double origin[3], const double normal[3], const double bounds[6])
{
  if (bounds[0] > bounds[1] || bounds[2] > bounds[3] || bounds[4] > bounds[5])
  {
    return false;
  }
  const double dx = bounds[1] - bounds[0];
  const double dy = bounds[3] - bounds[2];
  const double dz = bounds[5] - bounds[4];
  const double diag = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (!(diag > 0.0) || !std::isfinite(diag))
  {
    return false;
  }
  double minDist = std::numeric_limits<double>::infinity();
  double maxDist = -std::numeric_limits<double>::infinity();
  for (int ix = 0; ix < 2; ++ix)
  {
    for (int iy = 0; iy < 2; ++iy)
    {
      for (int iz = 0; iz < 2; ++iz)
      {
        const double px = bounds[ix] - origin[0];
        const double py = bounds[2 + iy] - origin[1];
        const double pz = bounds[4 + iz] - origin[2];
        const double dist = px * normal[0] + py * normal[1] + pz * normal[2];
        minDist = std::min(minDist, dist);
        maxDist = std::max(maxDist, dist);
      }
    }
  }
  const double epsilon = diag * 1e-9;
  return !(minDist > epsilon || maxDist < -epsilon);
}

struct Loop2D
{
  std::vector<std::array<double, 2>> Points;
  double Area = 0.0;
  double MinX = 0.0;
  double MaxX = 0.0;
  double MinY = 0.0;
  double MaxY = 0.0;
};

bool PointInPolygon(
  const std::array<double, 2>& point, const std::vector<std::array<double, 2>>& polygon)
{
  bool inside = false;
  const std::size_t n = polygon.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++)
  {
    const auto& a = polygon[i];
    const auto& b = polygon[j];
    if (((a[1] > point[1]) != (b[1] > point[1])) &&
      (point[0] < (b[0] - a[0]) * (point[1] - a[1]) / (b[1] - a[1]) + a[0]))
    {
      inside = !inside;
    }
  }
  return inside;
}

void AppendLoopsFromInstance(const ClipInstance& instance, const double origin[3],
  const double normal[3], const double u[3], const double v[3], const double weldTolerance,
  std::vector<Loop2D>& loops, bool& limitReached)
{
  vtkNew<vtkPoints> worldPoints;
  worldPoints->SetDataTypeToDouble();
  worldPoints->SetNumberOfPoints(instance.Data->GetNumberOfPoints());
  for (vtkIdType i = 0; i < instance.Data->GetNumberOfPoints(); ++i)
  {
    double xyzw[4] = { 0.0, 0.0, 0.0, 1.0 };
    instance.Data->GetPoint(i, xyzw);
    double transformed[4];
    vtkMatrix4x4::MultiplyPoint(instance.Matrix.data(), xyzw, transformed);
    worldPoints->SetPoint(i, transformed[0], transformed[1], transformed[2]);
  }

  vtkNew<vtkPolyData> worldData;
  worldData->ShallowCopy(instance.Data);
  worldData->SetPoints(worldPoints);

  vtkNew<vtkPlane> plane;
  plane->SetOrigin(origin[0], origin[1], origin[2]);
  plane->SetNormal(normal[0], normal[1], normal[2]);

  vtkNew<vtkCutter> cutter;
  cutter->SetCutFunction(plane);
  cutter->SetInputData(worldData);
  cutter->Update();
  vtkPolyData* cut = cutter->GetOutput();
  if (!cut || !cut->GetLines() || cut->GetLines()->GetNumberOfCells() == 0)
  {
    return;
  }

  vtkNew<vtkCleanPolyData> clean;
  clean->SetInputData(cut);
  clean->PointMergingOn();
  clean->SetToleranceIsAbsolute(true);
  clean->SetAbsoluteTolerance(weldTolerance);
  clean->ConvertLinesToPointsOff();
  clean->ConvertPolysToLinesOff();
  clean->ConvertStripsToPolysOff();
  clean->Update();
  vtkPolyData* welded = clean->GetOutput();
  if (!welded || !welded->GetLines() || welded->GetLines()->GetNumberOfCells() == 0)
  {
    return;
  }

  struct Edge
  {
    vtkIdType A;
    vtkIdType B;
  };
  std::vector<Edge> edges;
  std::set<std::pair<vtkIdType, vtkIdType>> seenEdges;
  vtkCellArray* lines = welded->GetLines();
  lines->InitTraversal();
  vtkIdType npts = 0;
  const vtkIdType* ids = nullptr;
  while (lines->GetNextCell(npts, ids))
  {
    for (vtkIdType k = 0; k + 1 < npts; ++k)
    {
      const vtkIdType a = ids[k];
      const vtkIdType b = ids[k + 1];
      if (a == b)
      {
        continue;
      }
      const auto key = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
      if (seenEdges.insert(key).second)
      {
        edges.push_back({ a, b });
      }
    }
  }
  if (edges.size() < 3)
  {
    return;
  }

  std::unordered_map<vtkIdType, std::vector<std::size_t>> adjacency;
  for (std::size_t i = 0; i < edges.size(); ++i)
  {
    adjacency[edges[i].A].push_back(i);
    adjacency[edges[i].B].push_back(i);
  }

  std::vector<int> edgeComponent(edges.size(), -1);
  int componentId = 0;
  for (std::size_t firstEdge = 0; firstEdge < edges.size(); ++firstEdge)
  {
    if (edgeComponent[firstEdge] != -1)
    {
      continue;
    }
    std::vector<std::size_t> componentEdges;
    std::unordered_set<vtkIdType> componentVertices;
    std::vector<vtkIdType> stack;
    edgeComponent[firstEdge] = componentId;
    componentEdges.push_back(firstEdge);
    componentVertices.insert(edges[firstEdge].A);
    componentVertices.insert(edges[firstEdge].B);
    stack.push_back(edges[firstEdge].A);
    stack.push_back(edges[firstEdge].B);
    while (!stack.empty())
    {
      const vtkIdType v = stack.back();
      stack.pop_back();
      auto it = adjacency.find(v);
      if (it == adjacency.end())
      {
        continue;
      }
      for (std::size_t ei : it->second)
      {
        if (edgeComponent[ei] != -1)
        {
          continue;
        }
        edgeComponent[ei] = componentId;
        componentEdges.push_back(ei);
        const vtkIdType other = edges[ei].A == v ? edges[ei].B : edges[ei].A;
        if (componentVertices.insert(other).second)
        {
          stack.push_back(other);
        }
      }
    }

    bool closed = componentEdges.size() >= 3;
    for (vtkIdType v : componentVertices)
    {
      auto it = adjacency.find(v);
      if (it == adjacency.end() || it->second.size() != 2)
      {
        closed = false;
        break;
      }
    }
    if (!closed)
    {
      ++componentId;
      continue;
    }

    const std::size_t startEdge = componentEdges.front();
    const vtkIdType startVertex = edges[startEdge].A;
    vtkIdType currentVertex = edges[startEdge].B;
    std::vector<vtkIdType> loopIds;
    loopIds.reserve(componentEdges.size());
    loopIds.push_back(startVertex);
    std::unordered_set<std::size_t> usedEdges;
    usedEdges.insert(startEdge);
    bool traceOk = true;
    while (currentVertex != startVertex)
    {
      loopIds.push_back(currentVertex);
      std::size_t nextEdge = std::numeric_limits<std::size_t>::max();
      auto it = adjacency.find(currentVertex);
      if (it != adjacency.end())
      {
        for (std::size_t ei : it->second)
        {
          if (usedEdges.find(ei) == usedEdges.end())
          {
            nextEdge = ei;
            break;
          }
        }
      }
      if (nextEdge == std::numeric_limits<std::size_t>::max())
      {
        traceOk = false;
        break;
      }
      usedEdges.insert(nextEdge);
      currentVertex = edges[nextEdge].A == currentVertex ? edges[nextEdge].B : edges[nextEdge].A;
      if (loopIds.size() > componentEdges.size() + 1)
      {
        traceOk = false;
        break;
      }
    }
    if (!traceOk || currentVertex != startVertex || loopIds.size() < 3 ||
      usedEdges.size() != componentEdges.size())
    {
      ++componentId;
      continue;
    }

    if (loops.size() >= MaxCapContainedTests || loopIds.size() > MaxCapContourPoints)
    {
      limitReached = true;
      return;
    }

    Loop2D loop;
    loop.Points.reserve(loopIds.size());
    double minX = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    for (vtkIdType id : loopIds)
    {
      double p[3];
      welded->GetPoint(id, p);
      const double px = p[0] - origin[0];
      const double py = p[1] - origin[1];
      const double pz = p[2] - origin[2];
      const double x = px * u[0] + py * u[1] + pz * u[2];
      const double y = px * v[0] + py * v[1] + pz * v[2];
      const std::array<double, 2> pt = { x, y };
      if (!loop.Points.empty() && loop.Points.back() == pt)
      {
        continue;
      }
      loop.Points.push_back(pt);
      minX = std::min(minX, x);
      maxX = std::max(maxX, x);
      minY = std::min(minY, y);
      maxY = std::max(maxY, y);
    }
    if (loop.Points.size() >= 2 && loop.Points.front() == loop.Points.back())
    {
      loop.Points.pop_back();
    }
    if (loop.Points.size() < 3)
    {
      ++componentId;
      continue;
    }
    const double extentX = maxX - minX;
    const double extentY = maxY - minY;
    const double diag2 = std::sqrt(extentX * extentX + extentY * extentY);
    if (!(diag2 > 1e-12))
    {
      ++componentId;
      continue;
    }
    double area = 0.0;
    for (std::size_t i = 0; i < loop.Points.size(); ++i)
    {
      const auto& a = loop.Points[i];
      const auto& b = loop.Points[(i + 1) % loop.Points.size()];
      area += a[0] * b[1] - b[0] * a[1];
    }
    area *= 0.5;
    if (std::abs(area) < 1e-12 * diag2 * diag2)
    {
      ++componentId;
      continue;
    }
    loop.Area = area;
    loop.MinX = minX;
    loop.MaxX = maxX;
    loop.MinY = minY;
    loop.MaxY = maxY;
    loops.push_back(std::move(loop));
    ++componentId;
  }
}

vtkSmartPointer<vtkPolyData> BuildCapForPlane(
  const std::vector<ClipInstance>& instances, const double rawOrigin[3], const double rawNormal[3])
{
  double normal[3], u[3], v[3];
  if (!MakePlaneBasis(rawNormal, normal, u, v))
  {
    return nullptr;
  }
  const double origin[3] = { rawOrigin[0], rawOrigin[1], rawOrigin[2] };

  auto triangulateLoops = [&](const std::vector<Loop2D>& loops) -> vtkSmartPointer<vtkPolyData>
  {
    const std::size_t loopCount = loops.size();
    std::vector<int> depths(loopCount, 0);
    const bool checksContainment = loopCount <= MaxCapContainedTests;
    if (checksContainment && loopCount > 1)
    {
      for (std::size_t i = 0; i < loopCount; ++i)
      {
        const auto& testPoint = loops[i].Points.front();
        for (std::size_t j = 0; j < loopCount; ++j)
        {
          if (i == j || std::abs(loops[j].Area) <= std::abs(loops[i].Area))
          {
            continue;
          }
          if (testPoint[0] < loops[j].MinX || testPoint[0] > loops[j].MaxX ||
            testPoint[1] < loops[j].MinY || testPoint[1] > loops[j].MaxY)
          {
            continue;
          }
          if (PointInPolygon(testPoint, loops[j].Points))
          {
            ++depths[i];
          }
        }
      }
    }

    std::size_t totalPoints = 0;
    for (const auto& loop : loops)
    {
      totalPoints += loop.Points.size();
    }
    if (totalPoints > MaxCapContourPoints)
    {
      return nullptr;
    }

    vtkNew<vtkPoints> contourPoints;
    contourPoints->SetDataTypeToDouble();
    contourPoints->SetNumberOfPoints(static_cast<vtkIdType>(totalPoints));
    vtkNew<vtkCellArray> contourLines;
    vtkIdType pointOffset = 0;
    for (std::size_t i = 0; i < loopCount; ++i)
    {
      const bool wantPositive = (depths[i] % 2) == 0;
      const bool isPositive = loops[i].Area > 0.0;
      const auto& loopPoints = loops[i].Points;
      for (std::size_t k = 0; k < loopPoints.size(); ++k)
      {
        const std::size_t sourceIndex =
          isPositive == wantPositive ? k : (loopPoints.size() - k) % loopPoints.size();
        const auto& p = loopPoints[sourceIndex];
        contourPoints->SetPoint(pointOffset + static_cast<vtkIdType>(k), p[0], p[1], 0.0);
      }
      for (std::size_t k = 0; k < loopPoints.size(); ++k)
      {
        const vtkIdType a = pointOffset + static_cast<vtkIdType>(k);
        const vtkIdType b = pointOffset + static_cast<vtkIdType>((k + 1) % loopPoints.size());
        const vtkIdType segment[2] = { a, b };
        contourLines->InsertNextCell(2, segment);
      }
      pointOffset += static_cast<vtkIdType>(loopPoints.size());
    }

    vtkNew<vtkPolyData> contourPolyData;
    contourPolyData->SetPoints(contourPoints);
    contourPolyData->SetLines(contourLines);

    vtkNew<vtkContourTriangulator> triangulator;
    triangulator->SetInputData(contourPolyData);
    triangulator->TriangulationErrorDisplayOff();
    triangulator->Update();
    if (triangulator->GetTriangulationError())
    {
      return nullptr;
    }
    vtkPolyData* triangulated = triangulator->GetOutput();
    if (!triangulated || !triangulated->GetPolys() ||
      triangulated->GetPolys()->GetNumberOfCells() == 0)
    {
      return nullptr;
    }

    vtkNew<vtkPoints> outputPoints;
    outputPoints->SetDataTypeToDouble();
    const vtkIdType outputPointCount = triangulated->GetNumberOfPoints();
    outputPoints->SetNumberOfPoints(outputPointCount);
    for (vtkIdType i = 0; i < outputPointCount; ++i)
    {
      double p[3];
      triangulated->GetPoint(i, p);
      const double x = origin[0] + p[0] * u[0] + p[1] * v[0] + p[2] * normal[0];
      const double y = origin[1] + p[0] * u[1] + p[1] * v[1] + p[2] * normal[1];
      const double z = origin[2] + p[0] * u[2] + p[1] * v[2] + p[2] * normal[2];
      outputPoints->SetPoint(i, x, y, z);
    }

    vtkNew<vtkCellArray> outputPolys;
    vtkCellArray* sourcePolys = triangulated->GetPolys();
    sourcePolys->InitTraversal();
    vtkIdType npts = 0;
    const vtkIdType* ids = nullptr;
    while (sourcePolys->GetNextCell(npts, ids))
    {
      if (npts < 3)
      {
        continue;
      }
      outputPolys->InsertNextCell(npts, ids);
    }
    if (outputPolys->GetNumberOfCells() == 0)
    {
      return nullptr;
    }

    vtkSmartPointer<vtkPolyData> result = vtkSmartPointer<vtkPolyData>::New();
    result->SetPoints(outputPoints);
    result->SetPolys(outputPolys);
    return result;
  };

  vtkNew<vtkPoints> outputPoints;
  outputPoints->SetDataTypeToDouble();
  vtkNew<vtkCellArray> outputPolys;
  vtkIdType processedCells = 0;
  std::size_t keptTriangles = 0;
  for (const ClipInstance& instance : instances)
  {
    if (!instance.Actor || !instance.Data)
    {
      continue;
    }
    double bounds[6];
    instance.Actor->GetBounds(bounds);
    if (!PlaneIntersectsBounds(origin, normal, bounds))
    {
      continue;
    }
    const vtkIdType cells = instance.Data->GetNumberOfCells();
    if (cells <= 0 || processedCells + cells > MaxCapSourceCells)
    {
      break;
    }
    processedCells += cells;

    const double dx = bounds[1] - bounds[0];
    const double dy = bounds[3] - bounds[2];
    const double dz = bounds[5] - bounds[4];
    const double diag = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double weldTolerance = std::max(1e-9, diag * 1e-8);

    std::vector<Loop2D> loops;
    bool limitReached = false;
    AppendLoopsFromInstance(instance, origin, normal, u, v, weldTolerance, loops, limitReached);
    if (limitReached || loops.empty())
    {
      continue;
    }

    vtkSmartPointer<vtkPolyData> instanceCap = triangulateLoops(loops);
    if (!instanceCap || !instanceCap->GetPolys() || instanceCap->GetNumberOfPolys() <= 0)
    {
      continue;
    }
    const vtkIdType polyCount = instanceCap->GetNumberOfPolys();
    vtkPoints* instancePoints = instanceCap->GetPoints();
    if (!instancePoints)
    {
      continue;
    }
    if (keptTriangles + static_cast<std::size_t>(polyCount) > MaxCapTriangles ||
      static_cast<std::size_t>(outputPoints->GetNumberOfPoints()) +
          static_cast<std::size_t>(instancePoints->GetNumberOfPoints()) >
        MaxCapContourPoints)
    {
      continue;
    }

    const vtkIdType basePoint = outputPoints->GetNumberOfPoints();
    for (vtkIdType i = 0; i < instancePoints->GetNumberOfPoints(); ++i)
    {
      double p[3];
      instancePoints->GetPoint(i, p);
      outputPoints->InsertNextPoint(p);
    }
    vtkCellArray* instancePolys = instanceCap->GetPolys();
    instancePolys->InitTraversal();
    vtkIdType npts = 0;
    const vtkIdType* ids = nullptr;
    while (instancePolys->GetNextCell(npts, ids))
    {
      outputPolys->InsertNextCell(npts);
      for (vtkIdType k = 0; k < npts; ++k)
      {
        outputPolys->InsertCellPoint(basePoint + ids[k]);
      }
    }
    keptTriangles += static_cast<std::size_t>(polyCount);
  }

  if (keptTriangles == 0)
  {
    return nullptr;
  }

  vtkSmartPointer<vtkPolyData> result = vtkSmartPointer<vtkPolyData>::New();
  result->SetPoints(outputPoints);
  result->SetPolys(outputPolys);
  return result;
}
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ClearClipCaps(bool removeActors)
{
  this->ClipCapValid = false;
  this->ClipCapSig = ClipCapSignature{};
  this->ClipCapPlanes1->RemoveAllItems();
  this->ClipCapPlanes2->RemoveAllItems();

  if (!removeActors)
  {
    if (this->ClipCapActor1)
    {
      this->ClipCapActor1->SetVisibility(false);
    }
    if (this->ClipCapActor2)
    {
      this->ClipCapActor2->SetVisibility(false);
    }
    return;
  }

  if (this->ClipCapActor1)
  {
    this->RemoveActor(this->ClipCapActor1);
    this->ClipCapActor1 = nullptr;
  }
  if (this->ClipCapActor2)
  {
    this->RemoveActor(this->ClipCapActor2);
    this->ClipCapActor2 = nullptr;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateClipCaps()
{
  if (!this->Clip.Enabled || !this->Clip.CapEnabled || !this->Clip.BoundsValid || !this->Importer)
  {
    // Only hide/detach for reuse here, never remove actors: destroying them during
    // a render can leave vtkOpenGLRenderPass::PreRenderProp with a dangling pointer.
    if (this->ClipCapValid)
    {
      this->ClearClipCaps(false);
    }
    return;
  }

  const bool plane2Enabled = this->Clip.Plane2Enabled;

  std::vector<ClipInstance> instances;
  GatherVisibleInstances(this->Importer, instances);

  const double* origin1 = this->ClipPlane->GetOrigin();
  const double* normal1 = this->ClipPlane->GetNormal();
  ClipCapSignature signature;
  signature.Plane1Origin = { origin1[0], origin1[1], origin1[2] };
  signature.Plane1Normal = { normal1[0], normal1[1], normal1[2] };
  signature.Plane2Enabled = plane2Enabled;
  if (plane2Enabled)
  {
    const double* origin2 = this->ClipPlane2->GetOrigin();
    const double* normal2 = this->ClipPlane2->GetNormal();
    signature.Plane2Origin = { origin2[0], origin2[1], origin2[2] };
    signature.Plane2Normal = { normal2[0], normal2[1], normal2[2] };
  }
  signature.Instances.reserve(instances.size());
  for (const ClipInstance& instance : instances)
  {
    ClipCapSignature::Instance entry;
    entry.Actor = instance.Actor;
    entry.Data = instance.Data;
    entry.DataMTime = static_cast<unsigned long long>(instance.Data->GetMTime());
    entry.Matrix = instance.Matrix;
    signature.Instances.push_back(entry);
  }

  if (this->ClipCapValid && signature == this->ClipCapSig)
  {
    return;
  }

  this->ClipCapSig = signature;
  this->ClipCapValid = true;

  vtkSmartPointer<vtkPolyData> cap1 = BuildCapForPlane(instances, origin1, normal1);
  vtkSmartPointer<vtkPolyData> cap2 = plane2Enabled
    ? BuildCapForPlane(instances, this->ClipPlane2->GetOrigin(), this->ClipPlane2->GetNormal())
    : nullptr;

  this->ClipCapPlanes1->RemoveAllItems();
  if (plane2Enabled)
  {
    this->ClipCapPlanes1->AddItem(this->ClipPlane2);
  }
  this->ClipCapPlanes2->RemoveAllItems();
  this->ClipCapPlanes2->AddItem(this->ClipPlane);

  auto ensureCapActor = [this](vtkSmartPointer<vtkActor>& actor) -> vtkActor*
  {
    if (!actor)
    {
      vtkNew<vtkPolyDataMapper> mapper;
      actor = vtkSmartPointer<vtkActor>::New();
      actor->SetMapper(mapper);
      actor->SetPickable(false);
      actor->SetUseBounds(false);
      vtkProperty* property = actor->GetProperty();
      property->SetColor(1.0, 0.45, 0.05);
      property->SetOpacity(1.0);
      property->LightingOff();
      this->AddActor(actor);
    }
    return actor;
  };

  auto applyCap = [&](vtkSmartPointer<vtkActor>& actor, vtkSmartPointer<vtkPolyData> data,
                    vtkPlaneCollection* clippingPlanes)
  {
    if (data && data->GetNumberOfPolys() > 0)
    {
      vtkActor* capActor = ensureCapActor(actor);
      auto* mapper = vtkPolyDataMapper::SafeDownCast(capActor->GetMapper());
      if (mapper)
      {
        mapper->SetInputData(data);
        if (clippingPlanes)
        {
          mapper->SetClippingPlanes(clippingPlanes);
        }
      }
      capActor->SetVisibility(true);
      return;
    }
    if (actor)
    {
      if (auto* mapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper()))
      {
        mapper->RemoveAllClippingPlanes();
        mapper->SetInputData(vtkSmartPointer<vtkPolyData>::New());
      }
      actor->SetVisibility(false);
    }
  };

  applyCap(this->ClipCapActor1, cap1, this->ClipCapPlanes1);
  applyCap(this->ClipCapActor2, cap2, this->ClipCapPlanes2);
}
