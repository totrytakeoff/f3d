#include "vtkF3DRenderer.h"

#include "vtkF3DMetaImporter.h"

#include <vtkGLTFImporter.h>

//----------------------------------------------------------------------------
void vtkF3DRenderer::ResetBillOfMaterials()
{
  this->BOMLoaded = false;
  this->BOMValid = false;
  this->BOMDocument = {};
  this->BOMError.clear();
  this->BOMExportStatus.clear();
  this->BOMExportFailed = false;
  ++this->BOMRevision;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::EnsureBillOfMaterialsLoaded() const
{
  if (this->BOMLoaded)
  {
    return;
  }
  this->BOMLoaded = true;
  this->BOMValid = false;
  this->BOMDocument = {};
  this->BOMError.clear();
  if (!this->Importer)
  {
    this->BOMError = "没有可用的模型，无法读取物料清单";
    return;
  }
  if (this->Importer->GetImporterInfoCount() != 1)
  {
    this->BOMError = this->Importer->GetImporterInfoCount() > 1
      ? "存在多个模型，无法确定唯一的物料清单"
      : "当前模型没有可用的 glTF 文件，无法读取物料清单";
    return;
  }
  auto* gltf = vtkGLTFImporter::SafeDownCast(this->Importer->GetImporterInfo(0).Importer);
  if (!gltf || !gltf->GetFileName() || !*gltf->GetFileName())
  {
    this->BOMError = "当前模型没有可用的 glTF 文件，无法读取物料清单";
    return;
  }
  this->BOMValid = F3DBillOfMaterials::LoadForModel(
    F3DBillOfMaterials::PathFromUtf8(gltf->GetFileName()), this->BOMDocument, this->BOMError);
}

//----------------------------------------------------------------------------
const F3DBillOfMaterials::Document* vtkF3DRenderer::GetBillOfMaterials(std::string& error) const
{
  this->EnsureBillOfMaterialsLoaded();
  if (!this->BOMValid)
  {
    error = this->BOMError;
    return nullptr;
  }
  error.clear();
  return &this->BOMDocument;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::ExportBillOfMaterialsCsv(
  bool flat, const fs::path& csvPath, std::string& error) const
{
  this->EnsureBillOfMaterialsLoaded();
  if (!this->BOMValid)
  {
    error = this->BOMError;
    return false;
  }
  return F3DBillOfMaterials::WriteCsv(this->BOMDocument, flat, csvPath, error);
}

//----------------------------------------------------------------------------
unsigned long long vtkF3DRenderer::GetBillOfMaterialsRevision() const
{
  return this->BOMRevision;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetBOMPanelVisible() const
{
  return this->BOMPanelVisible;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBOMPanelVisible(bool visible)
{
  this->BOMPanelVisible = visible;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBOMExportStatus(bool failed, const std::string& status)
{
  this->BOMExportFailed = failed;
  this->BOMExportStatus = status;
}

//----------------------------------------------------------------------------
const std::string& vtkF3DRenderer::GetBOMExportStatus(bool& failed) const
{
  failed = this->BOMExportFailed;
  return this->BOMExportStatus;
}
