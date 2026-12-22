#include "vtkF3DGLTFImporter.h"

#include "vtkF3DImporter.h"

#if defined(F3D_MODULE_OCCT_SW_BREP)
#include "F3DOCCTSWBRep.h"
#if defined(__linux__)
#include <sys/stat.h>
#endif
#endif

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
#include <cstdlib>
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
constexpr std::size_t MaxBrepBytesPerPrimitive = 16 * 1024 * 1024;
constexpr std::size_t MaxTotalBrepBytes = 64 * 1024 * 1024;

#if defined(F3D_MODULE_OCCT_SW_BREP)
bool IsRegularNonSymlink(const std::string& path)
{
#if defined(__linux__)
  struct stat st{};
  return ::lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#else
  (void)path;
  return false;
#endif
}

bool IsDirectoryNonSymlink(const std::string& path)
{
#if defined(__linux__)
  struct stat st{};
  return ::lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#else
  (void)path;
  return false;
#endif
}

bool ValidateSwCachePath(const char* file, std::string& binPath)
{
  if (!file || !*file || file[0] != '/')
  {
    return false;
  }
  std::string base;
  if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
  {
    base = xdg;
  }
  else
  {
    const char* home = std::getenv("HOME");
    if (!home || !*home || home[0] != '/')
    {
      return false;
    }
    base = home;
    base += "/.cache";
  }
  if (base.empty() || base[0] != '/')
  {
    return false;
  }
  while (base.size() > 1 && base.back() == '/')
  {
    base.pop_back();
  }

  const std::string fileStr(file);
  const std::string prefix = base + "/swview-native/";
  if (fileStr.size() != prefix.size() + 64 + 14 || fileStr.compare(0, prefix.size(), prefix) != 0)
  {
    return false;
  }
  std::size_t pos = prefix.size();
  for (std::size_t i = 0; i < 64; ++i)
  {
    const char c = fileStr[pos + i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
    {
      return false;
    }
  }
  pos += 64;
  if (fileStr.compare(pos, 14, ".model/sw.gltf") != 0)
  {
    return false;
  }
  const std::string nativeDir = base + "/swview-native";
  const std::string modelDir = fileStr.substr(0, fileStr.size() - 8);
  binPath = modelDir + "/sw.bin";
  return IsDirectoryNonSymlink(nativeDir) && IsDirectoryNonSymlink(modelDir) &&
    IsRegularNonSymlink(fileStr) && IsRegularNonSymlink(binPath);
}

bool ReadJsonUnsigned(const nlohmann::json& value, std::uint64_t& out)
{
  if (!value.is_number_integer() || value.is_boolean())
  {
    return false;
  }
  try
  {
    if (value.is_number_unsigned())
    {
      out = value.get<std::uint64_t>();
      return true;
    }
    const std::int64_t signedValue = value.get<std::int64_t>();
    if (signedValue < 0)
    {
      return false;
    }
    out = static_cast<std::uint64_t>(signedValue);
    return true;
  }
  catch (...)
  {
    return false;
  }
}
#endif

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
  // Pure mesh output from our converter has no circle or BRep metadata; avoid parsing it as JSON.
#if defined(F3D_MODULE_OCCT_SW_BREP)
  const bool hasBrepMarker = bytes.find("f3dOcctBrepV1") != std::string::npos;
#else
  constexpr bool hasBrepMarker = false;
#endif
  if (bytes.find("f3dOcctCirclesV1") == std::string::npos && !hasBrepMarker)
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
  struct PendingBrep
  {
    vtkPolyData* Geometry = nullptr;
    std::size_t Offset = 0;
    std::size_t Length = 0;
  };
  std::vector<PendingArray> pending;
  std::vector<PendingBrep> pendingBreps;
  std::vector<unsigned char> referencedViews;
  const char* brepBuffer = nullptr;
  std::size_t brepBufferSize = 0;
  std::size_t totalBrepBytes = 0;
  bool brepValid = false;
#if defined(F3D_MODULE_OCCT_SW_BREP)
  if (hasBrepMarker)
  {
    std::string binPath;
    const auto buffersIt = doc.find("buffers");
    const auto viewsIt = doc.find("bufferViews");
    if (ValidateSwCachePath(file, binPath) && buffersIt != doc.end() && buffersIt->is_array() &&
      buffersIt->size() == 1 && viewsIt != doc.end() && viewsIt->is_array() &&
      viewsIt->size() == model->BufferViews.size() && model->Buffers.size() == 1 &&
      !model->Buffers[0].empty())
    {
      const auto& bufferJson = (*buffersIt)[0];
      if (bufferJson.is_object())
      {
        const auto uriIt = bufferJson.find("uri");
        const auto lengthIt = bufferJson.find("byteLength");
        std::uint64_t declaredLength = 0;
        if (uriIt != bufferJson.end() && uriIt->is_string() &&
          uriIt->get<std::string>() == "sw.bin" && lengthIt != bufferJson.end() &&
          ReadJsonUnsigned(*lengthIt, declaredLength) && declaredLength == model->Buffers[0].size())
        {
          brepValid = true;
          brepBuffer = model->Buffers[0].data();
          brepBufferSize = model->Buffers[0].size();
          referencedViews.assign(model->BufferViews.size(), 0);
          for (const auto& accessor : model->Accessors)
          {
            if (accessor.BufferView >= 0 &&
              static_cast<std::size_t>(accessor.BufferView) < referencedViews.size())
            {
              referencedViews[static_cast<std::size_t>(accessor.BufferView)] = 1;
            }
            if (accessor.IsSparse)
            {
              const int sparseViews[2] = { accessor.SparseObject.IndicesBufferView,
                accessor.SparseObject.ValuesBufferView };
              for (int viewIndex : sparseViews)
              {
                if (viewIndex >= 0 && static_cast<std::size_t>(viewIndex) < referencedViews.size())
                {
                  referencedViews[static_cast<std::size_t>(viewIndex)] = 1;
                }
              }
            }
          }
        }
      }
    }
  }
#endif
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
      if (rowsIt != extrasIt->end())
      {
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
        if (!rowsJson.empty())
        {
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

#if defined(F3D_MODULE_OCCT_SW_BREP)
      const auto brepIt = extrasIt->find("f3dOcctBrepV1");
      if (brepIt != extrasIt->end() && brepValid)
      {
        std::uint64_t viewIndex = 0;
        bool validBrep =
          ReadJsonUnsigned(*brepIt, viewIndex) && viewIndex < model->BufferViews.size();
        if (validBrep)
        {
          const std::size_t index = static_cast<std::size_t>(viewIndex);
          const auto& view = model->BufferViews[index];
          const bool aligned = view.ByteOffset >= 0 && (view.ByteOffset % 4) == 0;
          const std::uint64_t offset =
            view.ByteOffset >= 0 ? static_cast<std::uint64_t>(view.ByteOffset) : 0;
          const std::uint64_t length =
            view.ByteLength > 0 ? static_cast<std::uint64_t>(view.ByteLength) : 0;
          validBrep = referencedViews.size() == model->BufferViews.size() &&
            !referencedViews[index] && view.Buffer == 0 && view.ByteStride == 0 &&
            view.Target == 0 && aligned && length > 0 && length <= MaxBrepBytesPerPrimitive &&
            offset <= brepBufferSize && length <= brepBufferSize - offset &&
            totalBrepBytes <= MaxTotalBrepBytes - static_cast<std::size_t>(length);
          if (validBrep)
          {
            totalBrepBytes += static_cast<std::size_t>(length);
            pendingBreps.push_back({ model->Meshes[i].Primitives[j].Geometry,
              static_cast<std::size_t>(offset), static_cast<std::size_t>(length) });
          }
        }
        if (!validBrep)
        {
          brepValid = false;
          pendingBreps.clear();
          totalBrepBytes = 0;
        }
      }
#endif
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

#if defined(F3D_MODULE_OCCT_SW_BREP)
  if (brepValid && brepBuffer && !pendingBreps.empty())
  {
    // BRep bytes are authored in SolidWorks Z-up millimetres; glTF local is
    // Y-up with (x, y, z) -> (x, z, -y). Keep this fixed per primitive so a
    // shared mesh remains valid for every instance's actor matrix.
    constexpr double swizzleZUpToGltf[16] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1 };
    for (const auto& brep : pendingBreps)
    {
      if (!brep.Geometry)
      {
        continue;
      }
      F3DOCCTShapeDistance::AttachBrep(
        brep.Geometry, brepBuffer + brep.Offset, brep.Length, swizzleZUpToGltf);
    }
  }
#endif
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
