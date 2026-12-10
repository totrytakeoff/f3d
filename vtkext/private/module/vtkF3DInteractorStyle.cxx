#include "vtkF3DInteractorStyle.h"

#include "F3DLog.h"
#include "vtkF3DMetaImporter.h"
#include "vtkF3DRenderer.h"
#include "vtkF3DUserEvents.h"

#include <vtkActorCollection.h>
#include <vtkCellPicker.h>
#include <vtkCamera.h>
#include <vtkDataAssembly.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>

#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRendererCollection.h>
#include <vtkSkybox.h>
#include <vtkStringArray.h>
#include <vtkTransform.h>

vtkStandardNewMacro(vtkF3DInteractorStyle);

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnLeftButtonDown()
{
  this->DownPosition[0] = this->Interactor->GetEventPosition()[0];
  this->DownPosition[1] = this->Interactor->GetEventPosition()[1];

  this->FindPokedRenderer(
    this->Interactor->GetEventPosition()[0], this->Interactor->GetEventPosition()[1]);
  assert(this->CurrentRenderer != nullptr);

  if (this->InteractionMode == TWO_D || this->Interactor->GetShiftKey())
  {
    this->StartPan();
  }
  else if (this->Interactor->GetControlKey())
  {
    this->StartSpin();
  }
  else
  {
    this->StartRotate();
  }
}

//------------------------------------------------------------------------------
//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::PickAndSelect(int x, int y, bool toggleMulti)
{
  vtkF3DRenderer* renderer = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
  if (!renderer)
  {
    return;
  }

  vtkF3DMetaImporter* importer = renderer->GetMetaImporter();
  if (!importer)
  {
    return;
  }

  if (renderer->GetMeasuring())
  {
    renderer->PickMeasurement(x, y);
    this->Interactor->Render();
    return;
  }

  if (renderer->GetClipEnabled() && renderer->GetClipPickToPlace())
  {
    if (renderer->PickClipOrigin(x, y))
    {
      this->Interactor->Render();
      return;
    }
  }

  // vtkCellPicker intersects the geometry with the view ray. Hardware picking
  // (vtkPropPicker) comes back empty with F3D's custom render passes, and the
  // exact hit point is what measurement needs anyway.
  vtkNew<vtkCellPicker> picker;
  picker->SetTolerance(0.005);
  picker->Pick(x, y, 0, this->CurrentRenderer);
  vtkActor* pickedActor = picker->GetActor();

  if (!pickedActor)
  {
    if (!toggleMulti)
    {
      importer->ClearSelection();
      renderer->UpdateSelection(false);
      this->Interactor->Render();
    }
    return;
  }

  // Rendering uses the importer's coloring actors, which are clones of the
  // actors kept in the actor collections. Map the picked clone back to the
  // original actor so the flat_actor_id lookup works.
  vtkActor* modelActor = pickedActor;
  for (const auto& coloring : importer->GetColoringActorsAndMappers())
  {
    if (coloring.Actor == pickedActor)
    {
      modelActor = coloring.OriginalActor;
      break;
    }
  }

  for (int i = 0; i < importer->GetImporterInfoCount(); ++i)
  {
    const vtkF3DMetaImporter::ImporterInfo& info = importer->GetImporterInfo(i);
    vtkActorCollection* actors = info.Importer->GetImportedActors();
    if (!actors)
    {
      continue;
    }

    const int flatActorId = actors->IsItemPresent(modelActor) - 1;
    if (flatActorId < 0)
    {
      continue;
    }

    vtkDataAssembly* assembly = info.DataAssembly;
    for (int nodeId : assembly->GetChildNodes(assembly->GetRootNode(), true))
    {
      if (assembly->GetAttributeOrDefault(nodeId, "flat_actor_id", -1) != flatActorId)
      {
        continue;
      }

      // MetaImporter collapses single-child wrapper nodes on load, so the node
      // carrying flat_actor_id is normally hidden and the row the scene
      // hierarchy draws for this actor is its outermost single-child ancestor
      // that has a label. Select that row so the tree highlights it.
      int rowNodeId = nodeId;
      while (true)
      {
        const int parent = assembly->GetParent(rowNodeId);
        if (parent <= 0 || assembly->GetNumberOfChildren(parent) != 1 ||
          !assembly->HasAttribute(parent, "label"))
        {
          break;
        }
        rowNodeId = parent;
      }

      if (toggleMulti)
      {
        importer->ToggleSelectedNode(i, rowNodeId);
        renderer->UpdateSelection(false);
      }
      else
      {
        importer->SetSelectedNode(i, rowNodeId);
        renderer->UpdateSelection(true);
      }
      this->Interactor->Render();
      return;
    }
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::PickForContextMenu(int x, int y)
{
  vtkF3DRenderer* renderer = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
  if (!renderer)
  {
    return;
  }

  vtkF3DMetaImporter* importer = renderer->GetMetaImporter();
  if (!importer)
  {
    return;
  }

  vtkNew<vtkCellPicker> picker;
  picker->SetTolerance(0.005);
  picker->Pick(x, y, 0, this->CurrentRenderer);
  vtkActor* pickedActor = picker->GetActor();

  if (pickedActor)
  {
    vtkActor* modelActor = pickedActor;
    for (const auto& coloring : importer->GetColoringActorsAndMappers())
    {
      if (coloring.Actor == pickedActor)
      {
        modelActor = coloring.OriginalActor;
        break;
      }
    }

    for (int i = 0; i < importer->GetImporterInfoCount(); ++i)
    {
      const vtkF3DMetaImporter::ImporterInfo& info = importer->GetImporterInfo(i);
      vtkActorCollection* actors = info.Importer->GetImportedActors();
      if (!actors)
      {
        continue;
      }
      const int flatActorId = actors->IsItemPresent(modelActor) - 1;
      if (flatActorId < 0)
      {
        continue;
      }
      vtkDataAssembly* assembly = info.DataAssembly;
      for (int nodeId : assembly->GetChildNodes(assembly->GetRootNode(), true))
      {
        if (assembly->GetAttributeOrDefault(nodeId, "flat_actor_id", -1) != flatActorId)
        {
          continue;
        }
        int rowNodeId = nodeId;
        while (true)
        {
          const int parent = assembly->GetParent(rowNodeId);
          if (parent <= 0 || assembly->GetNumberOfChildren(parent) != 1 ||
            !assembly->HasAttribute(parent, "label"))
          {
            break;
          }
          rowNodeId = parent;
        }
        if (!importer->IsNodeSelected(i, rowNodeId))
        {
          importer->SetSelectedNode(i, rowNodeId);
          renderer->UpdateSelection(false);
        }
        break;
      }
      break;
    }
  }

  renderer->RequestContextMenu();
  this->Interactor->Render();
}

void vtkF3DInteractorStyle::OnLeftButtonUp()
{
  if (this->State == VTKIS_ROTATE || this->State == VTKIS_SPIN)
  {
    const int* pos = this->Interactor->GetEventPosition();
    const int dx = pos[0] - this->DownPosition[0];
    const int dy = pos[1] - this->DownPosition[1];
    if (this->DownPosition[0] >= 0 && dx * dx + dy * dy <= 25)
    {
      this->PickAndSelect(pos[0], pos[1], this->Interactor->GetControlKey() != 0);
    }
  }

  switch (this->State)
  {
    case VTKIS_PAN:
      this->EndPan();
      break;

    case VTKIS_SPIN:
      this->EndSpin();
      break;

    case VTKIS_ROTATE:
      this->EndRotate();
      break;
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnMiddleButtonDown()
{
  this->FindPokedRenderer(
    this->Interactor->GetEventPosition()[0], this->Interactor->GetEventPosition()[1]);
  assert(this->CurrentRenderer != nullptr);

  this->StartPan();
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnMiddleButtonUp()
{
  switch (this->State)
  {
    case VTKIS_PAN:
      this->EndPan();
      break;
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnRightButtonDown()
{
  this->RightDownPosition[0] = this->Interactor->GetEventPosition()[0];
  this->RightDownPosition[1] = this->Interactor->GetEventPosition()[1];

  this->FindPokedRenderer(
    this->Interactor->GetEventPosition()[0], this->Interactor->GetEventPosition()[1]);
  assert(this->CurrentRenderer != nullptr);

  if (this->InteractionMode != TWO_D && this->Interactor->GetShiftKey())
  {
    this->StartEnvRotate();
  }
  else
  {
    this->StartDolly();
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnRightButtonUp()
{
  if (this->State == VTKIS_DOLLY)
  {
    const int* pos = this->Interactor->GetEventPosition();
    const int dx = pos[0] - this->RightDownPosition[0];
    const int dy = pos[1] - this->RightDownPosition[1];
    if (this->RightDownPosition[0] >= 0 && dx * dx + dy * dy <= 25)
    {
      this->EndDolly();
      this->PickForContextMenu(pos[0], pos[1]);
      return;
    }
  }

  switch (this->State)
  {
    case VTKIS_ENV_ROTATE:
      this->EndEnvRotate();
      break;

    case VTKIS_DOLLY:
      this->EndDolly();
      break;
  }
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnDropFiles(vtkStringArray* files)
{
  if (files == nullptr)
  {
    F3DLog::Print(F3DLog::Severity::Warning, "Drop event without any provided files.");
    return;
  }
  this->InvokeEvent(vtkF3DUserEvents::DropFilesEvent, files);
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::OnKeyPress()
{
  this->FindPokedRenderer(0, 0);
  auto* renderer = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
  if (renderer && renderer->GetMeasuring())
  {
    const std::string key = this->Interactor->GetKeySym();
    if (key == "Escape")
    {
      renderer->SetMeasuring(false);
      this->Interactor->Render();
      return;
    }
    if (key == "BackSpace" || key == "Delete")
    {
      renderer->UndoMeasurement();
      this->Interactor->Render();
      return;
    }
  }
  this->InvokeEvent(vtkF3DUserEvents::KeyPressEvent, nullptr);
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::Rotate()
{
  if (this->CameraMovementDisabled || this->InteractionMode == TWO_D)
  {
    return;
  }

  vtkF3DRenderer* ren = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
  vtkRenderWindowInteractor* rwi = this->Interactor;
  if (ren->GetClipEnabled() && ren->GetClipDragInViewport())
  {
    const int* size = ren->GetRenderWindow()->GetSize();
    const int dy = rwi->GetEventPosition()[1] - rwi->GetLastEventPosition()[1];
    if (dy != 0 && size[1] > 0)
    {
      ren->StepClipNormalized(2.0 * static_cast<double>(dy) / static_cast<double>(size[1]));
      rwi->Render();
    }
    return;
  }
  if ((ren->GetMeasuring() || (ren->GetClipEnabled() && ren->GetClipPickToPlace())) &&
    this->DownPosition[0] >= 0)
  {
    const int dx = rwi->GetEventPosition()[0] - this->DownPosition[0];
    const int dy = rwi->GetEventPosition()[1] - this->DownPosition[1];
    if (dx * dx + dy * dy <= 25)
    {
      return;
    }
  }

  const int dx = rwi->GetEventPosition()[0] - rwi->GetLastEventPosition()[0];
  const int dy = rwi->GetEventPosition()[1] - rwi->GetLastEventPosition()[1];

  const int* size = ren->GetRenderWindow()->GetSize();

  const double delta_elevation = -20.0 / size[1];
  const double delta_azimuth = -20.0 / size[0];

  const double rxf = dx * delta_azimuth * this->MotionFactor;
  const double ryf = dy * delta_elevation * this->MotionFactor;

  vtkCamera* camera = ren->GetActiveCamera();

  if (this->InteractionMode != TRACKBALL)
  {
    double up[3];
    this->InterpolateTemporaryUp(0.1, ren->GetUpDirection(), up);

    double envUpCamDirCross[3];
    vtkMath::Cross(up, camera->GetDirectionOfProjection(), envUpCamDirCross);
    constexpr double EPSILON = 128 * std::numeric_limits<double>::epsilon();
    if (vtkMath::Norm(envUpCamDirCross) < EPSILON)
    {
      // Keep setting the temporary up to the camera's up vector until the interpolated up vector
      // and the camera direction vector are not collinear
      this->SetTemporaryUp(camera->GetViewUp());
      this->InterpolateTemporaryUp(0.1, ren->GetUpDirection(), up);
    }

    // Rotate camera around the focal point about the environment's up vector
    vtkNew<vtkTransform> Transform;
    Transform->Identity();
    const double* fp = camera->GetFocalPoint();
    Transform->Translate(+fp[0], +fp[1], +fp[2]);
    Transform->RotateWXYZ(rxf, ren->GetUpDirection());
    Transform->Translate(-fp[0], -fp[1], -fp[2]);
    Transform->TransformPoint(camera->GetPosition(), camera->GetPosition());

    camera->SetViewUp(up);

    // Clamp parameter to `camera->Elevation()` to maintain -90 < elevation < +90
    constexpr double maxAbsElevation = 90 - 1e-10;
    const double elevation = vtkMath::DegreesFromRadians(
      vtkMath::AngleBetweenVectors(ren->GetUpDirection(), camera->GetDirectionOfProjection()) -
      vtkMath::Pi() / 2);
    camera->Elevation(std::clamp(ryf, -maxAbsElevation - elevation, +maxAbsElevation - elevation));

    camera->OrthogonalizeViewUp();
  }
  else
  {
    camera->Azimuth(rxf);
    camera->Elevation(ryf);
    camera->OrthogonalizeViewUp();
  }

  this->UpdateRendererAfterInteraction();

  rwi->Render();
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::Spin()
{
  if (this->CameraMovementDisabled || this->InteractionMode == TWO_D)
  {
    return;
  }
  this->Superclass::Spin();
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::Pan()
{
  if (this->CameraMovementDisabled)
  {
    return;
  }
  this->Superclass::Pan();
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::Dolly()
{
  if (this->CameraMovementDisabled)
  {
    return;
  }

  assert(this->CurrentRenderer != nullptr);

  vtkRenderWindowInteractor* rwi = this->Interactor;
  const double* center = this->CurrentRenderer->GetCenter();
  const int* current_position = rwi->GetEventPosition();
  const int* last_position = rwi->GetLastEventPosition();
  const int dy = current_position[1] - last_position[1];
  const int dx = current_position[0] - last_position[0];
  const double dxf = this->MotionFactor * dx / center[0];
  const double dyf = this->MotionFactor * dy / center[1];
  double dtf = std::abs(dyf) > std::abs(dxf) ? dyf : dxf;
  vtkF3DRenderer* ren = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
  if (ren && ren->GetInvertZoom())
  {
    dtf *= -1.;
  }
  this->Dolly(pow(1.1, dtf));
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::Dolly(double factor)
{
  if (this->CameraMovementDisabled)
  {
    return;
  }
  if (this->Interactor->GetControlKey())
  {
    vtkF3DInteractorStyle::DollyToPosition(
      factor, this->Interactor->GetEventPosition(), this->CurrentRenderer);
  }
  else
  {
    this->Superclass::Dolly(factor);
  }
  this->InvokeEvent(vtkCommand::InteractionEvent, nullptr);
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::DollyToPosition(double factor, int* position, vtkRenderer* renderer)
{
  vtkCamera* cam = renderer->GetActiveCamera();
  double viewFocus[4], originalViewFocus[3], cameraPos[3], newCameraPos[3];
  double newFocalPoint[4], norm[3];

  // Move focal point to cursor position
  cam->GetPosition(cameraPos);
  cam->GetFocalPoint(viewFocus);
  cam->GetFocalPoint(originalViewFocus);
  cam->GetViewPlaneNormal(norm);

  vtkF3DInteractorStyle::ComputeWorldToDisplay(
    renderer, viewFocus[0], viewFocus[1], viewFocus[2], viewFocus);

  vtkF3DInteractorStyle::ComputeDisplayToWorld(renderer, static_cast<double>(position[0]),
    static_cast<double>(position[1]), viewFocus[2], newFocalPoint);

  cam->SetFocalPoint(newFocalPoint);

  // Move camera in/out along projection direction
  cam->Dolly(factor);

  // Find new focal point
  cam->GetPosition(newCameraPos);

  double newPoint[3];
  newPoint[0] = originalViewFocus[0] + newCameraPos[0] - cameraPos[0];
  newPoint[1] = originalViewFocus[1] + newCameraPos[1] - cameraPos[1];
  newPoint[2] = originalViewFocus[2] + newCameraPos[2] - cameraPos[2];

  cam->SetFocalPoint(newPoint);
}

//----------------------------------------------------------------------------
void vtkF3DInteractorStyle::EnvironmentRotate()
{
  this->Superclass::EnvironmentRotate();

  vtkF3DRenderer* ren = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
  if (ren)
  {
    // update skybox orientation
    const double* up = ren->GetEnvironmentUp();
    const double* right = ren->GetEnvironmentRight();

    double front[3];
    vtkMath::Cross(right, up, front);

    ren->GetSkyboxActor()->SetFloorPlane(up[0], up[1], up[2], 0.0);
    ren->GetSkyboxActor()->SetFloorRight(front[0], front[1], front[2]);

    this->Interactor->Render();
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::UpdateRendererAfterInteraction()
{
  // Make sure this->CurrentRenderer is set
  this->FindPokedRenderer(0, 0);

  if (this->CurrentRenderer)
  {
    if (this->AutoAdjustCameraClippingRange)
    {
      this->CurrentRenderer->ResetCameraClippingRange();
    }

    vtkRenderWindowInteractor* rwi = this->Interactor;
    if (rwi->GetLightFollowCamera())
    {
      this->CurrentRenderer->UpdateLightsGeometryToFollowCamera();
    }
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::FindPokedRenderer(int vtkNotUsed(x), int vtkNotUsed(y))
{
  // No need for picking, F3D interaction are only with the first renderer
  this->SetCurrentRenderer(this->Interactor->GetRenderWindow()->GetRenderers()->GetFirstRenderer());
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::ResetTemporaryUp()
{
  // Make sure this->CurrentRenderer is set
  this->FindPokedRenderer(0, 0);

  if (this->CurrentRenderer)
  {
    vtkF3DRenderer* ren = vtkF3DRenderer::SafeDownCast(this->CurrentRenderer);
    SetTemporaryUp(ren->GetUpDirection());
  }
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::SetTemporaryUp(const double* tempUp)
{
  for (int i = 0; i < 3; i++)
  {
    this->TemporaryUp[i] = tempUp[i];
  }
  this->TemporaryUpFactor = 1.0;
}

//------------------------------------------------------------------------------
void vtkF3DInteractorStyle::InterpolateTemporaryUp(
  const double factorDelta, const double* target, double* output)
{
  this->TemporaryUpFactor = std::max(this->TemporaryUpFactor - factorDelta, 0.0);
  if (this->TemporaryUpFactor >= 0)
  {
    const double factor = (1.0 - std::cos(vtkMath::Pi() * this->TemporaryUpFactor)) * 0.5;
    for (int i = 0; i < 3; i++)
    {
      output[i] = factor * this->TemporaryUp[i] + (1.0 - factor) * target[i];
    }
    vtkMath::Normalize(output);
  }
}
