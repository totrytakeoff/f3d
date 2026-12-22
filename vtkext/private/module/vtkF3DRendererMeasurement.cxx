#include "vtkF3DRenderer.h"

#include "F3DLocalization.h"
#include "F3DOCCTDistanceProtocol.h"
#include "vtkF3DMetaImporter.h"

#include <vtkActorCollection.h>
#include <vtkCell.h>
#include <vtkCellPicker.h>
#include <vtkCleanPolyData.h>
#include <vtkCommand.h>
#include <vtkDataAssembly.h>
#include <vtkDoubleArray.h>
#include <vtkFeatureEdges.h>
#include <vtkFieldData.h>
#include <vtkGLTFImporter.h>
#include <vtkIdList.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkPlane.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkStaticCellLocator.h>
#include <vtkStripper.h>
#include <vtkTypeUInt64Array.h>
#include <vtkWeakPointer.h>
#include <vtk_nlohmannjson.h>
#include <vtksys/FStream.hxx>

#include VTK_NLOHMANN_JSON(json.hpp)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <set>
#include <string>

using namespace F3DMeasurementTools;

namespace
{
// Generators written by our own SolidWorks converters, whose coordinates are in mm.
// The current native converter and the previous sw_to_gltf script must match exactly.
constexpr char SwConvertGenerator[] = "f3d-clip sw_convert (native OpenSW)";
constexpr char SwLegacyGenerator[] = "sw_to_gltf (f3d-clip)";
constexpr std::size_t MaxGltfMetadataBytes = 64 * 1024;
struct StopGltfParse : std::exception
{
};
// Reads a bounded glTF JSON prefix and stops at the first complete top-level "asset".
bool ReadGltfGenerator(const char* file, std::string& generator)
{
  if (!file || !*file)
  {
    return false;
  }
  vtksys::ifstream input(file, std::ios::binary);
  if (!input)
  {
    return false;
  }
  std::string bytes(MaxGltfMetadataBytes, '\0');
  input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  bytes.resize(static_cast<std::size_t>(input.gcount()));
  if (bytes.starts_with("glTF"))
  {
    if (bytes.size() < 20)
    {
      return false;
    }
    auto readU32 = [&](std::size_t at)
    {
      std::uint32_t value = 0;
      for (int i = 3; i >= 0; --i)
      {
        value = (value << 8) | static_cast<unsigned char>(bytes[at + i]);
      }
      return value;
    };
    if (readU32(4) != 2 || readU32(16) != 0x4E4F534A)
    {
      return false;
    }
    bytes.resize(std::min(bytes.size(), std::size_t(20) + readU32(12)));
    bytes.erase(0, 20); // Skip the GLB header and JSON chunk header.
  }
  bool inAsset = false;
  bool found = false;
  auto onEvent = [&](int depth, nlohmann::json::parse_event_t event, nlohmann::json& parsed)
  {
    if (depth == 1 && event == nlohmann::json::parse_event_t::key)
    {
      inAsset = parsed.is_string() && parsed.get<std::string>() == "asset";
    }
    else if (inAsset && depth == 1 && event == nlohmann::json::parse_event_t::object_end)
    {
      const auto it = parsed.is_object() ? parsed.find("generator") : parsed.end();
      if (it != parsed.end() && it->is_string())
      {
        generator = it->get<std::string>();
        found = true;
      }
      throw StopGltfParse{};
    }
    return true;
  };
  try
  {
    [[maybe_unused]] const auto parsed =
      nlohmann::json::parse(bytes.begin(), bytes.end(), onEvent);
  }
  catch (const StopGltfParse&)
  {
  }
  catch (const nlohmann::json::exception&)
  {
  }
  return found;
}

bool IsSwConvertGltf(const char* file)
{
  std::string generator;
  return ReadGltfGenerator(file, generator) &&
    (generator == SwConvertGenerator || generator == SwLegacyGenerator);
}

Vec TransformMeasurementPoint(vtkActor* actor, const double p[3])
{
  const double local[4] = { p[0], p[1], p[2], 1 };
  double world[4];
  actor->GetMatrix()->MultiplyPoint(local, world);
  return { world[0] / world[3], world[1] / world[3], world[2] / world[3] };
}
Vec ProjectMeasurementPoint(vtkF3DRenderer* ren, const Vec& p)
{
  ren->SetWorldPoint(p[0], p[1], p[2], 1);
  ren->WorldToDisplay();
  const double* d = ren->GetDisplayPoint();
  return { d[0], d[1], d[2] };
}
// World-space length of a pixel span at the depth of a world point,
// or a negative value when the projection cannot be evaluated.
double WorldLengthAtPixel(vtkF3DRenderer* ren, const Vec& point, double pixels)
{
  const Vec display = ProjectMeasurementPoint(ren, point);
  ren->SetDisplayPoint(display[0] + pixels, display[1], display[2]);
  ren->DisplayToWorld();
  double world[4];
  ren->GetWorldPoint(world);
  if (!(world[3] > 1e-7))
  {
    return -1;
  }
  const Vec other{ world[0] / world[3], world[1] / world[3], world[2] / world[3] };
  if (!std::isfinite(other[0]) || !std::isfinite(other[1]) || !std::isfinite(other[2]))
  {
    return -1;
  }
  return Norm(Sub(other, point));
}
Circle SelectRing(vtkF3DRenderer* ren, const std::vector<Circle>& rings, const Vec& hit, int x,
  int y, bool snapOnly = false)
{
  double best = std::numeric_limits<double>::infinity();
  Circle selected;
  // A hidden circle can project onto a nearer surface; limit how far the
  // actual hit can be from the rim in 3D while snapping.
  const double maxWorldDistance =
    snapOnly ? WorldLengthAtPixel(ren, hit, 14) : std::numeric_limits<double>::infinity();
  for (const Circle& circle : rings)
  {
    // Cached rings may include mesh-fitted circles from other measurement tools.
    if (snapOnly && !circle.Analytic)
    {
      continue;
    }
    Vec u = Sub(hit, circle.Center);
    u = Sub(u, Mul(circle.Normal, Dot(u, circle.Normal)));
    if (Norm(u) <= 0)
    {
      continue;
    }
    const Vec rim = Add(circle.Center, Mul(u, circle.Radius / Norm(u)));
    const Vec display = ProjectMeasurementPoint(ren, rim);
    const double distance =
      (display[0] - x) * (display[0] - x) + (display[1] - y) * (display[1] - y);
    const double worldDistance = Norm(Sub(hit, rim));
    // Avoid replacing a CAD edge with the slightly closer fit of that same edge.
    if (selected.Analytic && !circle.Analytic &&
      Norm(Sub(selected.Center, circle.Center)) <= selected.Radius * 1e-5 &&
      std::abs(selected.Radius - circle.Radius) <= selected.Radius * 1e-5 &&
      std::abs(Dot(selected.Normal, circle.Normal)) > 0.999999)
    {
      continue;
    }
    if (display[2] >= 0 && display[2] <= 1 && distance <= 14 * 14 &&
      (!snapOnly || (maxWorldDistance >= 0 && worldDistance <= maxWorldDistance)) &&
      worldDistance < best)
    {
      best = worldDistance;
      selected = circle;
    }
  }
  return selected;
}
std::string ActorName(vtkF3DMetaImporter* importer, vtkActor* actor)
{
  vtkActor* original = actor;
  for (const auto& item : importer->GetColoringActorsAndMappers())
  {
    if (item.Actor == actor)
    {
      original = item.OriginalActor;
      break;
    }
  }
  for (int i = 0; i < importer->GetImporterInfoCount(); ++i)
  {
    const auto& info = importer->GetImporterInfo(i);
    auto* actors = info.Importer->GetImportedActors();
    const int id = actors ? actors->IsItemPresent(original) - 1 : -1;
    if (id < 0)
    {
      continue;
    }
    for (int node : info.DataAssembly->GetChildNodes(0, true))
    {
      if (info.DataAssembly->GetAttributeOrDefault(node, "flat_actor_id", -1) != id)
      {
        continue;
      }
      while (true)
      {
        const int parent = info.DataAssembly->GetParent(node);
        if (parent <= 0 || info.DataAssembly->GetNumberOfChildren(parent) != 1 ||
          !info.DataAssembly->HasAttribute(parent, "label"))
        {
          break;
        }
        node = parent;
      }
      return F3DLocalization::ModelLabel(vtkF3DMetaImporter::GetNodeLabel(info.DataAssembly, node));
    }
    return info.Name;
  }
  return "几何对象";
}
bool FindOCCTShapeCommand(vtkPolyData* data, vtkTypeUInt64Array*& marker, vtkCommand*& command)
{
  marker = nullptr;
  command = nullptr;
  if (!data)
  {
    return false;
  }
  marker = vtkTypeUInt64Array::SafeDownCast(
    data->GetFieldData()->GetArray(F3DOCCTDistanceProtocol::MarkerArrayName));
  if (!marker || marker->GetNumberOfComponents() != 1 || marker->GetNumberOfTuples() != 1)
  {
    return false;
  }
  const vtkTypeUInt64 tag = marker->GetValue(0);
  const unsigned long shortTag = static_cast<unsigned long>(tag);
  if (static_cast<vtkTypeUInt64>(shortTag) != tag)
  {
    return false;
  }
  command = marker->GetCommand(shortTag);
  return command && command->IsA(F3DOCCTDistanceProtocol::CommandClassName);
}
const char* SnapFeatureKindName(F3DOCCTDistanceProtocol::SnapKind kind)
{
  switch (kind)
  {
    case F3DOCCTDistanceProtocol::SnapKind::Vertex:
      return "解析端点";
    case F3DOCCTDistanceProtocol::SnapKind::Midpoint:
      return "解析中点";
    case F3DOCCTDistanceProtocol::SnapKind::Line:
      return "解析直线";
    case F3DOCCTDistanceProtocol::SnapKind::Arc:
      return "解析圆弧";
    default:
      return nullptr;
  }
}
const char* OCCTFallbackReason(F3DOCCTDistanceProtocol::Status status)
{
  switch (status)
  {
    case F3DOCCTDistanceProtocol::Status::NoShape:
      return "缺少 OCCT 解析形体";
    case F3DOCCTDistanceProtocol::Status::UnsupportedData:
      return "OCCT 曲面数据无效";
    case F3DOCCTDistanceProtocol::Status::UnsupportedTransform:
      return "仿射变换奇异或不支持";
    case F3DOCCTDistanceProtocol::Status::ComputationFailed:
      return "OCCT 曲面计算失败";
    default:
      return "OCCT 曲面不可用";
  }
}
}

struct vtkF3DRenderer::MeasurementInternals
{
  Session State;
  bool UnitInitialized = false;
  unsigned long long UnitModelRevision = ~0ULL;
  vtkNew<vtkCellPicker> Picker;
  std::map<vtkDataSet*, vtkSmartPointer<vtkStaticCellLocator>> Locators;
  std::array<vtkWeakPointer<vtkActor>, 2> GapActors;
  struct Geometry
  {
    vtkWeakPointer<vtkPolyData> Data;
    vtkMTimeType DataTime = 0;
    std::array<double, 16> Matrix{};
    std::shared_ptr<Mesh> Surface;
    bool AnalyticRingsBuilt = false;
    bool MeshRingsBuilt = false;
    std::vector<Circle> Rings;
  };
  std::map<vtkActor*, Geometry> Geometries;

  Geometry* GetGeometry(vtkActor* actor, bool needSurface)
  {
    auto* mapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper());
    auto* data = mapper ? mapper->GetInput() : nullptr;
    if (!data)
    {
      return nullptr;
    }
    std::array<double, 16> matrix;
    for (int i = 0; i < 4; ++i)
    {
      for (int j = 0; j < 4; ++j)
      {
        matrix[4 * i + j] = actor->GetMatrix()->GetElement(i, j);
      }
    }
    auto& cached = Geometries[actor];
    if (cached.Data != data || cached.DataTime != data->GetMTime() || cached.Matrix != matrix)
    {
      cached = {};
      cached.Data = data;
      cached.DataTime = data->GetMTime();
      cached.Matrix = matrix;
    }
    if (needSurface && !cached.Surface)
    {
      std::vector<Triangle> triangles;
      vtkNew<vtkIdList> ids;
      vtkNew<vtkPoints> vertices;
      for (vtkIdType id = 0; id < data->GetNumberOfCells(); ++id)
      {
        vtkCell* cell = data->GetCell(id);
        if (cell->GetCellDimension() != 2)
        {
          continue;
        }
        if (cell->GetNumberOfPoints() == 3)
        {
          Triangle triangle;
          for (int k = 0; k < 3; ++k)
          {
            triangle[k] = TransformMeasurementPoint(actor, cell->GetPoints()->GetPoint(k));
          }
          triangles.push_back(triangle);
        }
        else if (cell->Triangulate(0, ids, vertices))
        {
          for (vtkIdType k = 0; k + 2 < vertices->GetNumberOfPoints(); k += 3)
          {
            triangles.push_back({ TransformMeasurementPoint(actor, vertices->GetPoint(k)),
              TransformMeasurementPoint(actor, vertices->GetPoint(k + 1)),
              TransformMeasurementPoint(actor, vertices->GetPoint(k + 2)) });
          }
        }
      }
      cached.Surface = std::make_shared<Mesh>(std::move(triangles));
    }
    return &cached;
  }

  void FindRings(vtkActor* actor, Geometry& geometry, bool analyticOnly = false)
  {
    if (!geometry.AnalyticRingsBuilt)
    {
      geometry.AnalyticRingsBuilt = true;
      if (auto* cad =
            vtkDoubleArray::SafeDownCast(geometry.Data->GetFieldData()->GetArray("F3DOCCTCircles"));
        cad && cad->GetNumberOfComponents() == 9)
      {
        for (vtkIdType i = 0; i < cad->GetNumberOfTuples(); ++i)
        {
          double points[9];
          cad->GetTypedTuple(i, points);
          const Vec center = TransformMeasurementPoint(actor, points);
          const Vec u = Sub(TransformMeasurementPoint(actor, points + 3), center);
          const Vec v = Sub(TransformMeasurementPoint(actor, points + 6), center);
          const double radius = Norm(u);
          const Vec normal = Cross(u, v);
          // A non-uniform transform can turn a circle into an ellipse.
          if (radius > 0 && std::abs(Norm(v) - radius) <= 1e-9 * radius &&
            std::abs(Dot(u, v)) <= 1e-9 * radius * radius && Norm(normal) > 0)
          {
            geometry.Rings.push_back(
              { center, Mul(normal, 1 / Norm(normal)), radius, 0, true, true });
          }
        }
      }
    }
    if (analyticOnly || geometry.MeshRingsBuilt)
    {
      return;
    }
    geometry.MeshRingsBuilt = true;
    vtkNew<vtkCleanPolyData> clean;
    clean->SetInputData(geometry.Data);
    clean->ToleranceIsAbsoluteOn();
    clean->SetAbsoluteTolerance(0);
    vtkNew<vtkFeatureEdges> edges;
    edges->SetInputConnection(clean->GetOutputPort());
    edges->BoundaryEdgesOn();
    edges->FeatureEdgesOn();
    edges->ManifoldEdgesOff();
    edges->NonManifoldEdgesOff();
    edges->SetFeatureAngle(35);
    vtkNew<vtkStripper> strips;
    strips->SetInputConnection(edges->GetOutputPort());
    strips->JoinContiguousSegmentsOn();
    strips->SetMaximumLength(100000);
    strips->Update();
    vtkPolyData* lines = strips->GetOutput();
    for (vtkIdType i = 0; i < lines->GetNumberOfCells(); ++i)
    {
      vtkCell* cell = lines->GetCell(i);
      if (cell->GetNumberOfPoints() < 9)
      {
        continue;
      }
      std::vector<Vec> points;
      for (vtkIdType j = 0; j < cell->GetNumberOfPoints(); ++j)
      {
        points.push_back(TransformMeasurementPoint(actor, cell->GetPoints()->GetPoint(j)));
      }
      if (Norm(Sub(points.front(), points.back())) > 1e-8)
      {
        continue;
      }
      points.pop_back();
      Circle circle = FitCircle(points);
      if (circle.Valid)
      {
        geometry.Rings.push_back(circle);
      }
    }
  }
};

Session& vtkF3DRenderer::GetMeasurement()
{
  if (!this->Measurement)
  {
    this->Measurement = std::make_shared<MeasurementInternals>();
  }
  return this->Measurement->State;
}
void vtkF3DRenderer::ResetMeasurement()
{
  this->Measurement.reset();
}
void vtkF3DRenderer::EnsureMeasurementUnit()
{
  auto& state = this->GetMeasurement();
  if (this->Measurement->UnitModelRevision != this->MassPropertiesModelRevision)
  {
    this->Measurement->UnitModelRevision = this->MassPropertiesModelRevision;
    if (state.InputUnit == Unit::Unknown)
    {
      this->Measurement->UnitInitialized = false;
    }
  }
  if (state.InputUnit != Unit::Unknown)
  {
    this->Measurement->UnitInitialized = true;
    return;
  }
  if (this->Measurement->UnitInitialized || !this->Importer ||
    this->Importer->GetImporterInfoCount() <= 0)
  {
    return;
  }
  this->Measurement->UnitInitialized = true;
  bool allMillimeters = true;
  for (int i = 0; i < this->Importer->GetImporterInfoCount(); ++i)
  {
    const auto& info = this->Importer->GetImporterInfo(i);
    std::string name = info.Name;
    std::transform(
      name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
    bool millimeters =
      name.ends_with(".step") || name.ends_with(".stp") || name.ends_with(".fcstd");
    if (auto* gltf = vtkGLTFImporter::SafeDownCast(info.Importer))
    {
      // This generator is our own exporter, whose numeric coordinates are mm.
      // Generic glTF units remain unknown and can be declared in the panel.
      // VTK does not retain asset.generator, so read it from the file's bounded header.
      millimeters = false;
      if (const char* file = gltf->GetFileName())
      {
        millimeters = IsSwConvertGltf(file);
      }
    }
    allMillimeters = allMillimeters && millimeters;
  }
  if (allMillimeters)
  {
    state.InputUnit = Unit::Millimeter;
    if (state.OutputUnit == Unit::Unknown)
    {
      state.OutputUnit = Unit::Millimeter;
    }
  }
}
void vtkF3DRenderer::MarkMeasurementUnitExplicit()
{
  this->GetMeasurement();
  this->Measurement->UnitModelRevision = this->MassPropertiesModelRevision;
  this->Measurement->UnitInitialized = true;
}
void vtkF3DRenderer::SetMeasuring(bool active)
{
  auto& state = this->GetMeasurement();
  state.Active = active;
  if (active)
  {
    state.PanelVisible = true;
  }
  this->EnsureMeasurementUnit();
}
bool vtkF3DRenderer::GetMeasuring() const
{
  return this->Measurement && this->Measurement->State.Active;
}
void vtkF3DRenderer::SetMeasureMode(Mode mode)
{
  this->GetMeasurement().SetMode(mode);
  this->SetMeasuring(true);
  this->Measurement->GapActors = {};
}
void vtkF3DRenderer::ClearMeasurement()
{
  this->GetMeasurement().Clear();
  this->Measurement->GapActors = {};
}
void vtkF3DRenderer::NewMeasurement()
{
  this->GetMeasurement().NewMeasurement();
  this->Measurement->GapActors = {};
}
void vtkF3DRenderer::UndoMeasurement()
{
  auto& state = this->GetMeasurement();
  state.Undo();
  if (state.Points.size() < 2)
  {
    this->Measurement->GapActors[1] = nullptr;
  }
  if (state.Points.empty())
  {
    this->Measurement->GapActors[0] = nullptr;
  }
}
void vtkF3DRenderer::RestoreMeasurement(std::size_t index)
{
  this->GetMeasurement().Restore(index);
  this->Measurement->GapActors = {};
}
void vtkF3DRenderer::AddMeasureSample(const Sample& point)
{
  this->GetMeasurement().AddPoint(point);
}
void vtkF3DRenderer::AddMeasurePoint(double x, double y, double z)
{
  this->AddMeasureSample({ { x, y, z }, {}, "脚本", "指定坐标" });
}
int vtkF3DRenderer::GetMeasurePointCount() const
{
  return this->Measurement ? static_cast<int>(this->Measurement->State.Points.size()) : 0;
}
double vtkF3DRenderer::GetMeasureDistance() const
{
  return this->Measurement && this->Measurement->State.Value.Valid &&
      this->Measurement->State.Value.HasLength
    ? this->Measurement->State.Value.Length
    : -1;
}
void vtkF3DRenderer::GetMeasurePoint(int index, double point[3]) const
{
  if (!this->Measurement || index < 0 || index >= this->GetMeasurePointCount())
  {
    return;
  }
  const auto& p = this->Measurement->State.Points[index].Position;
  std::copy(p.begin(), p.end(), point);
}

bool vtkF3DRenderer::PickMeasurement(int x, int y)
{
  auto& state = this->GetMeasurement();
  if (!this->Importer)
  {
    return false;
  }
  auto* picker = this->Measurement->Picker.GetPointer();
  picker->InitializePickList();
  picker->PickFromListOn();
  picker->SetTolerance(0.0005);
  // Annotation, grid, selection outlines and clipping widgets are excluded.
  for (const auto& item : this->Importer->GetColoringActorsAndMappers())
  {
    for (vtkActor* model : { item.Actor.GetPointer(), item.OriginalActor })
    {
      if (model->GetVisibility() && model->GetPickable() &&
        model->GetProperty()->GetOpacity() > 0 && this->HasViewProp(model))
      {
        picker->AddPickList(model);
      }
    }
  }
  if (!picker->Pick(x, y, 0, this) || !picker->GetActor() || !picker->GetDataSet())
  {
    state.Value.Message = "鼠标位置没有可拾取的表面";
    return false;
  }
  auto* actor = picker->GetActor();
  auto* data = picker->GetDataSet();
  if (!this->Measurement->Locators.count(data) && data->GetNumberOfCells() > 128)
  {
    vtkNew<vtkStaticCellLocator> locator;
    locator->SetDataSet(data);
    locator->BuildLocator();
    picker->AddLocator(locator);
    this->Measurement->Locators[data] = locator;
  }
  const double* position = picker->GetPickPosition();
  Sample sample{ { position[0], position[1], position[2] }, {}, ActorName(this->Importer, actor),
    "表面" };
  vtkCell* cell = picker->GetCellId() >= 0 ? data->GetCell(picker->GetCellId()) : nullptr;
  if (cell && cell->GetCellDimension() == 2 && cell->GetNumberOfPoints() >= 3)
  {
    const Vec a = TransformMeasurementPoint(actor, cell->GetPoints()->GetPoint(0));
    const Vec b = TransformMeasurementPoint(actor, cell->GetPoints()->GetPoint(1));
    const Vec c = TransformMeasurementPoint(actor, cell->GetPoints()->GetPoint(2));
    sample.Normal = Cross(Sub(b, a), Sub(c, a));
  }
  if (state.Tool == Mode::Rim || state.Tool == Mode::HoleCenterDistance)
  {
    auto* geometry = this->Measurement->GetGeometry(actor, false);
    if (!geometry)
    {
      state.Value.Message = "该对象没有可测量的多边形表面";
      return false;
    }
    this->Measurement->FindRings(actor, *geometry);
    const Circle selected = SelectRing(this, geometry->Rings, sample.Position, x, y);
    if (!selected.Valid)
    {
      state.Value.Message = "此处未识别到闭合圆边，请靠近圆边点选或使用三点定圆";
      return false;
    }
    if (state.Tool == Mode::HoleCenterDistance)
    {
      sample.Position = selected.Center;
      sample.Normal = selected.Normal;
      sample.Kind = selected.Analytic ? "解析圆心" : "圆孔圆心";
      sample.FittedRing = selected;
      state.AddPoint(sample);
      return true;
    }
    state.AddPoint(sample);
    state.Value = {};
    state.Value.Valid = state.Value.HasLength = true;
    state.Value.Ring = selected;
    state.Value.Length = 2 * selected.Radius;
    return true;
  }
  const bool snapForPointToPlane = state.Tool == Mode::PointToPlane &&
    (state.ReplacePoint == 0 || (state.ReplacePoint < 0 && state.Points.size() != 1));
  bool centerSnapped = false;
  if (state.SnapCenter &&
    (state.Tool == Mode::Distance || state.Tool == Mode::Angle || state.Tool == Mode::Circle ||
      snapForPointToPlane))
  {
    if (auto* geometry = this->Measurement->GetGeometry(actor, false))
    {
      this->Measurement->FindRings(actor, *geometry, true);
      const Circle circle = SelectRing(this, geometry->Rings, sample.Position, x, y, true);
      if (circle.Valid && circle.Analytic)
      {
        sample.Position = circle.Center;
        sample.Normal = circle.Normal;
        sample.Kind = "解析圆心";
        sample.FittedRing = circle;
        centerSnapped = true;
      }
    }
  }
  // A visible hit may be within the snap radius of a feature hidden by the section.
  auto retained = [this](const Vec& point)
  {
    auto inside = [&point](vtkPlane* plane)
    {
      return plane->EvaluateFunction(point[0], point[1], point[2]) >=
        -F3DOCCTDistanceProtocol::Tolerance;
    };
    return !this->Clip.Enabled ||
      (inside(this->ClipPlane) && (!this->Clip.Plane2Enabled || inside(this->ClipPlane2)));
  };
  bool featureSnapped = false;
  if (!centerSnapped && state.SnapFeature &&
    (state.Tool == Mode::Distance || state.Tool == Mode::Angle || state.Tool == Mode::Circle ||
      snapForPointToPlane))
  {
    if (auto* geometry = this->Measurement->GetGeometry(actor, false))
    {
      vtkTypeUInt64Array* marker = nullptr;
      vtkCommand* command = nullptr;
      if (FindOCCTShapeCommand(geometry->Data.GetPointer(), marker, command))
      {
        const double snapRadius = WorldLengthAtPixel(this, sample.Position, 8);
        if (snapRadius > 0)
        {
          F3DOCCTDistanceProtocol::Request request;
          request.ActorMatrixA = geometry->Matrix;
          request.SnapPoint = sample.Position;
          request.SnapRadius = snapRadius;
          command->Execute(marker, F3DOCCTDistanceProtocol::SnapCommandEventId, &request);
          if (request.Result == F3DOCCTDistanceProtocol::Status::Ok &&
            request.SnapResult != F3DOCCTDistanceProtocol::SnapKind::None)
          {
            const Vec snapped{ request.SnapPosition[0], request.SnapPosition[1],
              request.SnapPosition[2] };
            const double worldDistance = Norm(Sub(snapped, sample.Position));
            const Vec display = ProjectMeasurementPoint(this, snapped);
            const double dx = display[0] - x;
            const double dy = display[1] - y;
            if (std::isfinite(snapped[0]) && std::isfinite(snapped[1]) &&
              std::isfinite(snapped[2]) && std::isfinite(worldDistance) &&
              worldDistance <= snapRadius * (1.0 + 1e-6) + 1e-9 && std::isfinite(display[0]) &&
              std::isfinite(display[1]) && std::isfinite(display[2]) && display[2] >= 0.0 &&
              display[2] <= 1.0 && dx * dx + dy * dy <= 8.0 * 8.0 && retained(snapped))
            {
              if (const char* kind = SnapFeatureKindName(request.SnapResult))
              {
                sample.Position = snapped;
                sample.Kind = kind;
                featureSnapped = true;
              }
            }
          }
        }
      }
    }
  }
  if (!centerSnapped && !featureSnapped && state.SnapVertices &&
    (state.Tool == Mode::Distance || state.Tool == Mode::Angle || state.Tool == Mode::Circle ||
      snapForPointToPlane) &&
    cell)
  {
    double best = 10 * 10;
    for (vtkIdType i = 0; i < cell->GetNumberOfPoints(); ++i)
    {
      const Vec world = TransformMeasurementPoint(actor, cell->GetPoints()->GetPoint(i));
      const Vec display = ProjectMeasurementPoint(this, world);
      const double distance =
        (display[0] - x) * (display[0] - x) + (display[1] - y) * (display[1] - y);
      if (display[2] >= 0 && display[2] <= 1 && distance <= best && retained(world))
      {
        best = distance;
        sample.Position = world;
        sample.Kind = "网格顶点";
      }
    }
  }
  if (state.Tool == Mode::Gap)
  {
    if (state.ReplacePoint < 0 && state.Points.size() >= 2)
    {
      this->NewMeasurement();
    }
    const int index =
      state.ReplacePoint >= 0 ? state.ReplacePoint : static_cast<int>(state.Points.size());
    if (this->Measurement->GapActors[1 - index] == actor)
    {
      state.Value.Message = "请选择两个不同的几何对象";
      return false;
    }
    this->Measurement->GapActors[index] = actor;
    state.AddPoint(sample);
    if (state.Points.size() == 2)
    {
      auto* a = this->Measurement->GapActors[0].GetPointer();
      auto* b = this->Measurement->GapActors[1].GetPointer();
      if (!a || !b)
      {
        state.Value.Message = "请重新点选两个对象，以重新计算恢复的结果";
        return false;
      }
      auto* ga = this->Measurement->GetGeometry(a, false);
      auto* gb = this->Measurement->GetGeometry(b, false);
      if (!ga || !gb)
      {
        state.Value.Message = "两个对象都需要包含表面几何";
        return false;
      }
      F3DOCCTDistanceProtocol::Request request;
      request.ActorMatrixA = ga->Matrix;
      request.ActorMatrixB = gb->Matrix;
      vtkTypeUInt64Array* markerA = nullptr;
      vtkTypeUInt64Array* markerB = nullptr;
      vtkCommand* commandA = nullptr;
      vtkCommand* commandB = nullptr;
      const bool hasOCCT = FindOCCTShapeCommand(ga->Data, markerA, commandA) &&
        FindOCCTShapeCommand(gb->Data, markerB, commandB);
      if (hasOCCT)
      {
        request.SecondMarker = markerB;
        commandA->Execute(markerA, F3DOCCTDistanceProtocol::CommandEventId, &request);
      }
      if (hasOCCT && request.Result == F3DOCCTDistanceProtocol::Status::Ok)
      {
        state.Value.Valid = state.Value.HasLength = true;
        state.Value.Length = request.Distance;
        state.Value.A = request.PointA;
        state.Value.B = request.PointB;
        state.Value.OCCTSurface = true;
        state.Value.Message = request.Distance == 0
          ? "两 OCCT 曲面接触或相交（算法容差 1e-7 模型单位）"
          : "已计算两个完整 OCCT 曲面的最小距离（算法容差 1e-7 模型单位）";
      }
      else
      {
        ga = this->Measurement->GetGeometry(a, true);
        gb = this->Measurement->GetGeometry(b, true);
        if (!ga || !gb || !ga->Surface || !gb->Surface)
        {
          state.Value.Message = "选中的对象缺少可测量的表面三角形";
          return false;
        }
        const auto closest = ga->Surface->DistanceTo(*gb->Surface);
        if (!closest.Valid)
        {
          state.Value.Message = "选中的对象缺少可测量的表面三角形";
          return false;
        }
        state.Value.Valid = state.Value.HasLength = true;
        state.Value.Length = closest.Distance;
        state.Value.A = closest.A;
        state.Value.B = closest.B;
        state.Value.OCCTSurface = false;
        const char* reason = hasOCCT ? OCCTFallbackReason(request.Result) : "未附带 OCCT 曲面数据";
        state.Value.Message = std::string("显示网格回退：") + reason + "；" +
          (closest.Distance == 0 ? "两网格表面接触或相交" : "已计算两个完整网格表面的最小距离");
      }
    }
  }
  else
  {
    state.AddPoint(sample);
  }
  return true;
}
