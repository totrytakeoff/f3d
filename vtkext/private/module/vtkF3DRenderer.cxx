#include "vtkF3DRenderer.h"

#include "F3DCheckerBoard.h"
#include "F3DColoringInfoHandler.h"
#include "F3DDefaultHDRI.h"
#include "F3DLocalization.h"
#include "F3DLog.h"
#include "F3DUtils.h"
#include "vtkF3DCachedLUTTexture.h"
#include "vtkF3DCachedSpecularTexture.h"
#include "vtkF3DDisplayDepthRenderPass.h"
#include "vtkF3DInteractorStyle.h"
#include "vtkF3DOpenGLGridMapper.h"
#include "vtkF3DOverlayRenderPass.h"
#include "vtkF3DPointSplatMapper.h"
#include "vtkF3DPointSplatUtilsSDF.h"
#include "vtkF3DPolyDataMapper.h"
#include "vtkF3DRenderPass.h"
#include "vtkF3DSolidBackgroundPass.h"
#include "vtkF3DUserRenderPass.h"

#include <vtkActor.h>
#include <vtkActorCollection.h>
#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellPicker.h>
#include <vtkDataAssembly.h>
#include <vtkFeatureEdges.h>
#include <vtkGLTFImporter.h>
#include <vtkLinearTransform.h>
#include <vtkPoints.h>
#include <vtkStaticCellLocator.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vtkAxesActor.h>
#include <vtkBoundingBox.h>
#include <vtkCamera.h>
#include <vtkCameraOrientationRepresentation.h>
#include <vtkCameraOrientationWidget.h>
#include <vtkCameraPass.h>
#include <vtkCellData.h>
#include <vtkCornerAnnotation.h>
#include <vtkCullerCollection.h>
#include <vtkDiscretizableColorTransferFunction.h>
#include <vtkFloatArray.h>
#include <vtkHDRReader.h>
#include <vtkImageAppendComponents.h>
#include <vtkImageData.h>
#include <vtkImageReader2.h>
#include <vtkImageReader2Factory.h>
#include <vtkOutlineFilter.h>
#include <vtkPolyDataMapper.h>
#include <vtkLineSource.h>
#include <vtkProperty.h>
#include <vtkSphereSource.h>
#include <vtkTubeFilter.h>
#include <vtkLight.h>
#include <vtkLightCollection.h>
#include <vtkMath.h>
#include <vtkMathUtilities.h>
#include <vtkMatrix4x4.h>
#include <vtkMultiBlockDataSet.h>
#include <vtkObjectFactory.h>
#include <vtkOpaquePass.h>
#include <vtkOpenGLFXAAPass.h>
#include <vtkOpenGLFramebufferObject.h>
#include <vtkOpenGLRenderWindow.h>
#include <vtkOpenGLRenderer.h>
#include <vtkOpenGLState.h>
#include <vtkOpenGLTexture.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkPBRLUTTexture.h>
#include <vtkPNGReader.h>
#include <vtkPiecewiseFunction.h>
#include <vtkPixelBufferObject.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkSSAAPass.h>
#include <vtkScalarBarActor.h>
#include <vtkShaderProperty.h>
#include <vtkSkybox.h>
#include <vtkSphericalHarmonics.h>
#include <vtkTable.h>
#include <vtkTextActor.h>
#include <vtkTextProperty.h>
#include <vtkTextureObject.h>
#include <vtkToneMappingPass.h>
#include <vtkTransform.h>
#include <vtkUniforms.h>
#include <vtkVersion.h>
#include <vtkVector.h>
#include <vtkVolumeProperty.h>
#include <vtkXMLImageDataReader.h>
#include <vtkXMLImageDataWriter.h>
#include <vtkXMLMultiBlockDataWriter.h>
#include <vtkXMLTableReader.h>
#include <vtkXMLTableWriter.h>
#include <vtk_glad.h>
#include <vtksys/FStream.hxx>
#include <vtksys/MD5.h>
#include <vtksys/SystemTools.hxx>

#if F3D_MODULE_UI
#include "F3DStyle.h"
#endif

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251016)
#include <vtkMemoryResourceStream.h>
#endif

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20250513)
#include <vtkGridAxesActor3D.h>
#endif

#if F3D_MODULE_RAYTRACING
#include <vtkOSPRayRendererNode.h>
#endif

#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <sstream>
#include <unordered_set>

namespace
{
// Placement of the horizontal scalar bar
constexpr double ScalarBarPositionX = 0.1;
constexpr double ScalarBarPositionY = 0.01;
constexpr double ScalarBarHeight = 0.07;

//----------------------------------------------------------------------------
// Compute the MD5 hash of an existing file on disk
std::string ComputeFileHash(const std::string& filepath)
{
  unsigned char digest[16];
  char md5Hash[33];
  md5Hash[32] = '\0';

  const std::size_t length = vtksys::SystemTools::FileLength(filepath);
  std::vector<char> buffer(length);

  vtksys::ifstream file;
  file.open(filepath.c_str(), std::ios_base::binary);
  file.read(buffer.data(), length);

  vtksysMD5* md5 = vtksysMD5_New();
  vtksysMD5_Initialize(md5);
  vtksysMD5_Append(
    md5, reinterpret_cast<const unsigned char*>(buffer.data()), static_cast<int>(length));
  vtksysMD5_Finalize(md5, digest);
  vtksysMD5_DigestToHex(digest, md5Hash);
  vtksysMD5_Delete(md5);

  return md5Hash;
}

//----------------------------------------------------------------------------
// Download texture from the GPU to a vtkImageData
vtkSmartPointer<vtkImageData> SaveTextureToImage(
  vtkTextureObject* tex, unsigned int target, unsigned int level, unsigned int size)
{
  const unsigned int nbFaces = tex->GetTarget() == GL_TEXTURE_CUBE_MAP ? 6 : 1;
  const int type = tex->GetVTKDataType();

  vtkNew<vtkImageData> img;
  img->SetDimensions(size, size, nbFaces);
  img->AllocateScalars(type, tex->GetComponents());

  tex->GetContext()->GetState()->PushFramebufferBindings();

  vtkNew<vtkOpenGLFramebufferObject> fbo;
  fbo->SetContext(tex->GetContext());
  fbo->Bind();

  for (unsigned int i = 0; i < nbFaces; i++)
  {
    fbo->RemoveColorAttachment(0);
    fbo->AddColorAttachment(0, tex, 0, target + i, level);
    fbo->ActivateReadBuffer(0);
    fbo->StartNonOrtho(size, size);

    glReadPixels(0, 0, size, size, tex->GetFormat(type, tex->GetComponents(), false),
      tex->GetDataType(type), img->GetScalarPointer(0, 0, i));
  }

  tex->GetContext()->GetState()->PopFramebufferBindings();

  return img;
}

//----------------------------------------------------------------------------
// TODO : add this function in a utils file for rendering in VTK directly
vtkSmartPointer<vtkTexture> GetTexture(const fs::path& filePath, bool isSRGB = false)
{
  vtkSmartPointer<vtkTexture> texture;
  const std::string fullPath = filePath.string();
  if (!fullPath.empty())
  {
    if (!vtksys::SystemTools::FileExists(fullPath))
    {
      F3DLog::Print(F3DLog::Severity::Warning, "Texture file does not exist " + fullPath);
    }
    else
    {
      auto reader = vtkSmartPointer<vtkImageReader2>::Take(
        vtkImageReader2Factory::CreateImageReader2(fullPath.c_str()));
      if (reader)
      {
        reader->SetFileName(fullPath.c_str());
        reader->Update();
        texture = vtkSmartPointer<vtkTexture>::New();
        texture->SetInputConnection(reader->GetOutputPort());
        if (isSRGB)
        {
          texture->UseSRGBColorSpaceOn();
        }
        texture->InterpolateOn();
        texture->SetColorModeToDirectScalars();
        return texture;
      }
      else
      {
        F3DLog::Print(F3DLog::Severity::Warning, "Cannot open texture file " + fullPath);
      }
    }
  }

  return texture;
}
}

//----------------------------------------------------------------------------
vtkStandardNewMacro(vtkF3DRenderer);

//----------------------------------------------------------------------------
vtkF3DRenderer::vtkF3DRenderer()
{
  this->Cullers->RemoveAllItems();
  this->AutomaticLightCreationOff();
  this->SetClippingRangeExpansion(0.99);

  // Create cached texture
  this->EnvMapLookupTable = vtkSmartPointer<vtkF3DCachedLUTTexture>::New();
  this->EnvMapPrefiltered = vtkSmartPointer<vtkF3DCachedSpecularTexture>::New();
  this->EnvMapPrefiltered->HalfPrecisionOff();

  this->SkyboxActor->SetProjection(vtkSkybox::Sphere);
  this->SkyboxActor->GammaCorrectOn();

  this->SkyboxActor->VisibilityOff();

  // Make sure an active camera is available on the renderer
  this->GetActiveCamera();
}

//----------------------------------------------------------------------------
vtkF3DRenderer::~vtkF3DRenderer() = default;

//----------------------------------------------------------------------------
void vtkF3DRenderer::ReleaseGraphicsResources(vtkWindow* w)
{
  if (this->Timer != 0)
  {
    glDeleteQueries(1, &this->Timer);
    this->Timer = 0;
  }

  this->UIActor->ReleaseGraphicsResources(w);
  this->FrameCapture->ReleaseGraphicsResources(w);

  this->Superclass::ReleaseGraphicsResources(w);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::Initialize()
{
  this->ResetMeasurement();
  this->ResetInteractionCaches();
  this->OriginalLightIntensities.clear();
  this->RemoveAllViewProps();
  this->RemoveAllLights();

  this->ImporterTimeStamp = 0;
  this->ImporterUpdateTimeStamp = 0;

  this->AddViewProp(this->ScalarBarActor);
  this->AddActor(this->GridActor);
  this->AddActor(this->SkyboxActor);
  this->AddActor(this->UIActor);

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20250513) && !defined(F3D_USE_GLES)
  // Add the grid axes actor if already initialized
  if (this->GridAxesActor != nullptr)
  {
    this->AddActor(this->GridAxesActor);
  }
#endif

  this->GridConfigured = false;
  this->CheatSheetConfigured = false;
  this->ActorsPropertiesConfigured = false;
  this->RenderPassesConfigured = false;
  this->LightIntensitiesConfigured = false;
  this->TextActorsConfigured = false;
  this->MetaDataConfigured = false;
  this->HDRITextureConfigured = false;
  this->HDRILUTConfigured = false;
  this->HDRISphericalHarmonicsConfigured = false;
  this->HDRISpecularConfigured = false;
  this->HDRISkyboxConfigured = false;

  this->GridInfo = "";

  this->ScalarBarActor->VisibilityOff();

  this->ExpandingRangeSet = false;

  this->ColorTransferFunctionConfigured = false;
  this->OpacityTransferFunctionConfigured = false;
  this->ColoringMappersConfigured = false;
  this->ColoringPointSpritesMappersConfigured = false;
  this->VolumePropsAndMappersConfigured = false;
  this->ScalarBarActorConfigured = false;
  this->CheatSheetConfigured = false;
  this->ColoringConfigured = false;
  this->NormalGlyphsConfigured = false;

  // create ImGui context if F3D_MODULE_UI is enabled
  this->UIActor->Initialize(vtkOpenGLRenderWindow::SafeDownCast(this->RenderWindow));

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251001)
  // create a window resize callback for axis
  vtkNew<vtkCallbackCommand> modernAxisWidgetResizeCallback;
  modernAxisWidgetResizeCallback->SetClientData(this);
  modernAxisWidgetResizeCallback->SetCallback(
    [](vtkObject* const, unsigned long, void* clientData, void*)
    {
      vtkF3DRenderer* self = static_cast<vtkF3DRenderer*>(clientData);
      self->UpdateAxisWidgetSize();
    });
  this->RenderWindow->AddObserver(vtkCommand::WindowResizeEvent, modernAxisWidgetResizeCallback);
#endif

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 7, 20260729)
  // create a dpi changed callback to rebuild UI with proper size
  vtkNew<vtkCallbackCommand> dpiChangedCallback;
  dpiChangedCallback->SetClientData(this);
  dpiChangedCallback->SetCallback(
    [](vtkObject* const, unsigned long, void* clientData, void* callData)
    {
      // Unreachable in CI
      // LCOV_EXCL_START
      vtkF3DRenderer* self = static_cast<vtkF3DRenderer*>(clientData);
      self->TextActorsConfigured = false;
      self->ConfigureTextActors();
      F3DLog::Print(
        F3DLog::Severity::Debug, "DPI changed to " + std::to_string(*static_cast<int*>(callData)));
      // LCOV_EXCL_STOP
    });
  this->RenderWindow->AddObserver(vtkCommand::DPIChangedEvent, dpiChangedCallback);
#endif
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ApplyUpDirection(const std::array<double, 3>& up)
{
  std::array<double, 3> right = { 1, 0, 0 };
  if (std::abs(vtkMath::Dot(right.data(), up.data())) > 0.999)
  {
    right = { 0, 1, 0 };
  }

  std::array<double, 3> front;
  vtkMath::Cross(right.data(), up.data(), front.data());
  vtkMath::Normalize(front.data());

  std::array<double, 3> orthRight;
  vtkMath::Cross(up.data(), front.data(), orthRight.data());
  vtkMath::Normalize(orthRight.data());

  std::ranges::copy(up, this->UpDirection);
  std::ranges::copy(orthRight, this->RightDirection);

  this->SkyboxActor->SetFloorPlane(up[0], up[1], up[2], 0.0);
  this->SkyboxActor->SetFloorRight(front[0], front[1], front[2]);

  this->SetEnvironmentUp(this->UpDirection);
  this->SetEnvironmentRight(this->RightDirection);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::InitializeUpDirection(const std::vector<double>& upVec)
{
  assert(upVec.size() == 3);

  this->SetPendingUpDirection(upVec);
  this->ConfigureUpDirection();

  double pos[3];
  vtkMath::Cross(this->UpDirection, this->RightDirection, pos);
  vtkMath::MultiplyScalar(pos, -1.0);

  vtkCamera* cam = this->GetActiveCamera();
  cam->SetFocalPoint(0.0, 0.0, 0.0);
  cam->SetPosition(pos);
  cam->SetViewUp(this->UpDirection);
  this->UpDirectionConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetPendingUpDirection(const std::vector<double>& upVec)
{
  assert(upVec.size() == 3);

  std::array<double, 3> up = { upVec[0], upVec[1], upVec[2] };

  constexpr double e = 1e-8;
  if (std::abs(up[0]) < e && std::abs(up[1]) < e && std::abs(up[2]) < e)
  {
    up = { 0.0, 1.0, 0.0 };
  }

  vtkMath::Normalize(up.data());

  if (vtkMathUtilities::FuzzyCompare(up[0], this->PendingUpDirection[0]) &&
    vtkMathUtilities::FuzzyCompare(up[1], this->PendingUpDirection[1]) &&
    vtkMathUtilities::FuzzyCompare(up[2], this->PendingUpDirection[2]))
  {
    return;
  }

  std::ranges::copy(up, this->PendingUpDirection);
  this->UpDirectionConfigured = false;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureUpDirection()
{
  std::array<double, 3> newUp = { this->PendingUpDirection[0], this->PendingUpDirection[1],
    this->PendingUpDirection[2] };
  std::array<double, 3> oldUp = { this->UpDirection[0], this->UpDirection[1],
    this->UpDirection[2] };

  std::array<double, 3> axis;
  vtkMath::Cross(oldUp.data(), newUp.data(), axis.data());
  const double sinAngle = vtkMath::Normalize(axis.data());
  const double cosAngle = vtkMath::Dot(oldUp.data(), newUp.data());
  const double angle = std::atan2(sinAngle, cosAngle) * 180.0 / std::numbers::pi;

  vtkCamera* cam = this->GetActiveCamera();
  double foc[3];
  cam->GetFocalPoint(foc);

  vtkNew<vtkTransform> camTransform;
  camTransform->Translate(foc[0], foc[1], foc[2]);
  camTransform->RotateWXYZ(angle, axis.data());
  camTransform->Translate(-foc[0], -foc[1], -foc[2]);

  double pos[3];
  cam->GetPosition(pos);
  camTransform->TransformPoint(pos, pos);
  cam->SetPosition(pos);

  double viewUp[3];
  cam->GetViewUp(viewUp);
  camTransform->TransformVector(viewUp, viewUp);
  cam->SetViewUp(viewUp);

  this->ApplyUpDirection(newUp);

  this->GridConfigured = false;
  this->UpDirectionConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureRenderPasses()
{
  // clean up previous pass
  vtkRenderPass* pass = this->GetPass();
  if (pass)
  {
    pass->ReleaseGraphicsResources(this->RenderWindow);
  }

  vtkNew<vtkF3DRenderPass> newPass;
#if F3D_MODULE_RAYTRACING
  newPass->SetUseRaytracing(this->UseRaytracing);
#endif
  newPass->SetUseSSAOPass(this->UseSSAOPass);
  newPass->SetUseBlurBackground(this->UseBlurBackground);
  newPass->SetCircleOfConfusionRadius(this->CircleOfConfusionRadius);
  newPass->SetForceOpaqueBackground(this->HDRISkyboxVisible);
  newPass->SetArmatureVisible(this->ArmatureVisible);
  newPass->SetRenderReflection(this->GridVisible && this->GridReflection > 0.0);

  double bounds[6];
  this->ComputeVisiblePropBounds(bounds);
  newPass->SetBounds(bounds);

  // Image post processing passes
  vtkSmartPointer<vtkRenderPass> renderingPass = newPass;

  if (this->DisplayDepth)
  {
    // discard vtkF3DRenderPass if displaying depth
    const vtkNew<vtkOpaquePass> opaqueP;
    vtkNew<vtkCameraPass> camP;
    vtkNew<vtkF3DDisplayDepthRenderPass> depthP;
    camP->SetDelegatePass(opaqueP);
    depthP->SetDelegatePass(camP);
    if (this->Coloring == vtkF3DRenderer::ColoringMode::SCIVIS)
    {
      this->ConfigureColoringAndVisibilities();
      depthP->SetColorMap(this->ColorTransferFunction);
    }
    renderingPass = depthP;
  }

  if (this->AntiAliasingModeEnabled == vtkF3DRenderer::AntiAliasingMode::SSAA)
  {
    vtkNew<vtkSSAAPass> ssaaP;
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20250329)
    ssaaP->SetColorFormat(vtkTextureObject::Float16);
#endif
    ssaaP->SetDelegatePass(renderingPass);
    renderingPass = ssaaP;
  }

  if (this->UseToneMappingPass)
  {
    vtkNew<vtkToneMappingPass> toneP;
    toneP->SetToneMappingType(vtkToneMappingPass::NeutralPBR);
    toneP->SetDelegatePass(renderingPass);
    renderingPass = toneP;
  }

  if (!this->HDRISkyboxVisible)
  {
    // if the background is transparent, we need to blend the result to the RGB background
    // before it goes through the next passes
    vtkNew<vtkF3DSolidBackgroundPass> bgPass;
    bgPass->SetDelegatePass(renderingPass);
    renderingPass = bgPass;
  }

  if (this->AntiAliasingModeEnabled == vtkF3DRenderer::AntiAliasingMode::FXAA)
  {
    vtkNew<vtkOpenGLFXAAPass> fxaaP;
    fxaaP->SetDelegatePass(renderingPass);
    renderingPass = fxaaP;
  }

  if (this->FinalShader.has_value())
  {
    // basic validation
    if (this->FinalShader.value().find("pixel") != std::string::npos)
    {
      vtkNew<vtkF3DUserRenderPass> userP;
      userP->SetUserShader(this->FinalShader.value().c_str());
      userP->SetDelegatePass(renderingPass);
      renderingPass = userP;
    }
    else
    {
      F3DLog::Print(
        F3DLog::Severity::Warning, "Final shader must define a function named \"pixel\"");
    }
  }

  vtkNew<vtkF3DOverlayRenderPass> overlayP;
  overlayP->SetDelegatePass(renderingPass);

  this->SetPass(overlayP);

#if F3D_MODULE_RAYTRACING
  vtkOSPRayRendererNode::SetRendererType("pathtracer", this);
  vtkOSPRayRendererNode::SetSamplesPerPixel(this->RaytracingSamples, this);
  vtkOSPRayRendererNode::SetEnableDenoiser(this->UseRaytracingDenoiser, this);
  vtkOSPRayRendererNode::SetDenoiserThreshold(0, this);
  vtkOSPRayRendererNode::SetCompositeOnGL(0, this);

  vtkOSPRayRendererNode::BackgroundMode mode = vtkOSPRayRendererNode::Backplate;
  if (this->GetUseImageBasedLighting())
  {
    mode = vtkOSPRayRendererNode::Both;
  }
  vtkOSPRayRendererNode::SetBackgroundMode(mode, this);
#else
  if (this->UseRaytracing || this->UseRaytracingDenoiser)
  {
    F3DLog::Print(F3DLog::Severity::Warning,
      "Raytracing options can't be used if F3D has not been built with raytracing");
  }
#endif
  this->RenderPassesConfigured = true;
}

//----------------------------------------------------------------------------
std::string vtkF3DRenderer::GetSceneDescription()
{
  std::string descr;

  std::stringstream stream;

  // Bounding box
  double bounds[6];
  this->ComputeVisiblePropBounds(bounds);

  stream << "Scene bounding box: "                                //
         << bounds[0] << " \u2264 x \u2264 " << bounds[1] << ", " //
         << bounds[2] << " \u2264 y \u2264 " << bounds[3] << ", " //
         << bounds[4] << " \u2264 z \u2264 " << bounds[5] << "\n\n";

  // Camera Info
  vtkCamera* cam = this->GetActiveCamera();
  double position[3];
  double focal[3];
  double up[3];
  cam->GetPosition(position);
  cam->GetFocalPoint(focal);
  cam->GetViewUp(up);

  stream << "Camera position: " << position[0] << ", " << position[1] << ", " << position[2] << "\n"
         << "Camera focal point: " << focal[0] << ", " << focal[1] << ", " << focal[2] << "\n"
         << "Camera view up: " << up[0] << ", " << up[1] << ", " << up[2] << "\n"
         << "Camera view angle: " << cam->GetViewAngle() << "\n\n";
  descr += stream.str();

  // Grid Info
  if (this->GridVisible)
  {
    descr += this->GridInfo;
  }
  return descr;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateAxisWidgetSize()
{
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251001)
  if (this->ModernAxisRepresentation)
  {
    const int* size = this->GetSize();
    // Maintain the axis widget size proportional (15%) to the shortest viewport dimension.
    const int widgetSize = static_cast<int>(std::min(size[0], size[1]) * 0.15);
    this->ModernAxisRepresentation->SetSize(widgetSize, widgetSize);
  }
#endif
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowAxis(bool show)
{
  // Dynamic visible axis
  // XXX this could be handled in UpdateActors
  // but it is not needed as axis actor is not impacted by
  // by any other parameters and require special
  // care when destructing this renderer
  if (this->AxisVisible != show)
  {
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251001)
    this->ModernAxisWidget = nullptr;
    this->ModernAxisRepresentation = nullptr;
    this->AxesActorConfigured = false;
#else
    this->AxisWidget = nullptr;
#endif
    if (show)
    {
      // Needs https://gitlab.kitware.com/vtk/vtk/-/merge_requests/12489
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251001)
      this->ModernAxisWidget = vtkSmartPointer<vtkCameraOrientationWidget>::New();
      this->ModernAxisRepresentation = vtkSmartPointer<vtkCameraOrientationRepresentation>::New();
      this->ModernAxisRepresentation->SetRenderer(this);
      this->ModernAxisRepresentation->AnchorToLowerRight();
      this->ModernAxisRepresentation->ContainerVisibilityOn();
      this->ModernAxisRepresentation->GetPadding(this->ModernAxisBasePadding);

#if F3D_MODULE_UI
      auto containerProperty = this->ModernAxisRepresentation->GetContainerProperty();
      containerProperty->SetOpacity(this->ModernAxisBackdropOpacity);
      const auto [r, g, b] = F3DStyle::GetF3DBlack();
      containerProperty->SetColor(r, g, b);
#endif

      this->ModernAxisWidget->SetRepresentation(this->ModernAxisRepresentation);

      this->ModernAxisWidget->SetParentRenderer(this);
      this->ModernAxisWidget->SetKeyPressActivation(false);
      this->ModernAxisWidget->SetProcessEvents(false);
      this->ModernAxisWidget->On();

      this->UpdateAxisWidgetSize();
#else
      assert(this->RenderWindow->GetInteractor());
      vtkNew<vtkAxesActor> axes;
      this->AxisWidget = vtkSmartPointer<vtkOrientationMarkerWidget>::New();
      this->AxisWidget->SetOrientationMarker(axes);
      this->AxisWidget->SetInteractor(this->RenderWindow->GetInteractor());
      this->AxisWidget->SetViewport(0.85, 0.0, 1.0, 0.15);
      this->AxisWidget->On();
      this->AxisWidget->InteractiveOff();
      this->AxisWidget->SetKeyPressActivation(false);
#endif
    }

    this->AxisVisible = show;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureAxesActor()
{
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251001)
  this->ModernAxisRepresentation->SetXAxisColor(this->ColorAxisX);
  this->ModernAxisRepresentation->SetYAxisColor(this->ColorAxisY);
  this->ModernAxisRepresentation->SetZAxisColor(this->ColorAxisZ);
  this->AxesActorConfigured = true;
#endif
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetGridAbsolute(bool absolute)
{
  if (this->GridAbsolute != absolute)
  {
    this->GridAbsolute = absolute;
    this->GridConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetGridUnitSquare(const std::optional<double>& unitSquare)
{
  if (this->GridUnitSquare != unitSquare)
  {
    this->GridUnitSquare = unitSquare;
    this->GridConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetGridSubdivisions(int subdivisions)
{
  if (this->GridSubdivisions != subdivisions)
  {
    this->GridSubdivisions = subdivisions;
    this->GridConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetGridColor(const std::vector<double>& color)
{
  assert(color.size() == 3);

  if (this->GridColor[0] != color[0] || this->GridColor[1] != color[1] ||
    this->GridColor[2] != color[2])
  {
    this->GridColor[0] = color[0];
    this->GridColor[1] = color[1];
    this->GridColor[2] = color[2];
    this->GridConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetGridOpacity(const double opacity)
{
  if (this->GridOpacity != opacity)
  {
    this->GridOpacity = opacity;
    this->GridConfigured = false;
    this->RenderPassesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetGridReflection(const double strength)
{
  if (this->GridReflection != strength)
  {
    this->GridReflection = strength;
    this->GridConfigured = false;
    this->RenderPassesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetAxesColor(const std::vector<double>& colorXAxis,
  const std::vector<double>& colorYAxis, const std::vector<double>& colorZAxis)
{
  assert(colorXAxis.size() == 3 && colorYAxis.size() == 3 && colorZAxis.size() == 3);

  if (!std::ranges::equal(colorXAxis, this->ColorAxisX) ||
    !std::ranges::equal(colorYAxis, this->ColorAxisY) ||
    !std::ranges::equal(colorZAxis, this->ColorAxisZ))
  {
    std::ranges::copy(colorXAxis, this->ColorAxisX);
    std::ranges::copy(colorYAxis, this->ColorAxisY);
    std::ranges::copy(colorZAxis, this->ColorAxisZ);
    this->GridConfigured = false;
    this->AxesActorConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowGrid(bool show)
{
  if (this->GridVisible != show)
  {
    this->GridVisible = show;
    this->RenderPassesConfigured = false;
    this->GridConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureGridUsingCurrentActors()
{
  // Configure grid using visible prop bounds and actors
  // Also initialize GridInfo
  bool show = this->GridVisible;
  if (show)
  {
    const double* up = this->GetEnvironmentUp();
    const double* right = this->GetEnvironmentRight();
    double front[3];
    vtkMath::Cross(right, up, front);

    vtkNew<vtkMatrix4x4> upMatrix;
    // clang-format off
    const double m[16] = {
      right[0], right[1], right[2], 0,
      up[0], up[1], up[2], 0,
      front[0], front[1], front[2], 0,
      0, 0, 0, 1,
    };
    // clang-format on
    upMatrix->DeepCopy(m);
    vtkNew<vtkMatrix4x4> upMatrixInv;
    upMatrixInv->DeepCopy(upMatrix);
    upMatrixInv->Transpose(); // matrix is orthonormal, no need to use `Invert()`

    const vtkBoundingBox bbox = this->ComputeVisiblePropOrientedBounds(upMatrix);

    if (!bbox.IsValid())
    {
      show = false;
    }
    else
    {
      const double diag = bbox.GetDiagonalLength();

      double tmpUnitSquare;
      if (this->GridUnitSquare.has_value())
      {
        tmpUnitSquare = this->GridUnitSquare.value();
      }
      else
      {
        tmpUnitSquare = pow(10.0, round(log10(diag * 0.1)));
      }

      double center[4] = { 0, 0, 0, 1 };
      bbox.GetCenter(center);

      double downShift = 0;
      if (this->GridAbsolute)
      {
        downShift += vtkMath::Dot(up, upMatrixInv->MultiplyDoublePoint(center));
      }
      else
      {
        // a small margin is added to the size to avoid z-fighting if large translucent
        // triangles are exactly aligned with the grid bounds
        constexpr double margin = 0.0001;
        downShift += bbox.GetLength(1) / 2 + margin;
      }

      double* gridPos = upMatrixInv->MultiplyDoublePoint(center);
      double delta[3];
      this->GetEnvironmentUp(delta);
      vtkMath::MultiplyScalar(delta, downShift);
      vtkMath::Subtract(gridPos, delta, gridPos);

      std::stringstream stream;
      stream << "Using grid unit square size = " << tmpUnitSquare << "\n"
             << "Grid origin set to [" << gridPos[0] << ", " << gridPos[1] << ", " << gridPos[2]
             << "]\n\n";
      this->GridInfo = stream.str();

      this->GridMapper->SetFadeDistance(diag);
      this->GridMapper->SetUnitSquare(tmpUnitSquare);
      this->GridMapper->SetSubdivisions(this->GridSubdivisions);
      this->GridMapper->SetLineOpacity(this->GridOpacity);
      this->GridMapper->SetReflectionStrength(this->GridReflection);

      if (this->GridAbsolute)
      {
        this->GridMapper->SetOriginOffset(-center[0], -center[1], -center[2]);
      }

      double orientation[3];
      vtkTransform::GetOrientation(orientation, upMatrixInv);
      this->GridActor->SetOrientation(orientation);
      this->GridActor->SetPosition(gridPos);

      this->GridActor->GetProperty()->SetColor(this->GridColor);

      const auto factor = [](const double* v, const double x, const double y, const double z)
      {
        const double ref[3] = { x, y, z };
        return std::abs(vtkMath::Dot(v, ref));
      };
      const double fX1 = factor(right, 1, 0, 0);
      const double fY1 = factor(right, 0, 1, 0);
      const double fZ1 = factor(right, 0, 0, 1);
      const double fX2 = factor(front, 1, 0, 0);
      const double fY2 = factor(front, 0, 1, 0);
      const double fZ2 = factor(front, 0, 0, 1);
      const double f1 = fX1 + fY1 + fZ1;
      const double f2 = fX2 + fY2 + fZ2;

      this->GridMapper->SetAxis1Color( //
        (this->ColorAxisX[0] * fX1 + this->ColorAxisY[0] * fY1 + this->ColorAxisZ[0] * fZ1) / f1,
        (this->ColorAxisX[1] * fX1 + this->ColorAxisY[1] * fY1 + this->ColorAxisZ[1] * fZ1) / f1,
        (this->ColorAxisX[2] * fX1 + this->ColorAxisY[2] * fY1 + this->ColorAxisZ[2] * fZ1) / f1,
        1);
      this->GridMapper->SetAxis2Color( //
        (this->ColorAxisX[0] * fX2 + this->ColorAxisY[0] * fY2 + this->ColorAxisZ[0] * fZ2) / f2,
        (this->ColorAxisX[1] * fX2 + this->ColorAxisY[1] * fY2 + this->ColorAxisZ[1] * fZ2) / f2,
        (this->ColorAxisX[2] * fX2 + this->ColorAxisY[2] * fY2 + this->ColorAxisZ[2] * fZ2) / f2,
        1);

      this->GridActor->ForceTranslucentOn();
      this->GridActor->SetMapper(this->GridMapper);
      this->GridActor->UseBoundsOff();
      this->GridActor->PickableOff();
      this->GridConfigured = true;
    }
  }

  this->GridActor->SetVisibility(show);
  this->ResetCameraClippingRange();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowAxesGrid([[maybe_unused]] bool show)
{
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20250513)
  if (this->AxesGridVisible != show)
  {
    this->AxesGridVisible = show;
    this->RenderPassesConfigured = false;
    this->GridAxesConfigured = false;
    this->CheatSheetConfigured = false;
  }
#endif
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureGridAxesUsingCurrentActors()
{
#ifdef F3D_USE_GLES
  if (this->AxesGridVisible)
  {
    F3DLog::Print(F3DLog::Severity::Warning, "Grid axes are not supported on OpenGL ES, ignoring.");
  }
#else
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20250513)
  bool show = this->AxesGridVisible;
  if (show)
  {
    const double* up = this->GetEnvironmentUp();
    const double* right = this->GetEnvironmentRight();
    double front[3];
    vtkMath::Cross(right, up, front);

    vtkNew<vtkMatrix4x4> upMatrix;
    // clang-format off
    const double m[16] = {
      right[0], right[1], right[2], 0,
      up[0], up[1], up[2], 0,
      front[0], front[1], front[2], 0,
      0, 0, 0, 1,
    };
    // clang-format on
    upMatrix->DeepCopy(m);
    vtkNew<vtkMatrix4x4> upMatrixInv;
    upMatrixInv->DeepCopy(upMatrix);
    upMatrixInv->Transpose();

    double orientation[3];
    vtkTransform::GetOrientation(orientation, upMatrixInv);
    const vtkBoundingBox bbox = this->ComputeVisiblePropOrientedBounds(upMatrix);

    if (!bbox.IsValid())
    {
      show = false;
    }
    else
    {
      if (this->GridAxesActor == nullptr)
      {
        this->GridAxesActor = vtkSmartPointer<vtkGridAxesActor3D>::New();
        this->GridAxesActor->SetUseBounds(false);
        this->AddActor(this->GridAxesActor);
      }

      this->GridAxesActor->SetOrientation(orientation);
      this->GridAxesActor->SetVisibility(true);

      double a, b, c, x, y, z;
      bbox.GetBounds(a, b, c, x, y, z);
      this->GridAxesActor->SetGridBounds(a, b, c, x, y, z);

      this->GridAxesActor->SetXTitle("X Axis");
      this->GridAxesActor->SetYTitle("Y Axis");
      this->GridAxesActor->SetZTitle("Z Axis");

      vtkNew<vtkProperty> property;
      // scaling must be applied to line width to keep it constant in screen space
      // the scaling is applied on both side of lines, which is why we multiply by 2
      property->SetLineWidth(1.0 + 2.0 * (this->GetScreenSpaceScaling() - 1.0));
      this->GridAxesActor->SetProperty(property);

      this->GridAxesConfigured = true;
    }
  }

  if (this->GridAxesActor != nullptr)
  {
    this->GridAxesActor->SetVisibility(show);
  }
#endif
#endif
}

//----------------------------------------------------------------------------
vtkBoundingBox vtkF3DRenderer::ComputeVisiblePropOrientedBounds(const vtkMatrix4x4* matrix)
{
  const auto isMatrixAxisAligned = [](const vtkMatrix4x4* m, const double tol = 1e-8)
  {
    for (size_t i = 0; i < 3; ++i)
    {
      size_t nonzerosI = 0;
      size_t nonzerosJ = 0;
      for (size_t j = 0; j < 3; ++j)
      {
        if (::abs(m->Element[i][j]) > tol)
        {
          nonzerosI++;
        }
        if (::abs(m->Element[j][i]) > tol)
        {
          nonzerosJ++;
        }
      }
      if (nonzerosI > 1 || nonzerosJ > 1)
      {
        return false;
      }
    }
    return true;
  };

  /* Use `PokeMatrix` around the call to `GetBounds()` to extend box.
   * Only gives the thightest bounds if the transformation is axis-aligned. */
  const auto extendBoxAxisAligned = [&](vtkProp3D* prop3d, vtkBoundingBox& box)
  {
    const vtkNew<vtkMatrix4x4> tmpMatrix;
    vtkMatrix4x4::Multiply4x4(matrix, prop3d->GetMatrix(), tmpMatrix);
    prop3d->PokeMatrix(tmpMatrix);

    box.AddBounds(prop3d->GetBounds());

    prop3d->PokeMatrix(nullptr);
  };

  /* Use custom logic to extend box.
   * Should give the tightest bounds even when non-axis-aligned.
   * Only implemented for `vtkPolyDataMapper`-based actors. */
  const auto extendBoxArbitrary = [&](vtkProp3D* prop3d, vtkBoundingBox& box)
  {
    vtkActor* actor = vtkActor::SafeDownCast(prop3d);
    if (actor)
    {
      vtkPolyDataMapper* polyMapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper());
      if (polyMapper)
      {
        vtkPolyData* polydata = polyMapper->GetInput();
        if (polydata)
        {
          vtkNew<vtkMatrix4x4> tmpMatrix;
          vtkMatrix4x4::Multiply4x4(matrix, actor->GetMatrix(), tmpMatrix);
          double p[4] = { 0, 0, 0, 1 };
          double q[4];
          for (vtkIdType i = 0; i < polydata->GetNumberOfPoints(); ++i)
          {
            polydata->GetPoint(i, p);
            tmpMatrix->MultiplyPoint(p, q);
            box.AddPoint(q);
          }
          return;
        }
      }
    }
    assert(false); /* custom bounds calculations not implemented for this `vtkProp3D` */
  };

  const bool isAxisAligned = isMatrixAxisAligned(matrix);
  vtkBoundingBox box;

  /* use `ComputeVisiblePropBounds()`'s logic to iterate `vtkProp3D`s contributing to the bounds */
  vtkProp* prop;
  vtkCollectionSimpleIterator pit;
  for (this->Props->InitTraversal(pit); (prop = this->Props->GetNextProp(pit));)
  {
    if (prop->GetVisibility() && prop->GetUseBounds())
    {
      const double* bounds = prop->GetBounds();
      if (bounds != nullptr && vtkMath::AreBoundsInitialized(bounds))
      {
        vtkProp3D* prop3d = vtkProp3D::SafeDownCast(prop);
        if (prop3d)
        {
          if (isAxisAligned)
          {
            extendBoxAxisAligned(prop3d, box);
          }
          else
          {
            extendBoxArbitrary(prop3d, box);
          }
        }
      }
    }
  }

  return box;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseCache(bool useCache)
{
  if (this->UseCache != useCache)
  {
    this->UseCache = useCache;

    this->HasValidHDRIReader = false;
    this->HasValidHDRIHash = false;
    this->HasValidHDRITexture = false;
    this->HasValidHDRILUT = false;
    this->HasValidHDRISH = false;
    this->HasValidHDRISpec = false;

    this->HDRIReaderConfigured = false;
    this->HDRIHashConfigured = false;
    this->HDRITextureConfigured = false;
    this->HDRILUTConfigured = false;
    this->HDRISphericalHarmonicsConfigured = false;
    this->HDRISpecularConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetHDRIFile(const std::optional<fs::path>& hdriFile)
{
  std::string hdriFileStr;
  if (hdriFile.has_value())
  {
    hdriFileStr = hdriFile.value().string();
  }

  // Check HDRI is different than current one
  if (this->HDRIFile != hdriFileStr)
  {
    this->HDRIFile = hdriFileStr;

    this->TextActorsConfigured = false;
    this->RenderPassesConfigured = false;

    this->HasValidHDRIReader = false;
    this->HasValidHDRIHash = false;
    this->HasValidHDRITexture = false;
    this->HasValidHDRISH = false;
    this->HasValidHDRISpec = false;

    this->HDRIReaderConfigured = false;
    this->HDRIHashConfigured = false;
    this->HDRITextureConfigured = false;
    this->HDRISphericalHarmonicsConfigured = false;
    this->HDRISpecularConfigured = false;
    this->HDRISkyboxConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseImageBasedLighting(bool use)
{
  if (use != this->GetUseImageBasedLighting())
  {
    this->Superclass::SetUseImageBasedLighting(use);

    this->HDRIReaderConfigured = false;
    this->HDRIHashConfigured = false;
    this->HDRITextureConfigured = false;
    this->HDRILUTConfigured = false;
    this->HDRISphericalHarmonicsConfigured = false;
    this->HDRISpecularConfigured = false;

    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetCachePath(const std::string& cachePath)
{
  if (this->CachePath != cachePath)
  {
    this->CachePath = cachePath;
    this->TextActorsConfigured = false;
    this->RenderPassesConfigured = false;

    this->HasValidHDRILUT = false;
    this->HasValidHDRISH = false;
    this->HasValidHDRISpec = false;

    this->HDRILUTConfigured = false;
    this->HDRISphericalHarmonicsConfigured = false;
    this->HDRISpecularConfigured = false;

    if (this->HasValidHDRIHash)
    {
      this->CreateCacheDirectory();
    }
  }
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::CheckForSHCache(std::string& path)
{
  if (!this->UseCache)
  {
    return false;
  }
  assert(this->HasValidHDRIHash);
  path = this->CachePath + "/" + this->HDRIHash + "/sh.vtt";
  return vtksys::SystemTools::FileExists(path, true);
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::CheckForSpecCache(std::string& path)
{
  if (!this->UseCache)
  {
    return false;
  }
  assert(this->HasValidHDRIHash);
  path = this->CachePath + "/" + this->HDRIHash + "/specular.vtm";
  return vtksys::SystemTools::FileExists(path, true);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRI()
{
  if (!this->HDRIReaderConfigured)
  {
    this->ConfigureHDRIReader();
  }

  if (!this->HDRIHashConfigured)
  {
    this->ConfigureHDRIHash();
  }

  if (!this->HDRITextureConfigured)
  {
    this->ConfigureHDRITexture();
  }

  if (!this->HDRILUTConfigured)
  {
    this->ConfigureHDRILUT();
  }

  if (!this->HDRISphericalHarmonicsConfigured)
  {
    this->ConfigureHDRISphericalHarmonics();
  }

  if (!this->HDRISpecularConfigured)
  {
    this->ConfigureHDRISpecular();
  }

  if (!this->HDRISkyboxConfigured)
  {
    this->ConfigureHDRISkybox();
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRIReader()
{
  if (!this->HasValidHDRIReader && (this->HDRISkyboxVisible || this->GetUseImageBasedLighting()))
  {
    this->HDRIReader = nullptr;
    if (!this->HDRIFile.empty())
    {
      if (!vtksys::SystemTools::FileExists(this->HDRIFile, true))
      {
        F3DLog::Print(
          F3DLog::Severity::Warning, std::string("HDRI file does not exist ") + this->HDRIFile);
      }
      else
      {
        this->HDRIReader = vtkSmartPointer<vtkImageReader2>::Take(
          vtkImageReader2Factory::CreateImageReader2(this->HDRIFile.c_str()));
        if (this->HDRIReader)
        {
          this->HDRIReader->SetFileName(this->HDRIFile.c_str());
          const std::filesystem::path hdriPath(this->HDRIFile);
          this->UIActor->SetHDRIFileName(hdriPath.filename().string().c_str());
        }
        else
        {
          F3DLog::Print(F3DLog::Severity::Warning,
            std::string("Cannot open HDRI file ") + this->HDRIFile +
              std::string(". Using default HDRI"));
        }
      }
    }

    if (!this->HDRIReader)
    {
      // No HDRI set, use default
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251016)
      this->HDRIReader = vtkSmartPointer<vtkHDRReader>::New();
      vtkNew<vtkMemoryResourceStream> stream;
      stream->SetBuffer(F3DDefaultHDRI, sizeof(F3DDefaultHDRI));
      this->HDRIReader->SetStream(stream);
      this->HDRIHash = "default_hdr";
#else
      this->HDRIReader = vtkSmartPointer<vtkPNGReader>::New();
      this->HDRIReader->SetMemoryBuffer(F3DDefaultHDRI);
      this->HDRIReader->SetMemoryBufferLength(sizeof(F3DDefaultHDRI));
      this->HDRIHash = "default_png";
#endif

      // Handled HDRI hash here, no hash computation needed
      this->HasValidHDRIHash = true;
      this->CreateCacheDirectory();
      this->HDRIHashConfigured = true;
    }
    this->HasValidHDRIReader = true;
  }
  this->HDRIReaderConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRIHash()
{
  if (!this->HasValidHDRIHash && this->GetUseImageBasedLighting() && this->HasValidHDRIReader)
  {
    // Compute HDRI MD5, here we know the HDRIFile is not empty
    this->HDRIHash = ::ComputeFileHash(this->HDRIFile);
    this->HasValidHDRIHash = true;
    this->CreateCacheDirectory();
    this->HDRIHashConfigured = true;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRITexture()
{
  if (!this->HasValidHDRITexture)
  {
    bool needHDRITexture = this->HDRISkyboxVisible || this->GetUseImageBasedLighting();

    if (this->HasValidHDRIHash)
    {
      std::string dummy;
      needHDRITexture = this->HDRISkyboxVisible ||
        (this->GetUseImageBasedLighting() &&
          (!this->CheckForSHCache(dummy) || !this->CheckForSpecCache(dummy) ||
            this->UseRaytracing));
    }

    if (needHDRITexture)
    {
      assert(this->HasValidHDRIReader);
      this->HDRIReader->Update();

      this->HDRITexture = vtkSmartPointer<vtkTexture>::New();
      this->HDRITexture->SetColorModeToDirectScalars();
      this->HDRITexture->MipmapOn();
      this->HDRITexture->InterpolateOn();

#ifdef F3D_USE_GLES
      // with OpenGL ES, we need to add an alpha channel because RGB32F is not filterable
      vtkImageData* rgb = this->HDRIReader->GetOutput();

      if (rgb->GetNumberOfScalarComponents() == 3 && rgb->GetScalarType() == VTK_FLOAT)
      {
        vtkNew<vtkImageData> alpha;
        alpha->SetDimensions(rgb->GetDimensions());
        alpha->AllocateScalars(VTK_FLOAT, 1);
        std::fill_n(
          static_cast<float*>(alpha->GetScalarPointer()), alpha->GetNumberOfPoints(), 1.0f);

        vtkNew<vtkImageAppendComponents> append;
        append->AddInputData(rgb);
        append->AddInputData(alpha);
        append->Update();
        this->HDRITexture->SetInputConnection(append->GetOutputPort());
      }
      else
      {
        this->HDRITexture->SetInputConnection(this->HDRIReader->GetOutputPort());
      }
#else
      this->HDRITexture->SetInputConnection(this->HDRIReader->GetOutputPort());
#endif

      // 8-bit textures are usually gamma-corrected
      if (this->HDRIReader->GetOutput() &&
        this->HDRIReader->GetOutput()->GetScalarType() == VTK_UNSIGNED_CHAR)
      {
        this->HDRITexture->UseSRGBColorSpaceOn();
      }
      this->HasValidHDRITexture = true;
    }
    else
    {
      // IBL without textures has been added in VTK in
      // https://gitlab.kitware.com/vtk/vtk/-/merge_requests/10454
      this->HDRITexture = nullptr;
      this->HasValidHDRITexture = false;
    }
  }

  if (this->GetUseImageBasedLighting())
  {
    this->SetEnvironmentTexture(this->HDRITexture);
  }
  else
  {
    this->SetEnvironmentTexture(nullptr);
  }

  this->HDRITextureConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRILUT()
{
  if (this->GetUseImageBasedLighting() && !this->HasValidHDRILUT)
  {
    vtkF3DCachedLUTTexture* lut = vtkF3DCachedLUTTexture::SafeDownCast(this->EnvMapLookupTable);
    assert(lut);

    // Check LUT cache
    const std::string lutCachePath = this->CachePath + "/lut.vti";
    const bool lutCacheExists =
      this->UseCache && vtksys::SystemTools::FileExists(lutCachePath, true);
    if (lutCacheExists)
    {
      lut->SetFileName(lutCachePath.c_str());
      lut->UseCacheOn();
    }
    else
    {
      if (!lut->GetTextureObject() || !this->HasValidHDRILUT)
      {
        lut->UseCacheOff();
        lut->Load(this);
        lut->PostRender(this);
      }
      assert(lut->GetTextureObject());

      if (!this->CachePath.empty())
      {
        if (this->UseCache)
        {
          const vtkSmartPointer<vtkImageData> img =
            ::SaveTextureToImage(lut->GetTextureObject(), GL_TEXTURE_2D, 0, lut->GetLUTSize());
          assert(img);

          vtkNew<vtkXMLImageDataWriter> writer;
          writer->SetFileName(lutCachePath.c_str());
          writer->SetInputData(img);
          writer->Write();
        }
      }
      else
      {
        F3DLog::Print(F3DLog::Severity::Warning,
          "Cannot cache HDRI LUT texture as no cache path has been set.");
      }
    }
    this->HasValidHDRILUT = true;
  }
  this->HDRILUTConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRISphericalHarmonics()
{
  if (this->GetUseImageBasedLighting() && !this->HasValidHDRISH)
  {
    // Check spherical harmonics cache
    std::string shCachePath;
    if (this->CheckForSHCache(shCachePath))
    {
      vtkNew<vtkXMLTableReader> reader;
      reader->SetFileName(shCachePath.c_str());
      reader->Update();

      this->SphericalHarmonics = vtkFloatArray::SafeDownCast(reader->GetOutput()->GetColumn(0));
    }
    else
    {
      if (!this->SphericalHarmonics ||
        this->HDRITexture->GetInput()->GetMTime() > this->SphericalHarmonics->GetMTime() ||
        !this->HasValidHDRISH)
      {
        vtkNew<vtkSphericalHarmonics> sh;
        sh->SetInputData(this->HDRITexture->GetInput());
        sh->Update();
        this->SphericalHarmonics = vtkFloatArray::SafeDownCast(
          vtkTable::SafeDownCast(sh->GetOutputDataObject(0))->GetColumn(0));
      }

      if (!this->CachePath.empty())
      {
        if (this->UseCache)
        {
          // Create spherical harmonics cache file
          vtkNew<vtkTable> table;
          table->AddColumn(this->SphericalHarmonics);

          vtkNew<vtkXMLTableWriter> writer;
          writer->SetInputData(table);
          writer->SetFileName(shCachePath.c_str());
          writer->Write();
        }
      }
      else
      {
        F3DLog::Print(F3DLog::Severity::Warning,
          "Cannot cache HDRI Spherical Harmonics as no cache path has been set.");
      }
    }
    this->HasValidHDRISH = true;
  }
  this->HDRISphericalHarmonicsConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRISpecular()
{
  if (this->GetUseImageBasedLighting() && !this->HasValidHDRISpec)
  {
    vtkF3DCachedSpecularTexture* spec =
      vtkF3DCachedSpecularTexture::SafeDownCast(this->EnvMapPrefiltered);
    assert(spec);

    // Check specular cache
    std::string specCachePath;
    if (this->CheckForSpecCache(specCachePath))
    {
      spec->SetFileName(specCachePath.c_str());
      spec->UseCacheOn();
    }
    else
    {
      if (!spec->GetTextureObject() || !this->HasValidHDRISpec)
      {
        spec->UseCacheOff();
        spec->Load(this);
        spec->PostRender(this);
      }
      assert(spec->GetTextureObject());

      if (!this->CachePath.empty())
      {
        if (this->UseCache)
        {
          const unsigned int nbLevels = spec->GetPrefilterLevels();
          const unsigned int size = spec->GetPrefilterSize();

          vtkNew<vtkMultiBlockDataSet> mb;
          mb->SetNumberOfBlocks(nbLevels);

          for (unsigned int i = 0; i < nbLevels; i++)
          {
            const vtkSmartPointer<vtkImageData> img = ::SaveTextureToImage(
              spec->GetTextureObject(), GL_TEXTURE_CUBE_MAP_POSITIVE_X, i, size >> i);
            assert(img);
            mb->SetBlock(i, img);
          }

          vtkNew<vtkXMLMultiBlockDataWriter> writer;
          writer->SetCompressorTypeToNone();
          writer->SetDataModeToAppended();
          writer->EncodeAppendedDataOff();
          writer->SetHeaderTypeToUInt64();
          writer->SetFileName(specCachePath.c_str());
          writer->SetInputData(mb);
          writer->Write();
        }
      }
      else
      {
        F3DLog::Print(F3DLog::Severity::Warning,
          "Cannot cache HDRI Specular texture as no cache path has been set.");
      }
    }
    this->HasValidHDRISpec = true;
  }

  this->HDRISpecularConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureHDRISkybox()
{
  this->SkyboxActor->SetTexture(this->HDRITexture);
  this->SkyboxActor->SetVisibility(this->HDRISkyboxVisible);
  this->HDRISkyboxConfigured = true;
}

//----------------------------------------------------------------------------
double vtkF3DRenderer::GetDPIScale()
{
  std::string forceDpiStr;
  if (vtksys::SystemTools::GetEnv("CTEST_F3D_FORCE_DPI_SCALE", forceDpiStr))
  {
    try
    {
      return std::stod(forceDpiStr);
    }
    catch (const std::exception&)
    {
      // silently ignore invalid values
    }
  }

#ifdef __APPLE__
  constexpr int baseDPI = 72;
#else
  constexpr int baseDPI = 96;
#endif

  if (this->DPIAware && this->GetRenderWindow()->DetectDPI())
  {
    // In the CI, DetectDPI() returns 0, even if .Xresources contains Xft.dpi
    // xvfb seems to ignore it, so we cannot cover this line
    return static_cast<double>(this->GetRenderWindow()->GetDPI()) / baseDPI; // LCOV_EXCL_LINE
  }
  return 1.0;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureTextActors()
{
  // Font
  std::string fontFileStr;
  if (this->FontFile.has_value())
  {
    fontFileStr = this->FontFile.value().string();
  }

  if (!fontFileStr.empty())
  {
    if (vtksys::SystemTools::FileExists(fontFileStr, true))
    {
      this->UIActor->SetFontFile(fontFileStr);
    }
    else
    {
      F3DLog::Print(
        F3DLog::Severity::Warning, std::string("Cannot find \"") + fontFileStr + "\" font file.");
    }
  }

  this->UIActor->SetFontColor(this->FontColor);
  this->UIActor->SetFontScale(this->FontScale * this->GetDPIScale());

  this->TextActorsConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetLineWidth(const std::optional<double>& lineWidth)
{
  if (this->LineWidth != lineWidth)
  {
    this->LineWidth = lineWidth;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetPointSize(const std::optional<double>& pointSize)
{
  if (this->PointSize != pointSize)
  {
    this->PointSize = pointSize;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetFontFile(const std::optional<fs::path>& fontFile)
{
  auto preferred = fontFile;
  if (!preferred.has_value() || preferred->empty())
  {
    for (const char* candidate : { "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
           "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
           "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc" })
    {
      if (fs::is_regular_file(candidate))
      {
        preferred = fs::path(candidate);
        break;
      }
    }
  }
  if (this->FontFile != preferred)
  {
    this->FontFile = preferred;
    this->TextActorsConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetFontScale(const double fontScale)
{
  if (this->FontScale != fontScale)
  {
    this->FontScale = fontScale;
    this->TextActorsConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetFontColor(const std::array<double, 3>& color)
{
  if (this->FontColor != color)
  {
    this->FontColor = color;
    this->TextActorsConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetDPIAware(bool enable)
{
  if (this->DPIAware != enable)
  {
    this->DPIAware = enable;
    this->TextActorsConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBackdropColor(const std::array<double, 3>& color)
{
  this->UIActor->SetBackdropColor(color);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBackdropOpacity(const double backdropOpacity)
{
  this->UIActor->SetBackdropOpacity(backdropOpacity);
  // Adjust axis opacity to visually match ImGui background (VTK appears darker)
  this->ModernAxisBackdropOpacity = backdropOpacity - 0.3;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBackground(const double* color)
{
  this->Superclass::SetBackground(color);
  this->TextActorsConfigured = false;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetLightIntensity(const double intensityFactor)
{
  if (this->LightIntensity != intensityFactor)
  {
    this->LightIntensity = intensityFactor;
    this->LightIntensitiesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetFilenameInfo(const std::string& info)
{
  this->UIActor->SetFileName(info);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetDropZoneInfo(const std::string& info)
{
  this->UIActor->SetDropText(info);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetDropZoneBinds(
  const std::vector<std::pair<std::string, std::string>>& dropZoneBinds)
{
  this->UIActor->SetDropBinds(dropZoneBinds);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBlendingMode(BlendingMode mode)
{
  if (this->BlendingModeEnabled != mode)
  {
    this->BlendingModeEnabled = mode;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
vtkF3DRenderer::BlendingMode vtkF3DRenderer::GetBlendingMode() const
{
  return this->BlendingModeEnabled;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseBlurBackground(bool use)
{
  if (this->UseBlurBackground != use)
  {
    this->UseBlurBackground = use;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBackfaceType(const std::optional<std::string>& backfaceType)
{
  if (this->BackfaceType != backfaceType)
  {
    this->BackfaceType = backfaceType;
    this->RenderPassesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBlurCircleOfConfusionRadius(double radius)
{
  if (this->CircleOfConfusionRadius != radius)
  {
    this->CircleOfConfusionRadius = radius;
    this->RenderPassesConfigured = false;
  }
}
//----------------------------------------------------------------------------
void vtkF3DRenderer::SetNormalGlyphScaleMultiplier(double multiplier)
{
  this->NormalGlyphScaleMultiplier = multiplier;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseSSAOPass(bool use)
{
  if (this->UseSSAOPass != use)
  {
    this->UseSSAOPass = use;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetFinalShader(const std::optional<std::string>& finalShader)
{
  if (this->FinalShader != finalShader)
  {
    this->FinalShader = finalShader;
    this->RenderPassesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetAntiAliasingMode(AntiAliasingMode mode)
{
  if (this->AntiAliasingModeEnabled != mode)
  {
    this->AntiAliasingModeEnabled = mode;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
    this->GridAxesConfigured = false;
  }
}

//----------------------------------------------------------------------------
vtkF3DRenderer::AntiAliasingMode vtkF3DRenderer::GetAntiAliasingMode() const
{
  return this->AntiAliasingModeEnabled;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseToneMappingPass(bool use)
{
  if (this->UseToneMappingPass != use)
  {
    this->UseToneMappingPass = use;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetDisplayDepth(bool use)
{
  if (this->DisplayDepth != use)
  {
    this->DisplayDepth = use;
    this->RenderPassesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseRaytracing(bool use)
{
  if (this->UseRaytracing != use)
  {
    this->UseRaytracing = use;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetRaytracingSamples(int samples)
{
  if (this->RaytracingSamples != samples)
  {
    this->RaytracingSamples = samples;
    this->RenderPassesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseRaytracingDenoiser(bool use)
{
  if (this->UseRaytracingDenoiser != use)
  {
    this->UseRaytracingDenoiser = use;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowTimer(bool show)
{
  if (this->TimerVisible != show)
  {
    this->TimerVisible = show;
    this->UIActor->SetFpsCounterVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowFilename(bool show)
{
  if (this->FilenameVisible != show)
  {
    this->FilenameVisible = show;
    this->UIActor->SetFileNameVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowMetaData(bool show)
{
  if (this->MetaDataVisible != show)
  {
    this->MetaDataVisible = show;
    this->UIActor->SetMetaDataVisibility(show);
    this->MetaDataConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowHDRIFilename(bool show)
{
  if (this->HDRIFilenameVisible != show)
  {
    this->HDRIFilenameVisible = show;
    this->UIActor->SetHDRIFileNameVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureMetaData()
{
  this->UIActor->SetMetaDataVisibility(this->MetaDataVisible);
  if (this->MetaDataVisible)
  {
    assert(this->Importer);
    this->UIActor->SetMetaData(this->Importer->GetMetaDataDescription());
  }
  this->MetaDataConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetSceneHierarchyMaxWidth(const int maxWidth)
{
  this->UIActor->SetSceneHierarchyMaxWidth(maxWidth);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowSceneHierarchy(bool show)
{
  if (this->SceneHierarchyVisible != show)
  {
    this->SceneHierarchyVisible = show;
    this->UIActor->SetSceneHierarchyVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowCheatSheet(bool show)
{
  if (this->CheatSheetVisible != show)
  {
    this->CheatSheetVisible = show;
    this->UIActor->SetCheatSheetVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowConsole(bool show)
{
  if (this->ConsoleVisible != show)
  {
    this->ConsoleVisible = show;
    this->UIActor->SetConsoleVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowMinimalConsole(bool show)
{
  if (this->MinimalConsoleVisible != show)
  {
    this->MinimalConsoleVisible = show;
    this->UIActor->SetMinimalConsoleVisibility(show);
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureCheatSheet(const std::vector<vtkF3DUIActor::CheatSheetGroup>& info)
{
  if (this->CheatSheetVisible)
  {
    this->UIActor->SetCheatSheet(info);
    this->CheatSheetConfigured = true;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowDropZone(bool show)
{
  if (this->DropZoneVisible != show)
  {
    this->DropZoneVisible = show;
    this->UIActor->SetDropZoneVisibility(show);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowDropZoneLogo(bool show)
{
  if (this->DropZoneLogoVisible != show)
  {
    this->DropZoneLogoVisible = show;
    this->UIActor->SetDropZoneLogoVisibility(show);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowHDRISkybox(bool show)
{
  if (this->HDRISkyboxVisible != show)
  {
    this->HDRISkyboxVisible = show;

    this->HDRIReaderConfigured = false;
    this->HDRITextureConfigured = false;
    this->HDRISkyboxConfigured = false;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowArmature(bool show)
{
  if (this->ArmatureVisible != show)
  {
    this->ArmatureVisible = show;
    this->RenderPassesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowNotification(bool show)
{
  this->UIActor->SetNotificationVisibility(show);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowBindings(bool show)
{
  this->UIActor->SetBindingsVisibility(show);
}

namespace
{
void ComputeClipFrame(
  double yawDeg, double pitchDeg, double rollDeg, bool flipped, double u[3], double v[3], double n[3])
{
  constexpr double degToRad = 3.14159265358979323846 / 180.0;
  const double cy = std::cos(yawDeg * degToRad);
  const double sy = std::sin(yawDeg * degToRad);
  const double cp = std::cos(pitchDeg * degToRad);
  const double sp = std::sin(pitchDeg * degToRad);
  const double cr = std::cos(rollDeg * degToRad);
  const double sr = std::sin(rollDeg * degToRad);

  // R = Rz(yaw) * Ry(pitch) * Rx(roll) applied to base frame (u0=X, v0=Y, n0=Z)
  u[0] = cy * cp;
  u[1] = sy * cp;
  u[2] = -sp;

  v[0] = cy * sp * sr - sy * cr;
  v[1] = sy * sp * sr + cy * cr;
  v[2] = cp * sr;

  n[0] = cy * sp * cr + sy * sr;
  n[1] = sy * sp * cr - cy * sr;
  n[2] = cp * cr;

  if (flipped)
  {
    n[0] = -n[0];
    n[1] = -n[1];
    n[2] = -n[2];
  }
}

double WrapClipAngle(double deg)
{
  while (deg > 180.0)
  {
    deg -= 360.0;
  }
  while (deg < -180.0)
  {
    deg += 360.0;
  }
  return deg;
}
}

//----------------------------------------------------------------------------
vtkF3DRenderer::ClipState& vtkF3DRenderer::GetClipState()
{
  return this->Clip;
}

//----------------------------------------------------------------------------
const vtkF3DRenderer::ClipState& vtkF3DRenderer::GetClipState() const
{
  return this->Clip;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetClipEnabled() const
{
  return this->Clip.Enabled;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetClipPickToPlace() const
{
  return this->Clip.PickToPlace;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetClipDragInViewport() const
{
  return this->Clip.DragInViewport;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::RefreshClipBounds()
{
  double bounds[6];
  this->ComputeVisiblePropBounds(bounds);
  if (bounds[0] <= bounds[1] && bounds[2] <= bounds[3] && bounds[4] <= bounds[5])
  {
    for (int i = 0; i < 6; ++i)
    {
      this->Clip.Bounds[i] = bounds[i];
    }
    this->Clip.BoundsValid = true;
    if (!this->Clip.OriginInitialized)
    {
      this->Clip.Origin[0] = 0.5 * (bounds[0] + bounds[1]);
      this->Clip.Origin[1] = 0.5 * (bounds[2] + bounds[3]);
      this->Clip.Origin[2] = 0.5 * (bounds[4] + bounds[5]);
      this->Clip.OriginInitialized = true;
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::GetClipEffectiveNormal(double normal[3]) const
{
  double u[3], v[3];
  ComputeClipFrame(
    this->Clip.Yaw, this->Clip.Pitch, this->Clip.Roll, this->Clip.Flipped, u, v, normal);
}

//----------------------------------------------------------------------------
double vtkF3DRenderer::GetClipNormalOffset() const
{
  if (!this->Clip.BoundsValid)
  {
    return 0.0;
  }
  double n[3];
  this->GetClipEffectiveNormal(n);
  const double cx = 0.5 * (this->Clip.Bounds[0] + this->Clip.Bounds[1]);
  const double cy = 0.5 * (this->Clip.Bounds[2] + this->Clip.Bounds[3]);
  const double cz = 0.5 * (this->Clip.Bounds[4] + this->Clip.Bounds[5]);
  return (this->Clip.Origin[0] - cx) * n[0] + (this->Clip.Origin[1] - cy) * n[1] +
    (this->Clip.Origin[2] - cz) * n[2];
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipNormalOffset(double offset)
{
  this->RefreshClipBounds();
  const double current = this->GetClipNormalOffset();
  this->StepClipAlongNormal(offset - current);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::StepClipAlongNormal(double distance)
{
  if (!this->Clip.Enabled || std::abs(distance) < 1e-12)
  {
    return;
  }
  this->RefreshClipBounds();
  double n[3];
  this->GetClipEffectiveNormal(n);
  this->Clip.Origin[0] += distance * n[0];
  this->Clip.Origin[1] += distance * n[1];
  this->Clip.Origin[2] += distance * n[2];
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::StepClipNormalized(double fraction)
{
  if (!this->Clip.Enabled)
  {
    return;
  }
  this->RefreshClipBounds();
  if (!this->Clip.BoundsValid)
  {
    return;
  }
  const double dx = this->Clip.Bounds[1] - this->Clip.Bounds[0];
  const double dy = this->Clip.Bounds[3] - this->Clip.Bounds[2];
  const double dz = this->Clip.Bounds[5] - this->Clip.Bounds[4];
  const double diag = std::sqrt(dx * dx + dy * dy + dz * dz);
  this->StepClipAlongNormal(fraction * 0.5 * diag);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipEnabled(bool enabled)
{
  this->Clip.Enabled = enabled;
  if (enabled)
  {
    this->RefreshClipBounds();
  }
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ToggleClipping()
{
  if (!this->Clip.Enabled)
  {
    this->Clip.Enabled = true;
    this->Clip.PanelVisible = true;
    this->RefreshClipBounds();
  }
  else
  {
    this->Clip.Enabled = false;
    this->Clip.PanelVisible = false;
  }
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipAxisPreset(int axis, bool flipped)
{
  if (axis < 0 || axis > 2)
  {
    this->SetClipEnabled(false);
    return;
  }
  if (axis == 0)
  {
    this->Clip.Yaw = 0.0;
    this->Clip.Pitch = 90.0;
    this->Clip.Roll = 0.0;
  }
  else if (axis == 1)
  {
    this->Clip.Yaw = 0.0;
    this->Clip.Pitch = 0.0;
    this->Clip.Roll = -90.0;
  }
  else
  {
    this->Clip.Yaw = 0.0;
    this->Clip.Pitch = 0.0;
    this->Clip.Roll = 0.0;
  }
  this->Clip.Flipped = flipped;
  this->Clip.Enabled = true;
  this->RefreshClipBounds();
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::FlipClipPlane()
{
  this->Clip.Flipped = !this->Clip.Flipped;
  if (this->Clip.Enabled)
  {
    this->ApplyClipping();
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipOrigin(double x, double y, double z)
{
  this->Clip.Origin[0] = x;
  this->Clip.Origin[1] = y;
  this->Clip.Origin[2] = z;
  this->Clip.OriginInitialized = true;
  if (this->Clip.Enabled)
  {
    this->ApplyClipping();
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipAngles(double yaw, double pitch, double roll)
{
  this->Clip.Yaw = WrapClipAngle(yaw);
  this->Clip.Pitch = WrapClipAngle(pitch);
  this->Clip.Roll = WrapClipAngle(roll);
  if (this->Clip.Enabled)
  {
    this->ApplyClipping();
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipPlaneVisible(bool visible)
{
  this->Clip.PlaneVisible = visible;
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ResetClipPlane()
{
  this->Clip.OriginInitialized = false;
  this->RefreshClipBounds();
  this->Clip.Yaw = 0.0;
  this->Clip.Pitch = 90.0;
  this->Clip.Roll = 0.0;
  this->Clip.Flipped = false;
  this->Clip.Plane2Enabled = false;
  this->Clip.Plane2Offset = 0.0;
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::PickClipOrigin(int x, int y)
{
  if (!this->Clip.Enabled)
  {
    return false;
  }
  double pos[3];
  double faceNormal[3] = { 0.0, 0.0, 0.0 };
  if (!this->PickModelActor(x, y, pos, this->Clip.AlignToFaceNormal ? faceNormal : nullptr))
  {
    return false;
  }
  this->Clip.Origin[0] = pos[0];
  this->Clip.Origin[1] = pos[1];
  this->Clip.Origin[2] = pos[2];
  this->Clip.OriginInitialized = true;

  if (this->Clip.AlignToFaceNormal)
  {
    const double len = std::sqrt(
      faceNormal[0] * faceNormal[0] + faceNormal[1] * faceNormal[1] + faceNormal[2] * faceNormal[2]);
    if (len > 1e-9)
    {
      const double nx = faceNormal[0] / len;
      const double ny = faceNormal[1] / len;
      const double nz = std::clamp(faceNormal[2] / len, -1.0, 1.0);
      constexpr double radToDeg = 180.0 / 3.14159265358979323846;
      this->Clip.Pitch = std::acos(nz) * radToDeg;
      this->Clip.Yaw = (nx * nx + ny * ny > 1e-12) ? (std::atan2(ny, nx) * radToDeg) : 0.0;
      this->Clip.Roll = 0.0;
      this->Clip.Flipped = false;
    }
  }
  this->ApplyClipping();
  return true;
}

//----------------------------------------------------------------------------
vtkActor* vtkF3DRenderer::PickModelActor(int x, int y, double hitPosition[3], double hitNormal[3])
{
  if (!this->Importer)
  {
    return nullptr;
  }

  constexpr double exactTolerance = 1e-5;
  constexpr double edgeTolerance = 0.001;
  constexpr double marginFactor = 4.0;

  // Conservative ray / expanded-AABB pre-filter before picker/locator setup.
  // The pick ray and world-space margins come from VTK's own display-to-world
  // transform. Any non-finite, degenerate or uncertain projection state
  // disables culling and keeps every candidate.
  bool cullEnabled = false;
  double rayOrigin[3] = { 0.0, 0.0, 0.0 };
  double rayDir[3] = { 0.0, 0.0, 0.0 };
  double rayDirLength = 0.0;
  double exactMargin = 0.0;
  double edgeMargin = 0.0;

  {
    vtkRenderWindow* window = this->GetRenderWindow();
    vtkCamera* camera = this->GetActiveCamera();
    const int* windowSize = window ? window->GetSize() : nullptr;
    const double* viewport = this->GetViewport();
    bool valid = window && camera && windowSize && windowSize[0] > 0 && windowSize[1] > 0 &&
      viewport && viewport[2] > viewport[0] && viewport[3] > viewport[1];
    for (int i = 0; valid && i < 4; ++i)
    {
      valid = std::isfinite(viewport[i]);
    }
    if (valid)
    {
      auto finiteVec = [](const vtkVector3d& v)
      {
        return std::isfinite(v.GetX()) && std::isfinite(v.GetY()) && std::isfinite(v.GetZ());
      };
      const double winW = static_cast<double>(windowSize[0]);
      const double winH = static_cast<double>(windowSize[1]);
      const vtkVector3d nearPick = this->DisplayToWorld(vtkVector3d(x, y, 0.0));
      const vtkVector3d farPick = this->DisplayToWorld(vtkVector3d(x, y, 1.0));
      const vtkVector3d nearMin = this->DisplayToWorld(vtkVector3d(0.0, 0.0, 0.0));
      const vtkVector3d nearMax = this->DisplayToWorld(vtkVector3d(winW, winH, 0.0));
      const vtkVector3d farMin = this->DisplayToWorld(vtkVector3d(0.0, 0.0, 1.0));
      const vtkVector3d farMax = this->DisplayToWorld(vtkVector3d(winW, winH, 1.0));
      valid = finiteVec(nearPick) && finiteVec(farPick) && finiteVec(nearMin) &&
        finiteVec(nearMax) && finiteVec(farMin) && finiteVec(farMax);
      if (valid)
      {
        rayOrigin[0] = nearPick.GetX();
        rayOrigin[1] = nearPick.GetY();
        rayOrigin[2] = nearPick.GetZ();
        rayDir[0] = farPick.GetX() - nearPick.GetX();
        rayDir[1] = farPick.GetY() - nearPick.GetY();
        rayDir[2] = farPick.GetZ() - nearPick.GetZ();
        rayDirLength = std::hypot(rayDir[0], rayDir[1], rayDir[2]);
        const double nearDiag = std::hypot(nearMax.GetX() - nearMin.GetX(),
          nearMax.GetY() - nearMin.GetY(), nearMax.GetZ() - nearMin.GetZ());
        const double farDiag = std::hypot(farMax.GetX() - farMin.GetX(),
          farMax.GetY() - farMin.GetY(), farMax.GetZ() - farMin.GetZ());
        const double worldDiag = std::max(nearDiag, farDiag);
        // Each pass uses a conservative margin for its own tolerance.
        exactMargin = marginFactor * exactTolerance * worldDiag;
        edgeMargin = marginFactor * edgeTolerance * worldDiag;
        valid = std::isfinite(rayDirLength) && rayDirLength > 1e-12 &&
          std::isfinite(exactMargin) && exactMargin > 0.0 && std::isfinite(edgeMargin) &&
          edgeMargin > 0.0;
      }
    }
    cullEnabled = valid;
  }

  // Anomalous affine or extremely non-uniform transforms keep the actor.
  auto transformIsUncertain = [](vtkActor* actor) -> bool
  {
    vtkMatrix4x4* m = actor->GetMatrix();
    if (!m)
    {
      return true;
    }
    for (int r = 0; r < 4; ++r)
    {
      for (int c = 0; c < 4; ++c)
      {
        if (!std::isfinite(m->Element[r][c]))
        {
          return true;
        }
      }
    }
    if (std::abs(m->Element[3][0]) > 1e-12 || std::abs(m->Element[3][1]) > 1e-12 ||
      std::abs(m->Element[3][2]) > 1e-12 || std::abs(m->Element[3][3] - 1.0) > 1e-12)
    {
      return true;
    }
    double minScale = std::numeric_limits<double>::infinity();
    double maxScale = 0.0;
    for (int c = 0; c < 3; ++c)
    {
      const double scale = std::hypot(m->Element[0][c], m->Element[1][c], m->Element[2][c]);
      minScale = std::min(minScale, scale);
      maxScale = std::max(maxScale, scale);
    }
    return !(minScale > 1e-12 && maxScale <= 1e3 * minScale);
  };

  // Returns false only when the pick ray certainly misses the actor's world
  // bounds expanded by the given margin. Doubtful cases return true.
  auto actorMayBePicked = [&](vtkActor* actor, double margin) -> bool
  {
    if (transformIsUncertain(actor))
    {
      return true;
    }
    double bounds[6];
    actor->GetBounds(bounds);
    for (double b : bounds)
    {
      if (!std::isfinite(b))
      {
        return true;
      }
    }
    if (bounds[0] > bounds[1] || bounds[2] > bounds[3] || bounds[4] > bounds[5])
    {
      return true;
    }

    double tMin = -std::numeric_limits<double>::infinity();
    double tMax = std::numeric_limits<double>::infinity();
    for (int axis = 0; axis < 3; ++axis)
    {
      const double slabMin = bounds[2 * axis] - margin;
      const double slabMax = bounds[2 * axis + 1] + margin;
      if (std::abs(rayDir[axis]) <= 1e-12 * rayDirLength)
      {
        if (rayOrigin[axis] < slabMin || rayOrigin[axis] > slabMax)
        {
          return false;
        }
        continue;
      }
      double t1 = (slabMin - rayOrigin[axis]) / rayDir[axis];
      double t2 = (slabMax - rayOrigin[axis]) / rayDir[axis];
      if (t1 > t2)
      {
        std::swap(t1, t2);
      }
      tMin = std::max(tMin, t1);
      tMax = std::min(tMax, t2);
      if (tMin > tMax)
      {
        return false;
      }
    }
    return true;
  };

  struct PickCandidate
  {
    vtkActor* Actor;
    bool InExact;
  };
  std::vector<PickCandidate> candidates;
  size_t exactCount = 0;
  std::unordered_set<vtkActor*> seenActors;
  auto addCandidate = [&](vtkActor* actor)
  {
    if (!actor || !actor->GetVisibility() || !actor->GetPickable() ||
      actor->GetProperty()->GetOpacity() <= 0.0)
    {
      return;
    }
    if (!seenActors.insert(actor).second)
    {
      return;
    }
    if (cullEnabled && !actorMayBePicked(actor, edgeMargin))
    {
      return;
    }
    if (!this->HasViewProp(actor))
    {
      return;
    }
    const bool inExact = !cullEnabled || actorMayBePicked(actor, exactMargin);
    candidates.push_back({ actor, inExact });
    exactCount += inExact ? 1 : 0;
  };

  for (const auto& item : this->Importer->GetColoringActorsAndMappers())
  {
    addCandidate(item.Actor.GetPointer());
    addCandidate(item.OriginalActor);
  }
  for (int i = 0; i < this->Importer->GetImporterInfoCount(); ++i)
  {
    if (vtkActorCollection* actors =
          this->Importer->GetImporterInfo(i).Importer->GetImportedActors())
    {
      actors->InitTraversal();
      while (vtkActor* actor = actors->GetNextActor())
      {
        addCandidate(actor);
      }
    }
  }

  if (candidates.empty())
  {
    return nullptr;
  }

  auto buildPicker = [&](vtkCellPicker* target, bool exactOnly)
  {
    target->PickFromListOn();
    std::unordered_set<vtkDataSet*> addedLocatorData;
    for (const auto& candidate : candidates)
    {
      if (exactOnly && !candidate.InExact)
      {
        continue;
      }
      target->AddPickList(candidate.Actor);
      if (auto* mapper = vtkPolyDataMapper::SafeDownCast(candidate.Actor->GetMapper()))
      {
        if (vtkDataSet* data = mapper->GetInput())
        {
          if (data->GetNumberOfCells() > 64)
          {
            auto it = this->PickLocators.find(data);
            if (it == this->PickLocators.end())
            {
              vtkNew<vtkStaticCellLocator> loc;
              loc->SetDataSet(data);
              loc->BuildLocator();
              it = this->PickLocators.emplace(data, loc).first;
            }
            if (addedLocatorData.insert(data).second)
            {
              target->AddLocator(it->second);
            }
          }
        }
      }
    }
  };

  vtkSmartPointer<vtkCellPicker> picker = vtkSmartPointer<vtkCellPicker>::New();
  bool hit = false;
  if (exactCount > 0)
  {
    // Pass 1: exact ray-triangle intersection with the narrower candidate set.
    buildPicker(picker, true);
    picker->SetTolerance(exactTolerance);
    hit = picker->Pick(x, y, 0, this) != 0 && picker->GetActor() != nullptr;
  }
  if (!hit)
  {
    // Pass 2: tiny ~2px fallback only when exact ray misses (helps click thin edges)
    if (exactCount != candidates.size())
    {
      picker = vtkSmartPointer<vtkCellPicker>::New();
      buildPicker(picker, false);
    }
    picker->SetTolerance(edgeTolerance);
    hit = picker->Pick(x, y, 0, this) != 0 && picker->GetActor() != nullptr;
  }
  if (!hit)
  {
    return nullptr;
  }

  if (hitPosition)
  {
    picker->GetPickPosition(hitPosition);
  }

  vtkActor* pickedActor = picker->GetActor();
  if (hitNormal)
  {
    hitNormal[0] = hitNormal[1] = hitNormal[2] = 0.0;
    if (vtkDataSet* data = picker->GetDataSet(); data && picker->GetCellId() >= 0)
    {
      if (vtkCell* cell = data->GetCell(picker->GetCellId());
          cell && cell->GetCellDimension() == 2 && cell->GetNumberOfPoints() >= 3)
      {
        auto xform = [&](int idx, double out[3])
        {
          const double* pt = cell->GetPoints()->GetPoint(idx);
          const double loc[4] = { pt[0], pt[1], pt[2], 1.0 };
          double w[4];
          pickedActor->GetMatrix()->MultiplyPoint(loc, w);
          out[0] = w[0] / w[3];
          out[1] = w[1] / w[3];
          out[2] = w[2] / w[3];
        };
        double a[3], b[3], c[3];
        xform(0, a);
        xform(1, b);
        xform(2, c);
        const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
        const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
        hitNormal[0] = uy * vz - uz * vy;
        hitNormal[1] = uz * vx - ux * vz;
        hitNormal[2] = ux * vy - uy * vx;
      }
    }
  }

  for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
  {
    if (coloring.Actor == pickedActor)
    {
      return coloring.OriginalActor;
    }
  }
  return pickedActor;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateClipping()
{
  this->ApplyClipping();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipAxis(int axis)
{
  if (axis < 0 || axis > 2)
  {
    this->SetClipEnabled(false);
    return;
  }
  this->SetClipAxisPreset(axis, false);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipOffset(double offset)
{
  this->RefreshClipBounds();
  if (!this->Clip.BoundsValid)
  {
    return;
  }
  double n[3];
  this->GetClipEffectiveNormal(n);
  const double halfExtent = 0.5 *
    (std::abs(n[0]) * (this->Clip.Bounds[1] - this->Clip.Bounds[0]) +
      std::abs(n[1]) * (this->Clip.Bounds[3] - this->Clip.Bounds[2]) +
      std::abs(n[2]) * (this->Clip.Bounds[5] - this->Clip.Bounds[4]));
  this->SetClipNormalOffset(offset * halfExtent);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetClipFromOptions(int axis, double offset)
{
  if (this->LastOptionClipAxis == axis && this->LastOptionClipOffset == offset)
  {
    return;
  }
  this->LastOptionClipAxis = axis;
  this->LastOptionClipOffset = offset;

  if (axis < 0)
  {
    this->SetClipEnabled(false);
    return;
  }
  const bool flipped = axis >= 3;
  const int baseAxis = flipped ? (axis - 3) : axis;
  if (baseAxis < 0 || baseAxis > 2)
  {
    this->SetClipEnabled(false);
    return;
  }
  this->SetClipAxisPreset(baseAxis, flipped);
  this->SetClipOffset(offset);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateClipPlaneVisual(const double u[3], const double v[3])
{
  const bool show = this->Clip.Enabled && this->Clip.PlaneVisible && this->Clip.BoundsValid;
  if (!show)
  {
    if (this->ClipPlaneActor)
    {
      this->ClipPlaneActor->SetVisibility(false);
    }
    if (this->ClipBorderActor)
    {
      this->ClipBorderActor->SetVisibility(false);
    }
    return;
  }

  const double dx = this->Clip.Bounds[1] - this->Clip.Bounds[0];
  const double dy = this->Clip.Bounds[3] - this->Clip.Bounds[2];
  const double dz = this->Clip.Bounds[5] - this->Clip.Bounds[4];
  const double halfSize = std::max(1e-3, 0.55 * std::sqrt(dx * dx + dy * dy + dz * dz));

  vtkNew<vtkPoints> points;
  points->SetNumberOfPoints(4);
  const double signs[4][2] = { { -1.0, -1.0 }, { 1.0, -1.0 }, { 1.0, 1.0 }, { -1.0, 1.0 } };
  for (int i = 0; i < 4; ++i)
  {
    const double su = signs[i][0] * halfSize;
    const double sv = signs[i][1] * halfSize;
    points->SetPoint(i, this->Clip.Origin[0] + su * u[0] + sv * v[0],
      this->Clip.Origin[1] + su * u[1] + sv * v[1], this->Clip.Origin[2] + su * u[2] + sv * v[2]);
  }

  vtkNew<vtkCellArray> quadCells;
  const vtkIdType quadIds[4] = { 0, 1, 2, 3 };
  quadCells->InsertNextCell(4, quadIds);

  vtkNew<vtkPolyData> quadPoly;
  quadPoly->SetPoints(points);
  quadPoly->SetPolys(quadCells);

  vtkNew<vtkCellArray> lineCells;
  const vtkIdType lineIds[5] = { 0, 1, 2, 3, 0 };
  lineCells->InsertNextCell(5, lineIds);

  vtkNew<vtkPolyData> borderPoly;
  borderPoly->SetPoints(points);
  borderPoly->SetLines(lineCells);

  if (!this->ClipPlaneActor)
  {
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputData(quadPoly);
    this->ClipPlaneActor = vtkSmartPointer<vtkActor>::New();
    this->ClipPlaneActor->SetMapper(mapper);
    this->ClipPlaneActor->SetPickable(false);
    this->ClipPlaneActor->SetUseBounds(false);
    this->ClipPlaneActor->GetProperty()->SetColor(0.24, 0.72, 1.0);
    this->ClipPlaneActor->GetProperty()->SetOpacity(0.16);
    this->ClipPlaneActor->GetProperty()->LightingOff();
    this->AddActor(this->ClipPlaneActor);
  }
  else
  {
    vtkPolyDataMapper::SafeDownCast(this->ClipPlaneActor->GetMapper())->SetInputData(quadPoly);
  }

  if (!this->ClipBorderActor)
  {
    vtkNew<vtkPolyDataMapper> borderMapper;
    borderMapper->SetInputData(borderPoly);
    this->ClipBorderActor = vtkSmartPointer<vtkActor>::New();
    this->ClipBorderActor->SetMapper(borderMapper);
    this->ClipBorderActor->SetPickable(false);
    this->ClipBorderActor->SetUseBounds(false);
    this->ClipBorderActor->GetProperty()->SetColor(0.35, 0.86, 1.0);
    this->ClipBorderActor->GetProperty()->SetLineWidth(1.5);
    this->ClipBorderActor->GetProperty()->LightingOff();
    this->AddActor(this->ClipBorderActor);
  }
  else
  {
    vtkPolyDataMapper::SafeDownCast(this->ClipBorderActor->GetMapper())->SetInputData(borderPoly);
  }

  this->ClipPlaneActor->SetVisibility(true);
  this->ClipBorderActor->SetVisibility(true);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateClipPlane2Visual(
  const double origin[3], const double u[3], const double v[3])
{
  const bool show =
    this->Clip.Enabled && this->Clip.Plane2Enabled && this->Clip.PlaneVisible && this->Clip.BoundsValid;
  if (!show)
  {
    if (this->ClipPlane2Actor)
    {
      this->ClipPlane2Actor->SetVisibility(false);
    }
    if (this->ClipBorder2Actor)
    {
      this->ClipBorder2Actor->SetVisibility(false);
    }
    return;
  }

  const double dx = this->Clip.Bounds[1] - this->Clip.Bounds[0];
  const double dy = this->Clip.Bounds[3] - this->Clip.Bounds[2];
  const double dz = this->Clip.Bounds[5] - this->Clip.Bounds[4];
  const double halfSize = std::max(1e-3, 0.55 * std::sqrt(dx * dx + dy * dy + dz * dz));

  vtkNew<vtkPoints> points;
  points->SetNumberOfPoints(4);
  const double signs[4][2] = { { -1.0, -1.0 }, { 1.0, -1.0 }, { 1.0, 1.0 }, { -1.0, 1.0 } };
  for (int i = 0; i < 4; ++i)
  {
    const double su = signs[i][0] * halfSize;
    const double sv = signs[i][1] * halfSize;
    points->SetPoint(i, origin[0] + su * u[0] + sv * v[0], origin[1] + su * u[1] + sv * v[1],
      origin[2] + su * u[2] + sv * v[2]);
  }

  vtkNew<vtkCellArray> quadCells;
  const vtkIdType quadIds[4] = { 0, 1, 2, 3 };
  quadCells->InsertNextCell(4, quadIds);

  vtkNew<vtkPolyData> quadPoly;
  quadPoly->SetPoints(points);
  quadPoly->SetPolys(quadCells);

  vtkNew<vtkCellArray> lineCells;
  const vtkIdType lineIds[5] = { 0, 1, 2, 3, 0 };
  lineCells->InsertNextCell(5, lineIds);

  vtkNew<vtkPolyData> borderPoly;
  borderPoly->SetPoints(points);
  borderPoly->SetLines(lineCells);

  if (!this->ClipPlane2Actor)
  {
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputData(quadPoly);
    this->ClipPlane2Actor = vtkSmartPointer<vtkActor>::New();
    this->ClipPlane2Actor->SetMapper(mapper);
    this->ClipPlane2Actor->SetPickable(false);
    this->ClipPlane2Actor->SetUseBounds(false);
    this->ClipPlane2Actor->GetProperty()->SetColor(1.0, 0.68, 0.24);
    this->ClipPlane2Actor->GetProperty()->SetOpacity(0.14);
    this->ClipPlane2Actor->GetProperty()->LightingOff();
    this->AddActor(this->ClipPlane2Actor);
  }
  else
  {
    vtkPolyDataMapper::SafeDownCast(this->ClipPlane2Actor->GetMapper())->SetInputData(quadPoly);
  }

  if (!this->ClipBorder2Actor)
  {
    vtkNew<vtkPolyDataMapper> borderMapper;
    borderMapper->SetInputData(borderPoly);
    this->ClipBorder2Actor = vtkSmartPointer<vtkActor>::New();
    this->ClipBorder2Actor->SetMapper(borderMapper);
    this->ClipBorder2Actor->SetPickable(false);
    this->ClipBorder2Actor->SetUseBounds(false);
    this->ClipBorder2Actor->GetProperty()->SetColor(1.0, 0.76, 0.32);
    this->ClipBorder2Actor->GetProperty()->SetLineWidth(1.5);
    this->ClipBorder2Actor->GetProperty()->LightingOff();
    this->AddActor(this->ClipBorder2Actor);
  }
  else
  {
    vtkPolyDataMapper::SafeDownCast(this->ClipBorder2Actor->GetMapper())->SetInputData(borderPoly);
  }

  this->ClipPlane2Actor->SetVisibility(true);
  this->ClipBorder2Actor->SetVisibility(true);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::RestoreClipBackfaces()
{
  for (auto& [actor, savedProp] : this->SavedBackfaceProperties)
  {
    if (actor)
    {
      actor->SetBackfaceProperty(savedProp);
    }
  }
  this->SavedBackfaceProperties.clear();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ApplyClipping()
{
  vtkActorCollection* actors = this->GetActors();
  if (!actors)
  {
    return;
  }

  auto isClipVisual = [this](vtkActor* actor)
  {
    return actor == this->ClipPlaneActor || actor == this->ClipBorderActor ||
      actor == this->ClipPlane2Actor || actor == this->ClipBorder2Actor ||
      actor == this->ClipCapActor1 || actor == this->ClipCapActor2;
  };

  if (!this->Clip.Enabled)
  {
    double u[3] = { 1.0, 0.0, 0.0 };
    double v[3] = { 0.0, 1.0, 0.0 };
    double zero[3] = { 0.0, 0.0, 0.0 };
    this->UpdateClipPlaneVisual(u, v);
    this->UpdateClipPlane2Visual(zero, u, v);
    this->RestoreClipBackfaces();

    actors->InitTraversal();
    while (vtkActor* actor = actors->GetNextActor())
    {
      if (isClipVisual(actor))
      {
        continue;
      }
      if (actor->GetMapper())
      {
        actor->GetMapper()->RemoveAllClippingPlanes();
      }
    }
    this->UpdateClipCaps();
    return;
  }

  this->RefreshClipBounds();
  if (!this->Clip.BoundsValid)
  {
    this->UpdateClipCaps();
    return;
  }

  double u[3], v[3], normal[3];
  ComputeClipFrame(
    this->Clip.Yaw, this->Clip.Pitch, this->Clip.Roll, this->Clip.Flipped, u, v, normal);

  this->ClipPlane->SetNormal(normal);
  this->ClipPlane->SetOrigin(this->Clip.Origin);
  this->ClipPlanes->RemoveAllItems();
  this->ClipPlanes->AddItem(this->ClipPlane);

  double o2[3] = { 0.5 * (this->Clip.Bounds[0] + this->Clip.Bounds[1]),
    0.5 * (this->Clip.Bounds[2] + this->Clip.Bounds[3]),
    0.5 * (this->Clip.Bounds[4] + this->Clip.Bounds[5]) };
  double u2[3] = { 1.0, 0.0, 0.0 }, v2[3] = { 0.0, 1.0, 0.0 };
  if (this->Clip.Plane2Enabled)
  {
    const int ax = std::clamp(this->Clip.Plane2Axis, 0, 2);
    const double sgn = this->Clip.Plane2Flipped ? -1.0 : 1.0;
    double n2[3] = { 0.0, 0.0, 0.0 };
    n2[ax] = sgn;
    o2[ax] += this->Clip.Plane2Offset * sgn;
    if (ax == 0)
    {
      u2[0] = 0.0;
      u2[1] = 1.0;
      u2[2] = 0.0;
      v2[0] = 0.0;
      v2[1] = 0.0;
      v2[2] = 1.0;
    }
    else if (ax == 1)
    {
      u2[0] = 1.0;
      u2[1] = 0.0;
      u2[2] = 0.0;
      v2[0] = 0.0;
      v2[1] = 0.0;
      v2[2] = 1.0;
    }
    this->ClipPlane2->SetNormal(n2);
    this->ClipPlane2->SetOrigin(o2);
    this->ClipPlanes->AddItem(this->ClipPlane2);
  }

  if (this->Clip.BackfaceColorEnabled)
  {
    if (!this->ClipBackfaceProperty)
    {
      this->ClipBackfaceProperty = vtkSmartPointer<vtkProperty>::New();
      this->ClipBackfaceProperty->SetColor(0.20, 0.24, 0.30);
      this->ClipBackfaceProperty->SetAmbient(0.45);
      this->ClipBackfaceProperty->SetDiffuse(0.55);
      this->ClipBackfaceProperty->SetSpecular(0.0);
    }
  }
  else
  {
    this->RestoreClipBackfaces();
  }

  actors->InitTraversal();
  while (vtkActor* actor = actors->GetNextActor())
  {
    if (isClipVisual(actor))
    {
      continue;
    }
    if (vtkMapper* mapper = actor->GetMapper())
    {
      mapper->SetClippingPlanes(this->ClipPlanes);
    }
    if (this->Clip.BackfaceColorEnabled && actor->GetPickable())
    {
      if (this->SavedBackfaceProperties.find(actor) == this->SavedBackfaceProperties.end())
      {
        this->SavedBackfaceProperties[actor] = actor->GetBackfaceProperty();
      }
      actor->SetBackfaceProperty(this->ClipBackfaceProperty);
    }
  }

  this->UpdateClipPlaneVisual(u, v);
  this->UpdateClipPlane2Visual(o2, u2, v2);
  this->UpdateClipCaps();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ClearSelectionHighlight()
{
  for (auto& entry : this->SelectedEntries)
  {
    if (entry.Actor)
    {
      entry.Actor->GetProperty()->SetColor(entry.Color);
    }
  }
  this->SelectedEntries.clear();

  for (auto& outline : this->SelectionOutlines)
  {
    this->RemoveActor(outline);
  }
  this->SelectionOutlines.clear();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ZoomToActors(const std::vector<vtkActor*>& actors)
{
  double bounds[6] = { VTK_DOUBLE_MAX, VTK_DOUBLE_MIN, VTK_DOUBLE_MAX, VTK_DOUBLE_MIN,
    VTK_DOUBLE_MAX, VTK_DOUBLE_MIN };
  for (vtkActor* actor : actors)
  {
    if (!actor)
    {
      continue;
    }
    double ab[6];
    actor->GetBounds(ab);
    if (ab[0] > ab[1])
    {
      continue;
    }
    bounds[0] = std::min(bounds[0], ab[0]);
    bounds[1] = std::max(bounds[1], ab[1]);
    bounds[2] = std::min(bounds[2], ab[2]);
    bounds[3] = std::max(bounds[3], ab[3]);
    bounds[4] = std::min(bounds[4], ab[4]);
    bounds[5] = std::max(bounds[5], ab[5]);
  }
  if (bounds[0] > bounds[1])
  {
    return;
  }

  const double center[3] = { 0.5 * (bounds[0] + bounds[1]), 0.5 * (bounds[2] + bounds[3]),
    0.5 * (bounds[4] + bounds[5]) };
  const double dx = bounds[1] - bounds[0];
  const double dy = bounds[3] - bounds[2];
  const double dz = bounds[5] - bounds[4];
  const double diag = std::sqrt(dx * dx + dy * dy + dz * dz);

  vtkCamera* camera = this->GetActiveCamera();
  double dir[3];
  camera->GetDirectionOfProjection(dir);
  const double viewAngle = camera->GetViewAngle() * vtkMath::Pi() / 180.0;
  const double distance = 0.75 * diag / std::tan(0.5 * viewAngle);

  camera->SetFocalPoint(center);
  camera->SetPosition(center[0] - dir[0] * distance, center[1] - dir[1] * distance,
    center[2] - dir[2] * distance);
  this->ResetCameraClippingRange();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateSelection(bool zoom)
{
  if (!this->Importer)
  {
    return;
  }

  std::vector<vtkActor*> actors;
  for (const auto& [selectedImporter, selectedNode] : this->Importer->GetSelectedNodes())
  {
    if (selectedImporter < 0 || selectedNode < 0 ||
      selectedImporter >= this->Importer->GetImporterInfoCount())
    {
      continue;
    }
    const vtkF3DMetaImporter::ImporterInfo& info =
      this->Importer->GetImporterInfo(selectedImporter);
    vtkActorCollection* collection = info.Importer->GetImportedActors();
    vtkDataAssembly* assembly = info.DataAssembly;
    std::function<void(int)> walk = [&](int nodeId)
    {
      const int flatActorId = assembly->GetAttributeOrDefault(nodeId, "flat_actor_id", -1);
      if (flatActorId >= 0 && collection && flatActorId < collection->GetNumberOfItems())
      {
        if (vtkActor* actor = vtkActor::SafeDownCast(collection->GetItemAsObject(flatActorId)))
        {
          if (std::find(actors.begin(), actors.end(), actor) == actors.end())
          {
            actors.push_back(actor);
          }
        }
      }
      for (int child : assembly->GetChildNodes(nodeId, false))
      {
        walk(child);
      }
    };
    walk(selectedNode);
  }

  bool same = actors.size() == this->SelectedEntries.size();
  for (size_t i = 0; same && i < actors.size(); ++i)
  {
    same = this->SelectedEntries[i].Actor == actors[i];
  }

  if (!same)
  {
    this->ClearSelectionHighlight();
    for (vtkActor* actor : actors)
    {
      double color[3];
      actor->GetProperty()->GetColor(color);
      this->SelectedEntries.push_back(SelectionEntry{ vtkSmartPointer<vtkActor>(actor),
        { color[0], color[1], color[2] } });
      actor->GetProperty()->SetColor(1.0, 0.55, 0.1);

      // CAD feature-edge highlight matching actual part geometry (no coarse bounding-box cube)
      if (auto* polyMapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper()))
      {
        if (vtkPolyData* pd = polyMapper->GetInput())
        {
          vtkNew<vtkFeatureEdges> edges;
          edges->SetInputData(pd);
          edges->BoundaryEdgesOn();
          edges->FeatureEdgesOn();
          edges->NonManifoldEdgesOn();
          edges->ManifoldEdgesOff();
          edges->ColoringOff();
          edges->SetFeatureAngle(30.0);
          edges->Update();

          vtkNew<vtkPolyDataMapper> edgeMapper;
          edgeMapper->SetInputConnection(edges->GetOutputPort());
          edgeMapper->SetResolveCoincidentTopologyToPolygonOffset();

          vtkNew<vtkActor> outlineActor;
          outlineActor->SetMapper(edgeMapper);
          outlineActor->SetPickable(false);
          outlineActor->SetUseBounds(false);
          outlineActor->GetProperty()->SetColor(1.0, 0.55, 0.1);
          outlineActor->GetProperty()->SetLineWidth(2.0);
          outlineActor->GetProperty()->LightingOff();
          outlineActor->SetUserMatrix(actor->GetMatrix());

          this->AddActor(outlineActor);
          this->SelectionOutlines.push_back(outlineActor);
        }
      }
    }
  }

  if (zoom && !actors.empty())
  {
    this->ZoomToActors(actors);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetSelectedOpacity(double opacity)
{
  const double clamped = std::clamp(opacity, 0.05, 1.0);
  for (auto& entry : this->SelectedEntries)
  {
    if (!entry.Actor)
    {
      continue;
    }
    vtkProperty* prop = entry.Actor->GetProperty();
    if (this->OriginalActorMaterials.find(entry.Actor) == this->OriginalActorMaterials.end())
    {
      this->OriginalActorMaterials[entry.Actor] = ActorMaterialBackup{
        { entry.Color[0], entry.Color[1], entry.Color[2] }, prop->GetOpacity(), prop->GetMetallic(),
        prop->GetRoughness()
      };
    }
    prop->SetOpacity(clamped);
    if (this->Importer)
    {
      for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
      {
        if (coloring.OriginalActor == entry.Actor && coloring.Actor)
        {
          coloring.Actor->GetProperty()->SetOpacity(clamped);
        }
      }
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetSelectedMaterial(
  const double color[3], double opacity, double metallic, double roughness)
{
  const double op = std::clamp(opacity, 0.05, 1.0);
  const double met = std::clamp(metallic, 0.0, 1.0);
  const double rough = std::clamp(roughness, 0.04, 1.0);
  for (auto& entry : this->SelectedEntries)
  {
    if (!entry.Actor)
    {
      continue;
    }
    vtkProperty* prop = entry.Actor->GetProperty();
    if (this->OriginalActorMaterials.find(entry.Actor) == this->OriginalActorMaterials.end())
    {
      this->OriginalActorMaterials[entry.Actor] = ActorMaterialBackup{
        { entry.Color[0], entry.Color[1], entry.Color[2] }, prop->GetOpacity(), prop->GetMetallic(),
        prop->GetRoughness()
      };
    }
    entry.Color[0] = color[0];
    entry.Color[1] = color[1];
    entry.Color[2] = color[2];
    prop->SetColor(color[0], color[1], color[2]);
    prop->SetOpacity(op);
    prop->SetMetallic(met);
    prop->SetRoughness(rough);
    if (this->Importer)
    {
      for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
      {
        if (coloring.OriginalActor == entry.Actor && coloring.Actor)
        {
          vtkProperty* cp = coloring.Actor->GetProperty();
          cp->SetColor(color[0], color[1], color[2]);
          cp->SetOpacity(op);
          cp->SetMetallic(met);
          cp->SetRoughness(rough);
        }
      }
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ResetSelectedMaterial()
{
  for (auto& entry : this->SelectedEntries)
  {
    if (!entry.Actor)
    {
      continue;
    }
    auto it = this->OriginalActorMaterials.find(entry.Actor);
    if (it == this->OriginalActorMaterials.end())
    {
      continue;
    }
    const ActorMaterialBackup& orig = it->second;
    entry.Color[0] = orig.Color[0];
    entry.Color[1] = orig.Color[1];
    entry.Color[2] = orig.Color[2];
    vtkProperty* prop = entry.Actor->GetProperty();
    prop->SetColor(1.0, 0.55, 0.1); // keep orange highlight while selected
    prop->SetOpacity(orig.Opacity);
    prop->SetMetallic(orig.Metallic);
    prop->SetRoughness(orig.Roughness);
    if (this->Importer)
    {
      for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
      {
        if (coloring.OriginalActor == entry.Actor && coloring.Actor)
        {
          vtkProperty* cp = coloring.Actor->GetProperty();
          cp->SetColor(orig.Color[0], orig.Color[1], orig.Color[2]);
          cp->SetOpacity(orig.Opacity);
          cp->SetMetallic(orig.Metallic);
          cp->SetRoughness(orig.Roughness);
        }
      }
    }
    this->OriginalActorMaterials.erase(it);
  }
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetSelectedMaterial(
  double color[3], double& opacity, double& metallic, double& roughness) const
{
  if (this->SelectedEntries.empty() || !this->SelectedEntries[0].Actor)
  {
    return false;
  }
  const auto& entry = this->SelectedEntries[0];
  vtkProperty* prop = entry.Actor->GetProperty();
  color[0] = entry.Color[0];
  color[1] = entry.Color[1];
  color[2] = entry.Color[2];
  opacity = prop->GetOpacity();
  metallic = prop->GetMetallic();
  roughness = prop->GetRoughness();
  return true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::RequestContextMenu()
{
  this->ContextMenuRequested = true;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::ConsumeContextMenuRequest()
{
  const bool was = this->ContextMenuRequested;
  this->ContextMenuRequested = false;
  return was;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetPropertiesPanelVisible() const
{
  return this->PropertiesPanelVisible;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetPropertiesPanelVisible(bool visible)
{
  this->PropertiesPanelVisible = visible;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::EnsurePartMaterialsLoaded() const
{
  if (this->PartMaterialsLoaded || !this->Importer)
  {
    return;
  }
  this->PartMaterialsLoaded = true;
  for (int i = 0; i < this->Importer->GetImporterInfoCount(); ++i)
  {
    auto* gltf = vtkGLTFImporter::SafeDownCast(this->Importer->GetImporterInfo(i).Importer);
    if (!gltf || !gltf->GetFileName())
    {
      continue;
    }
    fs::path gltfPath(gltf->GetFileName());
    fs::path tsvPath = gltfPath.parent_path() / (gltfPath.stem().string() + ".materials.tsv");
    std::ifstream in(tsvPath);
    if (!in)
    {
      continue;
    }
    std::string line;
    while (std::getline(in, line))
    {
      if (line.empty())
      {
        continue;
      }
      const size_t t1 = line.find('\t');
      if (t1 == std::string::npos)
      {
        continue;
      }
      const size_t t2 = line.find('\t', t1 + 1);
      std::string key = line.substr(0, t1);
      SourceMaterialMeta meta;
      if (t2 == std::string::npos)
      {
        meta.MaterialName = line.substr(t1 + 1);
      }
      else
      {
        meta.MaterialName = line.substr(t1 + 1, t2 - t1 - 1);
        meta.Density = line.substr(t2 + 1);
      }
      this->PartMaterialMetadata[key] = std::move(meta);
    }
  }
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetSelectedPartProperties(PartPropertiesInfo& out) const
{
  if (!this->Importer)
  {
    return false;
  }
  const auto& selected = this->Importer->GetSelectedNodes();
  if (selected.empty())
  {
    return false;
  }

  this->EnsurePartMaterialsLoaded();
  out = PartPropertiesInfo{};
  out.SelectedNodeCount = static_cast<int>(selected.size());

  if (selected.size() == 1)
  {
    const auto [impIdx, nodeId] = selected[0];
    if (impIdx >= 0 && impIdx < this->Importer->GetImporterInfoCount())
    {
      const auto& info = this->Importer->GetImporterInfo(impIdx);
      vtkDataAssembly* assembly = info.DataAssembly;
      out.Title = F3DLocalization::ModelLabel(vtkF3DMetaImporter::GetNodeLabel(assembly, nodeId));
      std::vector<std::string> chain;
      for (int cur = nodeId; cur >= 0; cur = assembly->GetParent(cur))
      {
        const std::string lbl =
          F3DLocalization::ModelLabel(vtkF3DMetaImporter::GetNodeLabel(assembly, cur));
        if (!lbl.empty())
        {
          chain.push_back(lbl);
        }
        if (cur == assembly->GetRootNode())
        {
          break;
        }
      }
      std::reverse(chain.begin(), chain.end());
      for (size_t i = 0; i < chain.size(); ++i)
      {
        if (i > 0)
        {
          out.AssemblyPath += " / ";
        }
        out.AssemblyPath += chain[i];
      }

      // Lookup SolidWorks material/density by part stem (strip trailing "-123" instance number)
      if (!this->PartMaterialMetadata.empty())
      {
        auto lookupKey = [&](const std::string& name) -> const SourceMaterialMeta*
        {
          auto it = this->PartMaterialMetadata.find(name);
          if (it != this->PartMaterialMetadata.end())
          {
            return &it->second;
          }
          const size_t dash = name.rfind('-');
          if (dash != std::string::npos && dash + 1 < name.size() &&
            std::all_of(name.begin() + dash + 1, name.end(),
              [](unsigned char c) { return std::isdigit(c) != 0; }))
          {
            auto it2 = this->PartMaterialMetadata.find(name.substr(0, dash));
            if (it2 != this->PartMaterialMetadata.end())
            {
              return &it2->second;
            }
          }
          return nullptr;
        };
        if (const auto* meta = lookupKey(out.Title))
        {
          out.SourceMaterialName = meta->MaterialName;
          out.SourceDensity = meta->Density;
        }
      }
    }
  }
  else
  {
    out.Title = "已选 " + std::to_string(selected.size()) + " 个零件";
  }

  double bmin[3] = { VTK_DOUBLE_MAX, VTK_DOUBLE_MAX, VTK_DOUBLE_MAX };
  double bmax[3] = { VTK_DOUBLE_MIN, VTK_DOUBLE_MIN, VTK_DOUBLE_MIN };
  for (const auto& entry : this->SelectedEntries)
  {
    vtkActor* actor = entry.Actor;
    if (!actor)
    {
      continue;
    }
    ++out.ActorCount;
    double ab[6];
    actor->GetBounds(ab);
    if (ab[0] <= ab[1] && ab[2] <= ab[3] && ab[4] <= ab[5])
    {
      out.BoundsValid = true;
      for (int k = 0; k < 3; ++k)
      {
        bmin[k] = std::min(bmin[k], ab[2 * k]);
        bmax[k] = std::max(bmax[k], ab[2 * k + 1]);
      }
    }
    if (auto* mapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper()))
    {
      if (vtkPolyData* pd = mapper->GetInput())
      {
        out.TriangleCount += pd->GetNumberOfCells();
        out.VertexCount += pd->GetNumberOfPoints();
      }
    }
  }

  if (out.BoundsValid)
  {
    for (int k = 0; k < 3; ++k)
    {
      out.BoundsMin[k] = bmin[k];
      out.BoundsMax[k] = bmax[k];
      out.Size[k] = bmax[k] - bmin[k];
      out.Center[k] = 0.5 * (bmin[k] + bmax[k]);
    }
    out.Diagonal =
      std::sqrt(out.Size[0] * out.Size[0] + out.Size[1] * out.Size[1] + out.Size[2] * out.Size[2]);
  }

  out.HasMaterial =
    this->GetSelectedMaterial(out.Color, out.Opacity, out.Metallic, out.Roughness);
  return true;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::GetAutoColorByPart() const
{
  return this->AutoColorEnabled;
}

//----------------------------------------------------------------------------
namespace
{
void HslToRgb(double hDeg, double s, double l, double rgb[3])
{
  const double c = (1.0 - std::abs(2.0 * l - 1.0)) * s;
  const double hp = std::fmod(hDeg, 360.0) / 60.0;
  const double x = c * (1.0 - std::abs(std::fmod(hp, 2.0) - 1.0));
  double r = 0, g = 0, b = 0;
  if (hp < 1.0)
  {
    r = c;
    g = x;
  }
  else if (hp < 2.0)
  {
    r = x;
    g = c;
  }
  else if (hp < 3.0)
  {
    g = c;
    b = x;
  }
  else if (hp < 4.0)
  {
    g = x;
    b = c;
  }
  else if (hp < 5.0)
  {
    r = x;
    b = c;
  }
  else
  {
    r = c;
    b = x;
  }
  const double m = l - 0.5 * c;
  rgb[0] = r + m;
  rgb[1] = g + m;
  rgb[2] = b + m;
}
}

void vtkF3DRenderer::SetAutoColorByPart(bool enabled)
{
  if (this->AutoColorEnabled == enabled || !this->Importer)
  {
    return;
  }
  this->AutoColorEnabled = enabled;

  auto isSelected = [this](vtkActor* actor)
  {
    for (auto& entry : this->SelectedEntries)
    {
      if (entry.Actor == actor)
      {
        return &entry;
      }
    }
    return static_cast<SelectionEntry*>(nullptr);
  };

  if (!enabled)
  {
    for (auto& [actor, orig] : this->AutoColorBackups)
    {
      if (!actor)
      {
        continue;
      }
      if (auto* sel = isSelected(actor))
      {
        sel->Color[0] = orig[0];
        sel->Color[1] = orig[1];
        sel->Color[2] = orig[2];
      }
      else
      {
        actor->GetProperty()->SetColor(orig[0], orig[1], orig[2]);
      }
      for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
      {
        if (coloring.OriginalActor == actor && coloring.Actor)
        {
          coloring.Actor->GetProperty()->SetColor(orig[0], orig[1], orig[2]);
        }
      }
    }
    this->AutoColorBackups.clear();
    return;
  }

  this->AutoColorBackups.clear();
  int colorIdx = 0;
  for (int i = 0; i < this->Importer->GetImporterInfoCount(); ++i)
  {
    const auto& info = this->Importer->GetImporterInfo(i);
    vtkActorCollection* actors = info.Importer->GetImportedActors();
    if (!actors)
    {
      continue;
    }
    actors->InitTraversal();
    while (vtkActor* actor = actors->GetNextActor())
    {
      double orig[3];
      if (auto* sel = isSelected(actor))
      {
        orig[0] = sel->Color[0];
        orig[1] = sel->Color[1];
        orig[2] = sel->Color[2];
      }
      else
      {
        actor->GetProperty()->GetColor(orig);
      }
      this->AutoColorBackups[actor] = { orig[0], orig[1], orig[2] };

      // Golden-angle hue stepping for clear, distinct CAD part colors
      const double hue = std::fmod(colorIdx * 137.507764, 360.0);
      const double lightness = 0.56 + 0.08 * ((colorIdx % 3) - 1);
      double rgb[3];
      HslToRgb(hue, 0.52, lightness, rgb);
      ++colorIdx;

      if (auto* sel = isSelected(actor))
      {
        sel->Color[0] = rgb[0];
        sel->Color[1] = rgb[1];
        sel->Color[2] = rgb[2];
      }
      else
      {
        actor->GetProperty()->SetColor(rgb[0], rgb[1], rgb[2]);
      }
      for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
      {
        if (coloring.OriginalActor == actor && coloring.Actor)
        {
          coloring.Actor->GetProperty()->SetColor(rgb[0], rgb[1], rgb[2]);
        }
      }
    }
  }
}

//----------------------------------------------------------------------------
vtkF3DRenderer::ExplodeState& vtkF3DRenderer::GetExplodeState()
{
  return this->Explode;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::EnsureExplodeBackups()
{
  if (!this->ExplodeBackups.empty() || !this->Importer)
  {
    return;
  }

  double rootMin[3] = { VTK_DOUBLE_MAX, VTK_DOUBLE_MAX, VTK_DOUBLE_MAX };
  double rootMax[3] = { VTK_DOUBLE_MIN, VTK_DOUBLE_MIN, VTK_DOUBLE_MIN };
  struct ActorInfo
  {
    vtkActor* Actor;
    std::array<double, 3> Center;
    int GroupKey = -1;
  };
  std::vector<ActorInfo> actorInfos;
  std::map<int, std::array<double, 6>> groupBounds;

  for (int i = 0; i < this->Importer->GetImporterInfoCount(); ++i)
  {
    const auto& info = this->Importer->GetImporterInfo(i);
    vtkActorCollection* actors = info.Importer->GetImportedActors();
    vtkDataAssembly* assembly = info.DataAssembly;
    if (!actors)
    {
      continue;
    }

    // Find top-level subassembly ancestor for each flat_actor_id
    std::map<int, int> actorToGroup;
    if (assembly)
    {
      int effectiveRoot = assembly->GetRootNode();
      while (assembly->GetNumberOfChildren(effectiveRoot) == 1)
      {
        effectiveRoot = assembly->GetChild(effectiveRoot, 0);
      }
      for (int topChild : assembly->GetChildNodes(effectiveRoot, false))
      {
        const int gKey = (i << 20) + topChild;
        auto assignGroup = [&](int nodeId)
        {
          const int flatId = assembly->GetAttributeOrDefault(nodeId, "flat_actor_id", -1);
          if (flatId >= 0)
          {
            actorToGroup[flatId] = gKey;
          }
        };
        assignGroup(topChild);
        for (int desc : assembly->GetChildNodes(topChild, true))
        {
          assignGroup(desc);
        }
      }
    }

    const int nActors = actors->GetNumberOfItems();
    for (int flatId = 0; flatId < nActors; ++flatId)
    {
      vtkActor* actor = vtkActor::SafeDownCast(actors->GetItemAsObject(flatId));
      if (!actor)
      {
        continue;
      }
      double b[6];
      actor->GetBounds(b);
      if (b[0] > b[1] || b[2] > b[3] || b[4] > b[5])
      {
        continue;
      }
      for (int k = 0; k < 3; ++k)
      {
        rootMin[k] = std::min(rootMin[k], b[2 * k]);
        rootMax[k] = std::max(rootMax[k], b[2 * k + 1]);
      }
      auto gIt = actorToGroup.find(flatId);
      const int gKey = (gIt != actorToGroup.end()) ? gIt->second : -1;
      if (gKey >= 0)
      {
        auto gbIt = groupBounds.find(gKey);
        if (gbIt == groupBounds.end())
        {
          groupBounds[gKey] = { b[0], b[1], b[2], b[3], b[4], b[5] };
        }
        else
        {
          for (int k = 0; k < 3; ++k)
          {
            gbIt->second[2 * k] = std::min(gbIt->second[2 * k], b[2 * k]);
            gbIt->second[2 * k + 1] = std::max(gbIt->second[2 * k + 1], b[2 * k + 1]);
          }
        }
      }
      actorInfos.push_back(
        { actor, { 0.5 * (b[0] + b[1]), 0.5 * (b[2] + b[3]), 0.5 * (b[4] + b[5]) }, gKey });
    }
  }

  if (actorInfos.empty())
  {
    return;
  }

  const double rootCenter[3] = { 0.5 * (rootMin[0] + rootMax[0]), 0.5 * (rootMin[1] + rootMax[1]),
    0.5 * (rootMin[2] + rootMax[2]) };

  for (const auto& item : actorInfos)
  {
    vtkActor* actor = item.Actor;
    ExplodeActorBackup backup;
    backup.OrigWorldMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
    backup.OrigWorldMatrix->DeepCopy(actor->GetMatrix());
    backup.OrigUserTransform = actor->GetUserTransform();
    if (vtkMatrix4x4* um = actor->GetUserMatrix())
    {
      backup.OrigUserMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
      backup.OrigUserMatrix->DeepCopy(um);
    }
    actor->GetPosition(backup.OrigPosition);
    actor->GetOrientation(backup.OrigOrientation);
    actor->GetScale(backup.OrigScale);
    actor->GetOrigin(backup.OrigOrigin);
    backup.PartOffsetDir[0] = item.Center[0] - rootCenter[0];
    backup.PartOffsetDir[1] = item.Center[1] - rootCenter[1];
    backup.PartOffsetDir[2] = item.Center[2] - rootCenter[2];
    auto gbIt = groupBounds.find(item.GroupKey);
    if (gbIt != groupBounds.end())
    {
      const auto& gb = gbIt->second;
      backup.GroupOffsetDir[0] = 0.5 * (gb[0] + gb[1]) - rootCenter[0];
      backup.GroupOffsetDir[1] = 0.5 * (gb[2] + gb[3]) - rootCenter[1];
      backup.GroupOffsetDir[2] = 0.5 * (gb[4] + gb[5]) - rootCenter[2];
    }
    else
    {
      backup.GroupOffsetDir[0] = backup.PartOffsetDir[0];
      backup.GroupOffsetDir[1] = backup.PartOffsetDir[1];
      backup.GroupOffsetDir[2] = backup.PartOffsetDir[2];
    }
    this->ExplodeBackups[actor] = std::move(backup);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetExplodeFactor(double factor, int mode, bool bySubAssembly)
{
  this->Explode.Factor = std::clamp(factor, 0.0, 3.0);
  this->Explode.Mode = std::clamp(mode, 0, 3);
  this->Explode.BySubAssembly = bySubAssembly;
  if (this->Explode.Factor > 0.0)
  {
    this->EnsureExplodeBackups();
  }
  if (this->ExplodeBackups.empty())
  {
    return;
  }

  for (const auto& [actor, backup] : this->ExplodeBackups)
  {
    if (!actor)
    {
      continue;
    }
    if (this->Explode.Factor <= 1e-6)
    {
      actor->SetUserMatrix(nullptr);
      actor->SetUserTransform(backup.OrigUserTransform);
      if (!backup.OrigUserTransform && backup.OrigUserMatrix)
      {
        vtkNew<vtkMatrix4x4> restored;
        restored->DeepCopy(backup.OrigUserMatrix);
        actor->SetUserMatrix(restored);
      }
      actor->SetPosition(backup.OrigPosition[0], backup.OrigPosition[1], backup.OrigPosition[2]);
      actor->SetOrientation(
        backup.OrigOrientation[0], backup.OrigOrientation[1], backup.OrigOrientation[2]);
      actor->SetScale(backup.OrigScale[0], backup.OrigScale[1], backup.OrigScale[2]);
      actor->SetOrigin(backup.OrigOrigin[0], backup.OrigOrigin[1], backup.OrigOrigin[2]);
    }
    else
    {
      const double* dir = this->Explode.BySubAssembly ? backup.GroupOffsetDir : backup.PartOffsetDir;
      double delta[3] = { 0.0, 0.0, 0.0 };
      if (this->Explode.Mode == 0)
      {
        delta[0] = this->Explode.Factor * dir[0];
        delta[1] = this->Explode.Factor * dir[1];
        delta[2] = this->Explode.Factor * dir[2];
      }
      else
      {
        const int axis = this->Explode.Mode - 1;
        delta[axis] = this->Explode.Factor * dir[axis];
      }
      vtkNew<vtkMatrix4x4> explodedMat;
      explodedMat->DeepCopy(backup.OrigWorldMatrix);
      explodedMat->SetElement(0, 3, backup.OrigWorldMatrix->GetElement(0, 3) + delta[0]);
      explodedMat->SetElement(1, 3, backup.OrigWorldMatrix->GetElement(1, 3) + delta[1]);
      explodedMat->SetElement(2, 3, backup.OrigWorldMatrix->GetElement(2, 3) + delta[2]);

      actor->SetUserTransform(nullptr);
      actor->SetPosition(0.0, 0.0, 0.0);
      actor->SetOrientation(0.0, 0.0, 0.0);
      actor->SetScale(1.0, 1.0, 1.0);
      actor->SetOrigin(0.0, 0.0, 0.0);
      actor->SetUserMatrix(explodedMat);
    }

    if (this->Importer)
    {
      for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
      {
        if (coloring.OriginalActor == actor && coloring.Actor)
        {
          vtkNew<vtkMatrix4x4> cm;
          cm->DeepCopy(actor->GetMatrix());
          coloring.Actor->SetUserTransform(nullptr);
          coloring.Actor->SetPosition(0.0, 0.0, 0.0);
          coloring.Actor->SetOrientation(0.0, 0.0, 0.0);
          coloring.Actor->SetScale(1.0, 1.0, 1.0);
          coloring.Actor->SetOrigin(0.0, 0.0, 0.0);
          coloring.Actor->SetUserMatrix(cm);
        }
      }
    }
  }

  // Keep selection outlines aligned with exploded actors
  for (size_t i = 0; i < this->SelectedEntries.size() && i < this->SelectionOutlines.size(); ++i)
  {
    if (this->SelectedEntries[i].Actor && this->SelectionOutlines[i])
    {
      this->SelectionOutlines[i]->SetUserMatrix(this->SelectedEntries[i].Actor->GetMatrix());
    }
  }
  this->ResetCameraClippingRange();
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ResetExplode()
{
  this->SetExplodeFactor(0.0, this->Explode.Mode, this->Explode.BySubAssembly);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ResetInteractionCaches()
{
  this->SelectedEntries.clear();
  this->SelectionOutlines.clear();
  this->OriginalActorMaterials.clear();
  this->PickLocators.clear();
  this->AutoColorBackups.clear();
  this->AutoColorEnabled = false;
  this->ExplodeBackups.clear();
  this->Explode.Factor = 0.0;
  this->SavedBackfaceProperties.clear();
  this->ClipPlaneActor = nullptr;
  this->ClipBorderActor = nullptr;
  this->ClipPlane2Actor = nullptr;
  this->ClipBorder2Actor = nullptr;
  this->ClearClipCaps(true);
  this->Clip.OriginInitialized = false;
  this->Clip.BoundsValid = false;
  this->PartMaterialsLoaded = false;
  this->PartMaterialMetadata.clear();
  this->ResetBillOfMaterials();
  ++this->MassPropertiesModelRevision;
}


void vtkF3DRenderer::ShowEdge(const std::optional<bool>& show)
{
  if (this->EdgeVisible != show)
  {
    this->EdgeVisible = show;
    this->ActorsPropertiesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseOrthographicProjection(const std::optional<bool>& use)
{
  // if the internal state is already the same as the target state there's nothing to do
  if (this->UseOrthographicProjection != use)
  {
    this->UseOrthographicProjection = use;

    // XXX This could be done in UpdateActors for coherency
    if (this->UseOrthographicProjection.has_value())
    {
      vtkCamera* camera = GetActiveCamera();
      const double angle = vtkMath::RadiansFromDegrees(camera->GetViewAngle());
      const double* position = camera->GetPosition();
      const double* focal = camera->GetFocalPoint();

      if (this->UseOrthographicProjection.value())
      {
        const double distance = std::sqrt(vtkMath::Distance2BetweenPoints(position, focal));
        const double parallelScale = distance * tan(angle / 2);
        camera->SetParallelScale(parallelScale);
      }
      else
      {
        const double distance = camera->GetParallelScale() / tan(angle / 2);
        double direction[3];
        vtkMath::Subtract(position, focal, direction);
        vtkMath::Normalize(direction);
        vtkMath::MultiplyScalar(direction, distance);
        double newPosition[3];
        vtkMath::Add(focal, direction, newPosition);
        camera->SetPosition(newPosition);
      }
      camera->SetParallelProjection(this->UseOrthographicProjection.value());
      this->ResetCameraClippingRange();
    }
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetInteractionStyle(const std::string& style)
{
  vtkRenderWindowInteractor* rwi =
    this->GetRenderWindow() ? this->GetRenderWindow()->GetInteractor() : nullptr;
  auto* interactorStyle =
    rwi ? vtkF3DInteractorStyle::SafeDownCast(rwi->GetInteractorStyle()) : nullptr;

  if (!interactorStyle)
  {
    return;
  }

  if (style == "2d")
  {
    interactorStyle->SetInteractionMode(vtkF3DInteractorStyle::TWO_D);
  }
  else if (style == "trackball")
  {
    interactorStyle->SetInteractionMode(vtkF3DInteractorStyle::TRACKBALL);
  }
  else if (style == "default")
  {
    interactorStyle->SetInteractionMode(vtkF3DInteractorStyle::DEFAULT);
  }
  else
  {
    F3DLog::Print(
      F3DLog::Severity::Warning, "Unrecognized interaction style \"" + style + "\", using default");
    interactorStyle->SetInteractionMode(vtkF3DInteractorStyle::DEFAULT);
  }
  this->CheatSheetConfigured = false;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateActors()
{
  assert(this->Importer);

  // Handle importer changes
  // XXX: Importer only modify itself when adding a new importer,
  // not when updating at a time step
  const vtkMTimeType importerMTime = this->Importer->GetMTime();
  if (importerMTime > this->ImporterTimeStamp)
  {
    this->ActorsPropertiesConfigured = false;
    this->GridConfigured = false;
    this->MetaDataConfigured = false;
  }
  this->ImporterTimeStamp = importerMTime;

  // XXX: Handle animation update in importer, which may have an impact on the colormap
  // We assume animation change do not change the number of actors
  const vtkMTimeType importerUpdateMTime = this->Importer->GetUpdateMTime();

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 4, 20250513)
  if (this->AxesGridVisible && importerUpdateMTime > this->ImporterUpdateTimeStamp)
  {
    this->GridAxesConfigured = false;
  }
#endif

  if (this->UsingExpandingRange && (importerUpdateMTime > this->ImporterUpdateTimeStamp) &&
    (this->Coloring != vtkF3DRenderer::ColoringMode::MATERIAL ||
      (!this->UseRaytracing && this->UseVolume)))
  {
    // XXX: This could be improved further to only configure mappers and actors
    // when the coloring range actually change
    this->ColorTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->ColoringConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
  }
  this->ImporterUpdateTimeStamp = importerUpdateMTime;

  if (!this->ActorsPropertiesConfigured)
  {
    this->ConfigureActorsProperties();
  }

  if (!this->UpDirectionConfigured)
  {
    this->ConfigureUpDirection();
  }

  if (!this->PointSpritesConfigured)
  {
    this->ConfigurePointSprites();
  }

  if (!this->ColoringConfigured)
  {
    this->ConfigureColoringAndVisibilities();
  }

  // Lift the scalar bar above the animation progress bar (which sits at the
  // bottom edge) so the two bottom overlays do not overlap.
  if (this->ScalarBarActor->GetVisibility())
  {
    const int* size = this->GetSize();
    const double winHeight = (size && size[1] > 0) ? static_cast<double>(size[1]) : 1.0;
    const double progressPx = this->UIActor->GetAnimationProgressBarHeight();
    const double posY = ::ScalarBarPositionY + (progressPx > 0.0 ? progressPx / winHeight : 0.0);
    this->ScalarBarActor->SetPosition(::ScalarBarPositionX, posY);
  }

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251001)
  // Raise the axis widget by the progress bar height to clear the bar.
  if (this->ModernAxisRepresentation)
  {
    const int progressPx = static_cast<int>(this->UIActor->GetAnimationProgressBarHeight());
    this->ModernAxisRepresentation->SetPadding(
      this->ModernAxisBasePadding[0], this->ModernAxisBasePadding[1] + progressPx);
  }
#endif

  if (!this->NormalGlyphsConfigured)
  {
    this->ConfigureNormalGlyphs();
  }

  this->ConfigureHDRI();

  if (!this->MetaDataConfigured)
  {
    this->ConfigureMetaData();
  }

  if (!this->TextActorsConfigured)
  {
    this->ConfigureTextActors();
  }

  if (!this->GridAxesConfigured)
  {
    this->ConfigureGridAxesUsingCurrentActors();
  }

  if (!this->RenderPassesConfigured)
  {
    this->ConfigureRenderPasses();
  }

  if (!this->AxesActorConfigured && this->ModernAxisRepresentation)
  {
    this->ConfigureAxesActor();
  }

  // Grid need all actors setup to be configured correctly
  if (!this->GridConfigured)
  {
    this->ConfigureGridUsingCurrentActors();
  }

  this->ApplyClipping();
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::CaptureVideoFrame(std::byte* yPlane, std::byte* uPlane, std::byte* vPlane)
{
  // Use the final rendered texture as input for the frame capture
  vtkF3DOverlayRenderPass* overlayPass = vtkF3DOverlayRenderPass::SafeDownCast(this->GetPass());

  if (overlayPass == nullptr)
  {
    F3DLog::Print(
      F3DLog::Severity::Error, "Cannot capture video frame: renderer is not initialized");
    return false;
  }

  this->FrameCapture->SetInputTexture(overlayPass->GetColorTexture());
  this->FrameCapture->Capture(this, yPlane, uPlane, vPlane);
  return true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::Render()
{
  if (this->UseNormalGlyphs)
  {
    this->UpdateNormalGlyphsScale();
  }

  if (!this->TimerVisible)
  {
    this->Superclass::Render();
    return;
  }

  auto cpuStart = std::chrono::high_resolution_clock::now();
  if (this->Timer == 0)
  {
    glGenQueries(1, &this->Timer);
  }

  vtkInformation* info = this->GetInformation();
  const bool uiOnly = info->Get(vtkF3DRenderPass::RENDER_UI_ONLY());

#ifndef F3D_USE_GLES
  if (!uiOnly)
  {
    glBeginQuery(GL_TIME_ELAPSED, this->Timer);
  }
#endif

  this->Superclass::Render();

  auto cpuElapsed = std::chrono::high_resolution_clock::now() - cpuStart;

  if (!uiOnly)
  {
    // Get CPU frame time
    double elapsedTime =
      std::chrono::duration_cast<std::chrono::microseconds>(cpuElapsed).count() * 1e-6;

#ifndef F3D_USE_GLES
    glEndQuery(GL_TIME_ELAPSED);
    GLint elapsed;
    glGetQueryObjectiv(this->Timer, GL_QUERY_RESULT, &elapsed);

    // Get min between CPU frame time and GPU frame time
    elapsedTime = std::min(elapsedTime, elapsed * 1e-9);
#endif

    this->UIActor->UpdateFpsValue(elapsedTime);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ResetCameraClippingRange()
{
  const bool gridUseBounds = this->GridActor->GetUseBounds();
  this->GridActor->SetUseBounds(!this->DisplayDepth);
  this->Superclass::ResetCameraClippingRange();
  this->GridActor->SetUseBounds(gridUseBounds);
}

//----------------------------------------------------------------------------
int vtkF3DRenderer::UpdateLights()
{
  // Update light shaders
  const int lightCount = this->Superclass::UpdateLights();

  if (!this->LightIntensitiesConfigured)
  {
    vtkCollectionSimpleIterator it;
    vtkLightCollection* lc = this->GetLights();
    vtkLight* light = nullptr;
    for (lc->InitTraversal(it); (light = lc->GetNextLight(it));)
    {
      double originalIntensity;
      if (this->OriginalLightIntensities.count(light))
      {
        originalIntensity = this->OriginalLightIntensities[light];
      }
      else
      {
        originalIntensity = light->GetIntensity();
        this->OriginalLightIntensities[light] = originalIntensity;
      }

      light->SetIntensity(originalIntensity * this->LightIntensity);
    }

    this->LightIntensitiesConfigured = true;
  }

  // Push IBLIntensity to every actor's custom uniforms so the HDRI ambient
  // contribution (iblDiffuse + iblSpecular) scales with the same factor.
  // This runs every frame (not just when intensity changes) to ensure that newly
  // added actors always have the uniform set before their shader is compiled.
  // VTK's //VTK::CustomUniforms::Dec mechanism then declares the uniform in the
  // GLSL shader source. The actual GPU upload (glUniform1f) is already performed
  // each frame by VTK's SetCustomUniforms, so this dict update is negligible.
  // see https://github.com/f3d-app/f3d/issues/3312
  {
    vtkActorCollection* actors = this->GetActors();
    vtkCollectionSimpleIterator ait;
    vtkActor* actor;
    for (actors->InitTraversal(ait); (actor = actors->GetNextActor(ait));)
    {
      actor->GetShaderProperty()->GetFragmentCustomUniforms()->SetUniformf(
        "IBLIntensity", static_cast<float>(this->LightIntensity));
    }
  }

  return lightCount;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::CreateCacheDirectory()
{
  assert(this->HasValidHDRIHash);

  if (!this->CachePath.empty() && this->UseCache)
  {
    // Cache folder for this HDRI
    const std::string currentCachePath = this->CachePath + "/" + this->HDRIHash;

    // Create the folder if it does not exists
    vtksys::SystemTools::MakeDirectory(currentCachePath);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetImporter(vtkF3DMetaImporter* importer)
{
  this->ResetBillOfMaterials();
  ++this->MassPropertiesModelRevision;
  if (this->Importer != importer)
  {
    this->ClearClipCaps(true);
  }
  this->Importer = importer;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetRoughness(const std::optional<double>& roughness)
{
  if (this->Roughness != roughness)
  {
    this->Roughness = roughness;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetBaseIOR(const std::optional<double>& baseIOR)
{
  if (this->BaseIOR != baseIOR)
  {
    this->BaseIOR = baseIOR;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetOpacity(const std::optional<double>& opacity)
{
  if (this->Opacity != opacity)
  {
    this->Opacity = opacity;
    this->ActorsPropertiesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetMetallic(const std::optional<double>& metallic)
{
  if (this->Metallic != metallic)
  {
    this->Metallic = metallic;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetNormalScale(const std::optional<double>& normalScale)
{
  if (this->NormalScale != normalScale)
  {
    this->NormalScale = normalScale;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetSurfaceColor(const std::optional<std::vector<double>>& color)
{
  if (this->SurfaceColor != color)
  {
    this->SurfaceColor = color;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetEmissiveFactor(const std::optional<std::vector<double>>& factor)
{
  if (this->EmissiveFactor != factor)
  {
    this->EmissiveFactor = factor;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetTexturesTransform(const std::optional<std::vector<double>>& transform)
{
  if (this->TexturesTransform != transform)
  {
    this->TexturesTransform = transform;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetTextureMatCap(const std::optional<fs::path>& tex)
{
  if (this->TextureMatCap != tex)
  {
    this->TextureMatCap = tex;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetTextureBaseColor(const std::optional<fs::path>& tex)
{
  if (this->TextureBaseColor != tex)
  {
    this->TextureBaseColor = tex;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetTextureMaterial(const std::optional<fs::path>& tex)
{
  if (this->TextureMaterial != tex)
  {
    this->TextureMaterial = tex;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetTextureEmissive(const std::optional<fs::path>& tex)
{
  if (this->TextureEmissive != tex)
  {
    this->TextureEmissive = tex;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetTextureNormal(const std::optional<fs::path>& tex)
{
  if (this->TextureNormal != tex)
  {
    this->TextureNormal = tex;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetEnableCheckerBoard(bool enable)
{
  if (this->EnableCheckerBoard != enable)
  {
    this->EnableCheckerBoard = enable;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUnlit(const std::optional<bool>& enable)
{
  if (this->Unlit != enable)
  {
    this->Unlit = enable;
    this->ActorsPropertiesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetPointSpritesType(vtkF3DRenderer::SplatType type)
{
  if (this->PointSpritesType != type)
  {
    this->PointSpritesType = type;
    this->PointSpritesConfigured = false;
    this->CheatSheetConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetPointSpritesSize(bool absoluteScale, double size)
{
  if (this->PointSpritesAbsoluteScale != absoluteScale || this->PointSpritesSize != size)
  {
    this->PointSpritesSize = size;
    this->PointSpritesAbsoluteScale = absoluteScale;
    this->PointSpritesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetPointSpritesUseInstancing(bool useInstancing)
{
  if (this->PointSpritesUseInstancing != useInstancing)
  {
    this->PointSpritesUseInstancing = useInstancing;
    this->PointSpritesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureActorsProperties()
{
  assert(this->Importer);

  const double* surfaceColor = nullptr;
  if (this->SurfaceColor.has_value())
  {
    assert(this->SurfaceColor->size() == 3);
    surfaceColor = this->SurfaceColor->data();
  }

  const double* emissiveFactor = nullptr;
  if (this->EmissiveFactor.has_value())
  {
    assert(this->EmissiveFactor->size() == 3);
    emissiveFactor = this->EmissiveFactor->data();
  }

  bool setBackfaceCulling = false;
  bool backfaceCulling = true;
  if (this->BackfaceType.has_value())
  {
    setBackfaceCulling = true;
    if (this->BackfaceType.value() == "visible")
    {
      backfaceCulling = false;
    }
    else if (this->BackfaceType.value() == "hidden")
    {
      backfaceCulling = true;
    }
    else
    {
      setBackfaceCulling = false;
      F3DLog::Print(F3DLog::Severity::Warning,
        this->BackfaceType.value() + " is not a valid backface type, assuming it is not set");
    }
  }

  for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
  {
    if (this->EdgeVisible.has_value())
    {
      coloring.Actor->GetProperty()->SetEdgeVisibility(this->EdgeVisible.value());
      coloring.OriginalActor->GetProperty()->SetEdgeVisibility(this->EdgeVisible.value());
    }

    if (this->LineWidth.has_value())
    {
      coloring.Actor->GetProperty()->SetLineWidth(this->LineWidth.value());
      coloring.OriginalActor->GetProperty()->SetLineWidth(this->LineWidth.value());
    }

    if (this->PointSize.has_value())
    {
      coloring.Actor->GetProperty()->SetPointSize(this->PointSize.value());
      coloring.OriginalActor->GetProperty()->SetPointSize(this->PointSize.value());
    }

    if (setBackfaceCulling)
    {
      coloring.Actor->GetProperty()->SetBackfaceCulling(backfaceCulling);
      coloring.OriginalActor->GetProperty()->SetBackfaceCulling(backfaceCulling);
    }

    if (surfaceColor)
    {
      double linearColor[3];
      linearColor[0] = std::pow(surfaceColor[0], 2.2);
      linearColor[1] = std::pow(surfaceColor[1], 2.2);
      linearColor[2] = std::pow(surfaceColor[2], 2.2);
      coloring.Actor->GetProperty()->SetColor(linearColor);
      coloring.OriginalActor->GetProperty()->SetColor(linearColor);
    }

    if (this->Opacity.has_value())
    {
      vtkInformation* info = coloring.OriginalActor->GetPropertyKeys();
      if (!info || !info->Has(vtkF3DImporter::ACTOR_IS_ARMATURE()))
      {
        coloring.Actor->GetProperty()->SetOpacity(this->Opacity.value());
        coloring.OriginalActor->GetProperty()->SetOpacity(this->Opacity.value());
      }
    }

    if (this->Roughness.has_value())
    {
      coloring.Actor->GetProperty()->SetRoughness(this->Roughness.value());
      coloring.OriginalActor->GetProperty()->SetRoughness(this->Roughness.value());
    }

    if (this->Metallic.has_value())
    {
      coloring.Actor->GetProperty()->SetMetallic(this->Metallic.value());
      coloring.OriginalActor->GetProperty()->SetMetallic(this->Metallic.value());
    }

    if (this->BaseIOR.has_value())
    {
      coloring.Actor->GetProperty()->SetBaseIOR(this->BaseIOR.value());
      coloring.OriginalActor->GetProperty()->SetBaseIOR(this->BaseIOR.value());
    }

    // Textures
    if (this->TexturesTransform.has_value())
    {
      const std::vector<double> texTransform = this->TexturesTransform.value();
      const double transform[] = {                              //
        texTransform[0], texTransform[1], texTransform[2], 0.0, //
        texTransform[3], texTransform[4], texTransform[5], 0.0, //
        texTransform[6], texTransform[7], texTransform[8], 0.0, //
        0.0, 0.0, 0.0, 1.0
      };

      this->ConfigureActorTextureTransform(coloring.OriginalActor, transform);
      this->ConfigureActorTextureTransform(coloring.Actor, transform);
    }

    if (this->TextureBaseColor.has_value())
    {
      auto colorTex = ::GetTexture(this->TextureBaseColor.value(), true);
      coloring.Actor->GetProperty()->SetBaseColorTexture(colorTex);
      coloring.OriginalActor->GetProperty()->SetBaseColorTexture(colorTex);

      // If the input texture is RGBA, flag the coloring.Actor as translucent
      if (colorTex && colorTex->GetImageDataInput(0)->GetNumberOfScalarComponents() == 4)
      {
        coloring.Actor->ForceTranslucentOn();
        coloring.OriginalActor->ForceTranslucentOn();
      }
    }

    if (this->TextureMaterial.has_value())
    {
      auto matTex = ::GetTexture(this->TextureMaterial.value());
      coloring.Actor->GetProperty()->SetORMTexture(matTex);
      coloring.OriginalActor->GetProperty()->SetORMTexture(matTex);
    }

    if (this->TextureEmissive.has_value())
    {
      auto emissTex = ::GetTexture(this->TextureEmissive.value(), true);
      coloring.Actor->GetProperty()->SetEmissiveTexture(emissTex);
      coloring.OriginalActor->GetProperty()->SetEmissiveTexture(emissTex);
    }

    if (emissiveFactor)
    {
      coloring.Actor->GetProperty()->SetEmissiveFactor(emissiveFactor);
      coloring.OriginalActor->GetProperty()->SetEmissiveFactor(emissiveFactor);
    }

    if (this->TextureNormal.has_value())
    {
      auto normTex = ::GetTexture(this->TextureNormal.value());
      coloring.Actor->GetProperty()->SetNormalTexture(normTex);
      coloring.OriginalActor->GetProperty()->SetNormalTexture(normTex);
    }

    if (this->NormalScale.has_value())
    {
      coloring.Actor->GetProperty()->SetNormalScale(this->NormalScale.value());
      coloring.OriginalActor->GetProperty()->SetNormalScale(this->NormalScale.value());
    }

    if (this->Unlit.has_value())
    {
      coloring.Actor->GetProperty()->SetLighting(!this->Unlit.value());
      coloring.OriginalActor->GetProperty()->SetLighting(!this->Unlit.value());
    }

    if (this->TextureMatCap.has_value())
    {
      auto matCapTex = ::GetTexture(this->TextureMatCap.value());
      coloring.Actor->GetProperty()->SetTexture("matcap", matCapTex);
      coloring.OriginalActor->GetProperty()->SetTexture("matcap", matCapTex);
    }

    if (this->EnableCheckerBoard)
    {
      vtkPolyData* polydata = vtkPolyData::SafeDownCast(coloring.Actor->GetMapper()->GetInput());
      const bool actorHasUV = polydata && polydata->GetPointData()->GetTCoords();

      if (actorHasUV)
      {
        if (!this->CheckerBoardReader)
        {
          this->CheckerBoardReader = vtkSmartPointer<vtkPNGReader>::New();
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251016)
          vtkNew<vtkMemoryResourceStream> stream;
          stream->SetBuffer(F3DCheckerBoard, sizeof(F3DCheckerBoard));
          this->CheckerBoardReader->SetStream(stream);
#else
          this->CheckerBoardReader->SetMemoryBuffer(F3DCheckerBoard);
          this->CheckerBoardReader->SetMemoryBufferLength(sizeof(F3DCheckerBoard));
#endif
        }

        if (!this->CheckerBoardTexture)
        {
          this->CheckerBoardReader->Update();
          this->CheckerBoardTexture = vtkSmartPointer<vtkTexture>::New();
          this->CheckerBoardTexture->SetInputConnection(this->CheckerBoardReader->GetOutputPort());
          this->CheckerBoardTexture->UseSRGBColorSpaceOn();
          this->CheckerBoardTexture->SetColorModeToDirectScalars();
        }

        assert(this->CheckerBoardTexture);
        coloring.Actor->GetProperty()->SetBaseColorTexture(this->CheckerBoardTexture);
        coloring.OriginalActor->GetProperty()->SetBaseColorTexture(this->CheckerBoardTexture);
        coloring.Actor->GetProperty()->SetMetallic(0.f);
        coloring.OriginalActor->GetProperty()->SetMetallic(0.f);
        coloring.Actor->GetProperty()->SetBaseIOR(1.f);
        coloring.OriginalActor->GetProperty()->SetBaseIOR(1.f);
        coloring.Actor->GetProperty()->SetNormalTexture(nullptr);
        coloring.OriginalActor->GetProperty()->SetNormalTexture(nullptr);
        coloring.Actor->GetProperty()->SetEmissiveTexture(nullptr);
        coloring.OriginalActor->GetProperty()->SetEmissiveTexture(nullptr);
      }
      else
      {
        F3DLog::Print(F3DLog::Severity::Warning,
          "Texture coordinates are required to display checkerboard texture.");
      }
    }
  }

  for (const auto& sprites : this->Importer->GetPointSpritesActorsAndMappers())
  {
    if (surfaceColor)
    {
      double linearColor[3];
      linearColor[0] = std::pow(surfaceColor[0], 2.2);
      linearColor[1] = std::pow(surfaceColor[1], 2.2);
      linearColor[2] = std::pow(surfaceColor[2], 2.2);
      sprites.Actor->GetProperty()->SetColor(linearColor);
    }

    if (this->Opacity.has_value())
    {
      sprites.Actor->GetProperty()->SetOpacity(this->Opacity.value());
    }
  }

  this->ActorsPropertiesConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigurePointSprites()
{
  if (!this->UsePointSprites)
  {
    return;
  }

  if (this->GetBlendingMode() == vtkF3DRenderer::BlendingMode::SORT &&
    !vtkShader::IsComputeShaderSupported())
  {
    F3DLog::Print(F3DLog::Severity::Warning,
      "Compute shaders are not supported, gaussians are not sorted, resulting in blending "
      "artifacts");
  }

  const vtkBoundingBox& bbox = this->Importer->GetGeometryBoundingBox();

  double scaleFactor = 1.0;
  if (!this->PointSpritesAbsoluteScale && bbox.IsValid())
  {
    scaleFactor = this->PointSpritesSize * bbox.GetDiagonalLength() * 0.001;
  }

  for (const auto& sprites : this->Importer->GetPointSpritesActorsAndMappers())
  {
    vtkF3DPointSplatMapper* splatMapper = vtkF3DPointSplatMapper::SafeDownCast(sprites.Mapper);
    splatMapper->SetUseInstancing(this->PointSpritesUseInstancing);

    // add SDF functions
    vtkShaderProperty* sp = sprites.Actor->GetShaderProperty();
    sp->ClearAllFragmentShaderReplacements();

    const std::string sdfFunctions = vtkF3DPointSplatUtilsSDF;
    sp->AddFragmentShaderReplacement(
      "//VTK::PositionVC::Dec\n", true, sdfFunctions + "//VTK::PositionVC::Dec\n", true);

    sprites.Mapper->EmissiveOff();
    sprites.Mapper->SetScaleFactor(scaleFactor);

    // in order to make sure the sprites are at least 1 pixel large we set a lowpass matrix
    // that will convolve the splat with another isotropic splat
    // the value 0.3 is coming from the Gaussian Splatting paper
    // ideally we should expose this as a parameter
    const int* viewport = this->GetSize();

    float lowPass[3] = { 0.3f / (viewport[0] * viewport[0]), 0.f,
      0.3f / (viewport[1] * viewport[1]) };
    sprites.Mapper->SetLowpassMatrix(lowPass);

    vtkPolyData* polyData = vtkPolyData::SafeDownCast(sprites.Mapper->GetInput());
    if (polyData && polyData->GetPointData()->HasArray("scale") &&
      polyData->GetPointData()->HasArray("rotation"))
    {
      sprites.Mapper->AnisotropicOn();
      sprites.Mapper->SetRotationArray("rotation");
      sprites.Mapper->SetScaleArray("scale");
    }
    else
    {
      sprites.Mapper->AnisotropicOff();
      sprites.Mapper->SetRotationArray(nullptr);
      sprites.Mapper->SetScaleArray(nullptr);
    }

    if (this->PointSpritesType == SplatType::GAUSSIAN)
    {
      sprites.Mapper->SetBoundScale(3.0);
      sprites.Mapper->SetSplatShaderCode(nullptr); // gaussian is the default VTK shader
      sprites.Actor->ForceTranslucentOn();
    }
    else if (this->PointSpritesType == SplatType::SPHERE)
    {
      sprites.Mapper->SetBoundScale(1.1);
      sprites.Mapper->SetSplatShaderCode(
        "//VTK::Color::Impl\n"
        "float dist = sdCircle(offsetVCVSOutput, 1.0);\n"
        "opacity = fill(dist);\n"
        // -dist is the cosine of the angle between the camera
        // direction (Z) and the normal of the "sphere"
        // so scaling with this value gives an approximation of the Lambertian diffuse
        "diffuseColor *= clamp(-dist, 0.0, 1.0);\n");

      sprites.Actor->ForceTranslucentOff();
    }
    else if (this->PointSpritesType == SplatType::CIRCLE)
    {
      sprites.Mapper->SetBoundScale(1.1);
      sprites.Mapper->SetSplatShaderCode(
        "//VTK::Color::Impl\n"
        "opacity = stroke(sdCircle(offsetVCVSOutput, 1.0), 2.0);\n");

      sprites.Actor->ForceTranslucentOff();
    }
    else if (this->PointSpritesType == SplatType::STD_DEV)
    {
      sprites.Mapper->SetBoundScale(3.1);
      sprites.Mapper->SetSplatShaderCode(
        "//VTK::Color::Impl\n"
        "opacity = fill(sdCircle(offsetVCVSOutput, 1.0));\n"
        "opacity += stroke(sdCircle(offsetVCVSOutput, 2.0), 2.0);\n"
        "opacity += stroke(sdCircle(offsetVCVSOutput, 3.0), 1.0);\n"
        "opacity = clamp(opacity, 0.0, 1.0);\n");

      sprites.Actor->ForceTranslucentOff();
    }
    else if (this->PointSpritesType == SplatType::BOUND)
    {
      sprites.Mapper->SetBoundScale(3.1);
      sprites.Mapper->SetSplatShaderCode(
        "//VTK::Color::Impl\n"
        "vec2 g = fwidth(offsetVCVSOutput);\n"
        "vec2 p = offsetVCVSOutput / g;\n"
        "opacity = strokePx(sdRoundBox(p, vec2(3.0) / g, 4.0), 2.0);\n");

      sprites.Actor->ForceTranslucentOff();
    }
    else if (this->PointSpritesType == SplatType::CROSS)
    {
      sprites.Mapper->SetBoundScale(1.1);
      sprites.Mapper->SetSplatShaderCode(
        "//VTK::Color::Impl\n"
        "vec2 g = fwidth(offsetVCVSOutput);\n"
        "vec2 p = offsetVCVSOutput / g;\n"
        "float d1 = sdSegment(p, vec2(0., -1.0) / g, vec2(0., 1.0) / g);\n"
        "float d2 = sdSegment(p, vec2(-1.0, 0.) / g, vec2(1.0, 0.) / g);\n"
        "const float thickness = 2.0;\n"
        "d1 = opShift(d1, thickness);\n"
        "d2 = opShift(d2, thickness);\n"
        "opacity = fillPx(opRoundMerge(d1, d2, thickness));\n");

      sprites.Actor->ForceTranslucentOff();
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureNormalGlyphs()
{
  const bool normalGlyphsVisible = !this->UseRaytracing && this->UseNormalGlyphs;
  for (const auto& normalGlyph : this->Importer->GetNormalGlyphsActorsAndMappers())
  {
    if (normalGlyphsVisible && !normalGlyph.InputDataHasNormals)
    {
      F3DLog::Print(F3DLog::Severity::Warning,
        "Data does not contain any normals to display the normal glyphs with");
      continue;
    }

    this->UpdateNormalGlyphsScale();
    normalGlyph.Actor->SetVisibility(normalGlyphsVisible);
  }

  this->NormalGlyphsConfigured = true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateNormalGlyphsScale()
{
  const double normalGlyphScaleMultiplier = 0.15 * this->NormalGlyphScaleMultiplier;
  const auto getScale = [](vtkCamera* camera)
  {
    if (camera->GetParallelProjection())
    {
      return camera->GetParallelScale();
    }
    else
    {
      const double angle = vtkMath::RadiansFromDegrees(camera->GetViewAngle());
      const double distance = camera->GetDistance();
      return distance * std::tan(0.5 * angle);
    }
  };

  const double scaleFactor = getScale(this->GetActiveCamera()) * normalGlyphScaleMultiplier;

  for (const auto& normalGlyph : this->Importer->GetNormalGlyphsActorsAndMappers())
  {
    normalGlyph.GlyphMapper->SetScaleFactor(scaleFactor);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ShowScalarBar(bool show)
{
  if (this->ScalarBarVisible != show)
  {
    this->ScalarBarVisible = show;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
  }
}

// ---------------------------------------------------------------------------
void vtkF3DRenderer::SetUseNormalGlyphs(bool use)
{
  if (this->UseNormalGlyphs != use)
  {
    this->CheatSheetConfigured = false;
    this->NormalGlyphsConfigured = false;
    this->UseNormalGlyphs = use;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUsePointSprites(bool use)
{
  if (this->UsePointSprites != use)
  {
    this->UsePointSprites = use;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->PointSpritesConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseVolume(bool use)
{
  if (this->UseVolume != use)
  {
    this->UseVolume = use;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUseInverseOpacityFunction(bool use)
{
  assert(this->Importer);

  if (this->UseInverseOpacityFunction != use)
  {
    this->UseInverseOpacityFunction = use;
    for (const auto& volume : this->Importer->GetVolumePropsAndMappers())
    {
      if (volume.Prop)
      {
        vtkPiecewiseFunction* pwf = volume.Prop->GetProperty()->GetScalarOpacity();
        double range[2];
        pwf->GetRange(range);

        pwf->RemoveAllPoints();

        vtkF3DRenderer::ConfigureOpacityTransferFunction(
          pwf, range, this->OpacityMap, this->UseInverseOpacityFunction);
      }
    }
    this->VolumePropsAndMappersConfigured = false;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetScalarBarRange(const std::optional<std::vector<double>>& range)
{
  if (this->UserScalarBarRange != range)
  {
    this->UserScalarBarRange = range;
    this->ColorTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->ColoringConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetColormap(const std::vector<double>& colormap)
{
  if (this->Colormap != colormap)
  {
    this->Colormap = colormap;

    this->ColorTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;

    this->ScalarBarActorConfigured = false;
    this->ColoringConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetColormapDiscretization(std::optional<int> discretization)
{
  if (this->ColormapDiscretization != discretization)
  {
    this->ColormapDiscretization = discretization;

    this->ColorTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;

    this->ScalarBarActorConfigured = false;
    this->ColoringConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetOpacityMap(const std::vector<double>& opacityMap)
{
  if (this->OpacityMap != opacityMap)
  {
    this->OpacityMap = opacityMap;

    this->OpacityTransferFunctionConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ColoringConfigured = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetColoring(ColoringMode mode)
{
  if (mode != this->Coloring)
  {
    this->Coloring = mode;
    this->ColorTransferFunctionConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->ExpandingRangeSet = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetDataFieldForColoring(const DataField& dataField)
{
  if (dataField != this->DataFieldForColoring)
  {
    this->DataFieldForColoring = dataField;
    this->ColorTransferFunctionConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->ExpandingRangeSet = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetArrayNameForColoring(const std::optional<std::string>& arrayName)
{
  if (arrayName != this->ArrayNameForColoring)
  {
    this->ArrayNameForColoring = arrayName;
    this->ColorTransferFunctionConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->ExpandingRangeSet = false;
  }
}

//----------------------------------------------------------------------------
std::optional<std::string> vtkF3DRenderer::GetArrayNameForColoring() const
{
  return this->ArrayNameForColoring;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetArrayIsCellData(const std::optional<bool>& arrayIsCellData)
{
  if (arrayIsCellData != this->ArrayIsCellData)
  {
    this->ArrayIsCellData = arrayIsCellData;
    this->ColorTransferFunctionConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->ExpandingRangeSet = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetComponentForColoring(const std::optional<int>& component)
{
  if (component != this->ComponentForColoring)
  {
    this->ComponentForColoring = component;
    this->ColorTransferFunctionConfigured = false;
    this->OpacityTransferFunctionConfigured = false;
    this->ColoringMappersConfigured = false;
    this->ColoringPointSpritesMappersConfigured = false;
    this->VolumePropsAndMappersConfigured = false;
    this->ScalarBarActorConfigured = false;
    this->CheatSheetConfigured = false;
    this->ColoringConfigured = false;
    this->ExpandingRangeSet = false;
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureColoringAndVisibilities()
{
  assert(this->Importer);

  // Recover coloring information and update handler
  F3DColoringInfoHandler& coloringHandler = this->Importer->GetColoringInfoHandler();

  const bool forcePoints = this->DataFieldForColoring == DataField::POINTS;
  const bool forceCells = this->DataFieldForColoring == DataField::CELLS;

  const auto info = coloringHandler.SetCurrentColoring(
    forcePoints, forceCells, this->ArrayIsCellData, this->ArrayNameForColoring, false);

  const bool hasColoring =
    info.has_value() && this->Coloring != vtkF3DRenderer::ColoringMode::MATERIAL;
  if (hasColoring && !this->ColorTransferFunctionConfigured)
  {
    if (this->Coloring == vtkF3DRenderer::ColoringMode::SCIVIS)
    {
      this->ConfigureRangeAndCTFForColoring(info.value());
    }
    this->ColorTransferFunctionConfigured = true;
  }

  // Handle surface geometry
  const bool geometriesVisible =
    this->UseRaytracing || (!this->UseVolume && !this->UsePointSprites);
  for (const auto& coloring : this->Importer->GetColoringActorsAndMappers())
  {
    if (geometriesVisible &&
      !(coloring.OriginalActor->GetPropertyKeys() &&
        coloring.OriginalActor->GetPropertyKeys()->Has(vtkF3DMetaImporter::ACTOR_HIDDEN())))
    {
      bool visible = false;
      if (hasColoring)
      {
        // Rely on the previous state of scalar visibility to know if we should show the
        // coloring.Actor by default
        visible = coloring.Mapper->GetScalarVisibility();
        if (!this->ColoringMappersConfigured)
        {
          visible = vtkF3DRenderer::ConfigureMapperForColoring(coloring.Mapper, info.value().Name,
            this->Coloring == vtkF3DRenderer::ColoringMode::DIRECT, this->ComponentForColoring,
            this->ColorTransferFunction, this->ColorRange, info.value().IsCellData);
        }
      }
      coloring.Actor->SetVisibility(visible);
      coloring.OriginalActor->SetVisibility(!visible);
    }
    else
    {
      coloring.Actor->VisibilityOff();
      coloring.OriginalActor->VisibilityOff();
    }
  }
  if (geometriesVisible)
  {
    this->ColoringMappersConfigured = true;
  }

  // Handle point sprites
  const bool pointSpritesVisible =
    !this->UseRaytracing && !this->UseVolume && this->UsePointSprites;
  for (const auto& sprites : this->Importer->GetPointSpritesActorsAndMappers())
  {
    if (pointSpritesVisible &&
      !(sprites.OriginalActor->GetPropertyKeys() &&
        sprites.OriginalActor->GetPropertyKeys()->Has(vtkF3DMetaImporter::ACTOR_HIDDEN())))
    {
      sprites.Actor->VisibilityOn();
      if (hasColoring)
      {
        if (!this->ColoringPointSpritesMappersConfigured)
        {
          vtkF3DRenderer::ConfigureMapperForColoring(sprites.Mapper, info.value().Name,
            this->Coloring == vtkF3DRenderer::ColoringMode::DIRECT, this->ComponentForColoring,
            this->ColorTransferFunction, this->ColorRange, info.value().IsCellData);
        }
      }
      sprites.Mapper->SetScalarVisibility(hasColoring);
    }
    else
    {
      sprites.Actor->VisibilityOff();
    }
  }
  if (pointSpritesVisible)
  {
    this->ColoringPointSpritesMappersConfigured = true;
  }

  // Handle Volume prop
  const bool volumeVisible = !this->UseRaytracing && this->UseVolume;
  const auto& volPropsAndMappers = this->Importer->GetVolumePropsAndMappers();
  for (const auto& volume : volPropsAndMappers)
  {
    if (volumeVisible &&
      !(volume.OriginalActor->GetPropertyKeys() &&
        volume.OriginalActor->GetPropertyKeys()->Has(vtkF3DMetaImporter::ACTOR_HIDDEN())))
    {
      bool visible = false;
      if (hasColoring)
      {
        // Initialize the visibility based on the mapper configuration
        visible = !std::string(volume.Mapper->GetArrayName()).empty();
        if (!this->VolumePropsAndMappersConfigured)
        {
          visible = vtkF3DRenderer::ConfigureVolumeForColoring(volume.Mapper, volume.Prop,
            info.value().Name, this->Coloring == vtkF3DRenderer::ColoringMode::DIRECT,
            this->ComponentForColoring, this->ColorTransferFunction, this->OpacityMap,
            this->ColorRange, this->OpacityTransferFunctionConfigured, info.value().IsCellData,
            this->UseInverseOpacityFunction);
          if (!visible)
          {
            F3DLog::Print(F3DLog::Severity::Warning,
              "Cannot find the array \"" + info.value().Name + "\" to display volume with");
          }
        }
      }
      else
      {
        F3DLog::Print(
          F3DLog::Severity::Warning, "Volume rendering in material color mode is invalid");
      }
      volume.Prop->SetVisibility(visible);
    }
    else
    {
      volume.Prop->VisibilityOff();
    }
  }
  if (volumeVisible)
  {
    if (!this->VolumePropsAndMappersConfigured && volPropsAndMappers.size() == 0 &&
      this->Importer->GetColoringActorsAndMappers().size() > 0)
    {
      F3DLog::Print(F3DLog::Severity::Error, "Cannot use volume with this data");
    }
    this->VolumePropsAndMappersConfigured = true;
  }

  // Handle scalar bar
  const bool barVisible =
    this->ScalarBarVisible && hasColoring && this->Coloring == vtkF3DRenderer::ColoringMode::SCIVIS;
  this->ScalarBarActor->SetVisibility(barVisible);
  if (barVisible && !this->ScalarBarActorConfigured)
  {
    vtkF3DRenderer::ConfigureScalarBarActorForColoring(
      this->ScalarBarActor, info.value().Name, this->ColorTransferFunction);
    this->ScalarBarActorConfigured = true;
  }

  this->RenderPassesConfigured = false;
  this->ColoringConfigured = true;
}

//----------------------------------------------------------------------------
std::string vtkF3DRenderer::GetColoringDescription()
{
  assert(this->Importer);

  std::stringstream stream;

  if (this->Coloring == vtkF3DRenderer::ColoringMode::MATERIAL)
  {
    return "Material";
  }

  auto info = this->Importer->GetColoringInfoHandler().GetCurrentColoringInfo();
  if (info.has_value())
  {
    stream << "Coloring using " << (info.value().IsCellData ? "cell" : "point") << " array named "
           << info.value().Name << ", " << vtkF3DRenderer::ComponentToString();
  }
  else
  {
    stream << "No coloring array";
  }
  return stream.str();
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::ConfigureMapperForColoring(vtkPolyDataMapper* mapper, const std::string& name,
  bool directColor, const std::optional<int>& component, vtkColorTransferFunction* ctf,
  double range[2], bool cellFlag)
{
  vtkDataSetAttributes* data = cellFlag
    ? static_cast<vtkDataSetAttributes*>(mapper->GetInput()->GetCellData())
    : static_cast<vtkDataSetAttributes*>(mapper->GetInput()->GetPointData());
  const vtkDataArray* array = data->GetArray(name.c_str());
  if (!array || (component.has_value() && (component.value() >= array->GetNumberOfComponents())))
  {
    mapper->ScalarVisibilityOff();
    return false;
  }

  mapper->SetColorModeToMapScalars();
  mapper->SelectColorArray(name.c_str());
  mapper->SetScalarMode(
    cellFlag ? VTK_SCALAR_MODE_USE_CELL_FIELD_DATA : VTK_SCALAR_MODE_USE_POINT_FIELD_DATA);
  mapper->ScalarVisibilityOn();

  if (directColor)
  {
    if (array->GetNumberOfComponents() > 4)
    {
      // comp > 4 is actually not supported and would fail with a vtk error
      F3DLog::Print(F3DLog::Severity::Warning,
        "Direct scalars rendering not supported by array with more than 4 components");
      return false;
    }
    else
    {
      mapper->SetColorModeToDirectScalars();
    }
  }
  else
  {
    mapper->SetColorModeToMapScalars();
    mapper->SetScalarRange(range);
    mapper->SetLookupTable(ctf);
  }
  return true;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::ConfigureVolumeForColoring(vtkSmartVolumeMapper* mapper, vtkVolume* volume,
  const std::string& name, bool directColor, const std::optional<int>& component,
  vtkColorTransferFunction* ctf, const std::vector<double>& opacityMap, double range[2],
  bool& opacityTransferFunctionConfigured, bool cellFlag, bool inverseOpacityFlag)
{
  vtkDataSetAttributes* data = cellFlag
    ? static_cast<vtkDataSetAttributes*>(mapper->GetInput()->GetCellData())
    : static_cast<vtkDataSetAttributes*>(mapper->GetInput()->GetPointData());
  const vtkDataArray* array = data->GetArray(name.c_str());
  if (!array || (component.has_value() && (component.value() >= array->GetNumberOfComponents())))
  {
    // We rely on the selected scalar array to check if this mapper can be shown or not
    mapper->SelectScalarArray("");
    return false;
  }

  mapper->SetScalarMode(
    cellFlag ? VTK_SCALAR_MODE_USE_CELL_FIELD_DATA : VTK_SCALAR_MODE_USE_POINT_FIELD_DATA);
  mapper->SelectScalarArray(name.c_str());

  if (directColor)
  {
    if (array->GetNumberOfComponents() > 4)
    {
      // comp > 4 is actually not supported and would fail with a vtk error
      F3DLog::Print(F3DLog::Severity::Warning,
        "Direct scalars rendering not supported by array with more than 4 components");
      return false;
    }
    else
    {
      mapper->SetVectorMode(vtkSmartVolumeMapper::DISABLED);
    }
  }
  else if (!component.has_value())
  {
    mapper->SetVectorMode(vtkSmartVolumeMapper::MAGNITUDE);
  }
  else if (component.value() >= 0)
  {
    mapper->SetVectorMode(vtkSmartVolumeMapper::COMPONENT);
    mapper->SetVectorComponent(component.value());
  }

  vtkNew<vtkVolumeProperty> property;
  property->ShadeOff();
  property->SetInterpolationTypeToLinear();

  if (!directColor)
  {
    vtkPiecewiseFunction* otf = volume->GetProperty()->GetScalarOpacity();
    if (!opacityTransferFunctionConfigured)
    {
      otf->RemoveAllPoints();
      vtkF3DRenderer::ConfigureOpacityTransferFunction(otf, range, opacityMap, inverseOpacityFlag);
      opacityTransferFunctionConfigured = true;
    }

    property->SetColor(ctf);
    property->SetScalarOpacity(otf);
  }

  volume->SetProperty(property);
  return true;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureOpacityTransferFunction(vtkPiecewiseFunction* otf, double range[2],
  const std::vector<double>& opacityMap, bool inverseOpacityFlag)
{
  if (!otf)
  {
    return;
  }

  if (opacityMap.size() % 2 != 0 || opacityMap.empty())
  {
    F3DLog::Print(F3DLog::Severity::Warning,
      "Opacity map empty or with an odd number of elements, resetting to default linear opacity "
      "function");
    otf->AddPoint(range[0], inverseOpacityFlag ? 1.0 : 0.0);
    otf->AddPoint(range[1], inverseOpacityFlag ? 0.0 : 1.0);
  }
  else
  {
    for (size_t i = 0; i + 1 < opacityMap.size(); i += 2)
    {
      const double value = inverseOpacityFlag ? 1.0 - opacityMap[i + 1] : opacityMap[i + 1];
      otf->AddPoint(range[0] + (range[1] - range[0]) * opacityMap[i], value);
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureScalarBarActorForColoring(
  vtkScalarBarActor* scalarBar, std::string arrayName, vtkColorTransferFunction* ctf)
{
  if (this->DisplayDepth)
  {
    arrayName = "Depth";
  }
  else
  {
    arrayName += " (";
    arrayName += this->ComponentToString();
    arrayName += ")";
  }

  scalarBar->SetLookupTable(ctf);
  scalarBar->SetTitle(arrayName.c_str());
  scalarBar->SetNumberOfLabels(4);
  scalarBar->SetOrientationToHorizontal();
  scalarBar->SetWidth(0.8);
  scalarBar->SetHeight(::ScalarBarHeight);
  scalarBar->SetPosition(::ScalarBarPositionX, ::ScalarBarPositionY);
  scalarBar->SetMaximumNumberOfColors(512);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureRangeAndCTFForColoring(
  const F3DColoringInfoHandler::ColoringInfo& info)
{
  std::optional<int> componentIndex = this->ComponentForColoring;

  if (componentIndex.has_value() && (componentIndex.value() >= info.MaximumNumberOfComponents))
  {
    F3DLog::Print(F3DLog::Severity::Warning,
      std::string("Invalid component index: ") + std::to_string(componentIndex.value()));
    componentIndex.reset();
  }

  // Set range
  this->UsingExpandingRange = true;
  if (this->UserScalarBarRange.has_value())
  {
    if (this->UserScalarBarRange.value().size() == 2 &&
      this->UserScalarBarRange.value()[0] <= this->UserScalarBarRange.value()[1])
    {
      this->UsingExpandingRange = false;
      this->ColorRange[0] = this->UserScalarBarRange.value()[0];
      this->ColorRange[1] = this->UserScalarBarRange.value()[1];
    }
    else
    {
      F3DLog::Print(F3DLog::Severity::Warning,
        std::string("Invalid scalar range provided, using automatic range"));
    }
  }

  if (this->UsingExpandingRange)
  {
    double minRange;
    double maxRange;
    if (componentIndex.has_value())
    {
      minRange = info.ComponentRanges[componentIndex.value()][0];
      maxRange = info.ComponentRanges[componentIndex.value()][1];
    }
    else
    {
      minRange = this->DisplayDepth ? 0.0 : info.MagnitudeRange[0];
      maxRange = this->DisplayDepth ? 1.0 : info.MagnitudeRange[1];
    }
    if (this->ExpandingRangeSet)
    {
      // Only extend the range when already set
      this->ColorRange[0] = minRange < this->ColorRange[0] ? minRange : this->ColorRange[0];
      this->ColorRange[1] = maxRange > this->ColorRange[1] ? maxRange : this->ColorRange[1];
    }
    else
    {
      this->ColorRange[0] = minRange;
      this->ColorRange[1] = maxRange;
    }
    this->ExpandingRangeSet = true;
  }

  // Only adjust automatic ranges. Respect an explicit --coloring-range as-is.
  if (this->UsingExpandingRange)
  {
    constexpr double degenerateColoringRangeEpsilon = 1e-4;

    if (vtkMathUtilities::NearlyEqual(
          this->ColorRange[0], this->ColorRange[1], degenerateColoringRangeEpsilon))
    {
      this->ColorRange[0] -= degenerateColoringRangeEpsilon;
      this->ColorRange[1] += degenerateColoringRangeEpsilon;
    }
  }

  // Create lookup table
  this->ColorTransferFunction = vtkSmartPointer<vtkDiscretizableColorTransferFunction>::New();

  if (this->Colormap.size() > 0)
  {
    if (this->Colormap.size() % 4 == 0)
    {
      for (size_t i = 0; i < this->Colormap.size(); i += 4)
      {
        const double val = this->Colormap[i];
        const double r = this->Colormap[i + 1];
        const double g = this->Colormap[i + 2];
        const double b = this->Colormap[i + 3];
        this->ColorTransferFunction->AddRGBPoint(
          this->ColorRange[0] + val * (this->ColorRange[1] - this->ColorRange[0]), r, g, b);
      }
      if (this->ColormapDiscretization.has_value() && (this->ColormapDiscretization.value() > 0))
      {
        this->ColorTransferFunction->DiscretizeOn();
        this->ColorTransferFunction->SetNumberOfValues(this->ColormapDiscretization.value());
      }
      else
      {
        this->ColorTransferFunction->DiscretizeOff();
      }
    }
    else
    {
      F3DLog::Print(F3DLog::Severity::Warning,
        "Specified color map list count is not a multiple of 4, ignoring it.");
    }
  }

  if (this->ComponentForColoring.has_value())
  {
    this->ColorTransferFunction->SetVectorModeToComponent();
    this->ColorTransferFunction->SetVectorComponent(this->ComponentForColoring.value());
  }
  else
  {
    this->ColorTransferFunction->SetVectorModeToMagnitude();
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::CycleModeForColoring()
{
  ColoringMode nextColoring;
  if (this->Coloring == ColoringMode::MATERIAL)
  {
    nextColoring = ColoringMode::SCIVIS;
  }
  else if (this->Coloring == ColoringMode::SCIVIS)
  {
    nextColoring = ColoringMode::DIRECT;
  }
  else
  {
    nextColoring = ColoringMode::MATERIAL;
  }

  this->SetColoring(nextColoring);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::ConfigureActorTextureTransform(vtkActor* actorBase, const double* matrix)
{
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20250802)
  vtkInformationDoubleVectorKey* generalTextureTransformKey = vtkProp::GENERAL_TEXTURE_TRANSFORM();
#else
  vtkInformationDoubleVectorKey* generalTextureTransformKey = vtkProp::GeneralTextureTransform();
#endif

  vtkInformation* info = actorBase->GetPropertyKeys();
  if (info)
  {
    /**
     * The actor already has a property key dictionary
     * Check that the general texture transform exists and combine them together,
     * Otherwise set the property to our texture transform
     */

    double finalTransform[16] = {};
    for (int i = 0; i < 16; i++)
    {
      finalTransform[i] = matrix[i];
    }

    if (auto transformPtr = info->Get(generalTextureTransformKey))
    {
      // We need to create 4x4 vtk matrixes from the arrays
      vtkNew<vtkMatrix4x4> matTransform;
      matTransform->Multiply4x4(transformPtr, matrix, finalTransform);
    }
    info->Set(generalTextureTransformKey, finalTransform, 16);
  }
  else
  {
    /**
     * No dictionary found, add new dictionary with transform
     */
    vtkNew<vtkInformation> properties;
    properties->Set(generalTextureTransformKey, matrix, 16);
    actorBase->SetPropertyKeys(properties);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::CycleArrayForColoring()
{
  assert(this->Importer);
  this->Importer->GetColoringInfoHandler().CycleColoringArray(
    this->DataFieldForColoring == DataField::POINTS,
    this->DataFieldForColoring == DataField::CELLS);
  auto info = this->Importer->GetColoringInfoHandler().GetCurrentColoringInfo();

  if (info.has_value())
  {
    this->SetArrayNameForColoring(info.value().Name);
    this->SetArrayIsCellData(info.value().IsCellData);
    if (this->ComponentForColoring >= info.value().MaximumNumberOfComponents)
    {
      // Cycle component if the current one is not valid
      this->CycleComponentForColoring();
    }
  }
  else
  {
    this->SetArrayNameForColoring(std::nullopt);
    this->SetArrayIsCellData(std::nullopt);
  }
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::CycleComponentForColoring()
{
  assert(this->Importer);

  auto info = this->Importer->GetColoringInfoHandler().GetCurrentColoringInfo();
  if (!info.has_value())
  {
    this->SetComponentForColoring(std::nullopt);
    return;
  }

  if (this->ComponentForColoring.has_value())
  {
    if (this->ComponentForColoring.value() >= info.value().MaximumNumberOfComponents - 1)
    {
      this->SetComponentForColoring(std::nullopt);
    }
    else
    {
      this->SetComponentForColoring(this->ComponentForColoring.value() + 1);
    }
  }
  else
  {
    this->SetComponentForColoring(0);
  }
}

//----------------------------------------------------------------------------
std::string vtkF3DRenderer::ComponentToString()
{
  assert(this->Importer);

  auto info = this->Importer->GetColoringInfoHandler().GetCurrentColoringInfo();
  if (!info.has_value())
  {
    return "No Array";
  }

  if (!this->ComponentForColoring.has_value() ||
    this->ComponentForColoring.value() >= info.value().MaximumNumberOfComponents)
  {
    return "Magnitude";
  }

  std::string componentName;
  if (this->ComponentForColoring.value() < static_cast<int>(info.value().ComponentNames.size()))
  {
    componentName = info.value().ComponentNames[this->ComponentForColoring.value()];
  }
  if (componentName.empty())
  {
    componentName = "Component #";
    componentName += std::to_string(this->ComponentForColoring.value());
  }
  return componentName;
}

//----------------------------------------------------------------------------
std::string vtkF3DRenderer::ArrayToString()
{
  assert(this->Importer);

  auto info = this->Importer->GetColoringInfoHandler().GetCurrentColoringInfo();
  if (!info.has_value())
  {
    return "No array";
  }

  // Unicode symbols represent a square for cell data and a dot for point data
  std::string arrayName = info.value().IsCellData ? "\uea72 " : "\uf4c3 ";
  arrayName += info.value().Name;

  return arrayName;
}

//----------------------------------------------------------------------------
bool vtkF3DRenderer::CheatSheetNeedsUpdate() const
{
  return this->CheatSheetVisible && !this->CheatSheetConfigured;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetCheatSheetConfigured(bool flag)
{
  this->CheatSheetConfigured = flag;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetUIDeltaTime(double time)
{
  this->UIActor->SetDeltaTime(time);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetConsoleBadgeEnabled(bool enabled)
{
  this->UIActor->SetConsoleBadgeEnabled(enabled);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::AddNotification(
  const std::string& desc, const std::string& value, const std::string& bind, double duration)
{
  this->UIActor->AddNotification(desc, value, bind, this->TotalTime, duration);
}

//----------------------------------------------------------------------------
vtkMatrix4x4* vtkF3DRenderer::GetGridMatrix() const
{
  return this->GridActor->GetMatrix();
}

//----------------------------------------------------------------------------
double vtkF3DRenderer::GetScreenSpaceScaling() const
{
  return this->AntiAliasingModeEnabled == vtkF3DRenderer::AntiAliasingMode::SSAA ? std::sqrt(5.0)
                                                                                 : 1.0;
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetAnimationProgressMode(vtkF3DUIActor::AnimationProgressBarMode mode)
{
  this->UIActor->SetAnimationProgressMode(mode);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetAnimationProgress(const std::pair<double, double>& timeRange,
  const std::string& name, const std::vector<double>& keyFrames)
{
  this->UIActor->SetAnimationProgress(timeRange, name, keyFrames);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetAnimationProgressColor(const std::array<double, 3>& color)
{
  this->UIActor->SetAnimationProgressColor(color);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::SetAnimationSpeedFactor(double speedFactor)
{
  this->UIActor->SetAnimationSpeedFactor(speedFactor);
}

//----------------------------------------------------------------------------
void vtkF3DRenderer::UpdateAnimationTime(double currentTime)
{
  this->UIActor->UpdateAnimationTime(currentTime);
}
