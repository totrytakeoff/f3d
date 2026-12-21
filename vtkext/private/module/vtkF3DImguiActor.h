/**
 * @class   vtkF3DImguiActor
 * @brief   A ImGui context handler and renderer
 *
 * This class is used instead of the generic vtkF3DUIActor if F3D_MODULE_UI is enabled
 */

#ifndef vtkF3DImguiActor_h
#define vtkF3DImguiActor_h

#include "F3DMassProperties.h"
#include "vtkF3DRenderer.h"
#include "vtkF3DUIActor.h"

#include <memory>
#include <string>
#include <vector>

class vtkOpenGLRenderWindow;
class vtkWindow;

class vtkF3DImguiActor : public vtkF3DUIActor
{
public:
  static vtkF3DImguiActor* New();
  vtkTypeMacro(vtkF3DImguiActor, vtkF3DUIActor);

  /**
   * Initialize the UI actor resources
   */
  void Initialize(vtkOpenGLRenderWindow* renwin) override;

  /**
   * Release the UI actor resources
   */
  void ReleaseGraphicsResources(vtkWindow* w) override;

  /**
   * Set imgui::DeltaTime, with time in seconds
   */
  void SetDeltaTime(double time) override;

protected:
  vtkF3DImguiActor();
  ~vtkF3DImguiActor() override;

private:
  struct Internals;
  std::unique_ptr<Internals> Pimpl;

  /**
   * Called at the beginning of the rendering step
   * Initialize the imgui context if needed and setup a new frame
   */
  void StartFrame(vtkOpenGLRenderWindow* renWin) override;

  /**
   * Called at the end of the rendering step
   * Finish the imgui frame and render data on the GPU
   */
  void EndFrame(vtkOpenGLRenderWindow* renWin) override;

  /**
   * Render the dropzone UI widget
   */
  void RenderDropZone() override;

  /**
   * Render the scene hierarchy UI widget
   */
  void RenderSceneHierarchy(vtkOpenGLRenderWindow* renWin) override;
  void RenderMeasurement(vtkOpenGLRenderWindow* renWin) override;
  void RenderClip(vtkOpenGLRenderWindow* renWin) override;
  void RenderToolbar(vtkOpenGLRenderWindow* renWin) override;
  void RenderContextMenu(vtkOpenGLRenderWindow* renWin) override;
  void RenderPartProperties(vtkOpenGLRenderWindow* renWin) override;
  void RenderBillOfMaterials(vtkOpenGLRenderWindow* renWin) override;
  void RenderExplode(vtkOpenGLRenderWindow* renWin) override;

  /**
   * Render the filename UI widget
   */
  void RenderFileName() override;

  /**
   * Render the metadata UI widget
   */
  void RenderMetaData() override;

  /**
   * Render the HDRI filename UI widget
   */
  void RenderHDRIFileName() override;

  /**
   * Render the cheatsheet UI widget
   */
  void RenderCheatSheet() override;

  /**
   * Render the fps UI widget
   */
  void RenderFpsCounter() override;

  /**
   * Render the animation progress bar at the bottom of the viewport.
   */
  void RenderAnimationProgressBar() override;

  /**
   * Compute the animation progress bar footprint in pixels, see base class.
   */
  double GetAnimationProgressBarHeight() const override;

  /**
   * Render the console widget
   */
  void RenderConsole(bool) override;

  /**
   * Render the console badge
   */
  void RenderConsoleBadge() override;

  /**
   * Render the notifications at the bottom left of viewport.
   * Newest to oldest, from bottom to top.
   */
  void RenderNotifications(double currentTime) override;

private:
  vtkF3DImguiActor(const vtkF3DImguiActor&) = delete;
  void operator=(const vtkF3DImguiActor&) = delete;

  /**
   * Filter text for the scene hierarchy widget
   */
  char SceneHierarchyFilter[128] = { 0 };

  /**
   * Render the text as a grey badge with the provided alpha value
   */
  void RenderBadge(const std::string& text, float alpha);

  /**
   * Compute the width of a badge
   */
  float CalcBadgeWidth(const std::string& text);

  // Bill of materials panel state. Table rows are referenced by source index
  // and filtered only when the document, view or search text changes.
  struct BOMStatistics
  {
    long long Instances = 0;
    long long Groups = 0;
    long long MissingGeometry = 0;
    long long ReferenceMissing = 0;
    long long AmbiguousReference = 0;
    long long GeometryMissing = 0;
    long long MaterialUnknown = 0;
    long long IdentityUnverified = 0;
  };
  char BOMSearch[512] = { 0 };
  bool BOMFlatView = false;
  bool BOMCacheInitialized = false;
  unsigned long long BOMCacheRevision = 0;
  bool BOMCacheFlat = false;
  std::string BOMCacheSearch;
  BOMStatistics BOMStats;
  std::string BOMWarning;
  std::vector<int> BOMVisibleRows;

  // Part properties mass estimation is only computed when the user presses
  // the button. Results and the hand-typed density are cleared whenever the
  // selection, model, units, actor matrix or explode state changes.
  char MassDensity[64] = { 0 };
  bool MassHasResult = false;
  F3DMassProperties::Result MassResult;
  std::string MassError;
  bool MassSelectionStateInitialized = false;
  vtkF3DRenderer::MassPropertiesSelectionState MassSelectionState;
  bool MassStateInitialized = false;
  vtkF3DRenderer::MassPropertiesState MassState;

  // Solid interference is computed only on demand for exactly two selected
  // parts. Results are cleared when selection, model, units, matrix or
  // explode state changes so stale volumes are never shown.
  bool InterferenceHasResult = false;
  vtkF3DRenderer::InterferenceResult InterferenceResult;
  std::string InterferenceError;
  bool InterferenceSelectionStateInitialized = false;
  vtkF3DRenderer::MassPropertiesSelectionState InterferenceSelectionState;
  bool InterferenceStateInitialized = false;
  vtkF3DRenderer::MassPropertiesState InterferenceState;
};

#endif
