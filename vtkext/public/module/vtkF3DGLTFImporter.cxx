#include "vtkF3DGLTFImporter.h"

#include "vtkF3DImporter.h"

#include <vtkActor.h>
#include <vtkDoubleArray.h>
#include <vtkFieldData.h>
#include <vtkGLTFDocumentLoader.h>
#include <vtkInformation.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>
#include <vtk_nlohmannjson.h>
#include <vtksys/FStream.hxx>

#include VTK_NLOHMANN_JSON(json.hpp)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>
#include <vector>

// need https://gitlab.kitware.com/vtk/vtk/-/merge_requests/13116
// which is backported in 9.6.2 in https://gitlab.kitware.com/vtk/vtk/-/merge_requests/13185
#if VTK_VERSION_NUMBER < VTK_VERSION_CHECK(9, 6, 2)
#include <vtkActorCollection.h>
#include <vtkProperty.h>
#endif

namespace
{
constexpr char SwConvertGenerator[] = "f3d-clip sw_convert (native OpenSW)";
constexpr std::size_t MaxGltfBytes = 32 * 1024 * 1024;
constexpr std::size_t MaxGeneratorPrefixBytes = 64 * 1024;
constexpr std::size_t MaxJsonEvents = 2 * 1000 * 1000;
constexpr int MaxJsonDepth = 64;
constexpr std::size_t MaxCircleRowsPerPrimitive = 16384;
constexpr std::size_t MaxTotalCircleRows = 262144;

struct StopJsonParse : std::exception
{
};

bool IsValidCircle(const std::array<double, 9>& row)
{
  const double du[3] = { row[3] - row[0], row[4] - row[1], row[5] - row[2] };
  const double dv[3] = { row[6] - row[0], row[7] - row[1], row[8] - row[2] };
  const double ru = std::hypot(du[0], du[1], du[2]);
  const double rv = std::hypot(dv[0], dv[1], dv[2]);
  if (!(ru > 0.0) || !std::isfinite(ru) || !std::isfinite(rv))
  {
    return false;
  }
  if (std::abs(rv - ru) > 1e-9 * ru)
  {
    return false;
  }
  const double dot = du[0] * dv[0] + du[1] * dv[1] + du[2] * dv[2];
  if (!std::isfinite(dot) || std::abs(dot) > 1e-9 * ru * rv)
  {
    return false;
  }
  const double cx = du[1] * dv[2] - du[2] * dv[1];
  const double cy = du[2] * dv[0] - du[0] * dv[2];
  const double cz = du[0] * dv[1] - du[1] * dv[0];
  const double crossNorm = std::hypot(cx, cy, cz);
  return crossNorm > 0.0 && std::isfinite(crossNorm);
}

void AttachOcctCircles(vtkGLTFDocumentLoader* loader, const char* file)
{
  if (!loader || !file || !*file)
  {
    return;
  }
  vtksys::ifstream input(file, std::ios::binary);
  if (!input)
  {
    return;
  }
  input.seekg(0, std::ios::end);
  const std::streamoff size = input.tellg();
  if (size <= 0 || static_cast<std::uint64_t>(size) > MaxGltfBytes)
  {
    return;
  }
  input.seekg(0, std::ios::beg);

  const std::size_t total = static_cast<std::size_t>(size);
  const std::size_t prefixSize = std::min(total, MaxGeneratorPrefixBytes);
  std::string bytes(prefixSize, '\0');
  input.read(bytes.data(), static_cast<std::streamsize>(prefixSize));
  const std::streamsize got = input.gcount();
  if (got <= 0)
  {
    return;
  }
  bytes.resize(static_cast<std::size_t>(got));
  if (bytes.starts_with("glTF"))
  {
    return;
  }

  // Skip generic glTF files without parsing the whole document.
  if (bytes.find(SwConvertGenerator) == std::string::npos)
  {
    return;
  }
  if (total > bytes.size())
  {
    const std::size_t oldSize = bytes.size();
    bytes.resize(total);
    input.read(bytes.data() + oldSize, static_cast<std::streamsize>(total - oldSize));
    const std::streamsize remainder = input.gcount();
    bytes.resize(oldSize + static_cast<std::size_t>(remainder));
    if (bytes.size() != total)
    {
      return;
    }
  }
  // Pure mesh output from our converter has no circle metadata; avoid parsing it as JSON.
  if (bytes.find("f3dOcctCirclesV1") == std::string::npos)
  {
    return;
  }

  nlohmann::json doc;
  try
  {
    std::size_t events = 0;
    auto guard = [&](int depth, nlohmann::json::parse_event_t, nlohmann::json&)
    {
      if (depth > MaxJsonDepth || ++events > MaxJsonEvents)
      {
        throw StopJsonParse{};
      }
      return true;
    };
    doc = nlohmann::json::parse(bytes.begin(), bytes.end(), guard);
  }
  catch (const StopJsonParse&)
  {
    return;
  }
  catch (const nlohmann::json::exception&)
  {
    return;
  }

  const auto model = loader->GetInternalModel();
  if (!model || !doc.is_object())
  {
    return;
  }
  const auto assetIt = doc.find("asset");
  if (assetIt == doc.end() || !assetIt->is_object())
  {
    return;
  }
  const auto generatorIt = assetIt->find("generator");
  if (generatorIt == assetIt->end() || !generatorIt->is_string() ||
    generatorIt->get<std::string>() != SwConvertGenerator)
  {
    return;
  }
  const auto meshesIt = doc.find("meshes");
  if (meshesIt == doc.end() || !meshesIt->is_array())
  {
    return;
  }
  const auto& meshes = *meshesIt;
  if (meshes.size() != model->Meshes.size())
  {
    return;
  }

  using CircleRow = std::array<double, 9>;
  using PendingArray = std::pair<vtkPolyData*, vtkSmartPointer<vtkDoubleArray>>;
  std::vector<PendingArray> pending;
  std::size_t totalRows = 0;
  for (std::size_t i = 0; i < meshes.size(); ++i)
  {
    const auto& meshJson = meshes[i];
    if (!meshJson.is_object())
    {
      return;
    }
    const auto primsIt = meshJson.find("primitives");
    if (primsIt == meshJson.end() || !primsIt->is_array())
    {
      return;
    }
    const auto& prims = *primsIt;
    if (prims.size() != model->Meshes[i].Primitives.size())
    {
      return;
    }
    for (std::size_t j = 0; j < prims.size(); ++j)
    {
      const auto& primJson = prims[j];
      if (!primJson.is_object())
      {
        return;
      }
      const auto extrasIt = primJson.find("extras");
      if (extrasIt == primJson.end())
      {
        continue;
      }
      if (!extrasIt->is_object())
      {
        return;
      }
      const auto rowsIt = extrasIt->find("f3dOcctCirclesV1");
      if (rowsIt == extrasIt->end())
      {
        continue;
      }
      if (!rowsIt->is_array())
      {
        return;
      }
      const auto& rowsJson = *rowsIt;
      if (rowsJson.size() > MaxCircleRowsPerPrimitive || rowsJson.size() > MaxTotalCircleRows ||
        totalRows > MaxTotalCircleRows - rowsJson.size())
      {
        return;
      }
      if (rowsJson.empty())
      {
        continue;
      }
      vtkSmartPointer<vtkDoubleArray> array = vtkSmartPointer<vtkDoubleArray>::New();
      array->SetName("F3DOCCTCircles");
      array->SetNumberOfComponents(9);
      array->SetNumberOfTuples(static_cast<vtkIdType>(rowsJson.size()));
      vtkIdType rowIndex = 0;
      for (const auto& rowJson : rowsJson)
      {
        if (!rowJson.is_array() || rowJson.size() != 9)
        {
          return;
        }
        CircleRow row{};
        for (std::size_t k = 0; k < 9; ++k)
        {
          const auto& value = rowJson[k];
          if (!value.is_number())
          {
            return;
          }
          const double number = value.get<double>();
          if (!std::isfinite(number))
          {
            return;
          }
          row[k] = number;
        }
        if (!IsValidCircle(row))
        {
          return;
        }
        array->SetTypedTuple(rowIndex++, row.data());
      }
      totalRows += rowsJson.size();
      pending.emplace_back(model->Meshes[i].Primitives[j].Geometry, array);
    }
  }

  // All metadata validated: bind each primitive's own local circles by exact index.
  for (const auto& [geometry, array] : pending)
  {
    if (!geometry)
    {
      continue;
    }
    geometry->GetFieldData()->AddArray(array);
  }
}
}

//----------------------------------------------------------------------------
vtkStandardNewMacro(vtkF3DGLTFImporter);

//----------------------------------------------------------------------------
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20241219)
vtkF3DGLTFImporter::vtkF3DGLTFImporter()
{
  this->SetImportArmature(true);
}
#else
vtkF3DGLTFImporter::vtkF3DGLTFImporter() = default;
#endif

//----------------------------------------------------------------------------
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20241219)
void vtkF3DGLTFImporter::ApplyArmatureProperties(vtkActor* actor)
{
  this->Superclass::ApplyArmatureProperties(actor);

  vtkNew<vtkInformation> info;
  info->Set(vtkF3DImporter::ACTOR_IS_ARMATURE(), 1);
  actor->SetPropertyKeys(info);
}
#endif

//----------------------------------------------------------------------------
void vtkF3DGLTFImporter::ImportActors(vtkRenderer* renderer)
{
  AttachOcctCircles(this->Loader, this->GetFileName());

  this->Superclass::ImportActors(renderer);

  // need https://gitlab.kitware.com/vtk/vtk/-/merge_requests/13116
  // which is backported in 9.6.2 in https://gitlab.kitware.com/vtk/vtk/-/merge_requests/13185
#if VTK_VERSION_NUMBER < VTK_VERSION_CHECK(9, 6, 2)
  // loop on actors
  vtkCollectionSimpleIterator ait;
  this->ActorCollection->InitTraversal(ait);
  while (vtkActor* actor = this->ActorCollection->GetNextActor(ait))
  {
    vtkProperty* prop = actor->GetProperty();
    if (prop->GetLighting() == false)
    {
      double color[3];
      prop->GetColor(color);

      // convert to linear space
      auto toLinear = [](double c) { return std::pow(c, 2.2); };
      color[0] = toLinear(color[0]);
      color[1] = toLinear(color[1]);
      color[2] = toLinear(color[2]);
      prop->SetColor(color);
    }
  }
#endif
}
