#include "vtkF3DRenderer.h"

#include "F3DMassProperties.h"
#include "F3DMeasurementTools.h"
#include "F3DOCCTDistanceProtocol.h"
#include "vtkF3DMetaImporter.h"

#include <vtkActor.h>
#include <vtkActorCollection.h>
#include <vtkCellType.h>
#include <vtkCommand.h>
#include <vtkDataAssembly.h>
#include <vtkFieldData.h>
#include <vtkIdList.h>
#include <vtkImporter.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkTypeUInt64Array.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace
{
constexpr std::size_t MaxMassActors = 4096;
constexpr double ExplodeFactorTolerance = 1e-6;

bool AssemblyContainsNode(vtkDataAssembly* assembly, int target)
{
  if (!assembly || target < 0)
  {
    return false;
  }
  const int root = assembly->GetRootNode();
  if (target == root)
  {
    return true;
  }
  std::vector<int> stack;
  stack.push_back(root);
  while (!stack.empty())
  {
    const int node = stack.back();
    stack.pop_back();
    const int childCount = assembly->GetNumberOfChildren(node);
    for (int i = 0; i < childCount; ++i)
    {
      const int child = assembly->GetChild(node, i);
      if (child == target)
      {
        return true;
      }
      stack.push_back(child);
    }
  }
  return false;
}

bool MatrixIsFinite(vtkMatrix4x4* matrix)
{
  if (!matrix)
  {
    return false;
  }
  for (int row = 0; row < 4; ++row)
  {
    for (int column = 0; column < 4; ++column)
    {
      if (!std::isfinite(matrix->Element[row][column]))
      {
        return false;
      }
    }
  }
  return true;
}

bool ApplyActorMatrix(vtkMatrix4x4* matrix, const double input[3], double output[3])
{
  if (!matrix)
  {
    return false;
  }
  const double w = matrix->Element[3][0] * input[0] + matrix->Element[3][1] * input[1] +
    matrix->Element[3][2] * input[2] + matrix->Element[3][3];
  if (!std::isfinite(w) || w == 0.0)
  {
    return false;
  }
  for (int row = 0; row < 3; ++row)
  {
    const double v = matrix->Element[row][0] * input[0] + matrix->Element[row][1] * input[1] +
      matrix->Element[row][2] * input[2] + matrix->Element[row][3];
    output[row] = v / w;
    if (!std::isfinite(output[row]))
    {
      return false;
    }
  }
  return true;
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

const char* OCCTInterferenceReason(F3DOCCTDistanceProtocol::Status status)
{
  switch (status)
  {
    case F3DOCCTDistanceProtocol::Status::NoShape:
      return "缺少 OCCT 实体形体";
    case F3DOCCTDistanceProtocol::Status::UnsupportedData:
      return "OCCT 实体数据无效或不可用";
    case F3DOCCTDistanceProtocol::Status::UnsupportedTransform:
      return "变换矩阵非刚性、奇异或不受支持";
    case F3DOCCTDistanceProtocol::Status::ComputationFailed:
      return "OCCT 布尔运算失败或结果无效";
    case F3DOCCTDistanceProtocol::Status::InvalidShape:
      return "所选形体不是单一有效闭合实体";
    case F3DOCCTDistanceProtocol::Status::ComplexityExceeded:
      return "实体几何过于复杂，超过面数或边数上限";
    default:
      return "OCCT 实体数据不可用";
  }
}
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::EstimateMassProperties(const std::optional<double>& densityKgPerM3,
  F3DMassProperties::Result& result, std::string& error)
{
  result = {};
  error.clear();
  const auto fail = [&](const std::string& message)
  {
    error = message;
    return false;
  };

  if (densityKgPerM3 && !(std::isfinite(*densityKgPerM3) && *densityKgPerM3 > 0.0))
  {
    return fail("密度必须为有限正数（kg/m³）");
  }
  if (!this->Importer)
  {
    return fail("没有可用的模型，无法估算体积与质量");
  }
  if (this->Explode.Factor > ExplodeFactorTolerance)
  {
    return fail("爆炸视图状态下无法估算体积与质量，请先复位归位");
  }
  if (this->Importer->GetNumberOfAnimations() > 0)
  {
    return fail("当前模型包含动画，无法估算动态场景的体积与质量");
  }

  const auto& selected = this->Importer->GetSelectedNodes();
  if (selected.empty())
  {
    return fail("请先在视口或装配树中单选一个零件");
  }
  if (selected.size() > 1)
  {
    return fail("体积与质量估算仅支持单个选择，请只选中一个零件");
  }
  const int importerIndex = selected[0].first;
  const int nodeId = selected[0].second;
  if (importerIndex < 0 || importerIndex >= this->Importer->GetImporterInfoCount())
  {
    return fail("当前选择不在模型层级中，请重新选择");
  }
  const vtkF3DMetaImporter::ImporterInfo& info = this->Importer->GetImporterInfo(importerIndex);
  vtkDataAssembly* assembly = info.DataAssembly;
  if (!assembly || !AssemblyContainsNode(assembly, nodeId))
  {
    return fail("当前选择不在模型层级中，请重新选择");
  }
  this->EnsureMeasurementUnit();
  const F3DMeasurementTools::Unit inputUnit = this->GetMeasurement().InputUnit;
  if (inputUnit == F3DMeasurementTools::Unit::Unknown)
  {
    return fail("输入单位未知，请按 D 打开测量面板，在“输入单位”中选择模型单位"
                "（如 mm；也可用 measure_units mm）");
  }
  const double scale = F3DMeasurementTools::MillimetersPerUnit(inputUnit);
  if (!(std::isfinite(scale) && scale > 0.0))
  {
    return fail("输入单位无效，请按 D 打开测量面板重新选择模型单位（或使用 measure_units mm）");
  }

  vtkActorCollection* collection = info.Importer ? info.Importer->GetImportedActors() : nullptr;
  if (!collection)
  {
    return fail("选中的节点不包含显示网格，无法估算体积与质量");
  }

  // Collect the actors reachable from the actual selected hierarchy node.
  std::vector<vtkActor*> expectedActors;
  std::vector<int> stack;
  stack.push_back(nodeId);
  while (!stack.empty())
  {
    const int node = stack.back();
    stack.pop_back();
    if (assembly->HasAttribute(node, "flat_actor_id"))
    {
      const int flatActorId = assembly->GetAttributeOrDefault(node, "flat_actor_id", -1);
      if (flatActorId < 0 || flatActorId >= collection->GetNumberOfItems())
      {
        return fail("选中节点引用了无效的显示网格索引，无法估算体积与质量");
      }
      vtkActor* actor = vtkActor::SafeDownCast(collection->GetItemAsObject(flatActorId));
      if (!actor)
      {
        return fail("选中节点引用了无效的显示网格对象，无法估算体积与质量");
      }
      if (std::find(expectedActors.begin(), expectedActors.end(), actor) == expectedActors.end())
      {
        expectedActors.push_back(actor);
      }
    }
    const int childCount = assembly->GetNumberOfChildren(node);
    for (int i = 0; i < childCount; ++i)
    {
      stack.push_back(assembly->GetChild(node, i));
    }
  }
  if (expectedActors.empty())
  {
    return fail("选中的节点不包含显示网格，无法估算体积与质量");
  }
  if (expectedActors.size() > MaxMassActors)
  {
    return fail("选中网格对象数量超过上限");
  }

  // The highlighted actors must exactly match the selected node subtree.
  if (this->SelectedEntries.size() != expectedActors.size())
  {
    return fail("当前选择高亮与选中节点不一致，请重新选择");
  }
  for (const auto& entry : this->SelectedEntries)
  {
    if (!entry.Actor ||
      std::find(expectedActors.begin(), expectedActors.end(), entry.Actor.GetPointer()) ==
        expectedActors.end())
    {
      return fail("当前选择高亮与选中节点不一致，请重新选择");
    }
  }

  // Prefer the exact OCCT solid for a single selected actor when the in-memory
  // shape reference is still live. Any failure safely falls back to the mesh.
  if (this->SelectedEntries.size() == 1)
  {
    vtkActor* actor = this->SelectedEntries[0].Actor.GetPointer();
    vtkPolyDataMapper* mapper =
      actor ? vtkPolyDataMapper::SafeDownCast(actor->GetMapper()) : nullptr;
    vtkPolyData* data = mapper ? mapper->GetInput() : nullptr;
    vtkTypeUInt64Array* marker = nullptr;
    vtkCommand* command = nullptr;
    vtkMatrix4x4* actorMatrix = actor ? actor->GetMatrix() : nullptr;
    if (data && MatrixIsFinite(actorMatrix) && FindOCCTShapeCommand(data, marker, command))
    {
      F3DOCCTDistanceProtocol::Request request;
      for (int row = 0; row < 4; ++row)
      {
        for (int column = 0; column < 4; ++column)
        {
          request.ActorMatrixA[static_cast<std::size_t>(4 * row + column)] =
            actorMatrix->Element[row][column];
        }
      }
      command->Execute(marker, F3DOCCTDistanceProtocol::MassCommandEventId, &request);
      if (request.Result == F3DOCCTDistanceProtocol::Status::Ok)
      {
        const double scale2 = scale * scale;
        const double scale3 = scale2 * scale;
        const double scale5 = scale3 * scale2;
        bool valid = std::isfinite(scale2) && std::isfinite(scale3) && std::isfinite(scale5) &&
          std::isfinite(request.VolumeA) && request.VolumeA > 0.0 && std::isfinite(request.AreaA) &&
          request.AreaA > 0.0;
        for (double value : request.CentroidA)
        {
          valid = valid && std::isfinite(value);
        }
        for (double value : request.InertiaA)
        {
          valid = valid && std::isfinite(value);
        }
        const double volumeMm3 = request.VolumeA * scale3;
        const double areaMm2 = request.AreaA * scale2;
        const double centroidMm[3] = { request.CentroidA[0] * scale, request.CentroidA[1] * scale,
          request.CentroidA[2] * scale };
        double inertiaMm5[6];
        for (std::size_t i = 0; i < 6; ++i)
        {
          inertiaMm5[i] = request.InertiaA[i] * scale5;
        }
        valid = valid && std::isfinite(volumeMm3) && volumeMm3 > 0.0 && std::isfinite(areaMm2) &&
          areaMm2 > 0.0 && std::isfinite(centroidMm[0]) && std::isfinite(centroidMm[1]) &&
          std::isfinite(centroidMm[2]);
        for (double value : inertiaMm5)
        {
          valid = valid && std::isfinite(value);
        }
        if (valid)
        {
          F3DMassProperties::Result occtResult;
          occtResult.Valid = true;
          occtResult.FromOCCT = true;
          occtResult.VolumeMm3 = volumeMm3;
          occtResult.SurfaceAreaMm2 = areaMm2;
          occtResult.CentroidMm = { centroidMm[0], centroidMm[1], centroidMm[2] };
          if (densityKgPerM3)
          {
            const double densityKgPerMm3 =
              *densityKgPerM3 * F3DMassProperties::KgPerCubicMeterToKgPerCubicMillimeter;
            const double massKg = volumeMm3 * densityKgPerMm3;
            double inertiaKgMm2[6];
            for (std::size_t i = 0; i < 6; ++i)
            {
              inertiaKgMm2[i] = inertiaMm5[i] * densityKgPerMm3;
            }
            bool densityValid = std::isfinite(densityKgPerMm3) && std::isfinite(massKg);
            for (double value : inertiaKgMm2)
            {
              densityValid = densityValid && std::isfinite(value);
            }
            if (densityValid)
            {
              occtResult.HasDensity = true;
              occtResult.DensityKgPerM3 = *densityKgPerM3;
              occtResult.HasMass = true;
              occtResult.MassKg = massKg;
              occtResult.Ixx = inertiaKgMm2[0];
              occtResult.Iyy = inertiaKgMm2[1];
              occtResult.Izz = inertiaKgMm2[2];
              occtResult.Ixy = inertiaKgMm2[3];
              occtResult.Ixz = inertiaKgMm2[4];
              occtResult.Iyz = inertiaKgMm2[5];
              result = occtResult;
              return true;
            }
          }
          else
          {
            result = occtResult;
            return true;
          }
        }
      }
    }
  }

  struct ActorGeometry
  {
    vtkActor* Actor;
    vtkPolyData* Data;
  };
  std::vector<ActorGeometry> geometries;
  geometries.reserve(this->SelectedEntries.size());

  std::size_t totalPoints = 0;
  std::size_t totalTriangles = 0;
  for (const auto& entry : this->SelectedEntries)
  {
    vtkActor* actor = entry.Actor.GetPointer();
    vtkPolyDataMapper* mapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper());
    vtkPolyData* data = mapper ? mapper->GetInput() : nullptr;
    if (!data)
    {
      return fail("选中对象包含不支持的显示网格，无法估算体积与质量");
    }
    if (!MatrixIsFinite(actor->GetMatrix()))
    {
      return fail("选中对象的变换矩阵无效，无法估算体积与质量");
    }
    if (data->GetNumberOfCells() == 0)
    {
      return fail("选中网格为空，无法估算体积与质量");
    }
    const vtkIdType rawPoints = data->GetNumberOfPoints();
    const vtkIdType rawCells = data->GetNumberOfCells();
    if (rawPoints < 0 || rawCells < 0)
    {
      return fail("选中网格索引无效，无法估算体积与质量");
    }
    const std::size_t pointCount = static_cast<std::size_t>(rawPoints);
    const std::size_t cellCount = static_cast<std::size_t>(rawCells);
    if (pointCount > F3DMassProperties::MaxVertices - totalPoints)
    {
      return fail(
        "选中网格顶点数量超过上限（" + std::to_string(F3DMassProperties::MaxVertices) + "）");
    }
    if (cellCount > F3DMassProperties::MaxTriangles - totalTriangles)
    {
      return fail(
        "选中网格三角形数量超过上限（" + std::to_string(F3DMassProperties::MaxTriangles) + "）");
    }
    totalPoints += pointCount;
    totalTriangles += cellCount;
    geometries.push_back({ actor, data });
  }

  std::vector<F3DMassProperties::Vec3> vertices;
  std::vector<F3DMassProperties::IndexTriangle> triangles;
  vertices.reserve(totalPoints);
  triangles.reserve(totalTriangles);
  vtkNew<vtkIdList> cellPointIds;
  for (const ActorGeometry& geometry : geometries)
  {
    vtkMatrix4x4* matrix = geometry.Actor->GetMatrix();
    const vtkIdType pointCount = geometry.Data->GetNumberOfPoints();
    const vtkIdType cellCount = geometry.Data->GetNumberOfCells();
    std::vector<std::int64_t> remap(static_cast<std::size_t>(pointCount), -1);
    for (vtkIdType cellId = 0; cellId < cellCount; ++cellId)
    {
      // Fetch connectivity without building cell points, so an invalid point
      // index is rejected before GetPoint reads vertex coordinates.
      if (geometry.Data->GetCellType(cellId) != VTK_TRIANGLE)
      {
        return fail("选中网格包含非三角形单元，无法估算体积与质量（仅支持三角形显示网格）");
      }
      geometry.Data->GetCellPoints(cellId, cellPointIds);
      if (cellPointIds->GetNumberOfIds() != 3)
      {
        return fail("选中网格包含非三角形单元，无法估算体积与质量（仅支持三角形显示网格）");
      }
      F3DMassProperties::IndexTriangle triangle{};
      for (int k = 0; k < 3; ++k)
      {
        const vtkIdType pointId = cellPointIds->GetId(k);
        if (pointId < 0 || pointId >= pointCount)
        {
          return fail("选中网格索引无效，无法估算体积与质量");
        }
        if (remap[pointId] < 0)
        {
          double local[3];
          geometry.Data->GetPoint(pointId, local);
          double world[3];
          if (!ApplyActorMatrix(matrix, local, world))
          {
            return fail("选中对象的变换矩阵或顶点无效，无法估算体积与质量");
          }
          world[0] *= scale;
          world[1] *= scale;
          world[2] *= scale;
          if (!std::isfinite(world[0]) || !std::isfinite(world[1]) || !std::isfinite(world[2]))
          {
            return fail("选中网格含非有限坐标，无法估算体积与质量");
          }
          remap[pointId] = static_cast<std::int64_t>(vertices.size());
          vertices.push_back({ world[0], world[1], world[2] });
        }
        triangle[static_cast<std::size_t>(k)] = static_cast<std::uint32_t>(remap[pointId]);
      }
      triangles.push_back(triangle);
    }
  }

  F3DMassProperties::Options options;
  options.DensityKgPerM3 = densityKgPerM3;
  F3DMassProperties::Result computed;
  std::string coreError;
  if (!F3DMassProperties::Compute(vertices, triangles, options, computed, coreError))
  {
    return fail("无法估算体积与质量：" + (coreError.empty() ? std::string("网格无效") : coreError));
  }
  result = computed;
  return true;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::ComputeInterference(InterferenceResult& result, std::string& error)
{
  result = {};
  error.clear();
  const auto fail = [&](const std::string& message)
  {
    error = message;
    return false;
  };

  if (!this->Importer)
  {
    return fail("没有可用的模型，无法判断实体干涉");
  }
  if (this->Explode.Factor > ExplodeFactorTolerance)
  {
    return fail("爆炸视图状态下无法判断实体干涉，请先复位归位");
  }
  if (this->Importer->GetNumberOfAnimations() > 0)
  {
    return fail("当前模型包含动画，无法判断实体干涉");
  }

  const auto& selected = this->Importer->GetSelectedNodes();
  if (selected.size() < 2)
  {
    return fail("请先准确选择两个零件，再检查实体干涉");
  }
  if (selected.size() > 2)
  {
    return fail("实体干涉检查仅支持恰好两个零件，请只选中两件");
  }

  std::vector<vtkActor*> expectedActors;
  for (const auto& [importerIndex, nodeId] : selected)
  {
    if (importerIndex < 0 || importerIndex >= this->Importer->GetImporterInfoCount())
    {
      return fail("当前选择不在模型层级中，请重新选择");
    }
    const vtkF3DMetaImporter::ImporterInfo& info = this->Importer->GetImporterInfo(importerIndex);
    vtkDataAssembly* assembly = info.DataAssembly;
    if (!assembly || !AssemblyContainsNode(assembly, nodeId))
    {
      return fail("当前选择不在模型层级中，请重新选择");
    }
    vtkActorCollection* collection = info.Importer ? info.Importer->GetImportedActors() : nullptr;
    if (!collection)
    {
      return fail("选中的节点不包含显示网格，无法判断实体干涉");
    }

    std::vector<vtkActor*> nodeActors;
    std::vector<int> stack;
    stack.push_back(nodeId);
    while (!stack.empty())
    {
      const int node = stack.back();
      stack.pop_back();
      if (assembly->HasAttribute(node, "flat_actor_id"))
      {
        const int flatActorId = assembly->GetAttributeOrDefault(node, "flat_actor_id", -1);
        if (flatActorId < 0 || flatActorId >= collection->GetNumberOfItems())
        {
          return fail("选中节点引用了无效的显示网格索引，无法判断实体干涉");
        }
        vtkActor* actor = vtkActor::SafeDownCast(collection->GetItemAsObject(flatActorId));
        if (!actor)
        {
          return fail("选中节点引用了无效的显示网格对象，无法判断实体干涉");
        }
        if (std::find(nodeActors.begin(), nodeActors.end(), actor) == nodeActors.end())
        {
          nodeActors.push_back(actor);
        }
      }
      const int childCount = assembly->GetNumberOfChildren(node);
      for (int i = 0; i < childCount; ++i)
      {
        stack.push_back(assembly->GetChild(node, i));
      }
    }
    if (nodeActors.empty())
    {
      return fail("选中的节点不包含显示网格，无法判断实体干涉");
    }
    if (nodeActors.size() > 1)
    {
      return fail("选中的单个零件包含多个显示对象，无法判断两件单一实体干涉");
    }
    if (std::find(expectedActors.begin(), expectedActors.end(), nodeActors[0]) !=
      expectedActors.end())
    {
      return fail("两个选中节点指向同一显示对象，无法判断两件实体干涉");
    }
    expectedActors.push_back(nodeActors[0]);
  }
  if (expectedActors.size() != 2)
  {
    return fail("请先准确选择两个零件，再检查实体干涉");
  }
  if (this->SelectedEntries.size() != expectedActors.size())
  {
    return fail("当前选择高亮与选中节点不一致，请重新选择");
  }
  for (const auto& entry : this->SelectedEntries)
  {
    if (!entry.Actor ||
      std::find(expectedActors.begin(), expectedActors.end(), entry.Actor.GetPointer()) ==
        expectedActors.end())
    {
      return fail("当前选择高亮与选中节点不一致，请重新选择");
    }
  }

  this->EnsureMeasurementUnit();
  const F3DMeasurementTools::Unit inputUnit = this->GetMeasurement().InputUnit;
  if (inputUnit == F3DMeasurementTools::Unit::Unknown)
  {
    return fail("输入单位未知，无法判断实体干涉：请按 D 打开测量面板选择模型单位"
                "（或用 measure_units mm）");
  }
  const double scale = F3DMeasurementTools::MillimetersPerUnit(inputUnit);
  if (!(std::isfinite(scale) && scale > 0.0))
  {
    return fail("输入单位无效，无法判断实体干涉：请重新选择模型单位（或用 measure_units mm）");
  }

  struct SolidActor
  {
    std::array<double, 16> Matrix{};
    vtkTypeUInt64Array* Marker = nullptr;
    vtkCommand* Command = nullptr;
  };
  SolidActor solids[2];
  for (int index = 0; index < 2; ++index)
  {
    vtkActor* actor = expectedActors[static_cast<std::size_t>(index)];
    vtkPolyDataMapper* mapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper());
    vtkPolyData* data = mapper ? mapper->GetInput() : nullptr;
    if (!data)
    {
      return fail("选中对象包含不支持的显示网格，无法判断实体干涉");
    }
    vtkMatrix4x4* matrix = actor->GetMatrix();
    if (!MatrixIsFinite(matrix))
    {
      return fail("选中对象的变换矩阵无效，无法判断实体干涉");
    }
    for (int row = 0; row < 4; ++row)
    {
      for (int column = 0; column < 4; ++column)
      {
        solids[index].Matrix[4 * row + column] = matrix->Element[row][column];
      }
    }
    if (!FindOCCTShapeCommand(data, solids[index].Marker, solids[index].Command))
    {
      return fail("选中对象缺少可用的 OCCT 实体数据（仅显示网格无法判断实体干涉），"
                  "可改用表面最小距离作参考；不能用零间距或包围盒代替实体干涉");
    }
  }

  F3DOCCTDistanceProtocol::Request request;
  request.ActorMatrixA = solids[0].Matrix;
  request.ActorMatrixB = solids[1].Matrix;
  request.SecondMarker = solids[1].Marker;
  solids[0].Command->Execute(
    solids[0].Marker, F3DOCCTDistanceProtocol::InterferenceCommandEventId, &request);
  if (request.Result != F3DOCCTDistanceProtocol::Status::Ok)
  {
    return fail(std::string("无法判断实体干涉：") + OCCTInterferenceReason(request.Result));
  }

  const double scaleVolume = scale * scale * scale;
  const double volume = request.CommonVolume * scaleVolume;
  const double tolerance = request.VolumeTolerance * scaleVolume;
  const double volumeA = request.VolumeA * scaleVolume;
  const double volumeB = request.VolumeB * scaleVolume;
  if (!std::isfinite(volume) || !std::isfinite(tolerance) || !std::isfinite(volumeA) ||
    !std::isfinite(volumeB) || volume < 0.0 || tolerance < 0.0 || volumeA < 0.0 || volumeB < 0.0)
  {
    return fail("无法判断实体干涉：OCCT 返回无效体积");
  }

  const double reported = volume <= tolerance ? 0.0 : volume;
  result.Valid = true;
  result.VolumeMm3 = reported;
  if (reported <= 0.0)
  {
    result.Relation = "no-positive-volume";
    result.Message = "未检出正体积干涉，仍可能存在接触。";
    return true;
  }
  const double smaller = std::min(volumeA, volumeB);
  if (std::abs(reported - smaller) <= tolerance)
  {
    result.Relation = "containment";
    result.Message = "交集体积与较小实体相同，可能完全包含或重合。";
  }
  else
  {
    result.Relation = "overlap";
    result.Message = "存在正体积干涉：两实体相交。";
  }
  return true;
}

//----------------------------------------------------------------------------
vtkF3DRenderer::MassPropertiesSelectionState vtkF3DRenderer::GetMassPropertiesSelectionState() const
{
  MassPropertiesSelectionState state;
  state.Importer = static_cast<const void*>(this->Importer);
  state.ModelRevision = this->MassPropertiesModelRevision;
  if (this->Importer)
  {
    state.SelectionRevision = this->Importer->GetSelectionRevision();
  }
  return state;
}

//----------------------------------------------------------------------------
vtkF3DRenderer::MassPropertiesState vtkF3DRenderer::GetMassPropertiesStateSignature()
{
  MassPropertiesState state;
  this->EnsureMeasurementUnit();
  state.InputUnit = static_cast<int>(this->GetMeasurement().InputUnit);
  state.ExplodeFactor = this->Explode.Factor;
  state.ExplodeMode = this->Explode.Mode;
  state.ExplodeBySubAssembly = this->Explode.BySubAssembly;
  state.SelectedActorCount = static_cast<unsigned long long>(this->SelectedEntries.size());
  const bool singleNodeSelection = this->Importer && this->Importer->GetSelectedNodes().size() == 1;
  if (!this->SelectedEntries.empty() && this->SelectedEntries.size() <= MaxMassActors)
  {
    unsigned long long maxMatrixMTime = 0;
    for (const auto& entry : this->SelectedEntries)
    {
      vtkActor* entryActor = entry.Actor.GetPointer();
      if (!entryActor)
      {
        continue;
      }
      vtkMatrix4x4* matrix = entryActor->GetMatrix();
      if (matrix)
      {
        maxMatrixMTime =
          std::max(maxMatrixMTime, static_cast<unsigned long long>(matrix->GetMTime()));
      }
    }
    state.MatrixMTime = maxMatrixMTime;
    if (singleNodeSelection && this->SelectedEntries.size() == 1 && this->SelectedEntries[0].Actor)
    {
      vtkActor* actor = this->SelectedEntries[0].Actor.GetPointer();
      state.Actor = actor;
      state.ActorMTime = static_cast<unsigned long long>(actor->GetMTime());
      state.Matrix = actor->GetMatrix();
    }
  }
  return state;
}
